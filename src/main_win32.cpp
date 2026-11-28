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
    DELETE_ACCESS                  = 0x00010000,
    ERROR_FILE_NOT_FOUND           = 2,
    ERROR_PATH_NOT_FOUND           = 3,
    ERROR_ACCESS_DENIED            = 5,
    ERROR_ALREADY_EXISTS           = 183,
    ERROR_FILE_EXISTS              = 80,
    ERROR_SHARING_VIOLATION        = 32,
    FILE_ATTRIBUTE_DIRECTORY       = 0x10,
    FILE_ATTRIBUTE_NORMAL          = 0x80,
    FILE_ATTRIBUTE_REPARSE_POINT   = 0x400,
    FILE_ATTRIBUTE_SPARSE_FILE     = 0x200,
    FILE_BEGIN                     = 0,
    FILE_FLAG_BACKUP_SEMANTICS     = 0x02000000,
    FILE_FLAG_NO_BUFFERING         = 0x20000000,
    FILE_FLAG_OPEN_REPARSE_POINT   = 0x00200000,
    FILE_READ_ATTRIBUTES           = 0x80,
    FILE_SHARE_ALL                 = 7,
    FILE_SHARE_READ                = 1,
    FIND_FIRST_EX_LARGE_FETCH      = 2,
    FileDispositionInfo            = 4,
    FileEndOfFileInfo              = 6,
    FileRenameInfo                 = 3,
    FindExInfoBasic                = 1,
    FindExSearchNameMatch          = 0,
    FSCTL_GET_REPARSE_POINT        = 0x000900a8,
    FSCTL_SET_REPARSE_POINT        = 0x000900a4,
    FSCTL_SET_SPARSE               = 0x000900c4,
    GENERIC_READ                   = (i32)0x80000000,
    GENERIC_WRITE                  = 0x40000000,
    GetFileExInfoStandard          = 0,
    INVALID_FILE_ATTRIBUTES        = -1,
    MAXIMUM_REPARSE_DATA_BUFFER_SIZE = 16*1024,
    MEM_COMMIT                     = 0x1000,
    MEM_RESERVE                    = 0x2000,
    MEM_RELEASE                    = 0x8000,
    PAGE_NOACCESS                  = 0x01,
    MOVEFILE_REPLACE_EXISTING      = 1,
    MOVEFILE_WRITE_THROUGH         = 8,
    OPEN_ALWAYS                    = 4,
    OPEN_EXISTING                  = 3,
    PAGE_READWRITE                 = 4,
    SW_SHOWNORMAL                  = 1,
    TH32CS_SNAPPROCESS             = 2,
    WAIT_OBJECT_0                  = 0,
    // WinHTTP
    ERROR_WINHTTP_OPERATION_CANCELLED       = 12017,
    ERROR_WINHTTP_SECURE_CERT_CN_INVALID    = 12038,
    ERROR_WINHTTP_SECURE_CERT_DATE_INVALID  = 12037,
    ERROR_WINHTTP_SECURE_CERT_REVOKED       = 12170,
    ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE   = 12179,
    ERROR_WINHTTP_SECURE_FAILURE            = 12175,
    ERROR_WINHTTP_SECURE_INVALID_CA         = 12045,
    ERROR_WINHTTP_SECURE_INVALID_CERT       = 12169,
    WINHTTP_ACCESS_TYPE_AUTOMATIC  = 4,
    WINHTTP_ACCESS_TYPE_DEFAULT    = 0,
    WINHTTP_DECOMPRESSION_FLAG_ALL = 3,
    WINHTTP_DISABLE_REDIRECTS      = 2,
    WINHTTP_FLAG_SECURE            = 0x00800000,
    WINHTTP_OPTION_DECOMPRESSION   = 118,
    WINHTTP_OPTION_DISABLE_FEATURE = 63,
    WINHTTP_OPTION_MAX_CONNS_PER_1_0_SERVER = 74,
    WINHTTP_OPTION_MAX_CONNS_PER_SERVER     = 73,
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

struct FileInfo {  // BY_HANDLE_FILE_INFORMATION
    u32      attr;
    Filetime ctime;
    Filetime atime;
    Filetime mtime;
    u32      volume;
    u32      sizehi;
    u32      sizelo;
    u32      links;
    u32      indexhi;
    u32      indexlo;
};
static_assert(sizeof(FileInfo) == 52);

struct Overlapped {
    uz  internal;
    uz  internalhigh;
    u32 offlo;
    u32 offhi;
    uz  event;
};

struct RenameInfo {  // FILE_RENAME_INFO, followed by the name
    u32 replace;     // a BOOLEAN, or flags in FILE_RENAME_INFO_EX
    uz  root;
    u32 namelen;     // in bytes, without a terminator
    c16 name[1];
};

struct SystemTime {
    u16 year, month, dow, day, hour, minute, second, ms;
};

struct ProcessEntry {  // PROCESSENTRY32W
    u32 size;
    u32 usage;
    u32 pid;
    uz  heapid;
    u32 moduleid;
    u32 threads;
    u32 parentpid;
    i32 pribase;
    u32 flags;
    c16 exe[260];
};

#define W32(r, p) extern "C" __declspec(dllimport) r __stdcall p noexcept
W32(b32,    CloseClipboard());
W32(b32,    CloseHandle(uz));
W32(i32,    CompareStringOrdinal(c16 *, i32, c16 *, i32, b32));
W32(b32,    CreateDirectoryW(c16 *, uz));
W32(uz,     CreateEventW(uz, b32, b32, c16 *));
W32(uz,     CreateFileW(c16 *, i32, i32, uz, i32, i32, uz));
W32(b32,    CreateHardLinkW(c16 *, c16 *, uz));
W32(uz,     CreateThread(uz, iz, u32 (__stdcall *)(void *), void *, i32, i32 *));
W32(uz,     CreateToolhelp32Snapshot(i32, i32));
W32(b32,    DeleteFileW(c16 *));
W32(b32,    DeviceIoControl(uz, i32, void *, i32, void *, i32, i32 *, Overlapped *));
W32(void,   EnterCriticalSection(void *));
W32(void,   ExitProcess[[noreturn]](i32));
W32(uz,     GetModuleHandleW(c16 *));
W32(void *, GetProcAddress(uz, char *));
W32(b32,    SetConsoleCtrlHandler(b32 (__stdcall *)(u32), b32));
W32(u32,    SetThreadExecutionState(u32));
W32(b32,    FileTimeToSystemTime(Filetime *, SystemTime *));
W32(b32,    FindClose(uz));
W32(uz,     FindFirstFileExW(c16 *, i32, FindData *, i32, uz, i32));
W32(b32,    FindNextFileW(uz, FindData *));
W32(b32,    FlushFileBuffers(uz));
W32(uz,     GetClipboardData(i32));
W32(u32,    GetClipboardSequenceNumber());
W32(c16 *,  GetCommandLineW());
W32(b32,    GetConsoleMode(uz, i32 *));
W32(b32,    GetDiskFreeSpaceExW(c16 *, u64 *, u64 *, u64 *));
W32(b32,    GetVolumePathNameW(c16 *, c16 *, u32));
W32(b32,    GetVolumeInformationW(c16 *, c16 *, u32, u32 *, u32 *, u32 *, c16 *, u32));
W32(i32,    GetEnvironmentVariableW(c16 *, c16 *, i32));
W32(b32,    GetFileAttributesExW(c16 *, i32, FileAttributes *));
W32(i32,    GetFileAttributesW(c16 *));
W32(b32,    GetFileInformationByHandle(uz, FileInfo *));
W32(b32,    GetFileSizeEx(uz, i64 *));
W32(i32,    GetFullPathNameW(c16 *, i32, c16 *, c16 **));
W32(i32,    GetLastError());
W32(i32,    GetLongPathNameW(c16 *, c16 *, i32));
W32(uz,     GetProcessHeap());
W32(uz,     GetStdHandle(i32));
W32(b32,    AttachConsole(i32));
W32(i32,    GetFileType(uz));
W32(b32,    SetStdHandle(i32, uz));
W32(void,   GetSystemTimeAsFileTime(Filetime *));
W32(i32,    GetTempPathW(i32, c16 *));
W32(void *, GlobalLock(uz));
W32(b32,    GlobalUnlock(uz));
W32(void *, HeapAlloc(uz, i32, uz));
W32(b32,    HeapFree(uz, i32, void *));
W32(b32,    InitializeCriticalSectionAndSpinCount(void *, i32));
W32(void,   LeaveCriticalSection(void *));
W32(b32,    MoveFileExW(c16 *, c16 *, i32));
W32(b32,    OpenClipboard(uz));
W32(b32,    Process32FirstW(uz, ProcessEntry *));
W32(b32,    Process32NextW(uz, ProcessEntry *));
W32(b32,    QueryPerformanceCounter(i64 *));
W32(b32,    QueryPerformanceFrequency(i64 *));
W32(b32,    ReadFile(uz, u8 *, i32, i32 *, Overlapped *));
W32(b32,    RemoveDirectoryW(c16 *));
W32(b32,    SetEvent(uz));
W32(b32,    SetFileInformationByHandle(uz, i32, void *, i32));
W32(b32,    SetFilePointerEx(uz, i64, i64 *, i32));
W32(void,   SetLastError(i32));
W32(uz,     ShellExecuteW(uz, c16 *, c16 *, c16 *, c16 *, i32));
W32(void,   Sleep(i32));
W32(b32,    SystemTimeToFileTime(SystemTime *, Filetime *));
W32(b32,    SystemTimeToTzSpecificLocalTime(void *, SystemTime *, SystemTime *));
W32(byte *, VirtualAlloc(uz, iz, i32, i32));
W32(b32,    VirtualFree(uz, iz, i32));
W32(i32,    WaitForSingleObject(uz, i32));
W32(b32,    WriteConsoleW(uz, c16 *, i32, i32 *, uz));
W32(b32,    WriteFile(uz, u8 *, i32, i32 *, Overlapped *));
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
#if !MAGOG_GUI && (defined(__x86_64__) || defined(__i386__))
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
    uz    std[3];
    uz    http;      // WinHTTP session
    u64   rng;       // atomic counter for temporary file names
    i64   qpf;       // performance counter ticks per second
    Str16 allow[2];  // the development guard's folders: temporary, data
    void *gui;       // the window (gui_win32.cpp), or null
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

// Absolute, extended-length, null-terminated form of a path, or null if
// it is empty, holds a NUL, or the system can't make it absolute. Never
// the path as given: a relative path would resolve against whatever the
// current directory happens to be.
static Str16 widepath(Arena *a, Str path)
{
    if (!path.len || hasnul(path)) {
        return {};
    }
    Str16 rel = towide(a, path);
    i32   cap = GetFullPathNameW(rel.data, 0, 0, 0);  // with terminator
    if (cap <= 0) {
        return {};
    }
    c16 *buf = alloc<c16>(a, (iz)cap+6);  // room for \\?\UNC before it
    i32  len = GetFullPathNameW(rel.data, cap, buf+6, 0);
    if (!len || len>=cap) {
        return {};
    }
    return extendpath(buf, len);
}

// The development guard: with MAGOG_DEVGUARD, the primitives that change
// a file system refuse any absolute path p (from widepath) not strictly
// below one of the allowed folders, or through a link below it. Refusals
// are reported on standard error, since they are always a bug.

static b32 haslink16(Arena scratch, Str16 p, iz from);

static b32 below(Str16 p, Str16 dir)
{
    return dir.len && p.len>dir.len+1 && p.data[dir.len]=='\\' &&
           CompareStringOrdinal(p.data, (i32)dir.len, dir.data, (i32)dir.len, 1)==2;
}

static b32 guardok(Os *os, Arena scratch, Str16 p)
{
#if MAGOG_DEVGUARD
    if (!p.data) {
        return 0;  // the call fails anyway
    }
    // No alternate stream: \\?\C: is the only colon a guarded path has
    b32 stream = 0;
    for (iz i = 6; i < p.len; i++) {
        stream |= p.data[i] == ':';
    }
    for (iz i = 0; !stream && i<countof(os->allow); i++) {
        Str16 dir = os->allow[i];
        if (below(p, dir) && !haslink16(scratch, p, dir.len)) {
            return 1;
        }
    }
    // Control characters escaped, so the message can't drive a terminal
    Str  s = fromwide(&scratch, p.data, p.len);
    Buf  b(&scratch, s.len*4 + 64);
    print(&b, "magog: development guard refused ");
    for (iz i = 0; i < s.len; i++) {
        if (s[i]<0x20 || s[i]==0x7f) {
            print(&b, "\\x");
            printhex(&b, s[i], 2);
        } else {
            putbyte(&b, s[i]);
        }
    }
    print(&b, "\n");
    writeall(os->std[2], finish(&b));
    SetLastError(ERROR_ACCESS_DENIED);
    return 0;
#else
    (void)os; (void)scratch; (void)p;
    return 1;
#endif
}

// Whether p is one of the guard's folders itself, which os_mkdirs may
// make: the data folder doesn't exist before the first run.
static b32 guardroot(Os *os, Str16 p)
{
    for (iz i = 0; i < countof(os->allow); i++) {
        Str16 dir = os->allow[i];
        if (dir.len && p.len==dir.len &&
                CompareStringOrdinal(p.data, (i32)p.len, dir.data, (i32)dir.len, 1)==2) {
            return 1;
        }
    }
    return 0;
}

// widepath, then the guard: null if either refuses.
static c16 *guardpath(Os *os, Arena *a, Str path)
{
    Str16 p = widepath(a, path);
    return p.data && guardok(os, *a, p) ? p.data : 0;
}

[[noreturn]] static void os_oom()
{
    writeall(GetStdHandle(-12), "magog: out of memory\n");
    ExitProcess(2);
}

// Reservations are committed on demand, a page at a time at minimum.
static Region *os_reserve(Os *, iz cap)
{
    iz    page = 1<<12;
    byte *p    = VirtualAlloc(0, cap, MEM_RESERVE, PAGE_NOACCESS);
    if (!p) {
        return 0;
    }
    if (!VirtualAlloc((uz)p, page, MEM_COMMIT, PAGE_READWRITE)) {
        VirtualFree((uz)p, 0, MEM_RELEASE);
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
    iz    len = upto - r->committed;
    byte *beg = r->base + r->committed;
    if (!VirtualAlloc((uz)beg, len, MEM_COMMIT, PAGE_READWRITE)) {
        return 0;
    }
    r->committed = upto;
    return 1;
}

static void os_release(Os *, Region *r)
{
    if (r) {
        VirtualFree((uz)r, 0, MEM_RELEASE);
    }
}

static i64 os_time(Os *)
{
    Filetime t = {};
    GetSystemTimeAsFileTime(&t);
    return unixms(t);
}

static i64 os_ticks(Os *os)
{
    i64 c = 0;
    QueryPerformanceCounter(&c);
    i64 f = os->qpf;
    return c/f*1000000 + c%f*1000000/f;
}

// By the time zone's rules for that time, as well as Windows knows them.
static i64 os_utcoffset(Os *, i64 ms)
{
    u64        ticks = (u64)(ms + 11644473600000) * 10000;
    Filetime   ft    = {(u32)ticks, (u32)(ticks>>32)};
    SystemTime utc   = {};
    SystemTime loc   = {};
    Filetime   lt    = {};
    if (ms<0 || !FileTimeToSystemTime(&ft, &utc) ||
            !SystemTimeToTzSpecificLocalTime(0, &utc, &loc) ||
            !SystemTimeToFileTime(&loc, &lt)) {
        return 0;
    }
    return unixms(lt) - unixms(ft);
}

static void os_sleep(Os *, i32 ms)
{
    Sleep(ms);
}

static Str os_readat(Os *, Arena *a, Str path, i64 off, iz len)
{
    Arena tmp = *a;
    c16  *p   = widepath(&tmp, path).data;
    if (!p) {
        return {};
    }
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
    c16 *tmp = guardpath(os, &scratch, finish(&b));
    c16 *dst = guardpath(os, &scratch, path);
    if (!tmp || !dst) {
        return 0;
    }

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

static b32 os_mkdirs(Os *os, Arena scratch, Str path)
{
    if (!path.len || hasnul(path)) {
        return 0;
    }
    Str16 p    = widepath(&scratch, path);
    c16  *s    = p.data;
    if (!s || (!guardroot(os, p) && !guardok(os, scratch, p))) {
        return 0;
    }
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
#if MAGOG_DEVGUARD
        // Nothing above a guard folder: only it and what is below it
        Str16 made  = {s, next};
        b32   under = guardroot(os, made);
        for (iz i = 0; i < countof(os->allow); i++) {
            under |= below(made, os->allow[i]);
        }
        if (!under) {
            return 0;
        }
#endif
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
    if (!dir.data) {
        return 0;
    }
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
        d->isdir   = !!(fd.attr & FILE_ATTRIBUTE_DIRECTORY);
        d->reparse = !!(fd.attr & FILE_ATTRIBUTE_REPARSE_POINT);
        d->sparse  = !!(fd.attr & FILE_ATTRIBUTE_SPARSE_FILE);
        d->next    = head;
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
    if (!p || !GetFileAttributesExW(p, GetFileExInfoStandard, &fa)) {
        return r;
    }
    r.exists = 1;
    r.isdir  = !!(fa.attr & FILE_ATTRIBUTE_DIRECTORY);
    r.size   = (i64)fa.sizehi<<32 | fa.sizelo;
    r.mtime  = unixms(fa.mtime);
    return r;
}

static FileId fileid(uz h)
{
    FileId   r  = {};
    FileInfo fi = {};
    if (!GetFileInformationByHandle(h, &fi)) {
        return r;
    }
    r.volume  = fi.volume;
    r.index   = (u64)fi.indexhi<<32 | fi.indexlo;
    r.size    = (i64)fi.sizehi<<32 | fi.sizelo;
    r.mtime   = unixms(fi.mtime);
    r.links   = (i32)fi.links;
    r.isdir   = !!(fi.attr & FILE_ATTRIBUTE_DIRECTORY);
    r.reparse = !!(fi.attr & FILE_ATTRIBUTE_REPARSE_POINT);
    r.sparse  = !!(fi.attr & FILE_ATTRIBUTE_SPARSE_FILE);
    r.ok      = 1;
    return r;
}

static FileId os_fileid(Os *, Arena scratch, Str path)
{
    c16 *p = widepath(&scratch, path).data;
    if (!p) {
        return {};
    }
    uz h = CreateFileW(
        p, FILE_READ_ATTRIBUTES, FILE_SHARE_ALL, 0, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT, 0
    );
    if (h == INVALID_HANDLE_VALUE) {
        return {};
    }
    FileId r = fileid(h);
    CloseHandle(h);
    return r;
}

static i64 os_diskfree(Os *, Arena scratch, Str path)
{
    Str16 p = widepath(&scratch, path);
    if (!p.data) {
        return -1;
    }
    // The root of a drive needs its backslash
    c16 *s = alloc<c16>(&scratch, p.len+2);
    copybytes(s, p.data, p.len*2);
    if (s[p.len-1] != '\\') {
        s[p.len] = '\\';
    }
    u64 avail = 0;
    if (!GetDiskFreeSpaceExW(s, &avail, 0, 0)) {
        return -1;
    }
    return avail>(u64)0x7fffffffffffffff ? 0x7fffffffffffffff : (i64)avail;
}

static b32 os_volumeok(Os *, Arena scratch, Str path)
{
    Str16 p = widepath(&scratch, path);
    if (!p.data) {
        return 0;
    }
    c16 *s = alloc<c16>(&scratch, p.len+1);
    copybytes(s, p.data, p.len*2);
    c16 *vol = alloc<c16>(&scratch, p.len+2);
    u32  flags = 0;
    if (!GetVolumePathNameW(s, vol, (u32)p.len+2) ||
            !GetVolumeInformationW(vol, 0, 0, 0, 0, &flags, 0, 0)) {
        return 0;
    }
    u32 const HARD_LINKS = 0x400000, FILE_IDS = 0x1000000;
    return (flags & HARD_LINKS) && (flags & FILE_IDS);
}

// Each component of p from offset from (in UTF-16 units) opened as itself
// (FILE_FLAG_OPEN_REPARSE_POINT): a reparse point that is a link, or one
// that can't be told, is a link; others (dedup, cloud placeholders) are
// not. A path off this computer's disks counts as one too.
static b32 haslink16(Arena scratch, Str16 p, iz from)
{
    if (!diskpath(p)) {
        return 1;
    }
    u8 *buf = (u8 *)alloc<u32>(&scratch, MAXIMUM_REPARSE_DATA_BUFFER_SIZE/4);
    c16 *s  = alloc<c16>(&scratch, p.len+1);
    copybytes(s, p.data, p.len*2);
    for (iz end = from+1; end <= p.len; end++) {
        if (end<p.len && s[end]!='\\') {
            continue;
        } else if (s[end-1] == '\\') {
            continue;
        }
        c16 save = s[end];
        s[end] = 0;
        uz h = CreateFileW(
            s, 0, FILE_SHARE_ALL, 0, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT, 0
        );
        s[end] = save;
        if (h == INVALID_HANDLE_VALUE) {
            // Missing: nothing opens past it. Anything else can't be told.
            i32 err = GetLastError();
            return err!=ERROR_FILE_NOT_FOUND && err!=ERROR_PATH_NOT_FOUND;
        }
        FileInfo fi = {};
        b32      ok = GetFileInformationByHandle(h, &fi);
        if (ok && !(fi.attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
            CloseHandle(h);
            continue;
        }
        i32 got = 0;
        ok = ok && DeviceIoControl(
            h, FSCTL_GET_REPARSE_POINT, 0, 0,
            buf, MAXIMUM_REPARSE_DATA_BUFFER_SIZE, &got, 0
        );
        CloseHandle(h);
        Reparse t = ok ? reparsedata(buf, got) : Reparse{{}, REPARSE_ODDLINK, 0};
        if (t.kind != REPARSE_NOTLINK) {
            return 1;
        }
    }
    return 0;
}

// The UTF-16 offset of the first from bytes of path, once widepath made
// it absolute: from must end at a component boundary of an absolute path.
static b32 os_haslink(Os *, Arena scratch, Str path, iz from)
{
    if (from<0 || from>path.len) {
        return 1;
    }
    Str16 p    = widepath(&scratch, path);
    Str16 root = from ? widepath(&scratch, takehead(path, from)) : Str16{};
    if (!p.data || (from && !root.data)) {
        return 1;
    }
    iz off = root.len;
    for (; off && root.data[off-1]=='\\'; off--) {}
    if (off > p.len) {
        return 1;
    }
    return haslink16(scratch, p, off ? off : rootlen(p));
}


// File handles

static iz os_fopen(Os *os, Arena scratch, Str path, i32 mode)
{
    c16 *p = 0;
    i32  access = GENERIC_READ;
    i32  share  = FILE_SHARE_ALL;
    i32  how    = OPEN_EXISTING;
    i32  flags  = FILE_ATTRIBUTE_NORMAL;
    switch (mode) {
    case FOPEN_READ:
        p = widepath(&scratch, path).data;
        break;
    case FOPEN_UNBUFFERED:
        p = widepath(&scratch, path).data;
        flags |= FILE_FLAG_NO_BUFFERING;
        break;
    case FOPEN_CREATE:
        p      = guardpath(os, &scratch, path);
        access = GENERIC_READ|GENERIC_WRITE;
        share  = FILE_SHARE_READ;
        how    = CREATE_NEW;
        break;
    case FOPEN_UPDATE:
        p      = guardpath(os, &scratch, path);
        access = GENERIC_READ|GENERIC_WRITE;
        share  = FILE_SHARE_READ;
        flags |= FILE_FLAG_OPEN_REPARSE_POINT;
        break;
    }
    if (!p) {
        return -1;
    }
    uz h = CreateFileW(p, access, share, 0, how, flags, 0);
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    FileId id = fileid(h);
    if (!id.ok || id.isdir || (mode==FOPEN_UPDATE && id.reparse)) {
        CloseHandle(h);
        return -1;
    }
    return (iz)h;
}

static iz os_fread(Os *, iz f, u8 *buf, iz len, i64 off)
{
    iz got = 0;
    while (got < len) {
        i32        n  = chunk(len - got);
        Overlapped ov = {};
        ov.offlo = (u32)(off + got);
        ov.offhi = (u32)((off + got) >> 32);
        i32 want = n;
        if (!ReadFile((uz)f, buf+got, want, &n, &ov)) {
            return GetLastError()==38 ? got : -1;  // ERROR_HANDLE_EOF
        }
        got += n;
        if (n < want) {
            break;  // end of file: unbuffered, the next offset is unaligned
        }
    }
    return got;
}

static b32 os_fwrite(Os *, iz f, Str data, i64 off)
{
    for (iz done = 0; done < data.len;) {
        i32        n  = chunk(data.len - done);
        Overlapped ov = {};
        ov.offlo = (u32)(off + done);
        ov.offhi = (u32)((off + done) >> 32);
        if (!WriteFile((uz)f, data.data+done, n, &n, &ov) || !n) {
            return 0;
        }
        done += n;
    }
    return 1;
}

static b32 os_fsetsize(Os *, iz f, i64 size)
{
    return SetFileInformationByHandle((uz)f, FileEndOfFileInfo, &size, sizeof(size));
}

static b32 os_fsparse(Os *, iz f)
{
    i32 got = 0;
    return DeviceIoControl((uz)f, FSCTL_SET_SPARSE, 0, 0, 0, 0, &got, 0);
}

static b32 os_fflush(Os *, iz f)
{
    return FlushFileBuffers((uz)f);
}

static FileId os_ffileid(Os *, iz f)
{
    return fileid((uz)f);
}

static void os_fclose(Os *, iz f)
{
    if (f != -1) {
        CloseHandle((uz)f);
    }
}


// Changes, one level at a time, never replacing anything
//
// Moves and removals act through a handle opened with DELETE access, on
// the file itself rather than through a link, whose identity is checked
// first: no other file can take its place between the check and the
// change. Other openers that don't share deletion make them fail.

// Open path itself for a move or removal: a regular file (or, with dir,
// a directory), not a reparse point, and want's file if want.ok.
static uz openfordelete(c16 *p, b32 dir, FileId want)
{
    if (!p) {
        return INVALID_HANDLE_VALUE;
    }
    uz h = CreateFileW(
        p, DELETE_ACCESS|FILE_READ_ATTRIBUTES, FILE_SHARE_READ, 0,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT, 0
    );
    if (h == INVALID_HANDLE_VALUE) {
        return h;
    }
    FileId id = fileid(h);
    if (!id.ok || id.reparse || id.isdir!=dir || (want.ok && !sameid(id, want))) {
        CloseHandle(h);
        SetLastError(ERROR_ACCESS_DENIED);
        return INVALID_HANDLE_VALUE;
    }
    return h;
}

static b32 os_mkdir(Os *os, Arena scratch, Str path)
{
    c16 *p = guardpath(os, &scratch, path);
    return p && CreateDirectoryW(p, 0);
}

static b32 os_move(Os *os, Arena scratch, Str from, Str to, FileId want)
{
    c16  *src = guardpath(os, &scratch, from);
    Str16 dst = widepath(&scratch, to);
    if (!src || !dst.data || !guardok(os, scratch, dst)) {
        return 0;
    }
    uz h = openfordelete(src, 0, want);
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }
    iz          size = (iz)sizeof(RenameInfo) + dst.len*2;
    RenameInfo *ri   = (RenameInfo *)alloc<u64>(&scratch, size/8 + 1);
    ri->replace = 0;
    ri->namelen = (u32)(dst.len * 2);
    copybytes(ri->name, dst.data, dst.len*2);
    b32 ok = SetFileInformationByHandle(h, FileRenameInfo, ri, (i32)size);
    CloseHandle(h);
    return ok;
}

// The existing file is held open, denying deletion and writing, while
// the link is made, so the link is to the file that was checked.
static b32 os_hardlink(Os *os, Arena scratch, Str existing, Str link)
{
    c16 *src = guardpath(os, &scratch, existing);
    c16 *dst = guardpath(os, &scratch, link);
    if (!src || !dst) {
        return 0;
    }
    uz h = CreateFileW(
        src, FILE_READ_ATTRIBUTES, FILE_SHARE_READ, 0, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, 0
    );
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }
    FileId id = fileid(h);
    b32    ok = id.ok && !id.isdir && !id.reparse && CreateHardLinkW(dst, src, 0);
    CloseHandle(h);
    return ok;
}

static b32 deletehandle(uz h)
{
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }
    u8  yes = 1;  // FILE_DISPOSITION_INFO
    b32 ok  = SetFileInformationByHandle(h, FileDispositionInfo, &yes, 1);
    CloseHandle(h);  // removed here, once no other handle is open
    return ok;
}

static b32 os_remove(Os *os, Arena scratch, Str path, FileId want)
{
    return deletehandle(openfordelete(guardpath(os, &scratch, path), 0, want));
}

static b32 os_rmdir(Os *os, Arena scratch, Str path)
{
    FileId any = {};
    return deletehandle(openfordelete(guardpath(os, &scratch, path), 1, any));
}

// A mount point (REPARSE_DATA_BUFFER) on a new empty directory.
static b32 os_mkjunction(Os *os, Arena scratch, Str link, Str target)
{
    c16  *dir = guardpath(os, &scratch, link);
    Str16 t   = widepath(&scratch, target);
    if (!dir || !t.data || !diskpath(t) || !CreateDirectoryW(dir, 0)) {
        return 0;
    }
    // \??\C:\x as the substitute name, C:\x as the print name
    iz  print = t.len - 4;
    iz  data  = 8 + (t.len+1)*2 + (print+1)*2;
    u8 *buf   = (u8 *)alloc<u32>(&scratch, (8+data)/4 + 1);
    u32 tag   = 0xa0000003;
    copybytes(buf, &tag, 4);
    u16 hdr[] = {(u16)data, 0, 0, (u16)(t.len*2), (u16)((t.len+1)*2), (u16)(print*2)};
    copybytes(buf+4, hdr, (iz)sizeof(hdr));
    c16 *names = (c16 *)(buf + 16);
    copybytes(names, t.data, t.len*2);
    names[1] = '?';
    copybytes(names+t.len+1, t.data+4, print*2);

    uz h = CreateFileW(
        dir, GENERIC_WRITE, 0, 0, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT, 0
    );
    i32 got = 0;
    b32 ok  = h!=INVALID_HANDLE_VALUE && DeviceIoControl(
        h, FSCTL_SET_REPARSE_POINT, buf, (i32)(8+data), 0, 0, &got, 0
    );
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
    }
    if (!ok) {
        RemoveDirectoryW(dir);
    }
    return ok;
}


static b32 os_rmjunction(Os *os, Arena scratch, Str link)
{
    // The guard sees the junction itself as a link: check its folder
    Str16 w   = widepath(&scratch, link);
    iz    dir = w.len;
    for (; dir>0 && w.data[dir-1]!='\\'; dir--) {}
    c16  *p   = w.data;
    if (!p || dir<2 || !guardok(os, scratch, {w.data, dir-1})) {
        return 0;
    }
    uz h = CreateFileW(
        p, FILE_READ_ATTRIBUTES, FILE_SHARE_ALL, 0, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT, 0
    );
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }
    u8 *buf = (u8 *)alloc<u32>(&scratch, MAXIMUM_REPARSE_DATA_BUFFER_SIZE/4);
    i32 got = 0;
    b32 ok  = DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, 0, 0, buf,
                              MAXIMUM_REPARSE_DATA_BUFFER_SIZE, &got, 0);
    CloseHandle(h);
    u32 tag = 0;
    if (ok && got >= 4) {
        copybytes(&tag, buf, 4);
    }
    // Removing a junction removes only the junction, never its target
    return tag==0xa0000003 && RemoveDirectoryW(p);
}


// Append-only logs and lock files
//
// Logs open with GENERIC_WRITE and get their append semantics per write:
// an offset of 0xffffffff:ffffffff writes at the current end of file
// atomically, as FILE_APPEND_DATA would.

static iz os_logopen(Os *os, Arena scratch, Str path)
{
    c16 *p = guardpath(os, &scratch, path);
    if (!p) {
        return -1;
    }
    uz h = CreateFileW(
        p, GENERIC_WRITE, FILE_SHARE_READ, 0, OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, 0
    );
    return h==INVALID_HANDLE_VALUE ? -1 : (iz)h;
}

static b32 os_logwrite(Os *, iz log, Str record)
{
    for (iz off = 0; off < record.len;) {
        i32        len = chunk(record.len - off);
        Overlapped ov  = {};
        ov.offlo = 0xffffffff;
        ov.offhi = 0xffffffff;
        if (!WriteFile((uz)log, record.data+off, len, &len, &ov) || !len) {
            return 0;
        }
        off += len;
    }
    return 1;
}

static b32 os_logsync(Os *, iz log)
{
    return FlushFileBuffers((uz)log);
}

// The file held open with no sharing, which the system closes when the
// process ends. A reader with full sharing (a backup, a scanner) makes
// the open fail too, so a lock that fails where such an open succeeds
// tries again.
static iz os_lockfile(Os *os, Arena scratch, Str path)
{
    c16 *p = guardpath(os, &scratch, path);
    if (!p) {
        return -1;
    }
    for (i32 n = 0; n < 200; n++) {
        uz h = CreateFileW(
            p, GENERIC_READ|GENERIC_WRITE, 0, 0, OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, 0
        );
        if (h != INVALID_HANDLE_VALUE) {
            return (iz)h;
        } else if (GetLastError() != ERROR_SHARING_VIOLATION) {
            return -1;
        }
        uz t = CreateFileW(
            p, GENERIC_READ, FILE_SHARE_ALL, 0, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL, 0
        );
        if (t == INVALID_HANDLE_VALUE) {
            return -1;  // held for real
        }
        CloseHandle(t);
        Sleep(1);
    }
    return -1;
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

static Str appdata(Arena *a)
{
    Str base = envvar(a, (c16 *)u"LOCALAPPDATA");
    if (!base.len) {
        base = envvar(a, (c16 *)u"APPDATA");
    }
    return base;
}

static Str os_datadir(Os *, Arena *a)
{
    Str base = appdata(a);
    if (!base.len) {
        return {};
    }
    Str r = concat(a, base, "/magog");
    for (iz i = 0; i < r.len; i++) {
        r[i] = r[i]=='\\' ? '/' : r[i];
    }
    return r;
}

// A folder the guard may allow, from an environment variable: absolute on
// a drive (X:\ or X:/), below the drive's root, existing, with no stream
// or link on the way. Its long form (no 8.3 names) without a trailing
// backslash, or null: a TEMP of F:\, or a relative one, mustn't widen
// the guard.
static Str16 guarddir(Arena *a, Str raw)
{
    for (; raw.len>3 && (raw[raw.len-1]=='\\' || raw[raw.len-1]=='/'); raw.len--) {}
    u8 d = raw.len ? (u8)(raw[0] | 0x20) : 0;
    if (raw.len<4 || d<'a' || d>'z' || raw[1]!=':' ||
            (raw[2]!='\\' && raw[2]!='/')) {
        return {};
    }
    for (iz i = 2; i < raw.len; i++) {
        if (raw[i] == ':') {
            return {};
        }
    }
    Str16 p = widepath(a, raw);
    if (!p.data || !diskpath(p)) {
        return {};
    }
    i32  cap  = GetLongPathNameW(p.data, 0, 0);
    c16 *full = alloc<c16>(a, cap>0 ? cap : 1);
    i32  len  = cap>0 ? GetLongPathNameW(p.data, full, cap) : 0;
    if (len<=0 || len>=cap) {
        return {};
    }
    Str16 r = {full, len};
    for (; r.len && r.data[r.len-1]=='\\'; r.len--) {
        r.data[r.len-1] = 0;
    }
    iz root = rootlen(r);
    if (!diskpath(r) || r.len<=root || haslink16(*a, r, root)) {
        return {};
    }
    return r;
}

// TMP, else TEMP: GetTempPathW would fall back to the profile folder or
// the Windows folder.
static Str16 tempdir16(Arena *a)
{
    Str tmp = envvar(a, (c16 *)u"TMP");
    if (!tmp.len) {
        tmp = envvar(a, (c16 *)u"TEMP");
    }
    return guarddir(a, tmp);
}

// The default data folder, if its parent passes guarddir.
static Str16 datadir16(Arena *a)
{
    Str16 base = guarddir(a, appdata(a));
    if (!base.data) {
        return {};
    }
    Str  name = "\\magog";
    c16 *s    = alloc<c16>(a, base.len+name.len+1);
    copybytes(s, base.data, base.len*2);
    for (iz i = 0; i < name.len; i++) {
        s[base.len+i] = name[i];
    }
    return {s, base.len+name.len};
}

static Str os_tempdir(Os *, Arena *a)
{
    Str16 w = tempdir16(a);
    if (!w.data) {
        return {};
    }
    // Without the \\?\ prefix
    iz  skip = w.len>4 && w.data[2]=='?' ? 4 : 0;
    Str r    = fromwide(a, w.data+skip, w.len-skip);
    for (iz i = 0; i < r.len; i++) {
        r[i] = r[i]=='\\' ? '/' : r[i];
    }
    return r;
}

static Str os_getenv(Os *, Arena *a, Str name)
{
    if (!name.len || hasnul(name)) {
        return {};
    }
    return envvar(a, towide(a, name).data);
}

static b32 os_running(Os *, Arena scratch, Str exe)
{
    Str16 want = towide(&scratch, exe);
    uz    snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return 0;
    }
    ProcessEntry pe = {};
    pe.size = sizeof(pe);
    b32 found = 0;
    for (b32 ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe)) {
        i32 len = 0;
        for (; len<countof(pe.exe) && pe.exe[len]; len++) {}
        found = CompareStringOrdinal(pe.exe, len, want.data, (i32)want.len, 1) == 2;
    }
    CloseHandle(snap);
    return found;
}

[[noreturn]] static void os_exit(Os *, i32 code)
{
    ExitProcess(code);
}

static i32 interrupted;  // atomic: set by the console's control handler

static b32 __stdcall ctrlhandler(u32)
{
    __atomic_store_n(&interrupted, 1, __ATOMIC_RELEASE);
    return 1;  // handled: the program stops on its own, cleanly
}

static b32 os_interrupted(Os *)
{
    return __atomic_load_n(&interrupted, __ATOMIC_ACQUIRE);
}

static void os_keepawake(Os *, b32 on)
{
    enum {
        ES_SYSTEM_REQUIRED = 0x00000001,
        ES_CONTINUOUS      = (i32)0x80000000,
        ProcessPowerThrottling = 4,
        PROCESS_POWER_THROTTLING_EXECUTION_SPEED = 1,
    };
    SetThreadExecutionState(ES_CONTINUOUS | (on ? ES_SYSTEM_REQUIRED : 0));

    // Windows 11's EcoQoS: off while transferring, the system's choice
    // otherwise. Looked up, since older Windows lacks it.
    typedef b32 __stdcall SetProcessInformationFn(uz, i32, void *, i32);
    struct { u32 version, controlmask, statemask; } st = {
        1, on ? (u32)PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0u, 0
    };
    uz    k32 = GetModuleHandleW((c16 *)u"kernel32.dll");
    void *fn  = k32 ? GetProcAddress(k32, (char *)"SetProcessInformation") : 0;
    if (fn) {
        ((SetProcessInformationFn *)fn)((uz)-1, ProcessPowerThrottling, &st, sizeof(st));
    }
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

// HTTP: WinHTTP, synchronous, through the one session
//
// A cancel closes the request handle, which makes the worker's blocked
// call fail. The worker checks under the lock before each call, so it
// does not start a call on a handle a cancel already closed, though a
// close can always land just after the check, which WinHTTP tolerates.

static b32 httplive(Cancel *c)
{
    if (!c) {
        return 1;
    }
    os_lock(&c->lock);
    b32 live = !c->stop;
    os_unlock(&c->lock);
    return live;
}

// Close the request unless a cancel already did.
static void httpclose(Cancel *c, uz request)
{
    b32 mine = 1;
    if (c) {
        os_lock(&c->lock);
        mine = c->handle == (iz)request;
        if (mine) {
            c->handle = 0;
        }
        os_unlock(&c->lock);
    }
    if (mine) {
        WinHttpCloseHandle(request);
    }
}

static void os_cancel(Os *, Cancel *c)
{
    os_lock(&c->lock);
    c->stop = 1;
    if (c->handle) {
        WinHttpCloseHandle((uz)c->handle);
        c->handle = 0;
    }
    os_unlock(&c->lock);
}

static HttpResult httperr(Cancel *c, i32 err, Str msg)
{
    HttpResult r = {};
    r.code = GetLastError();
    r.err  = err;
    r.msg  = msg;
    if (!httplive(c) || r.code==ERROR_WINHTTP_OPERATION_CANCELLED) {
        r.err = HTTP_ECANCEL;
        r.msg = "cancelled";
    }
    switch (r.code) {
    case ERROR_WINHTTP_SECURE_CERT_DATE_INVALID:
    case ERROR_WINHTTP_SECURE_CERT_CN_INVALID:
    case ERROR_WINHTTP_SECURE_INVALID_CA:
    case ERROR_WINHTTP_SECURE_INVALID_CERT:
    case ERROR_WINHTTP_SECURE_CERT_REVOKED:
    case ERROR_WINHTTP_SECURE_FAILURE:
    case ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE:
        r.err = HTTP_ETRUST;
        r.msg = "the server's certificate was refused";
    }
    return r;
}

// A header as text, converted in scratch, or null.
static Str httpheader(Arena *a, uz request, i32 level)
{
    i32 bytes = 0;
    WinHttpQueryHeaders(request, level, 0, 0, &bytes, 0);
    if (bytes <= 0) {
        return {};
    }
    c16 *w = alloc<c16>(a, bytes/2 + 1);
    if (!WinHttpQueryHeaders(request, level, 0, w, &bytes, 0)) {
        return {};
    }
    return fromwide(a, w, bytes/2);
}

static HttpResult os_http(Os *os, Arena scratch, HttpReq req, HttpSink *sink, Cancel *c)
{
    HttpResult r = {};
    r.err = HTTP_EINVALID;
    if (!startswith(req.url, "https://") || hasnul(req.url) ||
            hasnul(req.method) || hasnul(req.headers)) {
        r.msg = "not an https URL";
        return r;
    } else if (!os->http) {
        r.msg = "WinHTTP unavailable";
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
            r.msg = "bad port";
            return r;
        }
        port = (i32)n.val;
    }
    if (!hp.head.len) {
        r.msg = "no host";
        return r;
    }
    path = path.len ? path : Str{"/"};

    c16 *host    = towide(&scratch, hp.head).data;
    c16 *wpath   = towide(&scratch, path).data;
    c16 *method  = towide(&scratch, req.method).data;
    c16 *headers = req.headers.len ? towide(&scratch, req.headers).data : 0;

    uz connect = WinHttpConnect(os->http, host, (c16)port, 0);
    if (!connect) {
        return httperr(c, HTTP_ECONNECT, "could not connect");
    }
    uz request = WinHttpOpenRequest(connect, method, wpath, 0, 0, 0,
                                    WINHTTP_FLAG_SECURE);
    if (!request) {
        r = httperr(c, HTTP_ECONNECT, "could not connect");
        WinHttpCloseHandle(connect);
        return r;
    }
    i32 off = WINHTTP_DISABLE_REDIRECTS;
    WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off));
    if (!req.raw) {
        // Asks for gzip and deflate, and decodes them: Windows 8.1 and later
        i32 gz = WINHTTP_DECOMPRESSION_FLAG_ALL;
        WinHttpSetOption(request, WINHTTP_OPTION_DECOMPRESSION, &gz, sizeof(gz));
    }

    // Only now may a cancel close it, so nothing above touches a closed
    // handle. After this, each call is gated by httplive.
    if (c) {
        os_lock(&c->lock);
        b32 stopped = c->stop;
        if (!stopped) {
            c->handle = (iz)request;
        }
        os_unlock(&c->lock);
        if (stopped) {
            WinHttpCloseHandle(request);
            WinHttpCloseHandle(connect);
            r.err = HTTP_ECANCEL;
            r.msg = "cancelled";
            return r;
        }
    }

    r = {};
    if (!httplive(c) ||
            !WinHttpSendRequest(request, headers, headers ? -1 : 0,
                                req.body.data, (i32)req.body.len,
                                (i32)req.body.len, 0)) {
        r = httperr(c, HTTP_ECONNECT, "could not send the request");
    } else if (!httplive(c) || !WinHttpReceiveResponse(request, 0)) {
        r = httperr(c, HTTP_EIO, "no response");
    }

    if (!r.err && !httplive(c)) {
        r = httperr(c, HTTP_EIO, "no response");
    }
    if (!r.err) {
        HttpHead head = {};
        i32      size = sizeof(head.status);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                            0, &head.status, &size, 0);
        head.headers  = httpheader(&scratch, request, WINHTTP_QUERY_RAW_HEADERS_CRLF);
        head.location = httpheader(&scratch, request, WINHTTP_QUERY_LOCATION);
        if (!sink->head(sink->ctx, head)) {
            r.err = HTTP_EABORT;
            r.msg = "refused by the receiver";
        }
    }

    // A synchronous read waits to fill its buffer, so ask what is ready
    // first (waiting for at least a byte), then read only that much.
    iz  cap = 1<<16;
    u8 *buf = allocbytes(&scratch, cap);
    while (!r.err) {
        i32 avail = 0;
        i32 n     = 0;
        if (!httplive(c) || !WinHttpQueryDataAvailable(request, &avail)) {
            r = httperr(c, HTTP_EIO, "connection failed while reading");
            break;
        } else if (!avail) {
            break;
        }
        avail = avail<cap ? avail : (i32)cap;
        if (!httplive(c) || !WinHttpReadData(request, buf, avail, &n)) {
            r = httperr(c, HTTP_EIO, "connection failed while reading");
            break;
        } else if (!n) {
            break;
        }
        if (!sink->body(sink->ctx, {buf, n})) {
            r.err = HTTP_EABORT;
            r.msg = "refused by the receiver";
        }
    }

    httpclose(c, request);
    WinHttpCloseHandle(connect);
    return r;
}


// Threads, locks, and events

struct ThreadStart {
    void (*fn)(void *);
    void  *arg;
};

// The i686 ABI only promises 4-byte stack alignment at entry.
__attribute((force_align_arg_pointer))
static u32 __stdcall threadentry(void *p)
{
    ThreadStart s = *(ThreadStart *)p;
    HeapFree(GetProcessHeap(), 0, p);
    s.fn(s.arg);
    return 0;
}

// The start record is the one heap allocation in this layer: it must
// outlive this call, and the new thread frees it.
static b32 os_thread(Os *, void (*fn)(void *), void *arg)
{
    uz           heap = GetProcessHeap();
    ThreadStart *s    = (ThreadStart *)HeapAlloc(heap, 0, sizeof(ThreadStart));
    if (!s) {
        return 0;
    }
    s->fn  = fn;
    s->arg = arg;
    uz h = CreateThread(0, 0, threadentry, s, 0, 0);
    if (!h) {
        HeapFree(heap, 0, s);
        return 0;
    }
    CloseHandle(h);
    return 1;
}

static void os_lockinit(Lock *l)
{
    InitializeCriticalSectionAndSpinCount(l->opaque, 4000);
}

static void os_lock(Lock *l)
{
    EnterCriticalSection(l->opaque);
}

static void os_unlock(Lock *l)
{
    LeaveCriticalSection(l->opaque);
}

// An auto-reset event handle in h[0].
static b32 os_eventinit(Event *e)
{
    e->h[0] = (iz)CreateEventW(0, 0, 0, 0);
    e->h[1] = 0;
    return e->h[0] != 0;
}

static void os_signal(Event *e)
{
    SetEvent((uz)e->h[0]);
}

static b32 os_wait(Event *e, i32 ms)
{
    return WaitForSingleObject((uz)e->h[0], ms<0 ? -1 : ms) == WAIT_OBJECT_0;
}

#if MAGOG_GUI
#include "gui_win32.cpp"

// A GUI program run as a command at a console prompt has no standard
// output or error, so its messages would go nowhere: use its parent's
// console for those it lacks. The prompt has not waited for it, so they
// come after it. Redirected ones stay.
static void guiconsole(Os *os)
{
    b32 attached = 0;
    for (i32 fd = 1; fd < 3; fd++) {
        uz h = os->std[fd];
        if (h && h!=(uz)-1 && GetFileType(h)) {
            continue;
        } else if (!attached && !(attached = AttachConsole(-1))) {
            return;  // none: started from a desktop, say
        }
        h = CreateFileW((c16 *)u"CONOUT$", GENERIC_READ|GENERIC_WRITE, FILE_SHARE_ALL,
                        0, OPEN_EXISTING, 0, 0);
        if (h != (uz)-1) {
            os->std[fd] = h;
            SetStdHandle(-10 - fd, h);
        }
    }
}

// GUI builds start in the CRT, whose wWinMain (gui_win32.cpp) calls this.
extern "C" void magog_main()
#else
extern "C" __attribute((force_align_arg_pointer))
void mainCRTStartup()
#endif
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
    QueryPerformanceFrequency(&os.qpf);

    // The development guard's folders, fixed for the run: nothing magog
    // is told can widen them
    os.allow[0] = tempdir16(&a);
    os.allow[1] = datadir16(&a);

    // One WinHTTP session for every thread, so connections are reused
    c16 *agent = (c16 *)u"magog/0.1";
    os.http = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC, 0, 0, 0);
    if (!os.http) {
        // Before Windows 8.1: proxy settings from netsh winhttp
        os.http = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_DEFAULT, 0, 0, 0);
    }
    if (os.http) {
        // Resolve, connect, send, receive
        WinHttpSetTimeouts(os.http, 30000, 30000, 60000, 60000);
        i32 conns = 16;
        WinHttpSetOption(os.http, WINHTTP_OPTION_MAX_CONNS_PER_SERVER, &conns, sizeof(conns));
        WinHttpSetOption(os.http, WINHTTP_OPTION_MAX_CONNS_PER_1_0_SERVER, &conns, sizeof(conns));
    }

    c16 *cmd = GetCommandLineW();
    iz   len = 0;
    for (; cmd[len]; len++) {}
    Slice<Str> args = splitcmdline(&a, fromwide(&a, cmd, len));
    SetConsoleCtrlHandler(ctrlhandler, 1);
    #if MAGOG_GUI
    if (!guiwanted(args)) {
        guiconsole(&os);
    }
    #endif
    ExitProcess(app_main(&os, a, args));
}
