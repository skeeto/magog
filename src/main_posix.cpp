// POSIX platform layer (macOS, Linux)
// $ cmake -B build && cmake --build build
//
// Threads are detached pthreads that start with asynchronous signals
// blocked, so handlers run only on the main thread. Events are
// non-blocking self-pipes. Every descriptor is close-on-exec. A path or
// name holding a null byte names nothing, rather than being cut short at
// the system call. After prospero's src/main_posix.cpp.
//
// The promises Windows keeps for free are kept here by hand:
// - Names: every create first lists its folder and refuses a name that
//   differs from an existing one only in letter case, so magog never
//   makes a pair that Windows couldn't hold.
// - Never replacing: renameat2(RENAME_NOREPLACE) on Linux and
//   renamex_np(RENAME_EXCL) on macOS, linkat, O_EXCL.
// - Share modes: flock, without waiting, so a conflict fails at once as
//   a sharing violation does. FOPEN_CREATE and FOPEN_UPDATE hold LOCK_EX,
//   FOPEN_HOLD holds LOCK_SH, and a move, removal or recycling takes
//   LOCK_EX on the file first, so a held file, or one open for writing,
//   refuses them. The locks are advisory: they bind magog alone.
// - File identity: the volume is the file system's own stable ID (the
//   volume UUID on macOS, the UUID or else statfs's f_fsid on Linux),
//   never the device number of the run, so a root's identity in
//   config.json holds across runs.
//
// HTTP requests run through cpp-httplib in a separate translation unit
// (http_httplib.cpp) behind a small C interface.
//
// This is free and unencumbered software released into the public domain.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>     // rename, renameat2, renamex_np
#include <stdlib.h>    // getenv, malloc, realpath
#include <sys/file.h>  // flock
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#  include <libproc.h>     // proc_listallpids, proc_pidpath
#  include <sys/attr.h>    // getattrlist
#  include <sys/param.h>   // for sys/mount.h
#  include <sys/mount.h>   // statfs, MNT_LOCAL
extern "C" int _NSGetExecutablePath(char *, unsigned *);
#endif
#ifdef __linux__
#  include <dlfcn.h>       // libdbus, for logind (os_keepawake)
#  include <sys/vfs.h>     // statfs
#endif
#if MAGOG_GUI
#  include <SDL3/SDL.h>
#  include "imgui.h"
#  include "imgui_impl_sdl3.h"
#  include "imgui_impl_opengl3.h"
#  undef assert  // from <assert.h> in Release, by imgui.h: base.cpp's own wins
#endif

// The platform's words (magog.cpp)
#define MAGOG_BIN  "Trash"
#define MAGOG_EXE  ""
#define MAGOG_SEP  '/'
#define MAGOG_INSTALLS 0  // no registry: installed games aren't found
#define MAGOG_CREDITS  "SDL (zlib), Mbed TLS (Apache 2.0), cpp-httplib (MIT), "
#ifdef __APPLE__
#  define MAGOG_HOSTOS   OS_MAC
#  define MAGOG_HOSTNAME "mac"
#  define MAGOG_CTRL     "Cmd+"
#  define MAGOG_DATAHOME "HOME/Library/Application Support/magog"
#  define MAGOG_GALAXY   "GOG Galaxy"
#else
#  define MAGOG_HOSTOS   OS_LINUX
#  define MAGOG_HOSTNAME "linux"
#  define MAGOG_DATAHOME "XDG_DATA_HOME/magog"
#  define MAGOG_PICKER   " It needs xdg-desktop-portal, or zenity."
#endif
#include "magog.cpp"

extern char **environ;

enum : iz {
    IOMAX        = (iz)1 << 30,  // per call: macOS fails past INT_MAX
    THREAD_STACK = (iz)1 << 20,
    SPARSEFDS    = (iz)1 << 16,  // descriptors os_fsparse can mark
    VOLCACHE     = 32,
};

struct Volume {
    u64 dev;     // st_dev of this run
    u64 blocks;  // statfs's f_blocks and f_type, so a device number
    u64 type;    //   reused by another volume misses
    u64 id;      // the stable ID, below 2^63
};

struct Os {
    u64    rng;          // atomic counter for temporary names
    Str    allow[4];     // the development guard's folders, as given and
                         //   as realpath has them: temporary, data
    Lock   vollock;      // guards the two below
    Volume vols[VOLCACHE];
    i32    nvols;
    u64    sparse[SPARSEFDS/64];  // atomic: os_fsparse'd descriptors
    void  *awake;        // macOS: the activity held while transferring
    i32    awakefd;      // Linux: logind's inhibitor, plus one, or 0
    void  *gui;          // the window (gui_sdl.cpp), or null
};

// True if a string cannot cross the system call boundary intact.
static b32 hasnul(Str s)
{
    return cut(s, 0).ok;
}

static char *cstr(Arena *a, Str s)
{
    char *r = alloc<char>(a, s.len+1);
    copybytes(r, s.data, s.len);
    return r;
}

static Str fromcstr(char const *s)
{
    return {(u8 *)s, s ? (iz)__builtin_strlen(s) : 0};
}

static b32 writeall(i32 fd, Str s)
{
    for (iz off = 0; off < s.len;) {
        iz len = s.len-off<IOMAX ? s.len-off : IOMAX;
        iz n   = write(fd, s.data+off, (uz)len);
        if (n < 0) {
            if (errno == EINTR) continue;
            return 0;
        }
        off += n;
    }
    return 1;
}

// The last component of a path, after its last slash.
static Str basename(Str p)
{
    iz i = p.len;
    for (; i>0 && p[i-1]!='/'; i--) {}
    return cuthead(p, i);
}

// The folder holding a path's last component: "/" for one at the root,
// "." for a bare name.
static Str dirname(Str p)
{
    iz i = p.len;
    for (; i>0 && p[i-1]!='/'; i--) {}
    for (; i>1 && p[i-1]=='/'; i--) {}
    return i ? takehead(p, i) : Str{"."};
}

// Put what was written on the disk. On macOS plain fsync reaches the
// drive but not its platters, so the data folder's few files and logs
// use F_FULLFSYNC.
static b32 fullsync(i32 fd)
{
    #ifdef __APPLE__
    if (!fcntl(fd, F_FULLFSYNC)) {
        return 1;
    }
    #endif
    return !fsync(fd);
}


// The development guard: with MAGOG_DEVGUARD, the primitives that change
// a file system refuse any path not absolute, not strictly below one of
// the allowed folders, with a "." or ".." component, or through a link
// below the folder. Refusals are reported on standard error, since they
// are always a bug.

static b32 haslinkat(Arena scratch, Str p, iz from);

static b32 below(Str p, Str dir)
{
    if (!dir.len || p.len<=dir.len+1 || p[dir.len]!='/') {
        return 0;
    }
    for (iz i = 0; i < dir.len; i++) {
        if (p[i] != dir[i]) return 0;
    }
    return 1;
}

static b32 plainabs(Str p)
{
    if (!p.len || p[0]!='/') {
        return 0;
    }
    for (Cut c = {{}, cuthead(p, 1), 1}; c.ok;) {
        c = cut(c.tail, '/');
        if (c.head=="." || c.head=="..") {
            return 0;
        }
    }
    return 1;
}

static b32 guardok(Os *os, Arena scratch, Str p)
{
#if MAGOG_DEVGUARD
    if (plainabs(p) && !hasnul(p)) {
        for (iz i = 0; i < countof(os->allow); i++) {
            Str dir = os->allow[i];
            if (below(p, dir) && !haslinkat(scratch, p, dir.len)) {
                return 1;
            }
        }
    }
    // Control characters escaped, so the message can't drive a terminal
    Buf b(&scratch, p.len*4 + 64);
    print(&b, "magog: development guard refused ");
    for (iz i = 0; i < p.len; i++) {
        if (p[i]<0x20 || p[i]==0x7f) {
            print(&b, "\\x");
            printhex(&b, p[i], 2);
        } else {
            putbyte(&b, p[i]);
        }
    }
    print(&b, "\n");
    writeall(2, finish(&b));
    errno = EACCES;
    return 0;
#else
    (void)os; (void)scratch; (void)p;
    return 1;
#endif
}

// Whether p is one of the guard's folders itself, which os_mkdirs may
// make: the data folder doesn't exist before the first run.
static b32 guardroot(Os *os, Str p)
{
    for (iz i = 0; i < countof(os->allow); i++) {
        if (os->allow[i].len && p==os->allow[i]) {
            return 1;
        }
    }
    return 0;
}

// The path for a call that changes the file system, null-terminated, or
// null if the guard refuses it.
static char *guardpath(Os *os, Arena *a, Str path)
{
    if (!path.len || hasnul(path) || !guardok(os, *a, path)) {
        return 0;
    }
    return cstr(a, path);
}

[[noreturn]] static void os_oom()
{
    writeall(2, "magog: out of memory\n");
    _exit(2);
}


// Memory

static iz pagesize()
{
    return (iz)sysconf(_SC_PAGESIZE);
}

// Reservations are mapped inaccessible and made writable as committed.
static Region *os_reserve(Os *, iz cap)
{
    iz page = pagesize();
    cap += -cap & (page - 1);
    byte *p = (byte *)mmap(0, (uz)cap, PROT_NONE, MAP_PRIVATE|MAP_ANON, -1, 0);
    if (p == MAP_FAILED) {
        return 0;
    }
    if (mprotect(p, (uz)page, PROT_READ|PROT_WRITE)) {
        munmap(p, (uz)cap);
        return 0;
    }
    iz      hdr = (iz)sizeof(Region) + (-(iz)sizeof(Region) & 63);
    Region *r   = (Region *)p;
    r->base      = p + hdr;
    r->cap       = cap - hdr;
    r->committed = page - hdr;
    return r;
}

static b32 os_commit(Region *r, iz upto)
{
    if (upto <= r->committed) {
        return 1;
    }
    uz    page = (uz)pagesize();
    byte *lo   = (byte *)((uz)(r->base + r->committed) & -page);
    byte *hi   = r->base + upto;
    if (mprotect(lo, (uz)(hi - lo), PROT_READ|PROT_WRITE)) {
        return 0;
    }
    r->committed = upto;
    return 1;
}

static void os_release(Os *, Region *r)
{
    byte *p = (byte *)r;
    munmap(p, (uz)(r->base + r->cap - p));
}


// Time

static i64 os_ticks(Os *)
{
    struct timespec ts = {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (i64)ts.tv_sec*1000000 + ts.tv_nsec/1000;
}

static i64 os_time(Os *)
{
    struct timespec ts = {};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (i64)ts.tv_sec*1000 + ts.tv_nsec/1000000;
}

static i64 os_utcoffset(Os *, i64 ms)
{
    time_t    t  = (time_t)(ms>=0 ? ms/1000 : (ms - 999)/1000);
    struct tm tm = {};
    return localtime_r(&t, &tm) ? (i64)tm.tm_gmtoff*1000 : 0;
}

static void os_sleep(Os *, i32 ms)
{
    struct timespec ts = {ms/1000, (long)(ms%1000)*1000000};
    while (nanosleep(&ts, &ts) && errno==EINTR) {}
}


// Files

static i64 mtimems(struct stat *st)
{
    #ifdef __APPLE__
    struct timespec t = st->st_mtimespec;
    #else
    struct timespec t = st->st_mtim;
    #endif
    return (i64)t.tv_sec*1000 + t.tv_nsec/1000000;
}

// A cloud placeholder whose data isn't on this computer (macOS).
static b32 dataless(struct stat *st)
{
    #ifdef __APPLE__
    return !!(st->st_flags & 0x40000000);  // SF_DATALESS
    #else
    (void)st;
    return 0;
    #endif
}

// Fewer blocks than its size needs: holes. A compressed file looks the
// same, and is as unwelcome where sparse files are refused.
static b32 sparsefile(struct stat *st)
{
    return S_ISREG(st->st_mode) && (i64)st->st_blocks*512<(i64)st->st_size;
}

static Str os_readat(Os *, Arena *a, Str path, i64 off, iz len)
{
    if (!path.len || hasnul(path) || off<0 || len<0) {
        return {};
    }
    Arena tmp = *a;
    i32   fd  = open(cstr(&tmp, path), O_RDONLY|O_NONBLOCK|O_CLOEXEC);
    if (fd < 0) {
        return {};
    }
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
        close(fd);
        return {};
    }
    i64 avail = (i64)st.st_size>off ? (i64)st.st_size-off : 0;
    iz  want  = avail<len ? (iz)avail : len;

    Arena save = *a;
    Str   data = {allocbytes(a, want), 0};
    while (data.len < want) {
        iz n = want - data.len;
        n = n<IOMAX ? n : IOMAX;
        n = pread(fd, data.data+data.len, (uz)n, (off_t)(off+data.len));
        if (n<0 && errno==EINTR) {
            continue;
        } else if (n < 0) {
            close(fd);
            *a = save;
            return {};
        } else if (!n) {
            break;  // shrank while reading
        }
        data.len += n;
    }
    close(fd);
    a->beg = (byte *)(data.data + data.len);
    return data;
}

static Stat os_stat(Os *, Arena scratch, Str path)
{
    Stat r = {};
    struct stat st;
    if (!path.len || hasnul(path) || stat(cstr(&scratch, path), &st)) {
        return r;
    }
    r.exists = 1;
    r.isdir  = S_ISDIR(st.st_mode);
    r.size   = S_ISREG(st.st_mode) ? (i64)st.st_size : 0;
    r.mtime  = mtimems(&st);
    return r;
}

static Str os_read(Os *os, Arena *a, Str path, iz max)
{
    Stat st = os_stat(os, *a, path);
    if (!st.exists || st.isdir || st.size>max) {
        return {};
    }
    return os_readat(os, a, path, 0, max);
}

// The temporary sibling reaches the disk before the rename makes it
// visible, and the rename before this returns.
static b32 os_write(Os *os, Arena scratch, Str path, Str data)
{
    if (hasnul(path)) {
        return 0;
    }
    u64 n = __atomic_add_fetch(&os->rng, 1, __ATOMIC_RELAXED);
    n = (n ^ (u64)os_time(os)<<20 ^ (u64)getpid()<<44) * 1111111111111111111u;
    Buf b(&scratch, path.len+32);
    print(&b, path);
    putbyte(&b, '.');
    printhex(&b, n>>16, 12);
    print(&b, ".tmp");
    char *tmp = guardpath(os, &scratch, finish(&b));
    char *dst = guardpath(os, &scratch, path);
    if (!tmp || !dst) {
        return 0;
    }

    // Credentials live here: this user's alone
    i32 fd = open(tmp, O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC, 0600);
    if (fd < 0) {
        return 0;
    }
    b32 ok = writeall(fd, data) && fullsync(fd);
    ok &= !close(fd);
    ok = ok && !rename(tmp, dst);
    if (!ok) {
        unlink(tmp);
        return 0;
    }
    i32 dir = open(cstr(&scratch, dirname(path)), O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    if (dir >= 0) {
        fsync(dir);  // the rename itself
        close(dir);
    }
    return 1;
}

static b32 os_mkdirs(Os *os, Arena scratch, Str path)
{
    if (!path.len || hasnul(path) || path[0]!='/') {
        return 0;
    }
    if (!guardroot(os, path) && !guardok(os, scratch, path)) {
        return 0;
    }
    char *p = cstr(&scratch, path);
    for (iz i = 1; i <= path.len; i++) {
        if (i<path.len && p[i]!='/') {
            continue;
        }
        char save = p[i];
        p[i] = 0;
        struct stat st;
        if (stat(p, &st)) {
#if MAGOG_DEVGUARD
            // Nothing above a guard folder: only it and what is below it
            Str made  = {(u8 *)p, i};
            b32 under = guardroot(os, made);
            for (iz k = 0; k < countof(os->allow); k++) {
                under |= below(made, os->allow[k]);
            }
            if (!under) {
                return 0;
            }
#endif
            if (mkdir(p, 0700) && (stat(p, &st) || !S_ISDIR(st.st_mode))) {
                return 0;
            }
        } else if (!S_ISDIR(st.st_mode)) {
            return 0;
        }
        p[i] = save;
    }
    return 1;
}


// File identities

static u64 hashbytes(u8 const *p, iz len)
{
    u64 h = 0x100;
    for (iz i = 0; i < len; i++) {
        h ^= p[i];
        h *= 1111111111111111111u;
    }
    return h ^ h>>32;
}

#ifdef __linux__
// The hash of the UUID of the file system on block device dev, from the
// names in /dev/disk/by-uuid, or 0 if none links to it (btrfs, tmpfs,
// and network and FUSE file systems have no block device of their own).
static u64 uuidof(u64 dev)
{
    DIR *d = opendir("/dev/disk/by-uuid");
    if (!d) {
        return 0;
    }
    u64 r = 0;
    for (struct dirent *e; !r && (e = readdir(d));) {
        struct stat st;
        if (e->d_name[0]!='.' && !fstatat(dirfd(d), e->d_name, &st, 0) &&
                S_ISBLK(st.st_mode) && (u64)st.st_rdev==dev) {
            Str name = fromcstr(e->d_name);
            r = hashbytes(name.data, name.len) | 1;
        }
    }
    closedir(d);
    return r;
}
#endif

// The stable ID of the volume of st_dev dev, from a file on it: its
// descriptor if fd >= 0, else its path. Cached per device, checked
// against statfs so that a reused device number misses.
static u64 volumeid(Os *os, u64 dev, i32 fd, char const *path)
{
    struct statfs fs;
    if (fd>=0 ? fstatfs(fd, &fs) : statfs(path, &fs)) {
        return dev & ~((u64)1 << 63);  // not cached
    }
    u64 blocks = (u64)fs.f_blocks;
    u64 type   = (u64)fs.f_type;

    os_lock(&os->vollock);
    for (i32 i = 0; i < os->nvols; i++) {
        Volume *v = os->vols + i;
        if (v->dev==dev && v->blocks==blocks && v->type==type) {
            u64 id = v->id;
            os_unlock(&os->vollock);
            return id;
        }
    }
    os_unlock(&os->vollock);

    u64 id = dev;
    #ifdef __APPLE__
    // The volume's UUID, which APFS and HFS+ keep for good
    struct attrlist al = {};
    al.bitmapcount = ATTR_BIT_MAP_COUNT;
    al.volattr     = ATTR_VOL_INFO | ATTR_VOL_UUID;
    struct __attribute((packed, aligned(4))) {
        u32 len;
        u8  uuid[16];
    } buf = {};
    if (!getattrlist(fs.f_mntonname, &al, &buf, sizeof(buf), 0)) {
        id = hashbytes(buf.uuid, 16);
    }
    #else
    // The file system's UUID, else f_fsid: derived from the UUID on
    // btrfs, zero on some others, where the device number of the run
    // has to do (XFS's f_fsid is only that)
    u64 uuid = uuidof(dev);
    u64 lo   = (u32)fs.f_fsid.__val[0];
    u64 hi   = (u32)fs.f_fsid.__val[1];
    if (uuid) {
        id = uuid;
    } else if (lo || hi) {
        id = lo | hi<<32;
    }
    #endif
    id &= ~((u64)1 << 63);  // config.json reads it as a non-negative integer

    os_lock(&os->vollock);
    i32 slot = -1;
    for (i32 i = 0; i < os->nvols && slot<0; i++) {
        slot = os->vols[i].dev==dev ? i : -1;
    }
    if (slot<0 && os->nvols<VOLCACHE) {
        slot = os->nvols++;
    }
    if (slot >= 0) {
        os->vols[slot] = {dev, blocks, type, id};
    }
    os_unlock(&os->vollock);
    return id;
}

static FileId fileid(Os *os, struct stat *st, i32 fd, char const *path)
{
    FileId r  = {};
    r.volume  = volumeid(os, (u64)st->st_dev, fd, path);
    r.index   = (u64)st->st_ino;
    r.size    = S_ISREG(st->st_mode) ? (i64)st->st_size : 0;
    r.mtime   = mtimems(st);
    r.links   = (i32)st->st_nlink;
    r.isdir   = S_ISDIR(st->st_mode);
    r.reparse = S_ISLNK(st->st_mode) || dataless(st);
    r.sparse  = sparsefile(st);
    r.ok      = 1;
    return r;
}

// The identity of a path itself, not following a final link. A mount
// point is not a reparse point here, unlike a mounted folder on Windows:
// on POSIX a library is often a whole volume, its root the mount point.
// Mounts below a root still count, through os_list and os_haslink.
static FileId os_fileid(Os *os, Arena scratch, Str path)
{
    if (!path.len || hasnul(path)) {
        return {};
    }
    char       *p = cstr(&scratch, path);
    struct stat st;
    if (lstat(p, &st)) {
        return {};
    }
    // A link's own volume is its folder's: statfs would follow it
    char *at = S_ISLNK(st.st_mode) ? cstr(&scratch, dirname(path)) : p;
    return fileid(os, &st, -1, at);
}

static i64 os_diskfree(Os *, Arena scratch, Str path)
{
    struct statvfs fs;
    if (!path.len || hasnul(path) || statvfs(cstr(&scratch, path), &fs)) {
        return -1;
    }
    u64 avail = (u64)fs.f_bavail * (u64)fs.f_frsize;
    return avail>(u64)0x7fffffffffffffff ? 0x7fffffffffffffff : (i64)avail;
}

#ifdef __linux__
// The type of the file system on device dev, from /proc/self/mountinfo,
// whose third field is the device as "major:minor" and whose type
// follows the " - " separator. Null if not found.
static Str mounttype(Arena *a, u64 dev)
{
    Str info = {};
    i32 fd   = open("/proc/self/mountinfo", O_RDONLY|O_CLOEXEC);
    if (fd >= 0) {
        Buf b(a, 1<<16);
        for (;;) {
            u8 tmp[4096];
            iz n = read(fd, tmp, sizeof(tmp));
            if (n<0 && errno==EINTR) continue;
            if (n <= 0) break;
            print(&b, Str{tmp, n});
        }
        close(fd);
        info = finish(&b);
    }
    u64 major = (dev >> 8 & 0xfff) | (dev >> 32 & ~(u64)0xfff);
    u64 minor = (dev & 0xff) | (dev >> 12 & ~(u64)0xff);
    Buf want(a, 48);
    print(&want, (i64)major);
    putbyte(&want, ':');
    print(&want, (i64)minor);
    Str key = finish(&want);
    for (Cut line = {{}, info, 1}; line.ok;) {
        line = cut(line.tail, '\n');
        Cut f = cut(line.head, ' ');  // mount ID
        f = cut(f.tail, ' ');         // parent ID
        f = cut(f.tail, ' ');         // major:minor
        if (f.head != key) {
            continue;
        }
        for (Str rest = f.tail; rest.len;) {
            Cut sep = cut(rest, ' ');
            if (sep.head == "-") {
                return cut(sep.tail, ' ').head;
            }
            rest = sep.tail;
        }
    }
    return {};
}
#endif

static b32 os_volumeok(Os *, Arena scratch, Str path)
{
    if (!path.len || hasnul(path)) {
        return 0;
    }
    char *p = cstr(&scratch, path);
    #ifdef __APPLE__
    // The two capabilities the Windows layer checks
    struct statfs fs;
    if (statfs(p, &fs)) {
        return 0;
    }
    struct attrlist al = {};
    al.bitmapcount = ATTR_BIT_MAP_COUNT;
    al.volattr     = ATTR_VOL_INFO | ATTR_VOL_CAPABILITIES;
    struct __attribute((packed, aligned(4))) {
        u32                    len;
        vol_capabilities_attr_t caps;
    } buf = {};
    if (getattrlist(fs.f_mntonname, &al, &buf, sizeof(buf), 0)) {
        return 0;
    }
    u32 want  = VOL_CAP_FMT_HARDLINKS | VOL_CAP_FMT_PERSISTENTOBJECTIDS;
    u32 have  = buf.caps.capabilities[VOL_CAPABILITIES_FORMAT];
    u32 known = buf.caps.valid[VOL_CAPABILITIES_FORMAT];
    return (have & known & want) == want;
    #else
    // FAT and exFAT have no hard links nor stable inode numbers, and nor
    // has FUSE in general, but for ntfs-3g (fuseblk). NFS and SMB shares
    // can't keep flock's share modes between machines.
    enum : u32 {
        MSDOS = 0x4d44,
        EXFAT = 0x2011bab0,
        FUSE  = 0x65735546,
        NFS   = 0x6969,
        CIFS  = 0xff534d42,
        SMB2  = 0xfe534d42,
    };
    struct statfs fs;
    struct stat   st;
    if (statfs(p, &fs) || stat(p, &st)) {
        return 0;
    }
    u32 type = (u32)fs.f_type;
    if (type==MSDOS || type==EXFAT || type==NFS || type==CIFS || type==SMB2) {
        return 0;
    } else if (type == FUSE) {
        return mounttype(&scratch, (u64)st.st_dev) == "fuseblk";
    }
    return 1;
    #endif
}

// Whether a component of p past its first from bytes is a symbolic link
// or a mount point (a change of device, which Windows would show as a
// reparse point), or can't be told. A missing component ends the walk:
// nothing exists past it.
static b32 haslinkat(Arena scratch, Str p, iz from)
{
    char       *s = cstr(&scratch, p);
    struct stat st;
    char        save = s[from];
    s[from] = 0;
    i32 r   = stat(from ? s : "/", &st);
    i32 err = errno;
    s[from] = save;
    if (r) {
        return err!=ENOENT && err!=ENOTDIR;
    }
    dev_t dev = st.st_dev;
    for (iz end = from+1; end <= p.len; end++) {
        if (end<p.len && s[end]!='/') {
            continue;
        } else if (s[end-1] == '/') {
            continue;  // an empty component
        }
        save   = s[end];
        s[end] = 0;
        r      = lstat(s, &st);
        err    = errno;
        s[end] = save;
        if (r) {
            return err!=ENOENT && err!=ENOTDIR;
        } else if (S_ISLNK(st.st_mode) || st.st_dev!=dev) {
            return 1;
        }
    }
    return 0;
}

static b32 os_haslink(Os *, Arena scratch, Str path, iz from)
{
    if (from<0 || from>path.len || hasnul(path)) {
        return 1;
    }
    return haslinkat(scratch, path, from);
}

static Dirent *os_list(Os *os, Arena *a, Str path)
{
    if (!path.len || hasnul(path)) {
        return 0;
    }
    Arena tmp = *a;
    i32   fd  = open(cstr(&tmp, path), O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    if (fd < 0) {
        return 0;
    }
    struct stat self;
    DIR *dir = fstat(fd, &self) ? 0 : fdopendir(fd);
    if (!dir) {
        close(fd);
        return 0;
    }

    Dirent *head = 0;
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(dir);
        if (!e) {
            head = errno ? 0 : head;  // cut short is no listing
            break;
        }
        Str name = fromcstr(e->d_name);
        if (name == "." || name == "..") {
            continue;
        }
        struct stat st;
        if (fstatat(fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW)) {
            continue;
        }
        b32 link = S_ISLNK(st.st_mode);
        b32 isdir = S_ISDIR(st.st_mode);
        if (link) {
            struct stat to;
            isdir = !fstatat(fd, e->d_name, &to, 0) && S_ISDIR(to.st_mode);
        }
        Dirent *d = alloc<Dirent>(a);
        d->name    = clone(a, name);
        d->size    = S_ISREG(st.st_mode) ? (i64)st.st_size : 0;
        d->mtime   = mtimems(&st);
        d->isdir   = isdir;
        d->reparse = link || dataless(&st) || st.st_dev!=self.st_dev;
        d->sparse  = sparsefile(&st);
        d->next    = head;
        head = d;
    }
    closedir(dir);  // also closes fd
    (void)os;
    return head;
}

static b32 os_isempty(Os *, Arena scratch, Str path)
{
    if (!path.len || hasnul(path)) {
        return 0;
    }
    DIR *dir = opendir(cstr(&scratch, path));
    if (!dir) {
        return 0;
    }
    b32 empty = 1;
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(dir);
        if (!e) {
            empty &= !errno;
            break;
        }
        Str name = fromcstr(e->d_name);
        if (name!="." && name!="..") {
            empty = 0;
            break;
        }
    }
    closedir(dir);
    return empty;
}

// Whether the folder holding path has an entry whose name differs from
// path's last component only in letter case, other than self (the source
// of a case-only rename). Creating it would make two names that Windows
// couldn't hold, and that scan.cpp's case-folded maps would confuse.
static b32 casetaken(Arena scratch, Str path, Str self)
{
    Str  name = basename(path);
    DIR *dir  = opendir(cstr(&scratch, dirname(path)));
    if (!dir) {
        return 0;  // no folder: the create fails anyway
    }
    b32 taken = 0;
    for (struct dirent *e; !taken && (e = readdir(dir));) {
        Str other = fromcstr(e->d_name);
        taken = equalfold(other, name) && !(self.len && other==self);
    }
    closedir(dir);
    return taken;
}


// File handles

static b32 sparsebit(Os *os, iz fd)
{
    if (fd<0 || fd>=SPARSEFDS) {
        return 0;
    }
    u64 w = __atomic_load_n(os->sparse + fd/64, __ATOMIC_RELAXED);
    return (w >> (fd%64)) & 1;
}

static void setsparse(Os *os, iz fd, b32 on)
{
    if (fd<0 || fd>=SPARSEFDS) {
        return;
    }
    u64 bit = (u64)1 << (fd%64);
    if (on) {
        __atomic_fetch_or(os->sparse + fd/64, bit, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_and(os->sparse + fd/64, ~bit, __ATOMIC_RELAXED);
    }
}

static iz os_fopen(Os *os, Arena scratch, Str path, i32 mode)
{
    if (!path.len || hasnul(path)) {
        return -1;
    }
    char *p     = 0;
    i32   flags = O_RDONLY|O_NONBLOCK|O_CLOEXEC;
    i32   lock  = 0;
    switch (mode) {
    case FOPEN_READ:
    case FOPEN_UNBUFFERED:
        p = cstr(&scratch, path);
        break;
    case FOPEN_CREATE:
        p     = guardpath(os, &scratch, path);
        flags = O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC;
        lock  = LOCK_EX;
        if (p && casetaken(scratch, path, {})) {
            return -1;
        }
        break;
    case FOPEN_UPDATE:
        p     = guardpath(os, &scratch, path);
        flags = O_RDWR|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC;
        lock  = LOCK_EX;
        break;
    case FOPEN_HOLD:
        p     = cstr(&scratch, path);
        flags = O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC;
        lock  = LOCK_SH;
        break;
    }
    if (!p) {
        return -1;
    }

    i32 fd = -1;
    #ifdef __linux__
    if (mode == FOPEN_UNBUFFERED) {
        fd = open(p, flags|O_DIRECT);  // refused by some (tmpfs)
    }
    #endif
    if (fd < 0) {
        fd = open(p, flags, 0666);
    }
    if (fd < 0) {
        return -1;
    }
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || (lock && flock(fd, lock|LOCK_NB))) {
        close(fd);
        if (mode == FOPEN_CREATE) {
            unlink(p);  // can't be: it was just made, by this process
        }
        return -1;
    }
    #ifdef __APPLE__
    if (mode == FOPEN_UNBUFFERED) {
        fcntl(fd, F_NOCACHE, 1);
    }
    #endif
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK);
    setsparse(os, fd, 0);
    return fd;
}

static iz os_fread(Os *, iz f, u8 *buf, iz len, i64 off)
{
    iz got = 0;
    while (got < len) {
        iz n = len-got<IOMAX ? len-got : IOMAX;
        n = pread((i32)f, buf+got, (uz)n, (off_t)(off+got));
        if (n<0 && errno==EINTR) {
            continue;
        } else if (n < 0) {
            return -1;
        } else if (!n) {
            break;
        }
        got += n;
    }
    return got;
}

static b32 os_fwrite(Os *, iz f, Str data, i64 off)
{
    for (iz done = 0; done < data.len;) {
        iz n = data.len-done<IOMAX ? data.len-done : IOMAX;
        n = pwrite((i32)f, data.data+done, (uz)n, (off_t)(off+done));
        if (n<0 && errno==EINTR) {
            continue;
        } else if (n <= 0) {
            return 0;
        }
        done += n;
    }
    return 1;
}

// The space is reserved, as SetEndOfFile does on Windows, so the
// free-space check that transfer.cpp makes before it stays honest. A
// file marked sparse, or a file system that can't reserve, just grows.
static b32 os_fsetsize(Os *os, iz f, i64 size)
{
    i32         fd = (i32)f;
    struct stat st;
    if (size<0 || fstat(fd, &st)) {
        return 0;
    }
    if (!sparsebit(os, f) && size>(i64)st.st_size) {
        #ifdef __APPLE__
        fstore_t fs = {};
        fs.fst_flags   = F_ALLOCATECONTIG | F_ALLOCATEALL;
        fs.fst_posmode = F_PEOFPOSMODE;
        fs.fst_length  = (off_t)(size - (i64)st.st_size);
        if (fcntl(fd, F_PREALLOCATE, &fs)) {
            fs.fst_flags = F_ALLOCATEALL;
            if (fcntl(fd, F_PREALLOCATE, &fs) && (errno==ENOSPC || errno==EDQUOT)) {
                return 0;
            }
        }
        #else
        i32 r = 0;
        while ((r = fallocate(fd, 0, 0, (off_t)size)) && errno==EINTR) {}
        if (r && errno!=EOPNOTSUPP && errno!=ENOSYS) {
            return 0;  // out of space or quota, or an I/O error
        }
        #endif
    }
    return !ftruncate(fd, (off_t)size);
}

static b32 os_fsparse(Os *os, iz f)
{
    if (f<0 || f>=SPARSEFDS) {
        return 0;
    }
    setsparse(os, f, 1);
    return 1;
}

// On macOS a barrier keeps the writes after it ordered after it, which is
// what transfer.cpp needs (the data before the .state that claims it),
// without F_FULLFSYNC's cost.
static b32 os_fflush(Os *, iz f)
{
    #ifdef __APPLE__
    if (!fcntl((i32)f, 85)) {  // F_BARRIERFSYNC
        return 1;
    }
    #endif
    return !fsync((i32)f);
}

static FileId os_ffileid(Os *os, iz f)
{
    struct stat st;
    if (fstat((i32)f, &st)) {
        return {};
    }
    return fileid(os, &st, (i32)f, 0);
}

static void os_fclose(Os *os, iz f)
{
    if (f != -1) {
        setsparse(os, f, 0);
        close((i32)f);
    }
}


// Changes, one level at a time, never replacing anything
//
// A move, removal or recycling opens the file itself (O_NOFOLLOW), checks
// its identity on that descriptor, and takes LOCK_EX without waiting,
// which fails while another holds it. It then acts on the name, once a
// last look shows the name is still that file. Unlike Windows, which
// acts through the handle, a swap of names in between can't be ruled
// out, only made unlikely.

// The file at p for a move or removal, locked: a regular file, not a
// link, and want's if want.ok. -1 otherwise.
static i32 openchecked(Os *os, char const *p, FileId want, struct stat *st)
{
    i32 fd = open(p, O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    if (fstat(fd, st) || !S_ISREG(st->st_mode) ||
            (want.ok && !sameid(fileid(os, st, fd, 0), want)) ||
            flock(fd, LOCK_EX|LOCK_NB)) {
        close(fd);
        errno = EACCES;
        return -1;
    }
    return fd;
}

// Whether the name p is still the file st describes.
static b32 stillthere(char const *p, struct stat *st)
{
    struct stat now;
    return !lstat(p, &now) && now.st_dev==st->st_dev && now.st_ino==st->st_ino;
}

static b32 os_mkdir(Os *os, Arena scratch, Str path)
{
    char *p = guardpath(os, &scratch, path);
    return p && !casetaken(scratch, path, {}) && !mkdir(p, 0777);
}

// Rename without replacing. A file system without the call gets a link
// and an unlink, which also never replaces.
static b32 noreplace(char const *from, char const *to)
{
    #ifdef __APPLE__
    if (!renamex_np(from, to, RENAME_EXCL)) {
        return 1;
    } else if (errno!=ENOTSUP && errno!=EINVAL) {
        return 0;
    }
    #else
    if (!renameat2(AT_FDCWD, from, AT_FDCWD, to, RENAME_NOREPLACE)) {
        return 1;
    } else if (errno!=EINVAL && errno!=ENOSYS) {
        return 0;
    }
    #endif
    if (linkat(AT_FDCWD, from, AT_FDCWD, to, 0)) {
        return 0;
    }
    unlink(from);
    return 1;
}

static b32 os_move(Os *os, Arena scratch, Str from, Str to, FileId want)
{
    char *src = guardpath(os, &scratch, from);
    char *dst = guardpath(os, &scratch, to);
    if (!src || !dst) {
        return 0;
    }
    struct stat st;
    i32 fd = openchecked(os, src, want, &st);
    if (fd < 0) {
        return 0;
    }
    // Only the letter case changes: the name taken is the source's own
    Str  name     = basename(from);
    b32  caseonly = dirname(from)==dirname(to) && equalfold(name, basename(to)) &&
                    name!=basename(to);
    b32  ok       = !casetaken(scratch, to, caseonly ? name : Str{}) &&
                    stillthere(src, &st);
    if (ok && caseonly) {
        // A case-insensitive volume (macOS) sees the target as taken
        ok = noreplace(src, dst) ||
             (errno==EEXIST && stillthere(dst, &st) && !rename(src, dst));
    } else if (ok) {
        ok = noreplace(src, dst);
    }
    close(fd);
    return ok;
}

// The existing file is held (LOCK_SH, so not while another writes it)
// while the link is made, then the link checked to be that file.
static b32 os_hardlink(Os *os, Arena scratch, Str existing, Str link)
{
    char *src = guardpath(os, &scratch, existing);
    char *dst = guardpath(os, &scratch, link);
    if (!src || !dst) {
        return 0;
    }
    i32 fd = open(src, O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if (fd < 0) {
        return 0;
    }
    struct stat st;
    b32 ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && !flock(fd, LOCK_SH|LOCK_NB) &&
             !casetaken(scratch, link, {}) && stillthere(src, &st) &&
             !linkat(AT_FDCWD, src, AT_FDCWD, dst, 0);
    if (ok && !stillthere(dst, &st)) {
        unlink(dst);  // can't be, but if so, not a link to this file
        ok = 0;
    }
    close(fd);
    return ok;
}

static b32 os_remove(Os *os, Arena scratch, Str path, FileId want)
{
    char *p = guardpath(os, &scratch, path);
    if (!p) {
        return 0;
    }
    struct stat st;
    i32 fd = openchecked(os, p, want, &st);
    if (fd < 0) {
        return 0;
    }
    b32 ok = stillthere(p, &st) && !unlink(p);
    close(fd);
    return ok;
}

static b32 os_rmdir(Os *os, Arena scratch, Str path)
{
    char       *p = guardpath(os, &scratch, path);
    struct stat st;
    return p && !lstat(p, &st) && S_ISDIR(st.st_mode) && !rmdir(p);
}

// For magog selftest: a symbolic link stands in for a junction.
static b32 os_mkjunction(Os *os, Arena scratch, Str link, Str target)
{
    char *p = guardpath(os, &scratch, link);
    return p && !hasnul(target) && !symlink(cstr(&scratch, target), p);
}

static b32 os_rmjunction(Os *os, Arena scratch, Str link)
{
    // The guard sees the link itself as one: check its folder
    Str dir = dirname(link);
    if (!link.len || hasnul(link) || !guardok(os, scratch, dir)) {
        return 0;
    }
    char       *p = cstr(&scratch, link);
    struct stat st;
    return !lstat(p, &st) && S_ISLNK(st.st_mode) && !unlink(p);
}


// The Trash
//
// Recycling moves the file into a folder: no size limit applies, and
// nothing is ever deleted for good (TRASH_NUKED never happens). The file
// is opened and locked as for a removal first.

#ifdef __APPLE__
// The Objective-C runtime's C functions, with Foundation and AppKit
// linked for their classes
extern "C" void *objc_getClass(char const *);
extern "C" void *sel_registerName(char const *);
extern "C" void  objc_msgSend();
extern "C" void *objc_autoreleasePoolPush();
extern "C" void  objc_autoreleasePoolPop(void *);

template<typename R = void *, typename... A>
static R objcsend(void *o, char const *sel, A... a)
{
    using F = R (*)(void *, void *, A...);
    return ((F)(void *)objc_msgSend)(o, sel_registerName(sel), a...);
}

// An autoreleased NSString.
static void *nsstring(char const *s)
{
    return objcsend(objc_getClass("NSString"), "stringWithUTF8String:", s);
}

static TrashInfo os_trashinfo(Os *, Arena scratch, Str path)
{
    TrashInfo r = {};
    r.capacity = r.used = r.items = r.volsize = -1;
    struct statfs fs;
    if (!path.len || hasnul(path) || statfs(cstr(&scratch, path), &fs)) {
        return r;
    }
    r.volsize = (i64)fs.f_blocks * (i64)fs.f_bsize;
    r.nolimit = 1;
    // The Finder has no Trash for a network or read-only volume
    r.ok      = (fs.f_flags & MNT_LOCAL) && !(fs.f_flags & MNT_RDONLY);
    return r;
}

static i32 os_trash(Os *os, Arena scratch, Str path, FileId want, i32)
{
    char *p = guardpath(os, &scratch, path);
    if (!p) {
        return TRASH_FAIL;
    }
    struct stat st;
    i32 fd = open(p, O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if (fd<0 || fstat(fd, &st) || !S_ISREG(st.st_mode) ||
            (want.ok && !sameid(fileid(os, &st, fd, 0), want))) {
        if (fd >= 0) close(fd);
        return TRASH_NOTFILE;
    } else if (flock(fd, LOCK_EX|LOCK_NB) || !stillthere(p, &st)) {
        close(fd);
        return TRASH_FAIL;
    }

    void *pool = objc_autoreleasePoolPush();
    void *fm   = objcsend(objc_getClass("NSFileManager"), "defaultManager");
    void *url  = objcsend(objc_getClass("NSURL"), "fileURLWithPath:", nsstring(p));
    void *made = 0;
    void *err  = 0;
    b32   ok   = url && objcsend<signed char>(fm, "trashItemAtURL:resultingItemURL:error:",
                                              url, &made, &err);
    char const *to = ok && made ? objcsend<char const *>(made, "fileSystemRepresentation") : 0;
    i32 r = !ok ? TRASH_FAIL : to && stillthere(to, &st) ? TRASH_OK : TRASH_FAIL;
    objc_autoreleasePoolPop(pool);
    close(fd);
    return r;
}

#else
// The freedesktop.org Trash specification, 1.0: the home trash for files
// on its volume, else the volume's own ($topdir/.Trash/$uid, if an
// administrator made .Trash, sticky and no link, else $topdir/.Trash-$uid).

struct TrashDir {
    Str dir;  // holds files/ and info/
    Str top;  // the volume's top folder, or null for the home trash
    b32 ok;
};

static Str datahome(Arena *a);

// The top folder of the volume holding path: the last ancestor on the
// same device.
static Str topdir(Arena *a, Str path, dev_t dev)
{
    Str top = dirname(path);
    while (top.len > 1) {
        Arena       t  = *a;
        Str         up = dirname(top);
        struct stat st;
        if (stat(cstr(&t, up), &st) || st.st_dev!=dev) {
            break;
        }
        top = up;
    }
    return top;
}

// Whether dir is a usable trash: a folder of ours, not a link, with
// files/ and info/ made if make. Else, if it's missing and not make,
// whether it could be made in parent.
static b32 trashok(Arena scratch, Str dir, Str parent, b32 make)
{
    struct stat st;
    if (!lstat(cstr(&scratch, dir), &st)) {
        if (!S_ISDIR(st.st_mode) || st.st_uid!=getuid()) {
            return 0;
        }
    } else if (!make) {
        return errno==ENOENT && !access(cstr(&scratch, parent), W_OK);
    }
    if (!make) {
        return 1;
    }
    Str parts[] = {dir, concat(&scratch, dir, "/files"), concat(&scratch, dir, "/info")};
    for (iz i = 0; i < countof(parts); i++) {
        char *s = cstr(&scratch, parts[i]);
        if (mkdir(s, 0700) && (lstat(s, &st) || !S_ISDIR(st.st_mode))) {
            return 0;
        }
    }
    return 1;
}

// The trash for a file on device dev at path, made if make (its files/
// and info/ too).
static TrashDir trashdir(Arena *a, Str path, dev_t dev, b32 make)
{
    TrashDir    r = {};
    struct stat st;
    Str home = datahome(a);
    if (home.len && !stat(cstr(a, home), &st) && st.st_dev==dev) {
        r.dir = concat(a, home, "/Trash");
        r.ok  = trashok(*a, r.dir, home, make);
        return r;
    }

    Str top = topdir(a, path, dev);
    Buf uid(a, 24);
    print(&uid, (i64)getuid());
    Str id     = finish(&uid);
    Str shared = concat(a, top, "/.Trash");
    Str own    = concat(a, concat(a, shared, "/"), id);
    Str mine   = concat(a, concat(a, top, "/.Trash-"), id);
    r.top = top;
    if (!lstat(cstr(a, shared), &st) && S_ISDIR(st.st_mode) && (st.st_mode & S_ISVTX)) {
        r.dir = own;
        r.ok  = trashok(*a, own, shared, make);
    }
    if (!r.ok) {
        r.dir = mine;  // the spec's fallback
        r.ok  = trashok(*a, mine, top, make);
    }
    return r;
}

static TrashInfo os_trashinfo(Os *, Arena scratch, Str path)
{
    TrashInfo r = {};
    r.capacity = r.used = r.items = r.volsize = -1;
    struct stat    st;
    struct statvfs fs;
    if (!path.len || hasnul(path) || path[0]!='/') {
        return r;
    }
    char *p = cstr(&scratch, path);
    if (stat(p, &st) || statvfs(p, &fs)) {
        return r;
    }
    // As for a file in the folder: trashdir finds the volume's top from
    // the file's parent, so a folder that is a mount point is its own top
    Str probe = concat(&scratch, path, path[path.len-1]=='/' ? Str{"x"} : Str{"/x"});
    r.volsize = (i64)fs.f_blocks * (i64)fs.f_frsize;
    r.nolimit = 1;
    r.ok      = !(fs.f_flag & ST_RDONLY) && trashdir(&scratch, probe, st.st_dev, 0).ok;
    return r;
}

// The spec's Path: escaped as in a URI, but for '/'.
static void printescaped(Buf *b, Str s)
{
    for (iz i = 0; i < s.len; i++) {
        u8 c = s[i];
        b32 plain = (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') ||
                    c=='/' || c=='-' || c=='_' || c=='.' || c=='~';
        if (plain) {
            putbyte(b, c);
        } else {
            putbyte(b, '%');
            putbyte(b, "0123456789ABCDEF"[c>>4]);
            putbyte(b, "0123456789ABCDEF"[c&15]);
        }
    }
}

static void print02(Buf *b, i32 v)
{
    putbyte(b, (u8)('0' + v/10%10));
    putbyte(b, (u8)('0' + v%10));
}

static i32 os_trash(Os *os, Arena scratch, Str path, FileId want, i32)
{
    char *p = guardpath(os, &scratch, path);
    if (!p || path[0]!='/') {
        return TRASH_FAIL;
    }
    struct stat st;
    i32 fd = open(p, O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if (fd<0 || fstat(fd, &st) || !S_ISREG(st.st_mode) ||
            (want.ok && !sameid(fileid(os, &st, fd, 0), want))) {
        if (fd >= 0) close(fd);
        return TRASH_NOTFILE;
    } else if (flock(fd, LOCK_EX|LOCK_NB)) {
        close(fd);
        return TRASH_FAIL;
    }
    TrashDir t = trashdir(&scratch, path, st.st_dev, 1);
    if (!t.ok) {
        close(fd);
        return TRASH_NOBIN;
    }

    // The info file reserves the name: NAME, then NAME.2, NAME.3, ...
    struct tm tm  = {};
    time_t    now = time(0);
    localtime_r(&now, &tm);
    Str name = basename(path);
    Str rel  = t.top.len ? cuthead(path, t.top.len + (t.top.len>1)) : path;
    i32 r    = TRASH_FAIL;
    for (i32 n = 1; n<1000 && r==TRASH_FAIL; n++) {
        Arena a = scratch;
        Buf   nb(&a, name.len+16);
        print(&nb, name);
        if (n > 1) {
            putbyte(&nb, '.');
            print(&nb, (i64)n);
        }
        Str   as   = finish(&nb);
        char *info = cstr(&a, concat(&a, concat(&a, concat(&a, t.dir, "/info/"), as), ".trashinfo"));
        char *dst  = cstr(&a, concat(&a, concat(&a, t.dir, "/files/"), as));
        i32   inf  = open(info, O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC, 0600);
        if (inf < 0) {
            if (errno == EEXIST) continue;
            break;
        }
        Buf b(&a, rel.len*3 + 128);
        print(&b, "[Trash Info]\nPath=");
        printescaped(&b, rel);
        print(&b, "\nDeletionDate=");
        print(&b, (i64)tm.tm_year + 1900);
        putbyte(&b, '-');
        print02(&b, tm.tm_mon + 1);
        putbyte(&b, '-');
        print02(&b, tm.tm_mday);
        putbyte(&b, 'T');
        print02(&b, tm.tm_hour);
        putbyte(&b, ':');
        print02(&b, tm.tm_min);
        putbyte(&b, ':');
        print02(&b, tm.tm_sec);
        putbyte(&b, '\n');
        b32 ok = writeall(inf, finish(&b)) && !fsync(inf);
        ok &= !close(inf);
        if (ok && stillthere(p, &st) && noreplace(p, dst)) {
            r = TRASH_OK;
        } else {
            unlink(info);
            if (!ok || errno!=EEXIST) break;
        }
    }
    close(fd);
    return r;
}
#endif


// Append-only logs and lock files: handles are file descriptors

static iz os_logopen(Os *os, Arena scratch, Str path)
{
    char *p = guardpath(os, &scratch, path);
    if (!p) {
        return -1;
    }
    return open(p, O_WRONLY|O_APPEND|O_CREAT|O_NOFOLLOW|O_CLOEXEC, 0600);
}

static b32 os_logwrite(Os *, iz log, Str record)
{
    return writeall((i32)log, record);
}

static b32 os_logsync(Os *, iz log)
{
    return fullsync((i32)log);
}

// flock, which the kernel releases when the descriptor closes, as when
// the process ends.
static iz os_lockfile(Os *os, Arena scratch, Str path)
{
    char *p = guardpath(os, &scratch, path);
    if (!p) {
        return -1;
    }
    i32 fd = open(p, O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC, 0600);
    if (fd < 0) {
        return -1;
    } else if (flock(fd, LOCK_EX|LOCK_NB)) {
        close(fd);
        return -1;
    }
    return fd;
}


// The process and its environment

static b32 os_print(Os *, i32 fd, Str s)
{
    return writeall(fd, s);
}

static Str os_getenv(Os *, Arena *a, Str name)
{
    if (hasnul(name)) {
        return {};
    }
    Arena tmp = *a;
    char *v   = getenv(cstr(&tmp, name));
    return v ? clone(a, fromcstr(v)) : Str{};  // non-null even when empty
}

// HOME, else the password database's.
static Str homedir(Arena *a)
{
    char *home = getenv("HOME");
    if (home && home[0]=='/') {
        return clone(a, fromcstr(home));
    }
    struct passwd pw  = {};
    struct passwd *r  = 0;
    char          *buf = (char *)allocbytes(a, 1<<14);
    if (getpwuid_r(getuid(), &pw, buf, 1<<14, &r) || !r || !pw.pw_dir || pw.pw_dir[0]!='/') {
        return {};
    }
    return clone(a, fromcstr(pw.pw_dir));
}

static Str stripslashes(Str s)
{
    for (; s.len>1 && s[s.len-1]=='/'; s.len--) {}
    return s;
}

#ifdef __linux__
// $XDG_DATA_HOME if absolute, else ~/.local/share.
static Str datahome(Arena *a)
{
    char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && xdg[0]=='/') {
        return stripslashes(clone(a, fromcstr(xdg)));
    }
    Str home = homedir(a);
    return home.len ? concat(a, stripslashes(home), "/.local/share") : Str{};
}
#endif

static Str os_datadir(Os *, Arena *a)
{
    #ifdef __APPLE__
    Str home = homedir(a);
    return home.len ? concat(a, stripslashes(home), "/Library/Application Support/magog") : Str{};
    #else
    Str base = datahome(a);
    return base.len ? concat(a, base, "/magog") : Str{};
    #endif
}

// $TMPDIR if absolute (on macOS, a folder of this user's own), else /tmp.
static Str os_tempdir(Os *, Arena *a)
{
    char *t = getenv("TMPDIR");
    Str   r = t && t[0]=='/' && !hasnul(fromcstr(t)) ? fromcstr(t) : Str{"/tmp"};
    return stripslashes(clone(a, r));
}

// The base name of a program's path, split at either separator, so that
// a Windows program under Wine matches as itself.
static Str progname(Str path)
{
    iz i = path.len;
    for (; i>0 && path[i-1]!='/' && path[i-1]!='\\'; i--) {}
    return cuthead(path, i);
}

static RegKey os_regread(Os *, Arena *, Str)
{
    RegKey r = {};
    r.missing = 1;  // no registry, so no key
    return r;
}

static b32 os_launch(Os *, Arena, Str, Str, Str)
{
    return 0;  // installed games are Windows' (MAGOG_INSTALLS)
}

static Proc os_spawn(Os *, Arena, Str, Str, Str, Str)
{
    return {};  // installers are Windows' (MAGOG_INSTALLS)
}

static b32 os_procpoll(Os *, Proc *p)
{
    p->code = -1;
    return 1;
}

static void os_procfree(Os *, Proc *) {}

static ProcList os_procsunder(Os *, Arena *, Str)
{
    return {};  // not ok: callers fail closed
}

// Fails closed: if the processes can't be listed, it is running. The
// Galaxy gates rely on that.
static i32 os_running(Os *, Arena scratch, Slice<Str> exes)
{
    #ifdef __APPLE__
    i32 n = proc_listallpids(0, 0);
    if (n <= 0) {
        return 0;
    }
    n += 64;
    i32 *pids = alloc<i32>(&scratch, n);
    n = proc_listallpids(pids, n*(i32)sizeof(i32));
    if (n <= 0) {
        return 0;
    }
    char *buf = (char *)allocbytes(&scratch, PROC_PIDPATHINFO_MAXSIZE);
    for (i32 i = 0; i < n; i++) {
        i32 len = proc_pidpath(pids[i], buf, PROC_PIDPATHINFO_MAXSIZE);
        if (len<=0 && (len = proc_name(pids[i], buf, PROC_PIDPATHINFO_MAXSIZE))<=0) {
            continue;  // another user's, out of sight
        }
        Str name = progname({(u8 *)buf, len});
        for (i32 k = 0; k < (i32)exes.len; k++) {
            if (equalfold(name, exes[k])) {
                return k;
            }
        }
    }
    return -1;
    #else
    // argv[0] and comm, which is cut to 15 bytes
    DIR *proc = opendir("/proc");
    if (!proc) {
        return 0;
    }
    i32 found = -1;
    for (struct dirent *e; found<0 && (e = readdir(proc));) {
        if (e->d_name[0]<'1' || e->d_name[0]>'9') {
            continue;
        }
        Arena t = scratch;
        Str   names[2] = {"cmdline", "comm"};
        for (i32 k = 0; found<0 && k < 2; k++) {
            Buf b(&t, 64);
            print(&b, "/proc/");
            print(&b, fromcstr(e->d_name));
            putbyte(&b, '/');
            print(&b, names[k]);
            i32 fd = open(cstr(&t, finish(&b)), O_RDONLY|O_CLOEXEC);
            if (fd < 0) {
                continue;
            }
            u8 buf[4096];
            iz len = read(fd, buf, sizeof(buf));
            close(fd);
            if (len <= 0) {
                continue;
            }
            Str s = cut({buf, len}, k ? '\n' : 0).head;
            for (i32 x = 0; found<0 && x < (i32)exes.len; x++) {
                Str exe = exes[x];
                b32 hit = equalfold(progname(s), exe) ||
                          (k && s.len==15 && exe.len>15 && equalfold(s, takehead(exe, 15)));
                found = hit ? x : found;
            }
        }
    }
    closedir(proc);
    return found;
    #endif
}

[[noreturn]] static void os_exit(Os *, i32 code)
{
    _exit(code);
}

// Set by SIGINT and SIGTERM in the command line. A second one ends the
// process as the signal would have, for a program that won't stop.
static volatile sig_atomic_t interrupted;

static void oninterrupt(int sig)
{
    if (interrupted) {
        signal(sig, SIG_DFL);
        raise(sig);  // pending until this handler returns
    }
    interrupted = 1;
}

static b32 os_interrupted(Os *)
{
    return interrupted;
}

#ifdef __linux__
// libdbus, as much as an Inhibit call needs, declared by hand. Its
// DBusError is two pointers, flag bits and a pointer: room for more.
struct DbusError {
    void *words[8];
};
using DbusInit    = unsigned (*)();
using DbusErrInit = void  (*)(DbusError *);
using DbusErrFree = void  (*)(DbusError *);
using DbusGet     = void *(*)(i32 bus, DbusError *);
using DbusExit    = void  (*)(void *conn, unsigned on);
using DbusNew     = void *(*)(char const *, char const *, char const *, char const *);
using DbusArgs    = unsigned (*)(void *msg, i32 type, ...);
using DbusGetArgs = unsigned (*)(void *msg, DbusError *, i32 type, ...);
using DbusCall    = void *(*)(void *conn, void *msg, i32 ms, DbusError *);
using DbusUnref   = void  (*)(void *);

enum : i32 {
    DBUS_BUS_SYSTEM   = 1,
    DBUS_TYPE_INVALID = 0,
    DBUS_TYPE_STRING  = 's',
    DBUS_TYPE_UNIX_FD = 'h',
};

// A logind inhibitor of sleep and idle, held while its descriptor is
// open, or -1: the system bus over libdbus, loaded at run time, so a
// system without either still runs. A private connection, closed once
// the descriptor is in hand, which outlives it.
static i32 logindinhibit()
{
    void *h = dlopen("libdbus-1.so.3", RTLD_NOW|RTLD_LOCAL);
    if (!h) {
        return -1;
    }
    DbusInit    init    = (DbusInit)dlsym(h, "dbus_threads_init_default");
    DbusErrInit errinit = (DbusErrInit)dlsym(h, "dbus_error_init");
    DbusErrFree errfree = (DbusErrFree)dlsym(h, "dbus_error_free");
    DbusGet     get     = (DbusGet)dlsym(h, "dbus_bus_get_private");
    DbusExit    noexit  = (DbusExit)dlsym(h, "dbus_connection_set_exit_on_disconnect");
    DbusNew     newcall = (DbusNew)dlsym(h, "dbus_message_new_method_call");
    DbusArgs    args    = (DbusArgs)dlsym(h, "dbus_message_append_args");
    DbusGetArgs getargs = (DbusGetArgs)dlsym(h, "dbus_message_get_args");
    DbusCall    call    = (DbusCall)dlsym(h, "dbus_connection_send_with_reply_and_block");
    DbusUnref   unref   = (DbusUnref)dlsym(h, "dbus_message_unref");
    DbusUnref   closec  = (DbusUnref)dlsym(h, "dbus_connection_close");
    DbusUnref   unrefc  = (DbusUnref)dlsym(h, "dbus_connection_unref");
    if (!init || !errinit || !errfree || !get || !noexit || !newcall ||
            !args || !getargs || !call || !unref || !closec || !unrefc) {
        return -1;  // never unloaded: libdbus can't be
    }
    init();

    i32       fd   = -1;
    DbusError err  = {};
    errinit(&err);
    void     *conn = get(DBUS_BUS_SYSTEM, &err);
    if (!conn) {
        errfree(&err);
        return -1;
    }
    noexit(conn, 0);
    void *msg = newcall("org.freedesktop.login1", "/org/freedesktop/login1",
                        "org.freedesktop.login1.Manager", "Inhibit");
    char const *what = "sleep:idle";
    char const *who  = "Magog";
    char const *why  = "Transferring files";
    char const *mode = "block";
    if (msg && args(msg, DBUS_TYPE_STRING, &what, DBUS_TYPE_STRING, &who,
                    DBUS_TYPE_STRING, &why, DBUS_TYPE_STRING, &mode,
                    DBUS_TYPE_INVALID)) {
        void *reply = call(conn, msg, 5000, &err);
        if (reply) {
            if (!getargs(reply, &err, DBUS_TYPE_UNIX_FD, &fd, DBUS_TYPE_INVALID)) {
                fd = -1;
            }
            unref(reply);
        }
    }
    if (fd >= 0) {
        fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
    if (msg) {
        unref(msg);
    }
    errfree(&err);
    closec(conn);
    unrefc(conn);
    return fd;
}
#endif

static void os_keepawake(Os *os, b32 on)
{
    #ifdef __APPLE__
    // NSActivityUserInitiated: no idle sleep, and no App Nap
    void *pool = objc_autoreleasePoolPush();
    void *info = objcsend(objc_getClass("NSProcessInfo"), "processInfo");
    if (on && !os->awake) {
        void *act = objcsend(info, "beginActivityWithOptions:reason:",
                             (u64)0x00ffffff, nsstring("Transferring files"));
        os->awake = act ? objcsend(act, "retain") : 0;
    } else if (!on && os->awake) {
        objcsend<void>(info, "endActivity:", os->awake);
        objcsend<void>(os->awake, "release");
        os->awake = 0;
    }
    objc_autoreleasePoolPop(pool);
    #else
    if (on && !os->awakefd) {
        i32 fd = logindinhibit();
        os->awakefd = fd>=0 ? fd+1 : 0;
    } else if (!on && os->awakefd) {
        close(os->awakefd - 1);  // the inhibitor ends with its last fd
        os->awakefd = 0;
    }
    #endif
}

// A grandchild, so nothing waits for it: the child starts a session,
// forks it, and exits at once. Between fork and exec only
// async-signal-safe calls, everything prepared ahead.
static b32 launch(char const *prog, char **argv)
{
    // Closed by a successful exec, written to by a failed one: whether
    // the program started, without waiting for it
    i32 p[2];
    #ifdef __APPLE__
    if (pipe(p)) {
        return 0;
    }
    fcntl(p[0], F_SETFD, FD_CLOEXEC);
    fcntl(p[1], F_SETFD, FD_CLOEXEC);
    #else
    if (pipe2(p, O_CLOEXEC)) {
        return 0;
    }
    #endif

    pid_t pid = fork();
    if (pid < 0) {
        close(p[0]);
        close(p[1]);
        return 0;
    } else if (!pid) {
        setsid();
        pid_t gpid = fork();
        if (gpid) {
            _exit(gpid<0 ? 127 : 0);
        }
        close(p[0]);
        i32 null = open("/dev/null", O_RDWR|O_CLOEXEC);  // dup2 clears it
        if (null >= 0) {
            dup2(null, 0);
            dup2(null, 1);
            dup2(null, 2);
        }
        i32 sigs[] = {SIGTERM, SIGINT, SIGHUP, SIGPIPE};
        for (i32 i = 0; i < countof(sigs); i++) {
            signal(sigs[i], SIG_DFL);
        }
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, 0);
        execvp(prog, argv);
        u8 failed = 1;
        (void)!write(p[1], &failed, 1);
        _exit(127);
    }
    close(p[1]);
    i32 status = 0;
    while (waitpid(pid, &status, 0)<0 && errno==EINTR) {}
    u8 failed = 0;
    iz got    = 0;
    while ((got = read(p[0], &failed, 1))<0 && errno==EINTR) {}
    close(p[0]);
    return WIFEXITED(status) && !WEXITSTATUS(status) && got==0;
}

static b32 os_openurl(Os *, Arena scratch, Str url)
{
    if (!url.len || hasnul(url)) {
        return 0;
    }
    #ifdef __APPLE__
    char const *prog = "/usr/bin/open";
    #else
    char const *prog = "xdg-open";
    #endif
    char *argv[] = {(char *)prog, cstr(&scratch, url), 0};
    return launch(prog, argv);
}

#if MAGOG_GUI
static u32 guiclipseq(Os *);
static Str guiclipboard(Os *, Arena *);
#endif

// macOS: the pasteboard's change count, plus one so that 0 still means
// "can't watch". Linux: only a window sees the clipboard under Wayland.
static u32 os_clipseq(Os *os)
{
    #ifdef __APPLE__
    (void)os;
    void *pool = objc_autoreleasePoolPush();
    void *pb   = objcsend(objc_getClass("NSPasteboard"), "generalPasteboard");
    u32   seq  = pb ? (u32)objcsend<iz>(pb, "changeCount") + 1 : 0;
    objc_autoreleasePoolPop(pool);
    return seq;
    #elif MAGOG_GUI
    return os->gui ? guiclipseq(os) : 0;
    #else
    (void)os;
    return 0;
    #endif
}

static Str os_clipboard(Os *os, Arena *a)
{
    #ifdef __APPLE__
    (void)os;
    void *pool = objc_autoreleasePoolPush();
    void *pb   = objcsend(objc_getClass("NSPasteboard"), "generalPasteboard");
    void *s    = pb ? objcsend(pb, "stringForType:", nsstring("public.utf8-plain-text")) : 0;
    Str   r    = s ? fromcstr(objcsend<char const *>(s, "UTF8String")) : Str{};
    r = r.data ? clone(a, takehead(r, r.len<(1<<16) ? r.len : 1<<16)) : r;
    objc_autoreleasePoolPop(pool);
    return r;
    #elif MAGOG_GUI
    return os->gui ? guiclipboard(os, a) : Str{};
    #else
    (void)os;
    (void)a;
    return {};
    #endif
}


// HTTP: requests run through http_httplib.cpp, on the calling thread
//
// A cancel shuts down the edge's socket under the Cancel's lock, which
// os_http holds while it publishes and withdraws the edge, so a cancel
// never reaches an edge already freed.

extern "C" {
struct HttpEdgeReq {
    char const *origin;     // "scheme://host:port", null-terminated
    char const *path;       // with any query, null-terminated
    char const *method;     // null-terminated
    char const *headers;    // "Name: value\r\n" lines
    iz          headerslen;
    char const *body;
    iz          bodylen;
    int         connectms;
    int         readms;     // 0: no limit
    void       *ctx;
    int       (*head)(void *ctx, int status, char const *hdrs, iz len);
    int       (*data)(void *ctx, char const *buf, iz len);
    char       *err;        // receives a description, null-terminated
    iz          errcap;
};
void *httpedge_new();
void  httpedge_free(void *);
void  httpedge_cancel(void *);
int   httpedge_run(void *, HttpEdgeReq *);
}

enum {
    EDGE_OK,
    EDGE_CANCEL,
    EDGE_CONNECT,
    EDGE_IO,
    EDGE_ABORT,
    EDGE_TRUST,
};

static int httphead(void *ctx, int status, char const *hdrs, iz len)
{
    HttpSink *sink = (HttpSink *)ctx;
    HttpHead  h    = {};
    h.status   = status;
    h.headers  = len ? Str{(u8 *)hdrs, len} : Str{""};
    h.location = header(h.headers, "Location");
    return sink->head(sink->ctx, h);
}

static int httpdata(void *ctx, char const *buf, iz len)
{
    HttpSink *sink = (HttpSink *)ctx;
    return sink->body(sink->ctx, {(u8 *)buf, len});
}

static HttpResult os_http(Os *, Arena scratch, HttpReq req, HttpSink *sink, Cancel *c)
{
    HttpResult r = {};
    r.err = HTTP_EINVALID;
    if (!startswith(req.url, "https://") || hasnul(req.url) ||
            hasnul(req.method) || hasnul(req.headers)) {
        r.msg = "not an https URL";
        return r;
    }
    Str rest = cuthead(req.url, 8);
    iz  i    = 0;
    for (; i<rest.len && rest[i]!='/' && rest[i]!='?'; i++) {}
    Str hostport = takehead(rest, i);
    Str path     = cuthead(rest, i);
    if (!hostport.len || hostport[0]==':') {
        r.msg = "no host";
        return r;
    }
    path = path.len ? path : Str{"/"};

    // As WinHTTP's session names itself, unless the request does
    Str headers = req.headers;
    if (!header(headers, "User-Agent").data) {
        headers = concat(&scratch, headers, "User-Agent: magog/0.1\r\n");
    }

    HttpEdgeReq er = {};
    er.origin     = cstr(&scratch, concat(&scratch, "https://", hostport));
    er.path       = cstr(&scratch, path);
    er.method     = cstr(&scratch, req.method);
    er.headers    = (char *)headers.data;
    er.headerslen = headers.len;
    er.body       = (char *)req.body.data;
    er.bodylen    = req.body.len;
    er.connectms  = 30000;  // WinHTTP's timeouts
    er.readms     = 60000;
    er.ctx        = sink;
    er.head       = httphead;
    er.data       = httpdata;
    char err[256] = {};
    er.err        = err;
    er.errcap     = countof(err);

    void *edge = httpedge_new();
    if (c) {
        os_lock(&c->lock);
        b32 stopped = c->stop;
        if (!stopped) {
            c->handle = (iz)edge;
        }
        os_unlock(&c->lock);
        if (stopped) {
            httpedge_free(edge);
            r.err = HTTP_ECANCEL;
            r.msg = "cancelled";
            return r;
        }
    }
    i32 rc = httpedge_run(edge, &er);
    if (c) {
        os_lock(&c->lock);
        c->handle = 0;
        os_unlock(&c->lock);
    }
    httpedge_free(edge);

    r = {};
    switch (rc) {
    case EDGE_OK:      break;
    case EDGE_CANCEL:  r.err = HTTP_ECANCEL;  r.msg = "cancelled"; break;
    case EDGE_CONNECT: r.err = HTTP_ECONNECT; r.msg = "could not connect"; break;
    case EDGE_ABORT:   r.err = HTTP_EABORT;   r.msg = "refused by the receiver"; break;
    case EDGE_TRUST:   r.err = HTTP_ETRUST;   r.msg = "the server's certificate was refused"; break;
    default:           r.err = HTTP_EIO;      r.msg = "the connection failed"; break;
    }
    return r;
}

static void os_cancel(Os *, Cancel *c)
{
    os_lock(&c->lock);
    c->stop = 1;
    if (c->handle) {
        httpedge_cancel((void *)c->handle);
    }
    os_unlock(&c->lock);
}


// Threads, locks, and events

static_assert(sizeof(pthread_mutex_t) <= sizeof(Lock));
static_assert(alignof(pthread_mutex_t) <= alignof(Lock));

struct ThreadStart {
    void (*fn)(void *);
    void  *arg;
};

static void *threadentry(void *p)
{
    ThreadStart s = *(ThreadStart *)p;
    free(p);
    s.fn(s.arg);
    return 0;
}

// The start record is the one heap allocation in this layer: it must
// outlive this call, and the new thread frees it.
static b32 os_thread(Os *, void (*fn)(void *), void *arg)
{
    ThreadStart *s = (ThreadStart *)malloc(sizeof(ThreadStart));
    if (!s) {
        return 0;
    }
    s->fn  = fn;
    s->arg = arg;

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, (uz)THREAD_STACK);

    // The new thread inherits this mask: signals belong to the main
    // thread. Faults stay unblocked: on macOS a blocked SIGTRAP from a
    // failed assertion spins on the trap instead of stopping.
    sigset_t all, old;
    sigfillset(&all);
    sigdelset(&all, SIGTRAP);
    sigdelset(&all, SIGILL);
    sigdelset(&all, SIGSEGV);
    sigdelset(&all, SIGBUS);
    sigdelset(&all, SIGFPE);
    pthread_sigmask(SIG_SETMASK, &all, &old);
    pthread_t thr;
    b32 ok = !pthread_create(&thr, &attr, threadentry, s);
    pthread_sigmask(SIG_SETMASK, &old, 0);
    pthread_attr_destroy(&attr);

    if (!ok) {
        free(s);
    }
    return ok;
}

static void os_lockinit(Lock *l)
{
    pthread_mutex_init((pthread_mutex_t *)l->opaque, 0);
}

static void os_lock(Lock *l)
{
    pthread_mutex_lock((pthread_mutex_t *)l->opaque);
}

static void os_unlock(Lock *l)
{
    pthread_mutex_unlock((pthread_mutex_t *)l->opaque);
}

// A self-pipe: h[0] is the read end, h[1] the write end.
static b32 os_eventinit(Event *e)
{
    i32 fds[2];
    #ifdef __linux__
    if (pipe2(fds, O_CLOEXEC|O_NONBLOCK)) {
        return 0;
    }
    #else
    if (pipe(fds)) {  // a fork between these could leak them: macOS has no pipe2
        return 0;
    }
    for (i32 i = 0; i < 2; i++) {
        fcntl(fds[i], F_SETFD, FD_CLOEXEC);
        fcntl(fds[i], F_SETFL, O_NONBLOCK);
    }
    #endif
    e->h[0] = fds[0];
    e->h[1] = fds[1];
    return 1;
}

static void os_eventfree(Event *e)
{
    close((i32)e->h[0]);
    close((i32)e->h[1]);
}

// A full pipe (EAGAIN) is already signaled. Preserves errno.
static void os_signal(Event *e)
{
    i32 save = errno;
    u8  b    = 0;
    while (write((i32)e->h[1], &b, 1)<0 && errno==EINTR) {}
    errno = save;
}

// Every waiter polls readable after a signal, then they race to drain
// the pipe. The losers find it empty and keep waiting, so that one
// signal wakes one waiter, as with a Win32 auto-reset event.
static b32 os_wait(Event *e, i32 ms)
{
    i32 fd       = (i32)e->h[0];
    i64 deadline = ms<0 ? 0 : os_ticks(0) + (i64)ms*1000;
    for (;;) {
        i32 timeout = -1;
        if (ms >= 0) {
            i64 left = deadline - os_ticks(0);
            timeout = left>0 ? (i32)((left + 999)/1000) : 0;
        }
        struct pollfd p = {};
        p.fd     = fd;
        p.events = POLLIN;
        i32 r = poll(&p, 1, timeout);
        if (r<0 && errno==EINTR) {
            continue;
        } else if (r <= 0) {
            return 0;
        }
        b32 got = 0;
        for (;;) {
            u8 buf[64];
            iz n = read(fd, buf, sizeof(buf));
            if (n<0 && errno==EINTR) {
                continue;
            } else if (n == (iz)sizeof(buf)) {
                got = 1;
                continue;
            } else if (n>0 || got) {
                return 1;
            } else if (n<0 && errno==EAGAIN) {
                break;  // another waiter consumed it
            }
            return 0;
        }
    }
}


// Startup

// This executable's resolved path, or null.
static Str exepath(Arena *a)
{
    #if defined(__APPLE__)
    char    *out = (char *)allocbytes(a, 1024);  // PATH_MAX
    Arena    tmp = *a;
    unsigned len = 1024;
    char    *raw = (char *)allocbytes(&tmp, len);
    if (_NSGetExecutablePath(raw, &len)) {
        raw = (char *)allocbytes(&tmp, len);
        if (_NSGetExecutablePath(raw, &len)) {
            return {};
        }
    }
    if (!realpath(raw, out)) {
        return {};
    }
    Str r = fromcstr(out);
    a->beg = (byte *)(r.data + r.len + 1);
    return r;
    #else
    for (iz cap = 256; cap <= 1<<16; cap *= 4) {
        Arena t   = *a;
        char *buf = (char *)allocbytes(&t, cap);
        iz    len = readlink("/proc/self/exe", buf, (uz)cap);
        if (len < 0) {
            return {};
        } else if (len < cap) {
            Str r = {(u8 *)buf, len};
            if (endswith(r, " (deleted)")) {
                r.len -= 10;
            }
            *a = t;
            a->beg = (byte *)(buf + len);
            return r;
        }
    }
    return {};
    #endif
}

// A guard folder as given, and as realpath has it, if different. Only
// absolute folders below the root count: a TMPDIR of "/" mustn't widen
// the guard.
static void guardfolder(Os *os, Arena *a, i32 slot, Str dir)
{
    if (!plainabs(dir) || dir.len<2 || hasnul(dir)) {
        return;
    }
    os->allow[2*slot] = dir;
    // The data folder may not exist yet: resolve its parent
    Str   tail = {};
    char *real = realpath(cstr(a, dir), 0);
    if (!real) {
        tail = concat(a, "/", basename(dir));
        real = realpath(cstr(a, dirname(dir)), 0);
    }
    if (real) {
        Str r = concat(a, fromcstr(real), tail);
        free(real);
        if (r!=dir && r.len>1) {
            os->allow[2*slot+1] = r;
        }
    }
}

#if MAGOG_GUI
#include "gui_sdl.cpp"
#endif

int main(int argc, char **argv)
{
    // Standard descriptors must exist, or new ones would take their place
    for (i32 fd = open("/dev/null", O_RDWR); fd >= 0;) {
        if (fd > 2) {
            close(fd);
            break;
        }
        fd = dup(fd);
    }
    signal(SIGPIPE, SIG_IGN);

    // Finder starts apps with a soft limit of 256 descriptors
    struct rlimit rl;
    if (!getrlimit(RLIMIT_NOFILE, &rl)) {
        rlim_t want = rl.rlim_max<10240 ? rl.rlim_max : 10240;
        if (rl.rlim_cur < want) {
            rl.rlim_cur = want;
            setrlimit(RLIMIT_NOFILE, &rl);
        }
    }

    Os os = {};
    os_lockinit(&os.vollock);
    Region *r = os_reserve(&os, (iz)1<<34);
    if (!r) {
        os_oom();
    }
    Arena a = newarena(r);

    // The program's own path, however it was named: the selftest needs
    // it absolute
    Slice<Str> args = {alloc<Str>(&a, argc), argc, argc};
    for (i32 i = 0; i < argc; i++) {
        args[i] = fromcstr(argv[i]);
    }
    Str self = exepath(&a);
    if (argc && self.len) {
        args[0] = self;
    }

    // The development guard's folders, fixed for the run: nothing magog
    // is told can widen them
    guardfolder(&os, &a, 0, os_tempdir(&os, &a));
    guardfolder(&os, &a, 1, os_datadir(&os, &a));

    #if MAGOG_GUI
    if (guiwanted(args)) {
        return guiposix(&os, a, args);
    }
    #endif
    struct sigaction sa = {};
    sa.sa_handler = oninterrupt;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, 0);
    sigaction(SIGTERM, &sa, 0);
    return app_main(&os, a, args);
}
