// magog: keep a folder of GOG offline installers in sync with a library
//
// Unity build: a platform layer (main_win32.cpp) includes this file and
// implements the os_* API.
//   $ cmake -B build && cmake --build build
//   $ c++ -std=c++20 -nostartfiles -o magog.exe src/main_win32.cpp
//         -lwinhttp -luser32 -lshell32
//
// This first version is a command line spike: sign in, fetch and cache
// the library, and compare it with a download folder, which it only
// ever reads. Everything it writes goes under its own data directory.
//
// This is free and unencumbered software released into the public domain.
#include "base.cpp"
#include "json.cpp"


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


// URL helpers

static b32 unreserved(u8 c)
{
    return alnum(c) || c=='-' || c=='.' || c=='_' || c=='~';
}

static Str urlencode(Arena *a, Str s)
{
    Buf b(a, s.len*3);
    for (iz i = 0; i < s.len; i++) {
        if (unreserved(s[i])) {
            putbyte(&b, s[i]);
        } else {
            putbyte(&b, '%');
            printhex(&b, s[i], 2);
        }
    }
    a->beg = (byte *)(b.data + b.len);  // return the unused tail
    return finish(&b);
}

static i32 hexval(u8 c)
{
    if (digit(c))         return c - '0';
    if (c>='a' && c<='f') return c - 'a' + 10;
    if (c>='A' && c<='F') return c - 'A' + 10;
    return -1;
}

// Decode percent escapes, and with form, also '+' as a space (query
// strings, but not paths).
static Str urldecode(Arena *a, Str s, b32 form)
{
    Str r  = {};
    r.data = allocbytes(a, s.len);
    for (iz i = 0; i < s.len; i++) {
        u8 c = s[i];
        if (c=='%' && i+2<s.len && hexval(s[i+1])>=0 && hexval(s[i+2])>=0) {
            c = (u8)(hexval(s[i+1])<<4 | hexval(s[i+2]));
            i += 2;
        } else if (c=='+' && form) {
            c = ' ';
        }
        r.data[r.len++] = c;
    }
    a->beg = (byte *)(r.data + r.len);
    return r;
}

// The raw value of a query parameter in a URL, or null if absent.
static Str queryparam(Str url, Str name)
{
    Cut c = cut(url, '?');
    if (!c.ok) {
        return {};
    }
    Str q = cut(c.tail, '#').head;
    while (q.len) {
        Cut amp = cut(q, '&');
        Cut eq  = cut(amp.head, '=');
        if (eq.head == name) {
            return eq.tail;
        }
        q = amp.tail;
    }
    return {};
}

// Last path component of a URL, without its query.
static Str urlbasename(Str url)
{
    Str path = cut(cut(url, '?').head, '#').head;
    iz  i    = path.len;
    for (; i>0 && path[i-1]!='/'; i--) {}
    return cuthead(path, i);
}

// The host of an https URL, or null for anything else.
static Str urlhost(Str url)
{
    if (!startswith(url, "https://")) {
        return {};
    }
    Str rest = cuthead(url, 8);
    iz  i    = 0;
    for (; i<rest.len && rest[i]!='/' && rest[i]!='?' && rest[i]!=':'; i++) {}
    return takehead(rest, i);
}

// Does this https URL belong to GOG, so that it may see the token?
static b32 goghost(Str url)
{
    Str host = urlhost(url);
    return host=="gog.com" || endswith(host, ".gog.com");
}


// GOG authentication
//
// GOG issues no credentials to third parties, so like every other tool
// magog signs in as the Galaxy client. That client may only redirect to
// a page on embed.gog.com, never to a local listener, so the user copies
// that page's address once signed in, and magog takes the code from the
// clipboard (or from the command line).

static Str const CLIENT_ID     = "46899977096215655";
static Str const CLIENT_SECRET =
    "9d85c43b1482497dbbce61f6e4aa173a433796eeae2ca8c5f6129f2dc4de46d9";
static Str const REDIRECT_URI  = "https://embed.gog.com/on_login_success?origin=client";
static Str const AUTH_URL      =
    "https://auth.gog.com/auth?client_id=46899977096215655"
    "&redirect_uri=https%3A%2F%2Fembed.gog.com%2Fon_login_success%3Forigin%3Dclient"
    "&response_type=code&layout=client2";

// The login code from the address of the page GOG redirects to after a
// successful sign-in, or null if the text isn't one.
static Str logincode(Arena *a, Str text)
{
    text = trim(text);
    if (!startswith(text, "https://embed.gog.com/on_login_success") &&
        !startswith(text, "https://www.gog.com/on_login_success")) {
        return {};
    }
    Str code = queryparam(text, "code");
    return code.len ? urldecode(a, code, 1) : Str{};
}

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

// Write a file under the data directory, which is the only place magog
// ever writes in this version.
static b32 savefile(App *app, Arena scratch, Str path, Str data)
{
    assert(startswith(path, app->datadir) && path.len>app->datadir.len &&
           path[app->datadir.len]=='/');
    Str dir = path;
    for (; dir.len && dir[dir.len-1]!='/'; dir.len--) {}
    os_mkdirs(app->os, scratch, cuttail(dir, 1));
    return os_write(app->os, scratch, path, data);
}

static Str tokenpath(App *app, Arena *a)
{
    return concat(a, app->datadir, "/token.json");
}

static Token parsetoken(Arena *perm, Str src, i64 now)
{
    Token   t   = {};
    JsonDoc doc = jsonparse(perm, src);
    t.access  = jsonstr(jsonget(doc.root, "access_token"));
    t.refresh = jsonstr(jsonget(doc.root, "refresh_token"));
    t.userid  = jsonstr(jsonget(doc.root, "user_id"));
    i64 abs   = jsonint(jsonget(doc.root, "magog_expires"), 0);
    i64 rel   = jsonint(jsonget(doc.root, "expires_in"), 0);
    t.expires = abs ? abs : now + rel*1000;
    return t;
}

static Str rendertoken(Arena *a, Token t)
{
    Buf     b(a);
    JsonOut w = {&b};
    putobject(&w);
    putstrkey(&w, "access_token",  t.access);
    putstrkey(&w, "refresh_token", t.refresh);
    putstrkey(&w, "user_id",       t.userid);
    putintkey(&w, "magog_expires", t.expires);
    putend(&w);
    putbyte(&b, '\n');
    return finish(&b);
}

// Exchange a login code (grant "authorization_code") or a refresh token
// (grant "refresh_token") for a new token, saving it. 0 on failure.
static b32 tokenrequest(App *app, Arena scratch, Str grant, Str value)
{
    Buf u(&scratch);
    print(&u, "https://auth.gog.com/token?client_id=");
    print(&u, CLIENT_ID);
    print(&u, "&client_secret=");
    print(&u, CLIENT_SECRET);
    print(&u, "&grant_type=");
    print(&u, grant);
    if (grant == "authorization_code") {
        print(&u, "&code=");
        print(&u, urlencode(&scratch, value));
        print(&u, "&redirect_uri=");
        print(&u, urlencode(&scratch, REDIRECT_URI));
    } else {
        print(&u, "&refresh_token=");
        print(&u, urlencode(&scratch, value));
    }

    HttpReq req = {};
    req.method   = "GET";
    req.url      = finish(&u);
    req.maxbytes = 1<<16;
    HttpResp r = os_http(app->os, &scratch, req);
    __atomic_fetch_add(&app->requests, 1, __ATOMIC_RELAXED);
    if (r.err.data || r.status!=200) {
        print(app->err, "magog: token request failed: ");
        print(app->err, r.err.data ? r.err : Str{"HTTP status "});
        if (!r.err.data) print(app->err, (i64)r.status);
        putbyte(app->err, '\n');
        return 0;
    }

    Token t = parsetoken(&scratch, r.body, os_time(app->os));
    if (!t.access.len || !t.refresh.len) {
        print(app->err, "magog: token response lacks a token\n");
        return 0;
    }
    if (!savefile(app, scratch, tokenpath(app, &scratch), rendertoken(&scratch, t))) {
        print(app->err, "magog: could not save the token\n");
        return 0;
    }
    return 1;
}

// Load the saved token into app->token, refreshing it first if it's
// about to expire. 0 if there is none or it can't be refreshed.
static b32 loadtoken(App *app, Arena *perm)
{
    Str path = tokenpath(app, perm);
    Str src  = os_read(app->os, perm, path, 1<<16);
    if (!src.data) {
        print(app->err, "magog: not signed in, run: magog login\n");
        return 0;
    }
    i64   now = os_time(app->os);
    Token t   = parsetoken(perm, src, now);
    // Renew unless nearly an hour is left, so that no run, however long,
    // outlives its token: workers never refresh it themselves.
    if (t.expires-now < 50*60*1000) {
        if (!tokenrequest(app, *perm, "refresh_token", t.refresh)) {
            print(app->err, "magog: could not renew the session, run: magog login\n");
            return 0;
        }
        src = os_read(app->os, perm, path, 1<<16);
        t   = parsetoken(perm, src, now);
    }
    app->token = t;
    return 1;
}


// Cached API requests
//
// Each response body is saved under cache/ named after its URL. A cached
// response younger than maxage is used without asking GOG; an older one
// is still used when GOG can't be reached.

static Str cachepath(App *app, Arena *a, Str url)
{
    Str name = cuthead(url, (iz)sizeof("https://")-1);
    Buf b(a);
    print(&b, app->datadir);
    print(&b, "/cache/");
    for (iz i = 0; i < name.len; i++) {
        u8 c = name[i];
        putbyte(&b, alnum(c) || c=='.' || c=='-' || c=='_' ? c : '_');
    }
    print(&b, ".json");
    return finish(&b);
}

static HttpResp gogget(App *app, Arena *perm, Str url, iz maxbytes)
{
    if (!goghost(url)) {
        HttpResp r = {};
        r.err = "refusing to send the token outside gog.com";
        return r;
    }
    Buf h(perm);
    print(&h, "Authorization: Bearer ");
    print(&h, app->token.access);
    print(&h, "\r\n");
    HttpReq req  = {};
    req.method   = "GET";
    req.url      = url;
    req.headers  = finish(&h);
    req.maxbytes = maxbytes;
    __atomic_fetch_add(&app->requests, 1, __ATOMIC_RELAXED);
    return os_http(app->os, perm, req);
}

// A GOG API response, from the cache when fresh enough. Null on failure.
static Str cachedget(App *app, Arena *perm, Str url, i64 maxage)
{
    Str  path = cachepath(app, perm, url);
    Stat st   = os_stat(app->os, *perm, path);
    i64  now  = os_time(app->os);
    if (st.exists && now-st.mtime<maxage) {
        Str body = os_read(app->os, perm, path, 1<<26);
        if (body.data) return body;
    }

    HttpResp r = gogget(app, perm, url, 1<<26);
    if (!r.err.data && r.status==200) {
        savefile(app, *perm, path, r.body);
        return r.body;
    }

    print(app->err, "magog: ");
    print(app->err, url);
    print(app->err, ": ");
    if (r.err.data) {
        print(app->err, r.err);
    } else {
        print(app->err, "HTTP status ");
        print(app->err, (i64)r.status);
    }
    if (st.exists) {
        print(app->err, " (using stale cache)");
    }
    putbyte(app->err, '\n');
    return st.exists ? os_read(app->os, perm, path, 1<<26) : Str{};
}


// Library model

// One downloadable file of a game: an installer part, patch, or extra.
// The first fields come from gameDetails; the rest from resolving the
// download at the CDN, which is cached per file (resolve).
struct Download {
    Download *next;
    Str       url;      // manualUrl, relative to embed.gog.com
    Str       name;
    Str       os;       // windows, mac, linux; empty for extras
    Str       lang;     // as GOG names it, e.g. "English"; empty for extras
    Str       version;
    Str       size;     // as GOG states it, e.g. "1.2 GB"
    b32       extra;

    b32       wanted;   // passes the filters
    b32       resolved;
    Str       filename;
    i64       bytes;    // exact size, or -1 if unknown
    Str       md5;      // of the whole file, from the checksum XML
    i32       chunks;   // in the checksum XML, of 10 MiB each
    Str       err;      // why it could not be resolved
};

struct Game {
    Game     *next;
    Str       title;
    Str       slug;
    i64       id;
    Download *downloads;
    iz        ndownloads;
};

struct Library {
    Game *head;
    iz    len;
};

enum : i64 {
    MINUTE = 60*1000,
    HOUR   = 60*MINUTE,
    MAXAGE = 24*HOUR,  // before a listing is fetched again
};

struct Filter {
    Slice<Str> oses;    // empty means all
    Slice<Str> langs;   // empty means all
    b32        noextras;
};

static b32 member(Slice<Str> set, Str s)
{
    for (iz i = 0; i < set.len; i++) {
        if (equalfold(set[i], s)) return 1;
    }
    return 0;
}

static b32 wanted(Filter *f, Download *d)
{
    if (d->extra) {
        return !f->noextras;
    }
    return (!f->oses.len  || member(f->oses,  d->os)) &&
           (!f->langs.len || member(f->langs, d->lang));
}

// Gather the downloads of one gameDetails object, including those of
// its DLCs, which GOG places in the same folder.
static void parsedownloads(Arena *perm, Game *g, Json *details)
{
    // "downloads": [["English", {"windows": [{...}, ...], ...}], ...]
    for (Json *pair = jsonget(details, "downloads")->child; pair; pair = pair->next) {
        Str lang = jsonstr(jsonat(pair, 0));
        for (Json *os = jsonat(pair, 1)->child; os; os = os->next) {
            for (Json *f = os->child; f; f = f->next) {
                Download *d = alloc<Download>(perm);
                d->url      = jsonstr(jsonget(f, "manualUrl"));
                d->name     = jsonstr(jsonget(f, "name"));
                d->version  = jsonstr(jsonget(f, "version"));
                d->size     = jsonstr(jsonget(f, "size"));
                d->os       = os->key;
                d->lang     = lang;
                d->bytes    = -1;
                d->next     = g->downloads;
                g->downloads = d;
                g->ndownloads++;
            }
        }
    }
    for (Json *f = jsonget(details, "extras")->child; f; f = f->next) {
        Download *d = alloc<Download>(perm);
        d->url      = jsonstr(jsonget(f, "manualUrl"));
        d->name     = jsonstr(jsonget(f, "name"));
        d->size     = jsonstr(jsonget(f, "size"));
        d->extra    = 1;
        d->bytes    = -1;
        d->next     = g->downloads;
        g->downloads = d;
        g->ndownloads++;
    }
    for (Json *dlc = jsonget(details, "dlcs")->child; dlc; dlc = dlc->next) {
        parsedownloads(perm, g, dlc);
    }
}


// Resolving downloads
//
// A manualUrl redirects once to a signed CDN URL whose last component
// is the file name. Installers have a checksum XML beside it (the same
// URL plus ".xml") with the exact size, the MD5, and an MD5 per 10 MiB
// chunk. Extras have none, so their size comes from the CDN's answer to
// a HEAD request. Results are cached per manualUrl, and trusted while
// GOG still lists the same version and stated size.

// The value of a header, by case-insensitive name, or null.
static Str header(Str headers, Str name)
{
    while (headers.len) {
        Cut line = cut(headers, '\n');
        Cut kv   = cut(line.head, ':');
        if (kv.ok && equalfold(trim(kv.head), name)) {
            return trim(kv.tail);
        }
        headers = line.tail;
    }
    return {};
}

// Decode the XML entities GOG uses in attribute values.
static Str xmlunescape(Arena *a, Str s)
{
    if (!cut(s, '&').ok) {
        return s;
    }
    static struct { Str ent; u8 c; } table[] = {
        {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'},
        {"&quot;", '"'}, {"&apos;", '\''},
    };
    Buf b(a, s.len);
    for (iz i = 0; i < s.len;) {
        b32 done = 0;
        for (iz k = 0; k<countof(table) && !done; k++) {
            if (startswith(cuthead(s, i), table[k].ent)) {
                putbyte(&b, table[k].c);
                i += table[k].ent.len;
                done = 1;
            }
        }
        if (!done) {
            putbyte(&b, s[i++]);
        }
    }
    a->beg = (byte *)(b.data + b.len);
    return finish(&b);
}

// An attribute of the first element of an XML document, or null.
static Str xmlattr(Arena *a, Str xml, Str name)
{
    Str tag = cut(cut(xml, '<').tail, '>').head;
    for (iz i = 0; i+name.len+2 <= tag.len; i++) {
        if ((i==0 || whitespace(tag[i-1])) &&
                startswith(cuthead(tag, i), name) &&
                tag[i+name.len]=='=' && tag[i+name.len+1]=='"') {
            Str val = cut(cuthead(tag, i+name.len+2), '"').head;
            return xmlunescape(a, val);
        }
    }
    return {};
}

static Str filecache(App *app, Arena *a, Download *d, Str ext)
{
    Buf b(a);
    print(&b, app->datadir);
    print(&b, "/cache/files/");
    Str u = d->url;
    for (iz i = 0; i < u.len; i++) {
        u8 c = u[i];
        putbyte(&b, alnum(c) || c=='.' || c=='-' || c=='_' ? c : '_');
    }
    print(&b, ext);
    return finish(&b);
}

static b32 loadresolved(App *app, Arena *perm, Download *d)
{
    Str src = os_read(app->os, perm, filecache(app, perm, d, ".json"), 1<<16);
    if (!src.data) {
        return 0;
    }
    Json *j = jsonparse(perm, src).root;
    if (jsonstr(jsonget(j, "version"))!=d->version ||
            jsonstr(jsonget(j, "size"))!=d->size) {
        return 0;  // GOG changed the file since
    }
    d->filename = jsonstr(jsonget(j, "filename"));
    d->bytes    = jsonint(jsonget(j, "bytes"), -1);
    d->md5      = jsonstr(jsonget(j, "md5"));
    d->chunks   = (i32)jsonint(jsonget(j, "chunks"), 0);
    d->resolved = d->filename.len > 0;
    return d->resolved;
}

static void saveresolved(App *app, Arena scratch, Download *d)
{
    Buf     b(&scratch);
    JsonOut w = {&b};
    putobject(&w);
    putstrkey(&w, "url",      d->url);
    putstrkey(&w, "version",  d->version);
    putstrkey(&w, "size",     d->size);
    putstrkey(&w, "filename", d->filename);
    putintkey(&w, "bytes",    d->bytes);
    putstrkey(&w, "md5",      d->md5);
    putintkey(&w, "chunks",   d->chunks);
    putend(&w);
    putbyte(&b, '\n');
    Str path = filecache(app, &scratch, d, ".json");
    savefile(app, scratch, path, finish(&b));
}

// Resolve one download, from the cache or the network. Results go in
// perm; errors are recorded in d->err.
static void resolve(App *app, Arena *perm, Arena scratch, Download *d, b32 force)
{
    if (!force && loadresolved(app, perm, d)) {
        return;
    }

    if (!startswith(d->url, "/") || startswith(d->url, "//")) {
        d->err = "unexpected manualUrl";
        return;
    }
    Str      url = concat(&scratch, "https://embed.gog.com", d->url);
    HttpResp r   = gogget(app, &scratch, url, 1<<16);
    if (r.err.data || r.status/100!=3 || !r.location.len) {
        d->err = r.err.data ? clone(perm, r.err) : Str{"no redirect to the CDN"};
        return;
    }
    Str cdn = r.location;
    d->filename = urldecode(perm, urlbasename(cdn), 0);
    d->bytes    = -1;

    if (!d->extra) {
        HttpReq req  = {};
        req.method   = "GET";
        req.url      = concat(&scratch, cdn, ".xml");
        req.maxbytes = 1<<22;
        __atomic_fetch_add(&app->requests, 1, __ATOMIC_RELAXED);
        HttpResp x = os_http(app->os, &scratch, req);
        if (!x.err.data && x.status==200) {
            Str name = xmlattr(&scratch, x.body, "name");
            Int size = parseint(xmlattr(&scratch, x.body, "total_size"));
            Int n    = parseint(xmlattr(&scratch, x.body, "chunks"));
            if (name.len) d->filename = clone(perm, name);
            if (size.ok)  d->bytes    = size.val;
            if (n.ok)     d->chunks   = (i32)n.val;
            d->md5 = clone(perm, xmlattr(&scratch, x.body, "md5"));
            savefile(app, scratch, filecache(app, &scratch, d, ".xml"), x.body);
        }
    }

    if (d->bytes < 0) {
        HttpReq req  = {};
        req.method   = "HEAD";
        req.url      = cdn;
        req.maxbytes = 1<<16;
        __atomic_fetch_add(&app->requests, 1, __ATOMIC_RELAXED);
        HttpResp h = os_http(app->os, &scratch, req);
        if (!h.err.data && h.status==200) {
            Int n = parseint(header(h.headers, "Content-Length"));
            d->bytes = n.ok ? n.val : -1;
        }
    }

    d->resolved = 1;
    saveresolved(app, scratch, d);
}

struct Pool {
    App        *app;
    Download  **jobs;
    iz          njobs;
    iz          next;      // atomic: next job to take
    iz          done;      // atomic: jobs finished
    b32         force;
    Arena      *perms;     // one per worker
    Arena      *scratches; // one per worker
};

static void worker(void *arg, i32 id)
{
    Pool *p = (Pool *)arg;
    for (;;) {
        iz i = __atomic_fetch_add(&p->next, 1, __ATOMIC_RELAXED);
        if (i >= p->njobs) {
            return;
        }
        resolve(p->app, p->perms+id, p->scratches[id], p->jobs[i], p->force);
        iz n = __atomic_add_fetch(&p->done, 1, __ATOMIC_RELAXED);
        if (n%100==0 || n==p->njobs) {
            u8  tmp[64];
            Buf b  = {};
            b.data = tmp;
            b.cap  = countof(tmp);
            print(&b, (i64)n);
            putbyte(&b, '/');
            print(&b, (i64)p->njobs);
            putbyte(&b, '\n');
            os_print(p->app->os, 2, finish(&b));
        }
    }
}

// Resolve every wanted download in the library, in parallel. Results
// are allocated in perm.
static iz resolveall(App *app, Arena *perm, Library lib, b32 force, i32 nworkers)
{
    Slice<Download *> jobs = {};
    for (Game *g = lib.head; g; g = g->next) {
        for (Download *d = g->downloads; d; d = d->next) {
            if (d->wanted) jobs = push(perm, jobs, d);
        }
    }

    // Split the remaining memory among the workers
    Pool p = {};
    p.app       = app;
    p.jobs      = jobs.data;
    p.njobs     = jobs.len;
    p.force     = force;
    p.perms     = alloc<Arena>(perm, nworkers);
    p.scratches = alloc<Arena>(perm, nworkers);
    iz share = (perm->end - perm->beg) / 2 / nworkers;
    for (i32 i = 0; i < nworkers; i++) {
        Arena *a = &p.perms[i];
        a->beg = (byte *)allocbytes(perm, share);
        a->end = a->beg + share/2;
        p.scratches[i].beg = a->end;
        p.scratches[i].end = a->beg + share;
    }
    os_parallel(app->os, nworkers, worker, &p);

    iz failed = 0;
    for (iz i = 0; i < jobs.len; i++) {
        Download *d = jobs[i];
        if (!d->resolved) {
            failed++;
            print(app->err, "magog: ");
            print(app->err, d->url);
            print(app->err, ": ");
            print(app->err, d->err);
            putbyte(app->err, '\n');
        }
    }
    return failed;
}


// Local folder scanning (read-only)

// Galaxy's partial downloads: <dir>/<slug>/!Temp/<slug>/<file>.download
// beside <file>.state. The .download file is allocated at full size; the
// .state file is a count (u32 after a tag byte) followed by six-byte
// records, one per 10 MiB chunk, whose first byte is 0 for not yet
// fetched, 1 for in progress, and 2 for done. Files without a .state
// appear to be complete but not yet moved into place.
struct Partial {
    i64 size;
    i32 chunks;
    i32 done;
    i32 started;
    b32 hasstate;
};

static Partial parsestate(Str state, i64 size)
{
    Partial r = {};
    r.size     = size;
    r.hasstate = state.data != 0;
    if (state.len < 5) {
        return r;
    }
    i64 n = state[1] | state[2]<<8 | state[3]<<16 | (i64)state[4]<<24;
    if (n > (state.len-5)/6) {
        return r;
    }
    r.chunks = (i32)n;
    for (i64 i = 0; i < n; i++) {
        switch (state[5 + 6*i]) {
        case 2: r.done++;    break;
        case 1: r.started++; break;
        }
    }
    return r;
}

static b32 lessdirent(Dirent **a, Dirent **b)
{
    return compare((*a)->name, (*b)->name) < 0;
}

// Sort a directory listing by name, into an array.
static Slice<Dirent *> sorted(Arena *a, Dirent *head)
{
    Slice<Dirent *> r = {};
    for (Dirent *e = head; e; e = e->next) {
        r = push(a, r, e);
    }
    sort(r.data, r.len, lessdirent, *a);
    return r;
}

// Installer-looking file names, for spotting older versions.
static b32 installerlike(Str name)
{
    return endswith(name, ".exe") || endswith(name, ".bin") ||
           endswith(name, ".sh")  || endswith(name, ".pkg") ||
           endswith(name, ".dmg");
}


// Commands

static void usage(Out *o)
{
    print(o,
        "usage: magog <command> [options] [args]\n"
        "  login [URL]       sign in to GOG (URL: the address after signing in)\n"
        "  get URL           print an authorized GOG API response\n"
        "  sync              fetch the library, details, and file names\n"
        "  scan DIR          compare DIR with the library (read-only)\n"
        "options:\n"
        "  -f                ignore the cache (sync)\n"
        "  -o OS,...         only windows, mac, linux (default: all)\n"
        "  -l LANG,...       only these languages (default: English)\n"
        "  -x                skip extras\n"
        "  -j N              parallel requests (default: 8)\n"
        "  -v                list every file, not only differences (scan)\n"
    );
}

struct Opts {
    Slice<Str> args;   // positional, after the command
    Filter     filter;
    i32        jobs;
    b32        force;
    b32        verbose;
    b32        ok;
};

static Slice<Str> splitlist(Arena *a, Str s)
{
    Slice<Str> r = {};
    while (s.len) {
        Cut c = cut(s, ',');
        if (c.head.len) r = push(a, r, c.head);
        s = c.tail;
    }
    return r;
}

static Opts parseopts(Arena *a, Out *err, Slice<Str> args)
{
    Opts o = {};
    o.jobs = 8;
    o.filter.langs = push(a, o.filter.langs, Str{"English"});
    for (iz i = 2; i < args.len; i++) {
        Str  arg  = args[i];
        b32  more = i+1 < args.len;
        if (arg == "-f") {
            o.force = 1;
        } else if (arg == "-v") {
            o.verbose = 1;
        } else if (arg == "-x") {
            o.filter.noextras = 1;
        } else if (arg=="-o" && more) {
            o.filter.oses = splitlist(a, args[++i]);
        } else if (arg=="-l" && more) {
            o.filter.langs = splitlist(a, args[++i]);
            if (member(o.filter.langs, "all")) o.filter.langs = {};
        } else if (arg=="-j" && more) {
            Int n = parseint(args[++i]);
            if (!n.ok || n.val<1 || n.val>32) {
                print(err, "magog: -j must be 1 to 32\n");
                return o;
            }
            o.jobs = (i32)n.val;
        } else if (arg.len>1 && arg[0]=='-') {
            print(err, "magog: unknown option: ");
            print(err, arg);
            putbyte(err, '\n');
            return o;
        } else {
            o.args = push(a, o.args, arg);
        }
    }
    o.ok = 1;
    return o;
}

static i32 cmdlogin(App *app, Arena scratch, Slice<Str> args)
{
    Str code = args.len>2 ? logincode(&scratch, args[2]) : Str{};
    if (args.len>2 && !code.len) {
        print(app->err, "magog: not a GOG sign-in address\n");
        return 1;
    }

    if (!code.len) {
        print(app->out,
            "Opening GOG's sign-in page in your browser. Once signed in, GOG\n"
            "shows a blank page: copy its address from the address bar and\n"
            "magog will notice it on the clipboard.\n");
        flush(app->out);
        if (!os_openurl(app->os, scratch, AUTH_URL)) {
            print(app->out, "Could not open a browser. Visit:\n  ");
            print(app->out, AUTH_URL);
            putbyte(app->out, '\n');
            flush(app->out);
        }
        u32 seq = os_clipseq(app->os);
        for (i32 waited = 0; !code.len; waited += 250) {
            if (waited > 10*60*1000) {
                print(app->err, "magog: gave up waiting for the sign-in address\n");
                return 1;
            }
            os_sleep(app->os, 250);
            u32 now = os_clipseq(app->os);
            if (now != seq) {
                seq = now;
                Arena tmp = scratch;
                Str   txt = os_clipboard(app->os, &tmp);
                code = logincode(&scratch, txt);
            }
        }
    }

    if (!tokenrequest(app, scratch, "authorization_code", code)) {
        return 1;
    }
    print(app->out, "Signed in.\n");
    return 0;
}

static i32 cmdget(App *app, Arena scratch, Slice<Str> args)
{
    if (args.len != 3) {
        usage(app->err);
        return 1;
    }
    Str url = args[2];
    if (!goghost(url)) {
        print(app->err, "magog: only https://*.gog.com URLs get the token\n");
        return 1;
    }
    if (!loadtoken(app, &scratch)) {
        return 1;
    }
    HttpResp r = gogget(app, &scratch, url, 1<<26);
    if (r.err.data) {
        print(app->err, "magog: ");
        print(app->err, r.err);
        putbyte(app->err, '\n');
        return 1;
    }
    print(app->err, "HTTP ");
    print(app->err, (i64)r.status);
    putbyte(app->err, '\n');
    print(app->err, r.headers);
    flush(app->err);
    print(app->out, r.body);
    putbyte(app->out, '\n');
    return r.status>=200 && r.status<300 ? 0 : 1;
}

// Fetch every page of the owned products list. Returns the parsed pages'
// products as a list of games, without their downloads.
static Library fetchlibrary(App *app, Arena *perm, i64 maxage)
{
    Library lib  = {};
    Game  **tail = &lib.head;
    for (i64 page = 1, pages = 1; page <= pages; page++) {
        Buf u(perm);
        print(&u, "https://embed.gog.com/account/getFilteredProducts"
                  "?mediaType=1&sortBy=title&page=");
        print(&u, page);
        Str src = cachedget(app, perm, finish(&u), maxage);
        if (!src.data) {
            return {};
        }
        JsonDoc doc = jsonparse(perm, src);
        pages = jsonint(jsonget(doc.root, "totalPages"), 0);
        for (Json *p = jsonget(doc.root, "products")->child; p; p = p->next) {
            Game *g  = alloc<Game>(perm);
            g->id    = jsonint(jsonget(p, "id"), 0);
            g->title = trim(jsonstr(jsonget(p, "title")));
            g->slug  = jsonstr(jsonget(p, "slug"));
            *tail = g;
            tail  = &g->next;
            lib.len++;
        }
    }
    return lib;
}

static Str detailsurl(Arena *a, i64 id)
{
    Buf u(a);
    print(&u, "https://embed.gog.com/account/gameDetails/");
    print(&u, id);
    print(&u, ".json");
    return finish(&u);
}

// Load details for every game, from the cache when younger than maxage,
// and mark the downloads passing the filter.
static iz loaddetails(App *app, Arena *perm, Library lib, Filter *f, i64 maxage)
{
    iz failed = 0;
    for (Game *g = lib.head; g; g = g->next) {
        Str src = cachedget(app, perm, detailsurl(perm, g->id), maxage);
        if (!src.data) {
            failed++;
            continue;
        }
        JsonDoc doc = jsonparse(perm, src);
        parsedownloads(perm, g, doc.root);
        for (Download *d = g->downloads; d; d = d->next) {
            d->wanted = wanted(f, d);
        }
    }
    return failed;
}

static i32 cmdsync(App *app, Arena scratch, Opts *o)
{
    i64 maxage = o->force ? 0 : (i64)MAXAGE;
    if (!loadtoken(app, &scratch)) {
        return 1;
    }
    Library lib = fetchlibrary(app, &scratch, maxage);
    if (!lib.head) {
        return 1;
    }
    print(app->err, "library: ");
    print(app->err, (i64)lib.len);
    print(app->err, " games\n");
    flush(app->err);

    iz failed = loaddetails(app, &scratch, lib, &o->filter, maxage);
    print(app->err, "details: ");
    print(app->err, (i64)app->requests);
    print(app->err, " requests so far\n");
    flush(app->err);

    failed += resolveall(app, &scratch, lib, o->force, o->jobs);
    print(app->err, "done, ");
    print(app->err, (i64)app->requests);
    print(app->err, " requests, ");
    print(app->err, (i64)failed);
    print(app->err, " failed\n");
    return failed ? 1 : 0;
}

// What became of one expected file in the folder.
enum : i32 {
    FILE_OK,        // present with the expected size
    FILE_MISSING,
    FILE_SIZE,      // present with another size
    FILE_PARTIAL,   // a Galaxy partial download exists
    FILE_UNKNOWN,   // could not be resolved, so can't tell
};

static i32 cmdscan(App *app, Arena scratch, Opts *o)
{
    if (o->args.len != 1) {
        usage(app->err);
        return 1;
    }
    Str dir = o->args[0];
    for (; dir.len>1 && (dir[dir.len-1]=='/' || dir[dir.len-1]=='\\'); dir.len--) {}
    if (dir.len==2 && dir[1]==':') {
        dir = concat(&scratch, dir, "/");  // the drive's root, not its current directory
    }

    // Everything from the cache: a scan never needs the network unless
    // something was never synced.
    if (!loadtoken(app, &scratch)) {
        return 1;
    }
    Library lib = fetchlibrary(app, &scratch, I64MAX);
    loaddetails(app, &scratch, lib, &o->filter, I64MAX);
    // Every download's cached name, filtered out or not, so that a file
    // the filter skips is never mistaken for an older version
    for (Game *g = lib.head; g; g = g->next) {
        for (Download *d = g->downloads; d; d = d->next) {
            loadresolved(app, &scratch, d);
        }
    }

    Dirent *list = os_list(app->os, &scratch, dir);
    if (!list) {
        print(app->err, "magog: cannot list ");
        print(app->err, dir);
        putbyte(app->err, '\n');
        return 1;
    }
    Map<Dirent *> *folders = 0;
    for (Dirent *e = list; e; e = e->next) {
        if (e->isdir) *upsert(&folders, e->name, &scratch) = e;
    }

    iz  counts[5] = {};
    i64 needbytes = 0;
    iz  nold      = 0;
    i64 oldbytes  = 0;
    iz  nofolder  = 0;
    iz  current   = 0;
    Map<b32> *slugs = 0;
    for (Game *g = lib.head; g; g = g->next) {
        *upsert(&slugs, g->slug, &scratch) = 1;
        iz nwanted = 0;
        for (Download *d = g->downloads; d; d = d->next) {
            nwanted += d->wanted;
        }
        if (!nwanted) continue;

        Arena   tmp     = scratch;
        Str     gamedir = join(&tmp, dir, g->slug);
        b32     exists  = upsert(&folders, g->slug, 0) != 0;
        Map<Dirent *> *local = 0;
        Map<Dirent *> *parts = 0;
        Map<b32>      *known = 0;
        if (exists) {
            for (Dirent *f = os_list(app->os, &tmp, gamedir); f; f = f->next) {
                if (!f->isdir) *upsert(&local, f->name, &tmp) = f;
            }
            Str tempdir = join(&tmp, join(&tmp, gamedir, "!Temp"), g->slug);
            for (Dirent *f = os_list(app->os, &tmp, tempdir); f; f = f->next) {
                if (!f->isdir) *upsert(&parts, f->name, &tmp) = f;
            }
        } else {
            nofolder++;
        }

        // Every expected file, in listing order
        b32 allnamed = 1;  // every download's file name is known
        for (Download *d = g->downloads; d; d = d->next) {
            if (d->resolved) {
                *upsert(&known, d->filename, &tmp) = 1;
            } else {
                allnamed = 0;
            }
        }

        Buf report(&tmp);
        b32 complete = 1;
        Slice<Download *> ds = {};
        for (Download *d = g->downloads; d; d = d->next) {
            if (d->wanted) ds = push(&tmp, ds, d);
        }
        for (iz k = ds.len-1; k >= 0; k--) {
            Download *d = ds[k];
            i32 status = FILE_UNKNOWN;
            Str note   = {};
            if (d->resolved) {
                Dirent **f = upsert(&local, d->filename, 0);
                Dirent **p = upsert(&parts, d->filename, 0);
                Str dl     = concat(&tmp, d->filename, ".download");
                Dirent **q = upsert(&parts, dl, 0);
                if (f && (d->bytes<0 || (*f)->size==d->bytes)) {
                    status = FILE_OK;
                } else if (f) {
                    status = FILE_SIZE;
                } else if (q || p) {
                    status = FILE_PARTIAL;
                    if (q) {
                        Str sp = join(&tmp, join(&tmp, join(&tmp, gamedir, "!Temp"), g->slug),
                                      concat(&tmp, d->filename, ".state"));
                        Partial pt = parsestate(os_read(app->os, &tmp, sp, 1<<20), (*q)->size);
                        Buf nb(&tmp, 64);
                        if (pt.hasstate) {
                            print(&nb, (i64)pt.done);
                            putbyte(&nb, '/');
                            print(&nb, (i64)pt.chunks);
                            print(&nb, " chunks done");
                        } else {
                            print(&nb, "no state: likely complete");
                        }
                        note = finish(&nb);
                    } else {
                        note = "finished in !Temp, not moved";
                    }
                } else {
                    status = FILE_MISSING;
                }
            }
            counts[status]++;
            if (status != FILE_OK) {
                complete = 0;
                if (d->bytes > 0) needbytes += d->bytes;
            }
            if (status==FILE_OK && !o->verbose) continue;

            static Str marks[] = {"ok     ", "missing", "size   ", "partial", "unknown"};
            print(&report, "    ");
            print(&report, marks[status]);
            print(&report, "  ");
            print(&report, d->resolved ? d->filename : d->url);
            if (!d->extra) {
                print(&report, "  [");
                print(&report, d->os);
                print(&report, " ");
                print(&report, d->version);
                print(&report, "]");
            }
            if (note.len) {
                print(&report, "  (");
                print(&report, note);
                print(&report, ")");
            }
            putbyte(&report, '\n');
        }

        // Local installer-looking files GOG no longer lists
        for (Dirent *f = os_list(app->os, &tmp, exists ? gamedir : Str{}); f; f = f->next) {
            if (f->isdir || upsert(&known, f->name, 0) || !installerlike(f->name)) {
                continue;
            }
            nold++;
            oldbytes += f->size;
            // Unnamed downloads (never synced, as with other languages)
            // might be this file, so then it's only probably old
            print(&report, allnamed ? Str("    old      ") : Str("    old?     "));
            print(&report, f->name);
            putbyte(&report, '\n');
        }

        current += complete;
        if (report.len) {
            print(app->out, g->title);
            print(app->out, "  (");
            print(app->out, g->slug);
            print(app->out, exists ? Str(")\n") : Str(", no folder)\n"));
            print(app->out, finish(&report));
        }
    }

    iz stray = 0;
    for (Dirent *e = list; e; e = e->next) {
        if (e->isdir && !upsert(&slugs, e->name, 0)) {
            if (!stray++) print(app->out, "Folders not matching a library slug:\n");
            print(app->out, "    ");
            print(app->out, e->name);
            putbyte(app->out, '\n');
        }
    }

    print(app->out, "\n");
    print(app->out, (i64)lib.len);
    print(app->out, " games, ");
    print(app->out, (i64)current);
    print(app->out, " complete, ");
    print(app->out, (i64)nofolder);
    print(app->out, " without a folder\nfiles: ");
    print(app->out, (i64)counts[FILE_OK]);
    print(app->out, " ok, ");
    print(app->out, (i64)counts[FILE_MISSING]);
    print(app->out, " missing, ");
    print(app->out, (i64)counts[FILE_SIZE]);
    print(app->out, " wrong size, ");
    print(app->out, (i64)counts[FILE_PARTIAL]);
    print(app->out, " partial, ");
    print(app->out, (i64)counts[FILE_UNKNOWN]);
    print(app->out, " unresolved; ");
    printsize(app->out, needbytes);
    print(app->out, " to fetch\n");
    print(app->out, (i64)nold);
    print(app->out, " older installer files (");
    printsize(app->out, oldbytes);
    print(app->out, "), ");
    print(app->out, (i64)stray);
    print(app->out, " stray folders\n");
    return 0;
}

static i32 app_main(Os *os, Arena a, Slice<Str> args)
{
    App app = {};
    app.os      = os;
    app.out     = newout(&a, os, 1);
    app.err     = newout(&a, os, 2);
    app.datadir = os_datadir(os, &a);
    if (!app.datadir.len) {
        print(app.err, "magog: no place for its data (LOCALAPPDATA unset)\n");
        flush(app.err);
        return 1;
    }

    i32  r   = 1;
    Str  cmd = args.len>1 ? args[1] : Str{};
    Opts o   = parseopts(&a, app.err, args);
    if (!o.ok) {
        // already reported
    } else if (cmd == "login") {
        r = cmdlogin(&app, a, args);
    } else if (cmd == "get") {
        r = cmdget(&app, a, args);
    } else if (cmd == "sync") {
        r = cmdsync(&app, a, &o);
    } else if (cmd == "scan") {
        r = cmdscan(&app, a, &o);
    } else {
        usage(app.err);
    }

    flush(app.out);
    flush(app.err);
    return app.out->err ? 1 : r;
}
