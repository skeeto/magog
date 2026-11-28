// Unit tests: a platform layer with an in-memory file system, canned
// HTTP responses, and a fake clock. Threads run one after another.
// $ cmake --build build && ./build/magog_test
// This is free and unencumbered software released into the public domain.
#include <stdio.h>
#include <stdlib.h>
#include "magog.cpp"

struct VFile {
    VFile *next;
    Str    path;   // absolute, forward slashes
    Str    data;
    i64    mtime;  // os_time when last written
    b32    isdir;  // an explicit, perhaps empty, directory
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
    Str     err;       // a failure before any response
    i32     hits;
};

struct Os {
    Arena   mem;       // file contents and names live here
    VFile  *files;     // newest first
    VRoute *routes;
    i64     now;       // Unix epoch milliseconds, advanced by tests
    i32     requests;  // os_http calls
    Str     lastreq;   // headers of the latest request
    Buf     out;       // what was printed to fd 1
    Buf     err;       // and fd 2
};

[[noreturn]] static void os_oom()
{
    fprintf(stderr, "magog_test: out of memory\n");
    fflush(stderr);
    __builtin_trap();
}

static VFile *vfind(Os *os, Str path, b32 create)
{
    for (VFile *f = os->files; f; f = f->next) {
        if (f->path == path) {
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
    return f;
}

// Write a file, implicitly creating its directories.
static VFile *vput(Os *os, Str path, Str data)
{
    VFile *f = vfind(os, path, 1);
    f->data  = clone(&os->mem, data);
    f->mtime = os->now;
    f->isdir = 0;
    return f;
}

static void vmkdir(Os *os, Str path)
{
    vfind(os, path, 1)->isdir = 1;
}

static i64 os_time(Os *os) { return os->now; }
static void os_sleep(Os *os, i32 ms) { os->now += ms; }

static Str os_read(Os *os, Arena *a, Str path, iz max)
{
    VFile *f = vfind(os, path, 0);
    if (!f || f->isdir || f->data.len>max) {
        return {};
    }
    Str r = clone(a, f->data);
    if (!r.data) r.data = (u8 *)a->beg;  // empty, yet present
    return r;
}

static Str os_readat(Os *os, Arena *a, Str path, i64 off, iz len)
{
    VFile *f = vfind(os, path, 0);
    if (!f || f->isdir || off<0 || off>f->data.len) {
        return {};
    }
    Str r = takehead(cuthead(f->data, (iz)off), len);
    r = clone(a, r);
    if (!r.data) r.data = (u8 *)a->beg;
    return r;
}

static b32 os_write(Os *os, Arena, Str path, Str data)
{
    vput(os, path, data);
    return 1;
}

static b32 os_mkdirs(Os *os, Arena, Str path)
{
    vmkdir(os, path);
    return 1;
}

// Whether path is a directory: explicit, or holding anything.
static b32 visdir(Os *os, Str path)
{
    for (VFile *f = os->files; f; f = f->next) {
        if (f->path==path && f->isdir) {
            return 1;
        }
        if (f->path.len>path.len && startswith(f->path, path) &&
                (path[path.len-1]=='/' || f->path[path.len]=='/')) {
            return 1;
        }
    }
    return 0;
}

static Dirent *os_list(Os *os, Arena *a, Str path)
{
    Str prefix = endswith(path, "/") ? path : concat(a, path, "/");
    Dirent  *head = 0;
    Dirent **tail = &head;
    Map<b32> *seen = 0;
    for (VFile *f = os->files; f; f = f->next) {
        if (f->path.len<=prefix.len || !startswith(f->path, prefix)) {
            continue;
        }
        Cut c = cut(cuthead(f->path, prefix.len), '/');
        if (upsert(&seen, c.head, 0)) {
            continue;
        }
        *upsert(&seen, c.head, a) = 1;
        Dirent *e = alloc<Dirent>(a);
        e->name  = clone(a, c.head);
        e->isdir = c.ok || f->isdir;
        if (!e->isdir) {
            e->size  = f->data.len;
            e->mtime = f->mtime;
        }
        *tail = e;
        tail  = &e->next;
    }
    return head;
}

static Stat os_stat(Os *os, Arena, Str path)
{
    Stat   r = {};
    VFile *f = vfind(os, path, 0);
    if (f && !f->isdir) {
        r.exists = 1;
        r.size   = f->data.len;
        r.mtime  = f->mtime;
    } else if (visdir(os, path)) {
        r.exists = 1;
        r.isdir  = 1;
    }
    return r;
}

static b32 os_print(Os *os, i32 fd, Str s)
{
    print(fd==1 ? &os->out : &os->err, s);
    return 1;
}

static Str os_datadir(Os *, Arena *a) { return clone(a, Str("/data")); }
static b32 os_openurl(Os *, Arena, Str) { return 0; }
static u32 os_clipseq(Os *) { return 0; }
static Str os_clipboard(Os *, Arena *) { return {}; }

static HttpResp os_http(Os *os, Arena *a, HttpReq req)
{
    __atomic_fetch_add(&os->requests, 1, __ATOMIC_RELAXED);
    os->lastreq = clone(&os->mem, req.headers);
    for (VRoute *r = os->routes; r; r = r->next) {
        if (r->url==req.url && r->method==req.method) {
            r->hits++;
            HttpResp h = {};
            h.status   = r->status;
            h.headers  = clone(a, r->headers);
            h.location = clone(a, r->location);
            h.body     = req.method=="HEAD" ? Str{} : clone(a, r->body);
            h.err      = r->err;
            return h;
        }
    }
    HttpResp h = {};
    h.status = 404;
    return h;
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

static void os_parallel(Os *, i32 n, void (*fn)(void *, i32), void *arg)
{
    for (i32 i = 0; i < n; i++) {
        fn(arg, i);
    }
}

// A fresh test platform with its own storage carved from the arena.
static Os *newos(Arena *a, iz cap)
{
    Os *os  = alloc<Os>(a);
    os->mem = carve(a, cap);
    os->out = Buf(a, 1<<12);
    Arena e = carve(a, 1<<20);
    os->err = Buf(&e, 1<<12);
    os->now = (i64)1764000000 * 1000;  // late 2025
    return os;
}

// An App over a fresh test platform, printing into its buffers.
static App *newapp(Arena *a)
{
    App *app = alloc<App>(a);
    app->os      = newos(a, (iz)16<<20);
    app->out     = newout(a, app->os, 1);
    app->err     = newout(a, app->os, 2);
    app->datadir = os_datadir(app->os, a);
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
#include "test/library_test.cpp"
#include "test/state_test.cpp"
#include "test/scan_test.cpp"

int main()
{
    iz    cap = (iz)1<<28;
    byte *mem = (byte *)malloc((uz)cap);
    Test  t   = {};
    t.perm = {mem, mem+cap};

    test_md5(&t);
    test_config(&t);
    test_sets(&t);
    test_names(&t);
    test_state(&t);
    test_scan(&t);

    fprintf(stderr, "%d tests, %d failed\n", t.run, t.failed);
    return t.failed ? 1 : 0;
}
