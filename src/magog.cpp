// magog: keep a folder of GOG offline installers in sync with a library
//
// Unity build: a platform layer (main_win32.cpp, main_posix.cpp for macOS
// and Linux, or main_test.cpp for the unit tests) includes this file and
// implements the os_* API, and this file includes the modules in
// dependency order.
//   $ cmake -B build && cmake --build build
//   $ c++ -std=c++20 -nostartfiles -o magog.exe src/main_win32.cpp
//         -lwinhttp -luser32 -lshell32 -lole32 -ladvapi32
//
// So far a command line: sign in, fetch and cache the library, and
// compare it with a download folder, which it only ever reads. Everything
// it writes goes under its own data directory.
//
// This is free and unencumbered software released into the public domain.
#ifndef MAGOG_VERSION
#  define MAGOG_VERSION "0.2.0"  // CMake sets it from the project's
#endif

#include "base.cpp"
#include "json.cpp"
#include "md5.cpp"


// lint: off, for the platform API's declarations (cmake/lint.cmake)
// Platform API
//
// The platform does raw OS work only. Arena* parameters receive results;
// Arena by value is scratch the platform may use freely. Paths are UTF-8
// with forward slashes; the platform may accept either separator.
//
// No primitive ever replaces or copies a file. The ones that change a
// file system (os_mkdir, os_move, os_hardlink, os_remove, os_rmdir,
// os_trash, os_fopen with FOPEN_CREATE or FOPEN_UPDATE, os_logopen,
// os_lockfile, and the data folder's os_write and os_mkdirs) are called
// only from safefs.cpp and config.cpp, which the lint test enforces.
// With the development guard compiled in (MAGOG_DEVGUARD), each of them
// refuses any path outside the temporary folder and the default data
// folder, or through a link below either. FOPEN_HOLD changes nothing.

// On unless the build says otherwise: only the build used on real
// libraries turns it off (cmake -DMAGOG_DEVGUARD=OFF).
#ifndef MAGOG_DEVGUARD
#  define MAGOG_DEVGUARD 1
#endif

// What the platform calls things, for messages: a platform layer defines
// its own before including this file. These are Windows' (and the unit
// tests', so their results don't depend on the host).
#ifndef MAGOG_BIN
#  define MAGOG_BIN "Recycle Bin"             // where recycled files go
#endif
#ifndef MAGOG_CTRL
#  define MAGOG_CTRL "Ctrl+"                  // the shortcut modifier
#endif
#ifndef MAGOG_EXE
#  define MAGOG_EXE ".exe"                    // a program's file suffix
#endif
#ifndef MAGOG_CREDITS
#  define MAGOG_CREDITS ""                    // libraries past the core's
#endif
#ifndef MAGOG_PICKER
#  define MAGOG_PICKER ""                     // what the folder picker needs
#endif
#ifndef MAGOG_HOSTOS
#  define MAGOG_HOSTOS   OS_WINDOWS           // the filter's default system,
#  define MAGOG_HOSTNAME "windows"            //   and its -o name
#endif
#ifndef MAGOG_SEP
#  define MAGOG_SEP '\\'                      // a path's separator, shown
#endif
#ifndef MAGOG_DATAHOME
#  define MAGOG_DATAHOME "LOCALAPPDATA/magog" // the default data folder
#endif
// Whether installed games can be found: GOG's installers register them
// in Windows' registry (os_regread), which other platforms lack
#ifndef MAGOG_INSTALLS
#  define MAGOG_INSTALLS 1
#endif
// Galaxy's programs, as os_running names them (on Linux, Galaxy runs only
// under Wine, as these same names)
#ifndef MAGOG_GALAXY
#  define MAGOG_GALAXY \
    "GalaxyClient.exe", "GalaxyClientService.exe", "GalaxyCommunication.exe"
#endif

struct Os;

struct Lock {
    alignas(8) u8 opaque[64];
};

// Auto-reset event: os_signal from any thread wakes one os_wait.
struct Event {
    iz h[2];
};

// A program os_spawn started, with the job holding it and all it starts.
struct Proc {
    iz  h[2];  // the platform's: the job and the first process
    i32 code;  // the first process's exit code, once polled done
    b32 ok;    // it started
};

struct ProcList {
    Slice<Str> paths;
    b32        ok;  // the processes could be listed
};

// Stops an HTTP request from another thread. The platform keeps its
// in-flight request in handle, under the lock, and os_cancel closes it.
// Initialize the lock with os_lockinit; clear stop, under the lock, to
// reuse it for another request.
struct Cancel {
    Lock lock;
    iz   handle;  // under lock: the platform's request, 0 when none
    b32  stop;    // under lock
};

// Identity of a file: its volume and its index within it, as the file
// system knows them, so a rename doesn't change it but a replacement
// does. ok is 0 if the file couldn't be opened.
struct FileId {
    u64 volume;
    u64 index;
    i64 size;
    i64 mtime;    // Unix epoch milliseconds
    i32 links;    // hard links to it
    b32 isdir;
    b32 reparse;  // a reparse point: a link, or a dedup or cloud file
    b32 sparse;
    b32 ok;
};

static b32 sameid(FileId a, FileId b)
{
    return a.ok && b.ok && a.volume==b.volume && a.index==b.index;
}

struct Dirent {
    Dirent *next;
    Str     name;
    i64     size;
    i64     mtime;    // Unix epoch milliseconds
    b32     isdir;
    b32     reparse;  // a reparse point (link, junction, cloud file)
    b32     sparse;
};

struct Stat {
    i64 size;
    i64 mtime;  // Unix epoch milliseconds
    b32 exists;
    b32 isdir;
};

enum : i32 {
    FOPEN_READ,        // existing file, shared with every other opener
    FOPEN_UNBUFFERED,  // likewise, bypassing the cache: offsets, lengths
                       //   and the buffer aligned to 4096 bytes
    FOPEN_CREATE,      // a new file, never an existing one: read and
                       //   write, other writers and deleters denied
    FOPEN_UPDATE,      // an existing regular file, never a link: read
                       //   and write, other writers and deleters denied
    FOPEN_HOLD,        // an existing regular file, never a link: read
                       //   only, other writers, renamers and deleters
                       //   denied, so it stays put while held
};

struct TrashInfo {   // the bin (MAGOG_BIN) of the volume holding a path
    i64 capacity;    // bytes, -1 if unknown
    i64 used;        // bytes in it now, -1 if unknown
    i64 items;       // items in it now, -1 if unknown
    i64 volsize;     // bytes on the volume, -1 if unknown
    i32 maxpath;     // the longest path it takes, in UTF-16 units (the
                     //   shell's MAX_PATH), 0 if any
    b32 nolimit;     // files move into a folder (macOS, Linux): no size
                     //   limit, so capacity and used don't matter
    b32 nuke;        // it deletes at once: NukeOnDelete, the NoRecycleFiles
                     //   policy, or no bin (not a fixed drive)
    b32 ok;          // the volume was identified, and has a bin to use
};

enum : i32 {
    TRASH_OK,
    TRASH_NOTFILE,  // not want's regular file, or not there
    TRASH_TOOLONG,  // a path the shell can't take (MAX_PATH)
    TRASH_TOOBIG,   // it wouldn't fit the bin, or the bin wouldn't take it
    TRASH_NUKE,     // the bin deletes at once
    TRASH_NOBIN,    // the bin's capacity is unknown
    TRASH_NUKED,    // deleted for good rather than recycled
    TRASH_FAIL,
};

enum : i32 {
    TRASHF_SINKONLY = 1,  // skip the size and nuke pre-checks: the
                          //   selftest's only, on a held file
};

// A registry value, as os_regread reads it.
struct RegValue {
    RegValue *next;
    Str       name;
    Str       text;  // a string (REG_SZ, or REG_EXPAND_SZ unexpanded),
                     //   without its terminator, else null
    i64       num;   // a REG_DWORD, else -1
};

struct RegKey {
    Slice<Str> subs;    // its subkeys' names
    RegValue  *values;  // in the registry's order
    b32        ok;      // it exists and was read
    b32        missing; // it doesn't exist: not ok, but no failure
};

struct HttpReq {
    Str method;
    Str url;      // https only
    Str headers;  // "Name: value\r\n" lines
    Str body;
    b32 raw;      // the bytes as sent: no compression is asked for
};

struct HttpHead {
    Str headers;   // raw "Name: value\r\n" lines
    Str location;  // redirects are never followed, only reported
    i32 status;
};

// Where a response goes, as it arrives, on the requesting thread. The
// strings are valid only during the call. Returning 0 ends the request.
struct HttpSink {
    b32  (*head)(void *ctx, HttpHead);
    b32  (*body)(void *ctx, Str data);
    void  *ctx;
};

enum : i32 {
    HTTP_OK,
    HTTP_EINVALID,  // not a request this platform will make
    HTTP_ECONNECT,  // no connection: DNS, refused, timed out
    HTTP_EIO,       // the connection failed part way
    HTTP_ETRUST,    // the server's certificate was refused
    HTTP_ECANCEL,   // os_cancel
    HTTP_EABORT,    // the sink returned 0
};

struct HttpResult {
    Str msg;   // static text, null on success
    i32 err;   // HTTP_*; a non-2xx status is still HTTP_OK
    i32 code;  // the system's error code, if any
};

// Reserve cap bytes of address space as a growable Region (os_commit
// grows it), or null. os_release frees all of it, from any thread.
static Region    *os_reserve(Os *, iz cap);
static void       os_release(Os *, Region *);
// Current time in Unix epoch milliseconds.
static i64        os_time(Os *);
// A monotonic clock in microseconds, for intervals only.
static i64        os_ticks(Os *);
// Local time minus UTC, in milliseconds, at the given Unix epoch time.
static i64        os_utcoffset(Os *, i64 ms);
static void       os_sleep(Os *, i32 ms);
// Read a regular file of at most max bytes. Null on failure.
static Str        os_read(Os *, Arena *, Str path, iz max);
// Read up to len bytes of a file starting at off. Null on failure.
static Str        os_readat(Os *, Arena *, Str path, i64 off, iz len);
// Replace a file atomically: write a temporary sibling, then rename it
// over the target. Only for magog's own data directory (config.cpp).
static b32        os_write(Os *, Arena, Str path, Str data);
// Create a directory and all its parents. Only for the data directory.
static b32        os_mkdirs(Os *, Arena, Str path);
// List a directory, excluding "." and "..". Null when empty, missing,
// or not listed to the end.
static Dirent    *os_list(Os *, Arena *, Str path);
// Whether a directory lists with no entries, stopping at the first.
// False when it has some, or can't be listed.
static b32        os_isempty(Os *, Arena, Str path);
static Stat       os_stat(Os *, Arena, Str path);
// The identity of a path itself, not following a final link.
static FileId     os_fileid(Os *, Arena, Str path);
// Bytes free to this user on the volume holding path, or -1.
static i64        os_diskfree(Os *, Arena, Str path);
// Whether the volume holding path has hard links and stable file IDs.
static b32        os_volumeok(Os *, Arena, Str path);
// Whether any component of path past its first from bytes is a link,
// or a reparse point that can't be told apart from one. A missing
// component ends the walk: nothing exists past it.
static b32        os_haslink(Os *, Arena, Str path, iz from);

// File handles, -1 on failure. Reads and writes are at explicit offsets.
static iz         os_fopen(Os *, Arena, Str path, i32 mode);
// Bytes read, short only at the end of the file, or -1.
static iz         os_fread(Os *, iz f, u8 *buf, iz len, i64 off);
static b32        os_fwrite(Os *, iz f, Str data, i64 off);
static b32        os_fsetsize(Os *, iz f, i64 size);
static b32        os_fsparse(Os *, iz f);
static b32        os_fflush(Os *, iz f);
static FileId     os_ffileid(Os *, iz f);
static void       os_fclose(Os *, iz f);

// One level, and never replacing: each fails if the target exists, in
// any letter case. With want.ok, os_move and os_remove act only on that
// very file (sameid), checked on the handle they act through.
static b32        os_mkdir(Os *, Arena, Str path);
static b32        os_move(Os *, Arena, Str from, Str to, FileId want);
static b32        os_hardlink(Os *, Arena, Str existing, Str link);
static b32        os_remove(Os *, Arena, Str path, FileId want);
// An empty directory only.
static b32        os_rmdir(Os *, Arena, Str path);
// The bin of the volume holding path: reads only, any thread.
static TrashInfo  os_trashinfo(Os *, Arena, Str path);
// Recycle one regular file, want's (sameid): a TRASH_* code. Refuses a
// file that wouldn't fit the bin, and a bin that deletes at once, unless
// TRASHF_SINKONLY; then only the shell's own answer stops a deletion for
// good, which TRASH_NUKED reports if it happened anyway. (The selftest
// finds Windows 11 doesn't refuse a too-big file there: don't rely on it.)
static i32        os_trash(Os *, Arena, Str path, FileId want, i32 flags);

// Append-only logs: each record lands whole at the end. os_fclose
// closes one; os_logsync puts what was written on the disk.
static iz         os_logopen(Os *, Arena, Str path);
static b32        os_logwrite(Os *, iz log, Str record);
static b32        os_logsync(Os *, iz log);
// An exclusive lock on a file, created if missing, held until os_fclose
// or the process ends. -1 if another holder has it.
static iz         os_lockfile(Os *, Arena, Str path);

// Write to standard output (1) or standard error (2).
static b32        os_print(Os *, i32 fd, Str);
// Where magog keeps its configuration, credentials, and cache, with
// forward slashes and no trailing slash.
static Str        os_datadir(Os *, Arena *);
// The user's temporary folder, likewise.
static Str        os_tempdir(Os *, Arena *);
// An environment variable, or null if unset.
static Str        os_getenv(Os *, Arena *, Str name);
// Whether a process with this executable name runs, in any letter case.
// Which of these programs is running, by index: the first one found,
// -1 if none, or 0 if processes can't be listed (fails closed).
static i32        os_running(Os *, Arena, Slice<Str> exes);
// A key of HKEY_LOCAL_MACHINE, read only, in the 32-bit view, where
// 32-bit installers write (WOW6432Node on 64-bit Windows): its subkeys'
// names and its values. Not ok where there is no registry.
static RegKey     os_regread(Os *, Arena *, Str key);
// Start a program and don't wait for it: exe, an absolute path, with
// args verbatim, in dir. It inherits no handles and gets a console of
// its own if it is a console program. One that must run as an
// administrator goes through the shell, which asks (UAC).
static b32        os_launch(Os *, Arena, Str exe, Str args, Str dir);
// Start a program and watch it: exe, an absolute path, with args
// verbatim, in dir, held in a job with everything it starts, the copies
// it runs elevated after UAC included. The job doesn't end them when
// magog ends. target is the folder the program will change: the
// development guard allows only one below the temporary folder. Never
// through the shell, which would start it outside the job. Not ok if it
// didn't start.
static Proc       os_spawn(Os *, Arena, Str exe, Str args, Str dir, Str target);
// Whether nothing of the program's job runs any longer, and then its
// first process's exit code in code.
static b32        os_procpoll(Os *, Proc *);
// Stop watching: close the handles, leaving whatever still runs alone.
static void       os_procfree(Os *, Proc *);
// The programs running from below dir, as absolute paths with forward
// slashes. Not ok if processes can't be listed: callers fail closed.
static ProcList   os_procsunder(Os *, Arena *, Str dir);
// End the process at once: no flushing, nothing more written. Only for
// the fault plan's "exit", which stands in for a crash.
[[noreturn]] static void os_exit(Os *, i32 code);
// Whether Ctrl+C or Ctrl+Break was pressed in the console (the CLI).
static b32        os_interrupted(Os *);
// While transferring: keep the computer awake, and ask for full speed
// rather than power-saving scheduling. Call from the coordinator only.
static void       os_keepawake(Os *, b32 on);
// Open a URL in the user's web browser.
static b32        os_openurl(Os *, Arena, Str url);
// Text on the clipboard, or null. Its sequence number changes whenever
// the clipboard does, so polling is cheap. 0 if it can't be watched here
// (a command line on Wayland).
static u32        os_clipseq(Os *);
static Str        os_clipboard(Os *, Arena *);

// A synchronous HTTPS request, callable from any thread, delivered to
// the sink as it arrives. With cancel, os_cancel stops it from another
// thread. Unless raw, compressed responses are asked for and decoded.
static HttpResult os_http(Os *, Arena, HttpReq, HttpSink *, Cancel *);
static void       os_cancel(Os *, Cancel *);

// Detached threads, locks, and events.
static b32        os_thread(Os *, void (*fn)(void *), void *arg);
static void       os_lockinit(Lock *);
static void       os_lock(Lock *);
static void       os_unlock(Lock *);
static b32        os_eventinit(Event *);
static void       os_eventfree(Event *);
static void       os_signal(Event *);
// Wait up to ms (forever if negative). 1 if signaled.
static b32        os_wait(Event *, i32 ms);
// For magog selftest only: a junction at link to the folder target, and
// its removal, which refuses anything but a junction.
static b32        os_mkjunction(Os *, Arena, Str link, Str target);
static b32        os_rmjunction(Os *, Arena, Str link);
// lint: on


// Output

struct Out {
    Buf  b;
    Os  *os;
    i32  fd;
    b32  err;
};

static Out *newout(Arena *a, Os *os, i32 fd)
{
    Out *o = alloc<Out>(a);
    o->b   = Buf(a, 1<<14);
    o->os  = os;
    o->fd  = fd;
    return o;
}

// Write out the buffer. Unless all, hold back a UTF-8 sequence cut
// short at its end, so a console's conversion never sees half of one.
static void flushsome(Out *o, b32 all)
{
    iz n = o->b.len;
    for (iz k = 1; !all && k<=3 && k<=n; k++) {
        u8 c = o->b.data[n-k];
        if ((c & 0xc0) == 0x80) continue;  // continuation byte
        iz need = c>=0xf0 ? 4 : c>=0xe0 ? 3 : c>=0xc0 ? 2 : 1;
        n -= need>k ? k : 0;
        break;
    }
    if (!o->err && n) {
        o->err = !os_print(o->os, o->fd, takehead(contents(&o->b), n));
    }
    iz rest = o->b.len - n;
    for (iz i = 0; i < rest; i++) {
        o->b.data[i] = o->b.data[n+i];
    }
    o->b.len = rest;
}

static void flush(Out *o)
{
    flushsome(o, 1);
}

// Output never grows past its first buffer, flushing instead.
static void print(Out *o, Str s)
{
    for (iz off = 0; off < s.len;) {
        iz room = o->b.cap - o->b.len;
        if (!room) {
            flushsome(o, 0);
            room = o->b.cap - o->b.len;
        }
        iz n = s.len-off < room ? s.len-off : room;
        copybytes(o->b.data+o->b.len, s.data+off, n);
        o->b.len += n;
        off      += n;
    }
}

static void print(Out *o, i64 v)
{
    u8  tmp[32];
    Buf b   = {};
    b.data  = tmp;
    b.cap   = countof(tmp);
    print(&b, v);
    print(o, finish(&b));
}

static void putbyte(Out *o, u8 c)
{
    print(o, Str{&c, 1});
}

// Human-readable byte count: 512 B, 1.5 MB, 4.3 GB (decimal units).
static void printsize(Out *o, i64 n)
{
    static Str units[] = {"B", "KB", "MB", "GB", "TB"};
    i32 u = 0;
    f64 v = (f64)n;
    for (; v>=1000 && u<countof(units)-1; u++) {
        v /= 1000;
    }
    u8  tmp[32];
    Buf b  = {};
    b.data = tmp;
    b.cap  = countof(tmp);
    printfloat(&b, v, u ? 1 : 0);
    print(o, finish(&b));
    putbyte(o, ' ');
    print(o, units[u]);
}


// Shared state

struct Token {
    Str access;
    Str refresh;
    Str userid;
    i64 expires;  // Unix epoch milliseconds
};

struct Faults;

struct App {
    Os    *os;
    Out   *out;
    Out   *err;
    Str    datadir;
    Str    tokendir;  // token.json and token.lock, by default datadir
    Lock   tokenlock; // for token and tokenmem, from any thread
    Lock   renewlock; // one renewal at a time in this process
    b32    unsaved;   // under renewlock: token.json is older than token
    b32    norenew;   // never renew the token (scan)
    i32    regions;   // atomic: reserved through the engine, not released
    Token  token;     // in tokenmem
    Arena  tokenmem;
    byte  *tokenbase;
    i32    requests;  // made to GOG this run, for the report
    Lock   fslock;    // held by every safefs primitive, from any thread
    iz     actlog;    // actions.log, when actlogok, under fslock
    b32    actlogok;
    i64    actseq;    // records written to it this run, under fslock
    Lock   spacelock; // checking free space and allocating a partial
    Faults *faults;   // the fault plan, under the temporary folder only
};


#include "mailbox.cpp"
#include "config.cpp"
#include "faults.cpp"
#include "safefs.cpp"
#include "gog.cpp"
#include "library.cpp"
#include "scan.cpp"
#include "installs.cpp"
#include "image.cpp"
#include "engine.cpp"
#include "transfer.cpp"
#include "finalize.cpp"
#include "jobs.cpp"
#include "sync.cpp"
#include "selftest.cpp"
#if MAGOG_DEBUG
#include "fixture.cpp"
#endif
#include "langs.cpp"
#include "theme.cpp"
#include "view.cpp"
#include "queue.cpp"
#include "trash.cpp"
#include "install.cpp"
#include "sched.cpp"
#include "place.cpp"

#if MAGOG_GUI
#include "imgui.h"
#include "imgui_internal.h"

// The GUI's platform API (gui_win32.cpp's core half). The window calls
// back into gui.cpp's gui_* hooks on the UI thread, except os_wake,
// callable from any thread, and the folder picker's answer (gui_picked),
// on the picker's own thread.
struct Gui;
static i32        os_guidisplays(Os *, WinBox *, i32 max);
static WinGeom    os_guiwhere(Os *);
static void       os_guiplace(Os *, WinGeom);
// Wake the loop from any thread: coalesced, and delivered as gui_wake.
static void       os_wake(Os *);
// Whether another window of this class answered, now raised.
static b32        os_guiother(Os *, Arena, Str cls);
static b32        os_guiopen(Os *, Gui *, Str title, Str cls);
// Wait up to us microseconds (-1 forever) for messages, dispatching
// them. 0 when the window is gone.
static b32        os_guiwait(Os *, i64 us);
static void       os_guinewframe(Os *);
static void       os_guipresent(Os *, b32 present, u32 clear);
static i64        os_guirefresh(Os *);  // µs per display refresh
static void       os_guikeyrepeat(Os *, f32 *delay, f32 *interval);
static void       os_guiraise(Os *);
static void       os_guiflash(Os *);
static b32        os_guifocused(Os *);
static b32        os_guitheme(Os *, b32 dark);
static void       os_guiclose(Os *);
static void       os_guiclipwatch(Os *, b32 on);
static void       os_guititle(Os *, Str);
static b32        os_guireveal(Os *, Arena, Str dir);
// Open the folder picker; its answer, or an empty path if cancelled,
// comes to gui_picked on another thread, with failed set if it could
// not be shown at all.
static b32        os_guipickdir(Os *, Gui *, Arena, Str title, Str at);

#include "fonts.cpp"
#include "icons.cpp"
#include "gui.cpp"
#include "ui.cpp"
#endif

#include "cli.cpp"
