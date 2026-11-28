// magog: keep a folder of GOG offline installers in sync with a library
//
// Unity build: a platform layer (main_win32.cpp, or main_test.cpp for the
// unit tests) includes this file and implements the os_* API, and this
// file includes the modules in dependency order.
//   $ cmake -B build && cmake --build build
//   $ c++ -std=c++20 -nostartfiles -o magog.exe src/main_win32.cpp
//         -lwinhttp -luser32 -lshell32
//
// So far a command line: sign in, fetch and cache the library, and
// compare it with a download folder, which it only ever reads. Everything
// it writes goes under its own data directory.
//
// This is free and unencumbered software released into the public domain.
#include "base.cpp"
#include "json.cpp"
#include "md5.cpp"


// Platform API
//
// The platform does raw OS work only. Arena* parameters receive results;
// Arena by value is scratch the platform may use freely.

struct Os;

struct Dirent {
    Dirent *next;
    Str     name;
    i64     size;
    i64     mtime;  // Unix epoch milliseconds
    b32     isdir;
};

struct Stat {
    i64 size;
    i64 mtime;  // Unix epoch milliseconds
    b32 exists;
    b32 isdir;
};

struct HttpReq {
    Str method;
    Str url;      // https only
    Str headers;  // "Name: value\r\n" lines
    Str body;
    iz  maxbytes; // response limit
};

struct HttpResp {
    Str headers;  // raw "Name: value\r\n" lines
    Str location; // redirects are never followed, only reported
    Str body;
    Str err;      // null on success, including non-2xx statuses
    i32 status;
};

// Current time in Unix epoch milliseconds.
static i64      os_time(Os *);
static void     os_sleep(Os *, i32 ms);
// Read a regular file of at most max bytes. Null on failure.
static Str      os_read(Os *, Arena *, Str path, iz max);
// Read up to len bytes of a file starting at off. Null on failure.
static Str      os_readat(Os *, Arena *, Str path, i64 off, iz len);
// Replace a file atomically: write a temporary sibling, then rename it
// over the target. Only for magog's own data directory.
static b32      os_write(Os *, Arena, Str path, Str data);
// Create a directory and all its parents.
static b32      os_mkdirs(Os *, Arena, Str path);
// List a directory, excluding "." and "..". Null when empty or missing.
static Dirent  *os_list(Os *, Arena *, Str path);
static Stat     os_stat(Os *, Arena, Str path);
// Write to standard output (1) or standard error (2).
static b32      os_print(Os *, i32 fd, Str);
// Where magog keeps its configuration, credentials, and cache, with
// forward slashes and no trailing slash.
static Str      os_datadir(Os *, Arena *);
// Open a URL in the user's web browser.
static b32      os_openurl(Os *, Arena, Str url);
// Text on the clipboard, or null. Its sequence number changes whenever
// the clipboard does, so polling is cheap.
static u32      os_clipseq(Os *);
static Str      os_clipboard(Os *, Arena *);
// A synchronous HTTPS request, callable from any thread.
static HttpResp os_http(Os *, Arena *, HttpReq);
// Run fn(arg, i) on n threads, i from 0 to n-1, and wait for them all.
static void     os_parallel(Os *, i32 n, void (*fn)(void *, i32), void *arg);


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
        o->err = !os_print(o->os, o->fd, takehead(finish(&o->b), n));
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

struct App {
    Os    *os;
    Out   *out;
    Out   *err;
    Str    datadir;
    Token  token;
    i32    requests;  // made to GOG this run, for the report
};


#include "safefs.cpp"
#include "config.cpp"
#include "gog.cpp"
#include "library.cpp"
#include "scan.cpp"
#include "cli.cpp"
