// Unit tests: a platform layer with an in-memory file system, canned
// HTTP responses, and a fake clock. There are no threads: the engine's
// workers are stepped by the tests, and a wait that would block forever
// is a test bug, so it traps. A timed wait or sleep advances the clock,
// and a test hook may act at each one, and at each piece of a response.
// $ cmake --build build && ./build/magog_test
//
// The file system is one volume, case-insensitive and case-preserving
// like NTFS. Files are names (VFile) for contents (VNode), so hard links
// share a node, and directories are explicit or implied by what is in
// them. The mutating primitives count their calls, and one of them can
// be made to fail (failat) without any effect, for fault tests, as can
// writes, appends and syncs (failio). Open handles share as the Win32
// layer's do: a writer or lock holder blocks other writers, moves,
// removals and links of that file, a holder (FOPEN_HOLD) blocks writers,
// moves, removals and recycling but not links, and unbuffered reads must
// be aligned. The Recycle Bin is a capacity and a count: recycling a
// file removes it.
//
// This is free and unencumbered software released into the public domain.
#include <stdio.h>
#include <stdlib.h>
#include "magog.cpp"

// os_exit's escape. clang has no __builtin_setjmp on arm64, so it uses
// the C library's, whose longjmp on Mingw-w64 unwinds through SEH (and
// so needs the frames' unwind tables).
#if __clang__
#  include <setjmp.h>
typedef jmp_buf Jmp;
#  define testsetjmp(b)  setjmp(b)
#  define testlongjmp(b) longjmp(b, 1)
#else
typedef void *Jmp[5];
#  define testsetjmp(b)  __builtin_setjmp(b)
#  define testlongjmp(b) __builtin_longjmp(b, 1)
#endif

struct VNode {
    u8  *data;
    iz   len;
    iz   cap;
    i64  mtime;   // os_time when last written
    u64  id;
    i32  links;
    b32  sparse;
};

struct VFile {
    VFile *next;
    Str    path;     // absolute, forward slashes, as spelled when made
    VNode *node;     // null for a directory
    u64    dirid;    // an explicit directory's identity
    i64    dirtime;  // an explicit directory's: os_time an entry last
                     //   came or went, as NTFS keeps it
    b32    isdir;    // an explicit, perhaps empty, directory
    b32    reparse;  // a link: os_haslink sees it, primitives refuse it
};

// What one hit on a route does instead of the route's usual answer:
// each field left zero (or null) keeps the route's own.
struct VStep {
    i32 status;
    i32 err;        // fail before any response with this HTTP_* error
    Str body;
    Str location;
    iz  cutat;      // a reset (HTTP_EIO) after this many body bytes, if > 0
    b32 wrongrange; // a 206 one byte later than asked
};

// A canned HTTP response, for a request with its method and URL.
struct VRoute {
    VRoute *next;
    Str     method;
    Str     url;
    i32     status;
    Str     headers;   // "Name: value\r\n" lines
    Str     location;
    Str     body;
    Str     err;       // a failure before any response (HTTP_ECONNECT)
    b32     prefix;    // matches any URL starting with url
    b32     ranges;    // answer "Range: bytes=A-B" or "A-" with 206,
                       //   or 416 when A is past the end
    Str     validator; // with ranges: If-Range must match it, or 200
    b32     ignoreifrange; // as GOG's CDN: If-Range changes nothing
    b32     wrongrange;    // a 206 one byte later than asked
    b32     autohead;  // add Content-Length, and ETag from validator
    VStep  *steps;     // what the first nsteps hits do instead
    i32     nsteps;
    i32     hits;
};

struct VHandle {
    VNode *node;
    Str    lock;     // a lock file's path, released at close
    i32    mode;
    b32    open;
};

struct VEnv {
    VEnv *next;
    Str   name;
    Str   value;
};

// A registry value, or with a null name a key that exists, of
// HKEY_LOCAL_MACHINE's 32-bit view (os_regread).
struct VReg {
    VReg *next;
    Str   key;
    Str   name;
    Str   text;
    i64   num;   // -1 for a string
};

struct Os {
    Arena    mem;       // file contents and names live here
    VReg    *reg;       // newest first
    b32      regfail;   // a missing key reads as a failure
    VFile   *files;     // newest first
    VRoute  *routes;
    VEnv    *env;
    Str      running;   // running processes' names, comma-separated
    Str      launched;  // os_launch's last: "exe|args|dir"
    i32      launches;
    b32      nolaunch;  // os_launch fails
    Buf      spawnlog;  // a line per os_spawn: exe|args|dir|target
    Arena    spawnmem;  // spawnlog's own, so it grows in place
    i32      spawns;    // os_spawn calls
    b32      nospawn;   // os_spawn fails
    i32      spawncode[8]; // the exit code of spawn N (from 0)
    i32      spawnpolls[8]; // os_procpoll calls before spawn N is done
    i32      procs;     // spawned and not yet freed
    Str      under;     // os_procsunder's paths, comma-separated
    b32      nounder;   // os_procsunder can't list
    i64      now;       // Unix epoch milliseconds, advanced by tests
    i64      utcoffset;
    i64      diskfree;
    b32      nolinks;   // os_volumeok: a volume without hard links
    i64      bincap;    // the Recycle Bin's capacity, -1 unknown
    i64      binused;   // bytes in it
    i64      binitems;  // items in it
    b32      binnuke;   // it deletes at once
    i64      volsize;   // os_trashinfo's volume size
    i32      binsink;   // 1: the shell nukes a too-big file despite the
                        //   sink (TRASHF_SINKONLY), a sink failure
    i32      recycled;  // files os_trash recycled
    u64      nextid;
    i32      requests;  // os_http calls
    iz       piece;     // body bytes per sink call, 0 for all at once
    Str      lastreq;   // headers of the latest request
    Buf      reqlog;    // "METHOD url-without-query range\n" per request
    Arena    reqmem;
    Buf      out;       // what was printed to fd 1
    Buf      err;       // and fd 2
    Arena    errmem;    // err's own, so it grows in place
    VHandle  handles[32];
    i32      mutations; // calls to the mutating primitives
    i32      failat;    // make this call (from 1) fail, 0 for none
    i32      syncs;     // os_logsync calls
    i32      regions;   // reserved and not yet released
    i32      ioops;     // writes, size changes, appends, syncs
    i32      failio;    // make this one (from 1) fail, 0 for none
    i32      writes;    // os_write calls
    i32      failwrite; // make this one (from 1) fail, 0 for none
    i32      nfailwrite; // writes failing from there, at least one
    b32      failthread; // os_thread fails rather than trapping
    Jmp     *exitjmp;   // os_exit longjmps here, or traps
    i32      exitcode;  // its code
    i32      exits;     // os_exit calls
    b32      interrupt; // os_interrupted's answer
    i32      awake;     // os_keepawake(1) calls minus os_keepawake(0)
    iz       regionmax; // bytes a Region really gets, at most
    // Called at each sleep or timed wait (arg: ms), before the clock
    // moves, and before each piece of a response body (arg: offset)
    void   (*hook)(Os *, i32 event, iz arg);
    void    *hookctx;
};

enum : i32 {
    HOOK_SLEEP,
    HOOK_PIECE,
    HOOK_SPAWN,  // arg: the spawn, from 0: it "runs" now, as an installer
};

[[noreturn]] static void os_oom()
{
    fprintf(stderr, "magog_test: out of memory\n");
    fflush(stderr);
    __builtin_trap();
}

static Str vparent(Str path);

// An entry came or went in path's directory.
static void vtouch(Os *os, Str path)
{
    Str d = vparent(path);
    for (VFile *f = os->files; f; f = f->next) {
        if (f->isdir && equalfold(f->path, d)) {
            f->dirtime = os->now;
        }
    }
}

static VFile *vfind(Os *os, Str path, b32 create)
{
    for (VFile *f = os->files; f; f = f->next) {
        if (equalfold(f->path, path)) {
            return f;
        }
    }
    if (!create) {
        return 0;
    }
    VFile *f  = alloc<VFile>(&os->mem);
    f->path   = clone(&os->mem, path);
    f->next   = os->files;
    os->files = f;
    vtouch(os, path);
    return f;
}

static VNode *newnode(Os *os)
{
    VNode *n = alloc<VNode>(&os->mem);
    n->id    = ++os->nextid;
    n->links = 1;
    n->mtime = os->now;
    return n;
}

static void vsetdata(Os *os, VNode *n, Str data)
{
    n->data  = clone(&os->mem, data).data;
    n->len   = data.len;
    n->cap   = data.len;
    n->mtime = os->now;
}

static Str vdata(VNode *n)
{
    return {n->data, n->len};
}

static void vmkdir(Os *os, Str path);
static Str  vparent(Str path);

// Write a file, creating its directories.
static VFile *vput(Os *os, Str path, Str data)
{
    for (Str d = vparent(path); d != "/"; d = vparent(d)) {
        VFile *p = vfind(os, d, 0);
        if (!p) {
            vmkdir(os, d);
        } else if (!p->isdir) {
            break;
        }
    }
    VFile *f = vfind(os, path, 1);
    if (!f->node) {
        f->node = newnode(os);
    }
    vsetdata(os, f->node, data);
    f->isdir = 0;
    return f;
}

static void vmkdir(Os *os, Str path)
{
    VFile *f = vfind(os, path, 1);
    if (!f->isdir) {
        f->dirid   = ++os->nextid;
        f->dirtime = os->now;
    }
    f->isdir = 1;
    f->node  = 0;
}

static VEnv *vsetenv(Os *os, Str name, Str value)
{
    VEnv *e = alloc<VEnv>(&os->mem);
    e->name  = name;
    e->value = value;
    e->next  = os->env;
    os->env  = e;
    return e;
}

// Whether path is a directory: explicit, or holding anything.
static b32 visdir(Os *os, Str path)
{
    if (path == "/") {
        return 1;
    }
    for (VFile *f = os->files; f; f = f->next) {
        if (equalfold(f->path, path) && f->isdir) {
            return 1;
        }
        if (f->path.len>path.len && equalfold(takehead(f->path, path.len), path) &&
                (path[path.len-1]=='/' || f->path[path.len]=='/')) {
            return 1;
        }
    }
    return 0;
}

static b32 vexists(Os *os, Str path)
{
    VFile *f = vfind(os, path, 0);
    return (f && f->node) || visdir(os, path);
}

static Str vparent(Str path)
{
    iz i = path.len;
    for (; i>0 && path[i-1]!='/'; i--) {}
    return i>1 ? takehead(path, i-1) : Str{"/"};
}

// Count a call to a mutating primitive: 0 if it is the one to fail.
static b32 vmutate(Os *os)
{
    return ++os->mutations != os->failat;
}

static b32 vio(Os *os)
{
    return ++os->ioops != os->failio;
}

// Whether an open handle writes n, or locks it: writers share only
// reading, and a lock shares nothing.
static b32 vwriting(Os *os, VNode *n)
{
    for (iz i = 0; i < countof(os->handles); i++) {
        VHandle *h = os->handles + i;
        if (h->open && h->node==n &&
                (h->mode==FOPEN_CREATE || h->mode==FOPEN_UPDATE || h->lock.data)) {
            return 1;
        }
    }
    return 0;
}

// Whether an open handle keeps n from being opened for writing or
// deletion: a writer or lock, or a holder, which shares only reading.
static b32 vbusy(Os *os, VNode *n)
{
    for (iz i = 0; i < countof(os->handles); i++) {
        VHandle *h = os->handles + i;
        if (h->open && h->node==n && h->mode==FOPEN_HOLD) {
            return 1;
        }
    }
    return vwriting(os, n);
}

static b32 vlocked(Os *os, VNode *n)
{
    for (iz i = 0; i < countof(os->handles); i++) {
        VHandle *h = os->handles + i;
        if (h->open && h->node==n && h->lock.data) {
            return 1;
        }
    }
    return 0;
}

// Regions are malloc'd whole, with everything committed at once, but
// no larger than regionmax.
static Region *os_reserve(Os *os, iz cap)
{
    cap = cap<os->regionmax ? cap : os->regionmax;
    byte *p = (byte *)malloc((uz)cap);
    if (!p) {
        return 0;
    }
    Region *r = (Region *)p;
    iz      hdr = (iz)sizeof(Region) + (-(iz)sizeof(Region) & 63);
    r->base      = p + hdr;
    r->cap       = cap - hdr;
    r->committed = r->cap;
    __atomic_add_fetch(&os->regions, 1, __ATOMIC_RELAXED);
    return r;
}

static b32 os_commit(Region *r, iz upto)
{
    return upto <= r->cap;
}

static void os_release(Os *os, Region *r)
{
    if (r) {
        __atomic_sub_fetch(&os->regions, 1, __ATOMIC_RELAXED);
        free(r);
    }
}

static i64  os_time(Os *os) { return os->now; }
static i64  os_ticks(Os *os) { return os->now * 1000; }
static i64  os_utcoffset(Os *os, i64) { return os->utcoffset; }
static void os_sleep(Os *os, i32 ms)
{
    if (os->hook) os->hook(os, HOOK_SLEEP, ms);
    os->now += ms;
}

static Str os_read(Os *os, Arena *a, Str path, iz max)
{
    VFile *f = vfind(os, path, 0);
    if (!f || !f->node || f->node->len>max) {
        return {};
    }
    Str r = clone(a, vdata(f->node));
    if (!r.data) r.data = (u8 *)a->beg;  // empty, yet present
    return r;
}

static Str os_readat(Os *os, Arena *a, Str path, i64 off, iz len)
{
    VFile *f = vfind(os, path, 0);
    if (!f || !f->node || off<0 || off>f->node->len) {
        return {};
    }
    Str r = cuthead(vdata(f->node), (iz)off);
    r = takehead(r, len<r.len ? len : r.len);  // up to len bytes
    r = clone(a, r);
    if (!r.data) r.data = (u8 *)a->beg;
    return r;
}

static b32 os_write(Os *os, Arena, Str path, Str data)
{
    i32 n = os->nfailwrite>1 ? os->nfailwrite : 1;
    ++os->writes;
    if (os->failwrite && os->writes>=os->failwrite && os->writes<os->failwrite+n) {
        return 0;
    }
    vput(os, path, data);
    return 1;
}

static b32 os_mkdirs(Os *os, Arena, Str path)
{
    vmkdir(os, path);
    return 1;
}

static Dirent *os_list(Os *os, Arena *a, Str path)
{
    Str prefix = endswith(path, "/") ? path : concat(a, path, "/");
    Dirent  *head = 0;
    Dirent **tail = &head;
    Map<b32> *seen = 0;
    for (VFile *f = os->files; f; f = f->next) {
        if (f->path.len<=prefix.len || !equalfold(takehead(f->path, prefix.len), prefix)) {
            continue;
        }
        Cut c   = cut(cuthead(f->path, prefix.len), '/');
        Str key = foldcase(a, c.head);
        if (upsert(&seen, key, 0)) {
            continue;
        }
        *upsert(&seen, key, a) = 1;
        Dirent *e = alloc<Dirent>(a);
        VFile *self = c.ok ? vfind(os, concat(a, prefix, c.head), 0) : f;
        e->name    = clone(a, c.head);
        e->isdir   = c.ok || f->isdir || !f->node;
        e->reparse = self && self->reparse;
        if (!e->isdir) {
            e->size   = f->node->len;
            e->mtime  = f->node->mtime;
            e->sparse = f->node->sparse;
        }
        *tail = e;
        tail  = &e->next;
    }
    return head;
}

static b32 os_isempty(Os *os, Arena scratch, Str path)
{
    return visdir(os, path) && !os_list(os, &scratch, path);
}

static Stat os_stat(Os *os, Arena, Str path)
{
    Stat   r = {};
    VFile *f = vfind(os, path, 0);
    if (f && f->node) {
        r.exists = 1;
        r.size   = f->node->len;
        r.mtime  = f->node->mtime;
    } else if (visdir(os, path)) {
        r.exists = 1;
        r.isdir  = 1;
    }
    return r;
}

static FileId nodeid(VNode *n)
{
    FileId r = {};
    r.volume = 1;
    r.index  = n->id;
    r.size   = n->len;
    r.mtime  = n->mtime;
    r.links  = n->links;
    r.sparse = n->sparse;
    r.ok     = 1;
    return r;
}

static FileId os_fileid(Os *os, Arena, Str path)
{
    FileId r = {};
    VFile *f = vfind(os, path, 0);
    if (f && f->node) {
        r = nodeid(f->node);
        r.reparse = f->reparse;
    } else if (f && f->isdir) {
        r.volume  = 1;
        r.index   = f->dirid;
        r.mtime   = f->dirtime;
        r.links   = 1;
        r.isdir   = 1;
        r.reparse = f->reparse;
        r.ok      = 1;
    } else if (visdir(os, path)) {
        r.volume  = 1;
        r.index   = hash(path) | (u64)1<<63;  // apart from file nodes
        r.links   = 1;
        r.isdir   = 1;
        r.reparse = f && f->reparse;
        r.ok      = 1;
    }
    return r;
}

static i64 os_diskfree(Os *os, Arena, Str) { return os->diskfree; }
static b32 os_volumeok(Os *os, Arena, Str) { return !os->nolinks; }

static b32 os_haslink(Os *os, Arena, Str path, iz from)
{
    for (iz end = from+1; end <= path.len; end++) {
        if (end<path.len && path[end]!='/') {
            continue;
        }
        VFile *f = vfind(os, takehead(path, end), 0);
        if (f && f->reparse) {
            return 1;
        }
    }
    return 0;
}

static iz newhandle(Os *os, VNode *n, i32 mode)
{
    for (iz i = 0; i < countof(os->handles); i++) {
        if (!os->handles[i].open) {
            os->handles[i] = {};
            os->handles[i].node = n;
            os->handles[i].mode = mode;
            os->handles[i].open = 1;
            return i;
        }
    }
    return -1;
}

static VHandle *vhandle(Os *os, iz f)
{
    assert(f>=0 && f<countof(os->handles) && os->handles[f].open);
    return os->handles + f;
}

static iz os_fopen(Os *os, Arena, Str path, i32 mode)
{
    VFile *f = vfind(os, path, 0);
    switch (mode) {
    case FOPEN_READ:
    case FOPEN_UNBUFFERED:
        return f && f->node && !vlocked(os, f->node) ? newhandle(os, f->node, mode) : -1;
    case FOPEN_CREATE:
        if (!vmutate(os) || vexists(os, path) || !visdir(os, vparent(path))) {
            return -1;
        }
        f = vput(os, path, "");
        return newhandle(os, f->node, mode);
    case FOPEN_UPDATE:
        if (!vmutate(os) || !f || !f->node || f->reparse || vbusy(os, f->node)) {
            return -1;
        }
        return newhandle(os, f->node, mode);
    case FOPEN_HOLD:
        if (!f || !f->node || f->reparse || vwriting(os, f->node)) {
            return -1;
        }
        return newhandle(os, f->node, mode);
    }
    return -1;
}

static iz os_fread(Os *os, iz f, u8 *buf, iz len, i64 off)
{
    VHandle *h = vhandle(os, f);
    VNode   *n = h->node;
    if (h->mode==FOPEN_UNBUFFERED && (off%4096 || len%4096 || (uz)buf%4096)) {
        return -1;
    }
    if (off<0 || off>=n->len) {
        return 0;
    }
    iz got = n->len-off<len ? n->len-(iz)off : len;
    copybytes(buf, n->data+off, got);
    return got;
}

static b32 vreserve(Os *os, VNode *n, i64 size)
{
    if (size <= n->cap) {
        return 1;
    }
    iz cap = n->cap*2>size ? n->cap*2 : (iz)size;
    u8 *d  = allocbytes(&os->mem, cap);
    copybytes(d, n->data, n->len);
    n->data = d;
    n->cap  = cap;
    return 1;
}

static b32 os_fwrite(Os *os, iz f, Str data, i64 off)
{
    VHandle *h = vhandle(os, f);
    if ((h->mode!=FOPEN_CREATE && h->mode!=FOPEN_UPDATE) || !vio(os)) {
        return 0;
    }
    VNode *n   = h->node;
    i64    end = off + data.len;
    vreserve(os, n, end);
    for (iz i = n->len; i < off; i++) {
        n->data[i] = 0;
    }
    copybytes(n->data+off, data.data, data.len);
    n->len   = end>n->len ? (iz)end : n->len;
    n->mtime = os->now;
    return 1;
}

static b32 os_fsetsize(Os *os, iz f, i64 size)
{
    VHandle *h = vhandle(os, f);
    if ((h->mode!=FOPEN_CREATE && h->mode!=FOPEN_UPDATE) || !vio(os)) {
        return 0;
    }
    VNode *n = h->node;
    vreserve(os, n, size);
    for (iz i = n->len; i < size; i++) {
        n->data[i] = 0;
    }
    n->len   = (iz)size;
    n->mtime = os->now;
    return 1;
}

static b32 os_fsparse(Os *os, iz f)
{
    vhandle(os, f)->node->sparse = 1;
    return 1;
}

static b32    os_fflush(Os *os, iz) { return vio(os); }
static FileId os_ffileid(Os *os, iz f) { return nodeid(vhandle(os, f)->node); }

static void os_fclose(Os *os, iz f)
{
    if (f != -1) {
        vhandle(os, f)->open = 0;
    }
}

static b32 os_mkdir(Os *os, Arena, Str path)
{
    if (!vmutate(os) || vexists(os, path) || !visdir(os, vparent(path))) {
        return 0;
    }
    vmkdir(os, path);
    return 1;
}

static b32 os_move(Os *os, Arena, Str from, Str to, FileId want)
{
    VFile *f = vfind(os, from, 0);
    VFile *t = vfind(os, to, 0);
    if (!vmutate(os) || !f || !f->node || f->reparse || vbusy(os, f->node) ||
            (want.ok && !sameid(nodeid(f->node), want)) ||
            (t && t!=f) || (!t && visdir(os, to)) || !visdir(os, vparent(to))) {
        return 0;
    }
    vtouch(os, from);
    f->path = clone(&os->mem, to);
    vtouch(os, to);
    return 1;
}

static b32 os_hardlink(Os *os, Arena, Str existing, Str link)
{
    VFile *f = vfind(os, existing, 0);
    if (!vmutate(os) || !f || !f->node || f->reparse || vwriting(os, f->node) ||
            vexists(os, link) || !visdir(os, vparent(link))) {
        return 0;
    }
    VFile *l = vfind(os, link, 1);
    l->node = f->node;
    l->node->links++;
    return 1;
}

static void vunlink(Os *os, VFile *f)
{
    for (VFile **p = &os->files; *p; p = &(*p)->next) {
        if (*p == f) {
            *p = f->next;
            vtouch(os, f->path);
            return;
        }
    }
}

static b32 os_remove(Os *os, Arena, Str path, FileId want)
{
    VFile *f = vfind(os, path, 0);
    if (!vmutate(os) || !f || !f->node || f->reparse || vbusy(os, f->node) ||
            (want.ok && !sameid(nodeid(f->node), want))) {
        return 0;
    }
    f->node->links--;
    vunlink(os, f);
    return 1;
}

static TrashInfo os_trashinfo(Os *os, Arena, Str)
{
    TrashInfo r = {};
    r.capacity = os->bincap;
    r.used     = os->binused;
    r.items    = os->binitems;
    r.volsize  = os->volsize;
    r.maxpath  = 260;  // as Windows' shell
    r.nuke     = os->binnuke;
    r.ok       = 1;
    return r;
}

// The Win32 layer's checks, in its order. The shell is the sink: it
// refuses whatever wouldn't fit, unless binsink makes it nuke instead.
static i32 os_trash(Os *os, Arena, Str path, FileId want, i32 flags)
{
    if (!vmutate(os)) {
        return TRASH_FAIL;
    } else if (path.len > 259) {
        return TRASH_TOOLONG;
    }
    VFile *f = vfind(os, path, 0);
    if (!f || !f->node || f->reparse || !sameid(nodeid(f->node), want)) {
        return TRASH_NOTFILE;
    }
    i64 size = f->node->len;
    i64 used = os->binused>0 ? os->binused : 0;
    b32 big  = os->binnuke || (os->bincap>=0 && size>os->bincap-used);
    if (!(flags & TRASHF_SINKONLY)) {
        if (os->binnuke) {
            return TRASH_NUKE;
        } else if (os->bincap < 0) {
            return TRASH_NOBIN;
        } else if (big) {
            return TRASH_TOOBIG;
        }
    }
    if (vbusy(os, f->node)) {
        return TRASH_FAIL;  // the shell can't move it
    } else if (big && os->binsink!=1) {
        return TRASH_TOOBIG;
    }
    f->node->links--;
    vunlink(os, f);
    if (big) {
        return TRASH_NUKED;
    }
    os->binused += size;
    os->binitems++;
    os->recycled++;
    return TRASH_OK;
}

static b32 os_rmdir(Os *os, Arena, Str path)
{
    VFile *f = vfind(os, path, 0);
    if (!vmutate(os) || !f || !f->isdir || f->reparse) {
        return 0;
    }
    for (VFile *c = os->files; c; c = c->next) {
        if (c->path.len>path.len+1 && c->path[path.len]=='/' &&
                equalfold(takehead(c->path, path.len), path)) {
            return 0;  // not empty
        }
    }
    vunlink(os, f);
    return 1;
}

static b32 os_mkjunction(Os *os, Arena, Str link, Str)
{
    if (vexists(os, link)) {
        return 0;
    }
    vmkdir(os, link);
    vfind(os, link, 0)->reparse = 1;
    return 1;
}

static b32 os_rmjunction(Os *os, Arena, Str link)
{
    VFile *f = vfind(os, link, 0);
    if (!f || !f->isdir || !f->reparse) {
        return 0;
    }
    vunlink(os, f);
    return 1;
}

// Like the Win32 layer, neither a log nor a lock makes its folder.
static iz os_logopen(Os *os, Arena, Str path)
{
    VFile *f = vfind(os, path, 0);
    if (!f) {
        if (!visdir(os, vparent(path))) {
            return -1;
        }
        f = vput(os, path, "");
    } else if (!f->node || vbusy(os, f->node)) {
        return -1;
    }
    return newhandle(os, f->node, FOPEN_UPDATE);
}

static b32 os_logwrite(Os *os, iz log, Str record)
{
    return os_fwrite(os, log, record, vhandle(os, log)->node->len);
}

static b32 os_logsync(Os *os, iz)
{
    os->syncs++;
    return vio(os);
}

static iz os_lockfile(Os *os, Arena, Str path)
{
    for (iz i = 0; i < countof(os->handles); i++) {
        if (os->handles[i].open && equalfold(os->handles[i].lock, path)) {
            return -1;
        }
    }
    VFile *f = vfind(os, path, 0);
    if (!f) {
        if (!visdir(os, vparent(path))) {
            return -1;
        }
        f = vput(os, path, "");
    } else if (!f->node) {
        return -1;
    }
    for (iz i = 0; i < countof(os->handles); i++) {
        if (os->handles[i].open && os->handles[i].node==f->node) {
            return -1;  // no sharing at all
        }
    }
    iz h = newhandle(os, f->node, FOPEN_READ);
    if (h >= 0) {
        os->handles[h].lock = f->path;
    }
    return h;
}

static b32 os_print(Os *os, i32 fd, Str s)
{
    print(fd==1 ? &os->out : &os->err, s);
    return 1;
}

static Str os_datadir(Os *, Arena *a) { return clone(a, Str("/data")); }
static Str os_tempdir(Os *, Arena *a) { return clone(a, Str("/tmp")); }

static Str os_getenv(Os *os, Arena *a, Str name)
{
    for (VEnv *e = os->env; e; e = e->next) {
        if (equalfold(e->name, name)) {
            return clone(a, e->value);
        }
    }
    return {};
}

static i32 os_running(Os *os, Arena, Slice<Str> exes)
{
    for (Cut c = {{}, os->running, 1}; c.ok;) {
        c = cut(c.tail, ',');
        Str name = trim(c.head);
        for (i32 i = 0; name.len && i < exes.len; i++) {
            if (equalfold(name, exes[i])) {
                return i;
            }
        }
    }
    return -1;
}

[[noreturn]] static void os_exit(Os *os, i32 code)
{
    os->exits++;
    os->exitcode = code;
    // The process is gone, and its handles with it, but not what it
    // wrote: that is a crash, not a power cut
    for (i32 i = 0; i < countof(os->handles); i++) {
        os->handles[i].open = 0;
    }
    if (!os->exitjmp) {
        __builtin_trap();
    }
    testlongjmp(*os->exitjmp);
}

static b32 os_interrupted(Os *os)
{
    return os->interrupt;
}

static void os_keepawake(Os *os, b32 on)
{
    os->awake += on ? 1 : -1;
}

// Set a string value, replacing one of the same name; a null name only
// makes the key.
static void vreg(Os *os, Str key, Str name, Str text)
{
    for (VReg *r = os->reg; r && name.data; r = r->next) {
        if (equalfold(r->key, key) && r->name.data && equalfold(r->name, name)) {
            r->text = clone(&os->mem, text);
            r->num  = -1;
            return;
        }
    }
    VReg *r = alloc<VReg>(&os->mem);
    r->key  = clone(&os->mem, key);
    r->name = name.data ? clone(&os->mem, name) : Str{};
    r->text = clone(&os->mem, text);
    r->num  = -1;
    r->next = os->reg;
    os->reg = r;
}

static void vregnum(Os *os, Str key, Str name, i64 num)
{
    vreg(os, key, name, {});
    for (VReg *r = os->reg; r; r = r->next) {
        if (equalfold(r->key, key) && r->name.data && equalfold(r->name, name)) {
            r->text = {};
            r->num  = num;
        }
    }
}

// Remove a key, its values and its subkeys.
static void vregdel(Os *os, Str key)
{
    for (VReg **p = &os->reg; *p;) {
        Str k = (*p)->key;
        if (equalfold(k, key) || (k.len>key.len && k[key.len]=='\\' &&
                equalfold(takehead(k, key.len), key))) {
            *p = (*p)->next;
        } else {
            p = &(*p)->next;
        }
    }
}

static RegKey os_regread(Os *os, Arena *a, Str key)
{
    RegKey r = {};
    RegValue **tail = &r.values;
    // Oldest first, as a key lists them in the order they were made
    iz    n   = 0;
    for (VReg *v = os->reg; v; v = v->next) n++;
    VReg **all = alloc<VReg *>(a, n);
    n = 0;
    for (VReg *v = os->reg; v; v = v->next) all[n++] = v;
    for (iz i = n-1; i >= 0; i--) {
        VReg *v = all[i];
        Str   k = v->key;
        if (equalfold(k, key)) {
            r.ok = 1;
            if (v->name.data) {
                RegValue *rv = alloc<RegValue>(a);
                rv->name = clone(a, v->name);
                rv->text = v->num<0 ? clone(a, v->text) : Str{};
                rv->text.data = v->num<0 && !rv->text.data ? (u8 *)"" : rv->text.data;
                rv->num  = v->num;
                *tail = rv;
                tail  = &rv->next;
            }
        } else if (k.len>key.len && k[key.len]=='\\' && equalfold(takehead(k, key.len), key)) {
            r.ok = 1;
            Str sub = cut(cuthead(k, key.len+1), '\\').head;
            b32 dup = 0;
            for (iz s = 0; s < r.subs.len; s++) {
                dup |= equalfold(r.subs[s], sub);
            }
            r.subs = dup ? r.subs : push(a, r.subs, clone(a, sub));
        }
    }
    r.missing = !r.ok && !os->regfail;
    return r;
}

static b32 os_openurl(Os *, Arena, Str) { return 0; }

static b32 os_launch(Os *os, Arena, Str exe, Str args, Str dir)
{
    Arena *a = &os->mem;
    os->launches++;
    os->launched = concat(a, concat(a, concat(a, exe, "|"), concat(a, args, "|")), dir);
    return !os->nolaunch;
}
// Logs the call, then lets a hook play the program (HOOK_SPAWN), which
// is then done after spawnpolls[N] polls with spawncode[N].
static Proc os_spawn(Os *os, Arena, Str exe, Str args, Str dir, Str target)
{
    if (!os->spawnmem.beg) {
        os->spawnmem = carve(&os->mem, 1<<20);
        os->spawnlog = Buf(&os->spawnmem, 1<<10);
    }
    Buf *b = &os->spawnlog;
    print(b, exe);
    putbyte(b, '|');
    print(b, args);
    putbyte(b, '|');
    print(b, dir);
    putbyte(b, '|');
    print(b, target);
    putbyte(b, '\n');
    i32  n = os->spawns++;
    Proc r = {};
    if (os->nospawn) {
        return r;
    }
    if (os->hook) {
        os->hook(os, HOOK_SPAWN, n);
    }
    os->procs++;
    r.h[0] = n + 1;
    r.h[1] = n<countof(os->spawnpolls) ? os->spawnpolls[n] : 0;
    r.ok   = 1;
    return r;
}

static b32 os_procpoll(Os *os, Proc *p)
{
    if (p->h[1]-- > 0) {
        return 0;
    }
    iz n = p->h[0] - 1;
    p->code = n<countof(os->spawncode) ? os->spawncode[n] : 0;
    return 1;
}

static void os_procfree(Os *os, Proc *p)
{
    os->procs -= p->h[0] != 0;
    p->h[0] = 0;
}

// The spawns logged since the last call.
static Str vspawns(Os *os)
{
    Str r = clone(&os->mem, Str{os->spawnlog.data, os->spawnlog.len});
    os->spawnlog.len = 0;
    return r;
}

static ProcList os_procsunder(Os *os, Arena *a, Str dir)
{
    ProcList r = {};
    r.ok = !os->nounder;
    for (Cut c = {{}, os->under, 1}; r.ok && c.ok;) {
        c = cut(c.tail, ',');
        Str p = trim(c.head);
        if (p.len && belowdir(p, dir)) {
            r.paths = push(a, r.paths, clone(a, p));
        }
    }
    return r;
}

static u32 os_clipseq(Os *) { return 0; }
static Str os_clipboard(Os *, Arena *) { return {}; }

// "Range: bytes=A-B" from request headers, or ok clear.
struct VRange {
    i64 beg;
    i64 end;  // inclusive
    b32 ok;
};

static VRange vrange(Str headers)
{
    VRange r = {};
    Str    v = header(headers, "Range");
    if (!startswith(v, "bytes=")) {
        return r;
    }
    Cut c = cut(cuthead(v, 6), '-');
    Int a = parseint(c.head);
    Int b = c.tail.len ? parseint(c.tail) : Int{I64MAX, 1};
    if (c.ok && a.ok && b.ok && a.val<=b.val) {
        r.beg = a.val;
        r.end = b.val;
        r.ok  = 1;
    }
    return r;
}

static void vlogreq(Os *os, HttpReq *req)
{
    if (!os->reqmem.beg) {
        os->reqmem = carve(&os->mem, 1<<20);
        os->reqlog = Buf(&os->reqmem, 1<<10);
    }
    print(&os->reqlog, req->method);
    putbyte(&os->reqlog, ' ');
    print(&os->reqlog, cut(req->url, '?').head);
    Str rg = header(req->headers, "Range");
    if (rg.len) {
        putbyte(&os->reqlog, ' ');
        print(&os->reqlog, rg);
    }
    putbyte(&os->reqlog, '\n');
}

// The requests logged since the last call.
static Str vreqs(Os *os)
{
    Str r = clone(&os->mem, Str{os->reqlog.data, os->reqlog.len});
    os->reqlog.len = 0;
    return r;
}

static HttpResult os_http(Os *os, Arena scratch, HttpReq req, HttpSink *sink, Cancel *c)
{
    __atomic_fetch_add(&os->requests, 1, __ATOMIC_RELAXED);
    Arena rbuf = scratch;  // pieces land here, as a platform's read buffer
    scratch.beg += scratch.end-scratch.beg>(iz)2<<20 ? (iz)1<<20 : 0;
    os->lastreq = clone(&os->mem, req.headers);
    vlogreq(os, &req);
    HttpResult res = {};
    if (c && c->stop) {
        res.err = HTTP_ECANCEL;
        res.msg = "cancelled";
        return res;
    }

    VRoute *r = os->routes;
    for (; r; r = r->next) {
        b32 url = r->prefix ? startswith(req.url, r->url) : r->url==req.url;
        if (url && r->method==req.method) break;
    }
    HttpHead head  = {};
    Str      body  = {};
    iz       cutat = -1;
    if (!r) {
        head.status = 404;
    } else if (r->err.data) {
        r->hits++;
        res.err = HTTP_ECONNECT;
        res.msg = r->err;
        return res;
    } else {
        r->hits++;
        VStep st = r->hits<=r->nsteps ? r->steps[r->hits-1] : VStep{};
        if (st.err) {
            res.err = st.err;
            res.msg = "failed by the test";
            return res;
        }
        head.status   = st.status ? st.status : r->status;
        head.location = st.location.data ? st.location : r->location;
        body          = st.body.data ? st.body : r->body;
        cutat         = st.cutat>0 ? st.cutat : -1;
        Buf h(&scratch);
        print(&h, r->headers);
        if (r->autohead) {
            print(&h, "Content-Length: ");
            print(&h, (i64)body.len);
            print(&h, "\r\n");
            if (r->validator.len) {
                print(&h, "ETag: ");
                print(&h, r->validator);
                print(&h, "\r\n");
            }
        }
        head.headers = finish(&h);

        b32    wrong = r->wrongrange || st.wrongrange;
        VRange rg    = vrange(req.headers);
        Str    ir    = header(req.headers, "If-Range");
        b32    match = r->ignoreifrange || !ir.len || ir==r->validator;
        if (head.status != 200) {
            // as given
        } else if (r->ranges && rg.ok && match && rg.beg>=body.len) {
            head.status  = 416;
            Buf h2(&scratch);
            print(&h2, head.headers);
            print(&h2, "Content-Range: bytes */");
            print(&h2, (i64)body.len);
            print(&h2, "\r\n");
            head.headers = finish(&h2);
            body         = {};
        } else if (r->ranges && rg.ok && match) {
            i64 beg = rg.beg + (wrong && rg.beg+1<body.len);
            i64 end = rg.end<body.len ? rg.end : body.len-1;
            Buf h2(&scratch);
            print(&h2, head.headers);
            print(&h2, "Content-Range: bytes ");
            print(&h2, beg);
            putbyte(&h2, '-');
            print(&h2, end);
            putbyte(&h2, '/');
            print(&h2, (i64)body.len);
            print(&h2, "\r\n");
            head.status  = 206;
            head.headers = finish(&h2);
            body = takehead(cuthead(body, (iz)beg), (iz)(end-beg+1));
        }
    }

    if (!sink->head(sink->ctx, head)) {
        res.err = HTTP_EABORT;
        res.msg = "refused by the receiver";
        return res;
    }
    if (req.method == "HEAD") {
        return res;
    }
    iz piece = os->piece ? os->piece : body.len;
    for (iz off = 0; off < body.len; off += piece) {
        if (os->hook) os->hook(os, HOOK_PIECE, off);
        if (c && c->stop) {
            res.err = HTTP_ECANCEL;
            res.msg = "cancelled";
            return res;
        } else if (cutat>=0 && off>=cutat) {
            res.err = HTTP_EIO;
            res.msg = "connection reset";
            return res;
        }
        // A copy, as a platform's buffer would be: at the start of the
        // scratch it was given, where a sink sharing that arena writes
        Arena t = rbuf;
        iz    n = body.len-off<piece ? body.len-off : piece;
        n = cutat>off && cutat<off+n ? cutat-off : n;
        Str   p = clone(&t, takehead(cuthead(body, off), n));
        if (!sink->body(sink->ctx, p)) {
            res.err = HTTP_EABORT;
            res.msg = "refused by the receiver";
            return res;
        }
    }
    return res;
}

static void os_cancel(Os *, Cancel *c)
{
    c->stop = 1;
}

static VRoute *vroute(Os *os, Str method, Str url, i32 status, Str body)
{
    VRoute *r = alloc<VRoute>(&os->mem);
    r->method  = method;
    r->url     = clone(&os->mem, url);
    r->status  = status;
    r->body    = clone(&os->mem, body);
    r->next    = os->routes;
    os->routes = r;
    return r;
}

// No threads; locks do nothing; an event is a flag that a wait takes.
// The read-ahead, refused its thread, reads each piece when asked.
static b32 os_thread(Os *os, void (*fn)(void *), void *)
{
    if (os->failthread || fn==readerthread) {
        return 0;
    }
    fprintf(stderr, "magog_test: a test started a thread\n");
    fflush(stderr);
    __builtin_trap();
}

static void os_lockinit(Lock *) {}
static void os_lock(Lock *) {}
static void os_unlock(Lock *) {}

static b32 os_eventinit(Event *e)
{
    e->h[0] = 0;
    return 1;
}

static void os_eventfree(Event *) {}

static void os_signal(Event *e)
{
    e->h[0] = 1;
}

// The current test platform, for os_wait, which isn't given one.
static Os *vcurrent;

static b32 os_wait(Event *e, i32 ms)
{
    if (!e->h[0] && ms) {
        if (ms < 0) {
            fprintf(stderr, "magog_test: waiting forever on an event\n");
            fflush(stderr);
            __builtin_trap();
        }
        if (vcurrent && vcurrent->hook) vcurrent->hook(vcurrent, HOOK_SLEEP, ms);
        if (!e->h[0] && vcurrent) vcurrent->now += ms;
    }
    b32 r = e->h[0] != 0;
    e->h[0] = 0;
    return r;
}

// A fresh test platform with its own storage carved from the arena.
static Os *newos(Arena *a, iz cap)
{
    Os *os  = alloc<Os>(a);
    os->mem = carve(a, cap);
    os->out = Buf(a, 1<<12);
    os->errmem = carve(a, (iz)4<<20);
    os->err    = Buf(&os->errmem, 1<<12);
    os->now = (i64)1764000000 * 1000;  // late 2025
    os->diskfree  = (i64)1 << 40;
    os->bincap    = -1;
    os->volsize   = (i64)1 << 41;
    os->regionmax = (iz)32 << 20;
    vcurrent = os;
    return os;
}

// An App over a fresh test platform, printing into its buffers.
static App *newapp(Arena *a)
{
    App *app = alloc<App>(a);
    app->os      = newos(a, (iz)16<<20);
    app->out     = newout(a, app->os, 1);
    app->err     = newout(a, app->os, 2);
    app->datadir  = os_datadir(app->os, a);
    app->tokendir = app->datadir;
    appinit(app, a);
    return app;
}


struct Test {
    Arena perm;
    i32   run;
    i32   failed;
};

static void printstr(FILE *f, Str s)
{
    fwrite(s.data, 1, (uz)s.len, f);
}

// Compare strings, printing both on mismatch.
static b32 expect(Test *t, Str name, Str got, Str want)
{
    t->run++;
    if (got == want) {
        return 1;
    }
    t->failed++;
    fprintf(stderr, "FAIL: ");
    printstr(stderr, name);
    fprintf(stderr, "\n  got:  [");
    printstr(stderr, got);
    fprintf(stderr, "]\n  want: [");
    printstr(stderr, want);
    fprintf(stderr, "]\n");
    fflush(stderr);
    return 0;
}

// Render an integer for comparison with expect.
static Str istr(Arena *a, i64 v)
{
    Buf b(a, 24);
    print(&b, v);
    return finish(&b);
}

#include "test/md5_test.cpp"
#include "test/config_test.cpp"
#include "test/gog_test.cpp"
#include "test/library_test.cpp"
#include "test/xml_test.cpp"
#include "test/safefs_test.cpp"
#include "test/state_test.cpp"
#include "test/scan_test.cpp"
#include "test/fsops_test.cpp"
#include "test/ostrash_test.cpp"
#include "test/mailbox_test.cpp"
#include "test/faults_test.cpp"
#include "test/http_test.cpp"
#include "test/engine_test.cpp"
#include "test/cache_test.cpp"
#include "test/sched_test.cpp"
#include "test/place_test.cpp"
#include "test/theme_test.cpp"
#include "test/langs_test.cpp"
#include "test/view_test.cpp"
#include "test/transfer_test.cpp"
#include "test/finalize_test.cpp"
#include "test/queue_test.cpp"
#include "test/trash_test.cpp"
#include "test/alias_test.cpp"
#include "test/installs_test.cpp"
#include "test/install_test.cpp"

int main()
{
    iz    cap = (iz)1<<29;
    byte *mem = (byte *)malloc((uz)cap);
    Test  t   = {};
    t.perm = {mem, mem+cap};

    test_md5(&t);
    test_config(&t);
    test_libfilter(&t);
    test_goghost(&t);
    test_logincode(&t);
    test_xml(&t);
    test_safename(&t);
    test_resolvenames(&t);
    test_resolvexml(&t);
    test_resolvedurl(&t);
    test_pagepath(&t);
    test_sets(&t);
    test_names(&t);
    test_nameonly(&t);
    test_recbuilt(&t);
    test_badbodies(&t);
    test_state(&t);
    test_scan(&t);
    test_fsops(&t);
    test_ostrash(&t);
    test_trashplan(&t);
    test_scanalias(&t);
    test_aliasconfig(&t);
    test_suggest(&t);
    test_trashrel(&t);
    test_fstrash(&t);
    test_fopenhold(&t);
    test_osrunning(&t);
    test_mailbox(&t);
    test_faults(&t);
    test_configjson(&t);
    test_fetch(&t);
    test_engine(&t);
    test_token(&t);
    test_sync(&t);
    test_synclang(&t);
    test_syncdlc(&t);
    test_syncrefetch(&t);
    test_sched(&t);
    test_place(&t);
    test_firstgeom(&t);
    test_theme(&t);
    test_langs(&t);
    test_view(&t);
    test_viewdlc(&t);
    test_viewextras(&t);
    test_rate(&t);
    test_transfer(&t);
    test_finalize(&t);
    test_queueunread(&t);
    test_longpath(&t);
    test_bytesleft(&t);
    test_queue(&t);
    test_installs(&t);
    test_instpaths(&t);
    test_installjob(&t);
    test_installnames(&t);
    test_planinstall(&t);
    test_planuninstall(&t);
    test_installtask(&t);
    test_uninstalltask(&t);
    test_planupgrade(&t);
    test_upgradetask(&t);
    char *cache = getenv("MAGOG_CACHE");
    if (cache) {
        test_realcache(&t, Str{(u8 *)cache, (iz)__builtin_strlen(cache)});
    }

    fprintf(stderr, "%d tests, %d failed\n", t.run, t.failed);
    return t.failed ? 1 : 0;
}
