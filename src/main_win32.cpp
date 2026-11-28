// Win32 platform layer: no CRT and no headers
// $ c++ -std=c++20 -nostartfiles -o magog.exe src/main_win32.cpp
//       -lwinhttp -luser32 -lshell32
//
// Imports only system DLLs: kernel32, winhttp, user32 (clipboard), and
// shell32 (opening the browser). HTTP is WinHTTP in synchronous mode
// through one session, so connections to a host are reused.
//
// Paths are UTF-8 with either separator. Each is made absolute and
// extended-length (\\?\) before use, so MAX_PATH never applies.
//
// This is free and unencumbered software released into the public domain.
#include "magog.cpp"
#include "wide.cpp"

enum : i32 {
    CF_UNICODETEXT                 = 13,
    CREATE_NEW                     = 1,
    ERROR_ALREADY_EXISTS           = 183,
    FILE_ATTRIBUTE_DIRECTORY       = 0x10,
    FILE_ATTRIBUTE_NORMAL          = 0x80,
    FILE_ATTRIBUTE_REPARSE_POINT   = 0x400,
    FILE_BEGIN                     = 0,
    FILE_SHARE_ALL                 = 7,
    FIND_FIRST_EX_LARGE_FETCH      = 2,
    FindExInfoBasic                = 1,
    FindExSearchNameMatch          = 0,
    GENERIC_READ                   = (i32)0x80000000,
    GENERIC_WRITE                  = 0x40000000,
    GetFileExInfoStandard          = 0,
    INVALID_FILE_ATTRIBUTES        = -1,
    MEM_COMMIT                     = 0x1000,
    MEM_RESERVE                    = 0x2000,
    MOVEFILE_REPLACE_EXISTING      = 1,
    MOVEFILE_WRITE_THROUGH         = 8,
    OPEN_EXISTING                  = 3,
    PAGE_READWRITE                 = 4,
    SW_SHOWNORMAL                  = 1,
    // WinHTTP
    WINHTTP_ACCESS_TYPE_AUTOMATIC  = 4,
    WINHTTP_ACCESS_TYPE_DEFAULT    = 0,
    WINHTTP_DECOMPRESSION_FLAG_ALL = 3,
    WINHTTP_DISABLE_REDIRECTS      = 2,
    WINHTTP_FLAG_SECURE            = 0x00800000,
    WINHTTP_OPTION_DECOMPRESSION   = 118,
    WINHTTP_OPTION_DISABLE_FEATURE = 63,
    WINHTTP_QUERY_FLAG_NUMBER      = 0x20000000,
    WINHTTP_QUERY_LOCATION         = 33,
    WINHTTP_QUERY_RAW_HEADERS_CRLF = 22,
    WINHTTP_QUERY_STATUS_CODE      = 19,
};

enum : uz {
    INVALID_HANDLE_VALUE = (uz)-1,
};

struct Filetime {
    u32 lo;
    u32 hi;
};

struct FileAttributes {  // WIN32_FILE_ATTRIBUTE_DATA
    u32      attr;
    Filetime ctime;
    Filetime atime;
    Filetime mtime;
    u32      sizehi;
    u32      sizelo;
};
static_assert(sizeof(FileAttributes) == 36);

struct FindData {  // WIN32_FIND_DATAW
    u32      attr;
    Filetime ctime;
    Filetime atime;
    Filetime mtime;
    u32      sizehi;
    u32      sizelo;
    u32      reparsetag;
    u32      reserved;
    c16      name[260];
    c16      altname[14];
};
static_assert(sizeof(FindData) == 592);

#define W32(r, p) extern "C" __declspec(dllimport) r __stdcall p noexcept
W32(b32,    CloseClipboard());
W32(b32,    CloseHandle(uz));
W32(b32,    CreateDirectoryW(c16 *, uz));
W32(uz,     CreateThread(uz, iz, u32 (__stdcall *)(void *), void *, i32, i32 *));
W32(uz,     CreateFileW(c16 *, i32, i32, uz, i32, i32, uz));
W32(b32,    DeleteFileW(c16 *));
W32(void,   ExitProcess[[noreturn]](i32));
W32(b32,    FindClose(uz));
W32(uz,     FindFirstFileExW(c16 *, i32, FindData *, i32, uz, i32));
W32(b32,    FindNextFileW(uz, FindData *));
W32(b32,    FlushFileBuffers(uz));
W32(uz,     GetClipboardData(i32));
W32(u32,    GetClipboardSequenceNumber());
W32(c16 *,  GetCommandLineW());
W32(b32,    GetConsoleMode(uz, i32 *));
W32(i32,    GetEnvironmentVariableW(c16 *, c16 *, i32));
W32(b32,    GetFileAttributesExW(c16 *, i32, FileAttributes *));
W32(i32,    GetFileAttributesW(c16 *));
W32(b32,    GetFileSizeEx(uz, i64 *));
W32(i32,    GetFullPathNameW(c16 *, i32, c16 *, c16 **));
W32(i32,    GetLastError());
W32(uz,     GetStdHandle(i32));
W32(void,   GetSystemTimeAsFileTime(Filetime *));
W32(void *, GlobalLock(uz));
W32(b32,    GlobalUnlock(uz));
W32(b32,    MoveFileExW(c16 *, c16 *, i32));
W32(b32,    OpenClipboard(uz));
W32(b32,    ReadFile(uz, u8 *, i32, i32 *, uz));
W32(b32,    SetFilePointerEx(uz, i64, i64 *, i32));
W32(uz,     ShellExecuteW(uz, c16 *, c16 *, c16 *, c16 *, i32));
W32(void,   Sleep(i32));
W32(byte *, VirtualAlloc(uz, iz, i32, i32));
W32(i32,    WaitForSingleObject(uz, i32));
W32(b32,    WriteConsoleW(uz, c16 *, i32, i32 *, uz));
W32(b32,    WriteFile(uz, u8 *, i32, i32 *, uz));
W32(b32,    WinHttpCloseHandle(uz));
W32(uz,     WinHttpConnect(uz, c16 *, c16, i32));
W32(uz,     WinHttpOpen(c16 *, i32, c16 *, c16 *, i32));
W32(uz,     WinHttpOpenRequest(uz, c16 *, c16 *, c16 *, c16 *, c16 **, i32));
W32(b32,    WinHttpQueryDataAvailable(uz, i32 *));
W32(b32,    WinHttpQueryHeaders(uz, i32, c16 *, void *, i32 *, i32 *));
W32(b32,    WinHttpReadData(uz, u8 *, i32, i32 *));
W32(b32,    WinHttpReceiveResponse(uz, uz));
W32(b32,    WinHttpSendRequest(uz, c16 *, i32, void *, i32, i32, uz));
W32(b32,    WinHttpSetOption(uz, i32, void *, i32));
W32(b32,    WinHttpSetTimeouts(uz, i32, i32, i32, i32));

// GCC emits calls to these even without a CRT. Defining them keeps
// msvcrt.dll out of the imports.
#if defined(__x86_64__) || defined(__i386__)
extern "C" __attribute((used)) void *memcpy(void *dst, void const *src, uz len)
{
    void *r = dst;
    __asm volatile ("rep movsb" : "+D"(dst), "+S"(src), "+c"(len) : : "memory");
    return r;
}

extern "C" __attribute((used)) void *memmove(void *dst, void const *src, uz len)
{
    void *r = dst;
    if ((uz)dst-(uz)src >= len) {  // forward is safe
        __asm volatile ("rep movsb" : "+D"(dst), "+S"(src), "+c"(len) : : "memory");
    } else {
        dst = (u8 *)dst + len - 1;
        src = (u8 *)src + len - 1;
        __asm volatile ("std; rep movsb; cld"
                        : "+D"(dst), "+S"(src), "+c"(len) : : "memory");
    }
    return r;
}

extern "C" __attribute((used)) void *memset(void *dst, i32 c, uz len)
{
    void *r = dst;
    __asm volatile ("rep stosb" : "+D"(dst), "+c"(len) : "a"(c) : "memory");
    return r;
}

extern "C" __attribute((used)) i32 memcmp(void const *a, void const *b, uz len)
{
    u8 *x = (u8 *)a;
    u8 *y = (u8 *)b;
    for (uz i = 0; i < len; i++) {
        if (x[i] != y[i]) {
            return x[i] - y[i];
        }
    }
    return 0;
}
#endif

struct Os {
    uz  std[3];
    uz  http;   // WinHTTP session, opened on first use
    u64 rng;    // atomic counter for temporary file names
};

static i32 chunk(iz len)
{
    return len<(1<<21) ? (i32)len : 1<<21;
}

static b32 writeall(uz h, Str s)
{
    for (iz off = 0; off < s.len;) {
        i32 len = chunk(s.len - off);
        if (!WriteFile(h, s.data+off, len, &len, 0) || !len) {
            return 0;
        }
        off += len;
    }
    return 1;
}

// FILETIME (100 ns units since 1601) to Unix epoch milliseconds.
static i64 unixms(Filetime t)
{
    u64 ticks = (u64)t.hi<<32 | t.lo;
    return (i64)(ticks/10000) - 11644473600000;
}

// True if a string cannot cross the system call boundary intact.
static b32 hasnul(Str s)
{
    return cut(s, 0).ok;
}

// Absolute, extended-length, null-terminated form of a path. Falls back
// to the plain conversion if the system rejects the path.
static Str16 widepath(Arena *a, Str path)
{
    Str16 rel = towide(a, path);
    i32   cap = GetFullPathNameW(rel.data, 0, 0, 0);  // with terminator
    if (cap <= 0) {
        return rel;
    }
    c16 *buf = alloc<c16>(a, (iz)cap+6);  // room for \\?\UNC before it
    i32  len = GetFullPathNameW(rel.data, cap, buf+6, 0);
    if (!len || len>=cap) {
        return rel;
    }
    return extendpath(buf, len);
}

[[noreturn]] static void os_oom()
{
    writeall(GetStdHandle(-12), "magog: out of memory\n");
    ExitProcess(2);
}

static i64 os_time(Os *)
{
    Filetime t = {};
    GetSystemTimeAsFileTime(&t);
    return unixms(t);
}

static void os_sleep(Os *, i32 ms)
{
    Sleep(ms);
}

static Str os_readat(Os *, Arena *a, Str path, i64 off, iz len)
{
    if (hasnul(path)) {
        return {};
    }
    Arena tmp = *a;
    c16  *p   = widepath(&tmp, path).data;
    uz    h   = CreateFileW(
        p, GENERIC_READ, FILE_SHARE_ALL, 0, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, 0
    );
    if (h == INVALID_HANDLE_VALUE) {
        return {};
    }
    i64 size = 0;
    if (!GetFileSizeEx(h, &size) || !SetFilePointerEx(h, off, 0, FILE_BEGIN)) {
        CloseHandle(h);
        return {};
    }
    i64 avail = size>off ? size-off : 0;
    len = avail<len ? (iz)avail : len;

    Arena save = *a;
    Str   data = {allocbytes(a, len), 0};
    while (data.len < len) {
        i32 n = chunk(len - data.len);
        if (!ReadFile(h, data.data+data.len, n, &n, 0)) {
            CloseHandle(h);
            *a = save;
            return {};
        } else if (!n) {
            break;  // shrank while reading
        }
        data.len += n;
    }
    CloseHandle(h);
    a->beg = (byte *)(data.data + data.len);
    return data;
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
// visible.
static b32 os_write(Os *os, Arena scratch, Str path, Str data)
{
    if (hasnul(path)) {
        return 0;
    }
    u64 n = __atomic_add_fetch(&os->rng, 1, __ATOMIC_RELAXED);
    n = (n ^ (u64)os_time(os)<<20) * 1111111111111111111u;
    Buf b(&scratch, path.len+32);
    print(&b, path);
    putbyte(&b, '.');
    printhex(&b, n>>16, 12);
    print(&b, ".tmp");
    c16 *tmp = widepath(&scratch, finish(&b)).data;
    c16 *dst = widepath(&scratch, path).data;

    uz h = CreateFileW(
        tmp, GENERIC_WRITE, 0, 0, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, 0
    );
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }
    i32 move = MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH;
    b32 ok   = writeall(h, data) && FlushFileBuffers(h);
    ok &= !!CloseHandle(h);
    ok = ok && MoveFileExW(tmp, dst, move);
    if (!ok) {
        DeleteFileW(tmp);
    }
    return ok;
}

static b32 os_mkdirs(Os *, Arena scratch, Str path)
{
    if (!path.len || hasnul(path)) {
        return 0;
    }
    Str16 p    = widepath(&scratch, path);
    c16  *s    = p.data;
    iz    root = rootlen(p);

    // Walk up to the nearest existing ancestor, usually the path itself...
    iz end = p.len;
    while (end > root) {
        c16 save = s[end];
        s[end] = 0;
        b32 exists = GetFileAttributesW(s) != INVALID_FILE_ATTRIBUTES;
        s[end] = save;
        if (exists) {
            break;
        }
        for (end--; end>root && s[end]!='\\' && s[end]!='/'; end--) {}
    }

    // ...then create the missing directories on the way back down.
    while (end < p.len) {
        iz next = end + 1;
        for (; next<p.len && s[next]!='\\' && s[next]!='/'; next++) {}
        c16 save = s[next];
        s[next] = 0;
        b32 ok = CreateDirectoryW(s, 0) ||
                 GetLastError()==ERROR_ALREADY_EXISTS;
        s[next] = save;
        if (!ok) {
            return 0;
        }
        end = next;
    }
    i32 attr = GetFileAttributesW(s);
    return attr!=INVALID_FILE_ATTRIBUTES && attr&FILE_ATTRIBUTE_DIRECTORY;
}

static Dirent *os_list(Os *, Arena *a, Str path)
{
    if (!path.len || hasnul(path)) {
        return 0;
    }

    Arena tmp = *a;
    Str16 dir = widepath(&tmp, path);
    c16  *pat = alloc<c16>(&tmp, dir.len+3);
    iz    len = dir.len;
    copybytes(pat, dir.data, len*(iz)sizeof(c16));
    if (!len || (pat[len-1]!='\\' && pat[len-1]!='/')) {
        pat[len++] = '\\';
    }
    pat[len] = '*';

    FindData fd = {};  // not in the arena: entries are allocated there
    uz h = FindFirstFileExW(
        pat, FindExInfoBasic, &fd, FindExSearchNameMatch, 0,
        FIND_FIRST_EX_LARGE_FETCH
    );
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }

    Dirent *head = 0;
    do {
        c16 *name = fd.name;
        if (name[0]=='.' && (!name[1] || (name[1]=='.' && !name[2]))) {
            continue;
        }
        iz namelen = 0;
        for (; namelen<countof(fd.name) && name[namelen]; namelen++) {}
        Dirent *d = alloc<Dirent>(a);
        d->name  = fromwide(a, name, namelen);
        d->size  = (i64)fd.sizehi<<32 | fd.sizelo;
        d->mtime = unixms(fd.mtime);
        d->isdir = !!(fd.attr & FILE_ATTRIBUTE_DIRECTORY);
        d->next  = head;
        head = d;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return head;
}

static Stat os_stat(Os *, Arena scratch, Str path)
{
    Stat r = {};
    if (hasnul(path)) {
        return r;
    }
    FileAttributes fa = {};
    c16 *p = widepath(&scratch, path).data;
    if (!GetFileAttributesExW(p, GetFileExInfoStandard, &fa)) {
        return r;
    }
    r.exists = 1;
    r.isdir  = !!(fa.attr & FILE_ATTRIBUTE_DIRECTORY);
    r.size   = (i64)fa.sizehi<<32 | fa.sizelo;
    r.mtime  = unixms(fa.mtime);
    return r;
}

static b32 os_print(Os *os, i32 fd, Str s)
{
    uz  h    = os->std[fd];
    i32 mode = 0;
    if (!GetConsoleMode(h, &mode)) {
        return writeall(h, s);
    }
    // Console: UTF-16 in pieces, so the conversion never needs an arena
    c16 buf[1<<10];
    for (iz i = 0; i < s.len;) {
        iz n = 0;
        while (i<s.len && n<countof(buf)-2) {
            n += utf16encode(buf+n, utf8decode(s, &i));
        }
        i32 len = 0;
        if (!WriteConsoleW(h, buf, (i32)n, &len, 0)) {
            return 0;
        }
    }
    return 1;
}

static Str envvar(Arena *a, c16 *name)
{
    i32 cap = GetEnvironmentVariableW(name, 0, 0);
    if (cap <= 0) {
        return {};
    }
    c16 *buf = alloc<c16>(a, cap);
    i32  len = GetEnvironmentVariableW(name, buf, cap);
    if (len<=0 || len>=cap) {
        return {};
    }
    return fromwide(a, buf, len);
}

static Str os_datadir(Os *, Arena *a)
{
    Str base = envvar(a, (c16 *)u"LOCALAPPDATA");
    if (!base.len) {
        base = envvar(a, (c16 *)u"APPDATA");
    }
    if (!base.len) {
        return {};
    }
    Str r = concat(a, base, "/magog");
    for (iz i = 0; i < r.len; i++) {
        r[i] = r[i]=='\\' ? '/' : r[i];
    }
    return r;
}

static b32 os_openurl(Os *, Arena scratch, Str url)
{
    c16 *w = towide(&scratch, url).data;
    uz   r = ShellExecuteW(0, (c16 *)u"open", w, 0, 0, SW_SHOWNORMAL);
    return r > 32;
}

static u32 os_clipseq(Os *)
{
    return GetClipboardSequenceNumber();
}

static Str os_clipboard(Os *, Arena *a)
{
    Str r = {};
    if (!OpenClipboard(0)) {
        return r;
    }
    uz h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        c16 *s = (c16 *)GlobalLock(h);
        if (s) {
            iz len = 0;
            for (; s[len] && len<(1<<16); len++) {}
            r = fromwide(a, s, len);
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return r;
}

static HttpResp os_http(Os *os, Arena *a, HttpReq req)
{
    HttpResp r = {};
    if (!startswith(req.url, "https://") || hasnul(req.url)) {
        r.err = "not an https URL";
        return r;
    }

    if (!os->http) {
        r.err = "WinHTTP unavailable";
        return r;
    }

    // Split https://host[:port]/path?query
    Str rest = cuthead(req.url, 8);
    iz  i    = 0;
    for (; i<rest.len && rest[i]!='/' && rest[i]!='?'; i++) {}
    Str hostport = takehead(rest, i);
    Str path     = cuthead(rest, i);
    Cut hp       = cut(hostport, ':');
    i32 port     = 443;
    if (hp.ok) {
        Int n = parseint(hp.tail);
        if (!n.ok || n.val<1 || n.val>65535) {
            r.err = "bad port";
            return r;
        }
        port = (i32)n.val;
    }
    if (!path.len) {
        path = "/";
    }

    Arena tmp     = *a;
    c16  *host    = towide(&tmp, hp.head).data;
    c16  *wpath   = towide(&tmp, path).data;
    c16  *method  = towide(&tmp, req.method).data;
    c16  *headers = req.headers.len ? towide(&tmp, req.headers).data : 0;

    uz connect = WinHttpConnect(os->http, host, (c16)port, 0);
    uz request = connect ? WinHttpOpenRequest(connect, method, wpath, 0, 0, 0,
                                              WINHTTP_FLAG_SECURE) : 0;
    if (!request) {
        if (connect) WinHttpCloseHandle(connect);
        r.err = "could not connect";
        return r;
    }
    i32 off = WINHTTP_DISABLE_REDIRECTS;
    WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off));
    i32 gz = WINHTTP_DECOMPRESSION_FLAG_ALL;  // Windows 8.1 and later
    WinHttpSetOption(request, WINHTTP_OPTION_DECOMPRESSION, &gz, sizeof(gz));

    b32 ok = WinHttpSendRequest(request, headers, headers ? -1 : 0,
                                req.body.data, (i32)req.body.len,
                                (i32)req.body.len, 0) &&
             WinHttpReceiveResponse(request, 0);
    if (!ok) {
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);
        r.err = "request failed";
        return r;
    }

    i32 size = sizeof(r.status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                        0, &r.status, &size, 0);

    // Header text, then the location if any: converted in scratch past
    // the wide text, never in place, then moved down
    for (i32 q = 0; q < 2; q++) {
        i32 level = q ? WINHTTP_QUERY_LOCATION : WINHTTP_QUERY_RAW_HEADERS_CRLF;
        i32 bytes = 0;
        WinHttpQueryHeaders(request, level, 0, 0, &bytes, 0);
        if (bytes <= 0) continue;
        Arena t = tmp;
        c16  *w = alloc<c16>(&t, bytes/2 + 1);
        if (WinHttpQueryHeaders(request, level, 0, w, &bytes, 0)) {
            Str u = fromwide(&t, w, bytes/2);
            Str s = {allocbytes(a, u.len), u.len};
            if (s.len) __builtin_memmove(s.data, u.data, (uz)s.len);  // may overlap
            tmp = *a;
            if (q) r.location = s; else r.headers = s;
        }
    }

    // Read the body directly into the arena as it arrives
    Str body = {(u8 *)a->beg, 0};
    for (;;) {
        i32 avail = 0;
        if (!WinHttpQueryDataAvailable(request, &avail)) {
            r.err = "connection failed while reading";
            break;
        } else if (!avail) {
            break;
        }
        if (avail > req.maxbytes-body.len) {
            r.err = "response too large";
            break;
        }
        allocbytes(a, avail);
        i32 n = 0;
        if (!WinHttpReadData(request, body.data+body.len, avail, &n)) {
            r.err = "connection failed while reading";
            break;
        }
        body.len += n;
        a->beg = (byte *)(body.data + body.len);
        if (!n) break;
    }
    r.body = body;

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connect);
    return r;
}

struct Thread {
    void (*fn)(void *, i32);
    void  *arg;
    i32    id;
};

__attribute((force_align_arg_pointer))
static u32 __stdcall threadentry(void *arg)
{
    Thread *t = (Thread *)arg;
    t->fn(t->arg, t->id);
    return 0;
}

static void os_parallel(Os *, i32 n, void (*fn)(void *, i32), void *arg)
{
    Thread t[64] = {};
    uz     h[64] = {};
    assert(n>0 && n<=countof(t));
    for (i32 i = 0; i < n; i++) {
        t[i].fn  = fn;
        t[i].arg = arg;
        t[i].id  = i;
        h[i] = CreateThread(0, 0, threadentry, t+i, 0, 0);
        if (!h[i]) {
            threadentry(t+i);  // run it here instead
        }
    }
    for (i32 i = 0; i < n; i++) {
        if (h[i]) {
            WaitForSingleObject(h[i], -1);
            CloseHandle(h[i]);
        }
    }
}

extern "C" __attribute((force_align_arg_pointer))
void mainCRTStartup()
{
    Os os = {};
    for (i32 fd = 0; fd < 3; fd++) {
        os.std[fd] = GetStdHandle(-10 - fd);
    }

    iz    cap = (iz)1<<30;
    byte *mem = VirtualAlloc(0, cap, MEM_COMMIT|MEM_RESERVE, PAGE_READWRITE);
    if (!mem) {
        os_oom();
    }
    Arena a = {mem, mem+cap};

    // One WinHTTP session for every thread, so connections are reused
    c16 *agent = (c16 *)u"magog/0.1";
    os.http = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC, 0, 0, 0);
    if (!os.http) {
        // Before Windows 8.1: proxy settings from netsh winhttp
        os.http = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_DEFAULT, 0, 0, 0);
    }
    if (os.http) {
        WinHttpSetTimeouts(os.http, 0, 30000, 30000, 60000);
    }

    c16 *cmd = GetCommandLineW();
    iz   len = 0;
    for (; cmd[len]; len++) {}
    Slice<Str> args = splitcmdline(&a, fromwide(&a, cmd, len));
    ExitProcess(app_main(&os, a, args));
}
