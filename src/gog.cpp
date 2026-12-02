// GOG: URLs, sign-in, cached API requests, and resolving downloads
// This is free and unencumbered software released into the public domain.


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

// May this URL see the bearer token? Only GOG's two API hosts, spelled
// exactly, with nothing (port, user info, fragment) between the host and
// the path. CDN hosts never get it.
static b32 goghost(Str url)
{
    return startswith(url, "https://embed.gog.com/") ||
           startswith(url, "https://api.gog.com/");
}


// GOG authentication
//
// GOG issues no credentials to third parties, so like every other tool
// magog signs in as the Galaxy client. That client may only redirect to
// a page on embed.gog.com, never to a local listener, so the user copies
// that page's address once signed in, and magog takes the code from the
// clipboard (or from the command line).

// Whole responses

struct HttpResp {
    Str headers;   // raw "Name: value\r\n" lines
    Str location;  // redirects are never followed, only reported
    Str body;
    Str err;       // null on success, including non-2xx statuses
    i32 status;
    i32 kind;      // HTTP_*
};

struct FetchSink {
    Arena    *a;
    HttpResp *r;
    Buf       body;
    iz        max;
    b32       big;
};

static b32 fetchhead(void *ctx, HttpHead h)
{
    FetchSink *s = (FetchSink *)ctx;
    s->r->status   = h.status;
    s->r->headers  = clone(s->a, h.headers);
    s->r->location = clone(s->a, h.location);
    s->body        = Buf(s->a, 0);
    return 1;
}

static b32 fetchbody(void *ctx, Str data)
{
    FetchSink *s = (FetchSink *)ctx;
    if (data.len > s->max-s->body.len) {
        s->big = 1;
        return 0;
    }
    // Grow in place, doubling while that fits, so a large body fails as
    // too large rather than running the arena out
    iz need = data.len - (s->body.cap - s->body.len);
    if (need > 0) {
        assert(s->body.data+s->body.cap == (u8 *)s->a->beg);
        iz room = s->a->end - s->a->beg;
        iz grow = s->body.cap>need ? s->body.cap : need;
        if (need > room) {
            s->big = 1;
            return 0;
        }
        allocbytes(s->a, grow<=room ? grow : need);
        s->body.cap += grow<=room ? grow : need;
    }
    print(&s->body, data);
    return 1;
}

// A request with the whole response in the arena, at most max bytes of
// body. The body is never null after a response, even when empty.
static HttpResp fetch(Os *os, Arena *a, HttpReq req, iz max, Cancel *c)
{
    HttpResp  r = {};
    FetchSink s = {};
    s.a   = a;
    s.r   = &r;
    s.max = max;
    HttpSink sink = {fetchhead, fetchbody, &s};
    // The platform's scratch is the far half, apart from the response,
    // which grows in place. A region-backed arena commits room for both
    // first, then may not grow while it is split.
    Region *region = a->region;
    if (region) {
        iz m    = max<region->cap ? max : region->cap;
        iz want = a->beg - region->base + 2*m + (2<<20);
        want = want<region->cap && want>0 ? want : region->cap;
        os_commit(region, want);  // on failure, less room: "too large"
        a->end = region->base + region->committed;
    }
    byte *end     = a->end;
    iz    half    = (end - a->beg) / 2;
    Arena scratch = {end-half, end};
    a->end    = end - half;
    a->region = 0;
    HttpResult h = os_http(os, scratch, req, &sink, c);
    a->end    = end;
    a->region = region;
    r.kind = h.err;
    r.err  = s.big ? Str{"response too large"} : h.msg;
    r.body = finish(&s.body);
    if (!r.body.data && !h.err) {
        r.body.data = (u8 *)a->beg;
    }
    return r;
}


static Str const CLIENT_ID     = "46899977096215655";
static Str const CLIENT_SECRET =
    "9d85c43b1482497dbbce61f6e4aa173a433796eeae2ca8c5f6129f2dc4de46d9";
static Str const REDIRECT_URI  = "https://embed.gog.com/on_login_success?origin=client";
static Str const AUTH_URL      =
    "https://auth.gog.com/auth?client_id=46899977096215655"
    "&redirect_uri=https%3A%2F%2Fembed.gog.com%2Fon_login_success%3Forigin%3Dclient"
    "&response_type=code&layout=client2";

// The login code from the address of the page GOG redirects to after a
// successful sign-in, or null if the text isn't one. Real codes are a
// few hundred bytes, so a longer one is refused (it must fit a job).
static Str logincode(Arena *a, Str text)
{
    enum { CODE_MAX = 1024 };
    text = trim(text);
    if (!startswith(text, "https://embed.gog.com/on_login_success") &&
        !startswith(text, "https://www.gog.com/on_login_success")) {
        return {};
    }
    Str code = queryparam(text, "code");
    if (!code.len || code.len>CODE_MAX) {
        return {};
    }
    return urldecode(a, code, 1);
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
    rel       = rel<0 ? 0 : rel>366*86400 ? 366*86400 : rel;  // untrusted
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
// (grant "refresh_token") for a new token, without saving it. On failure
// the token is empty and err says why; revoked is set when GOG refuses
// the grant itself (invalid_grant), which no retry will change.
struct TokenResult {
    Token t;
    Str   err;
    b32   revoked;
};

static TokenResult tokenrequest(App *app, Arena *perm, Str grant, Str value)
{
    TokenResult res = {};
    Arena       scratch = *perm;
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
    perm->beg    = scratch.beg;  // the URL outlives the request
    HttpResp r = fetch(app->os, perm, req, 1<<16, 0);
    __atomic_fetch_add(&app->requests, 1, __ATOMIC_RELAXED);
    if (r.err.data) {
        res.err = concat(perm, "token request failed: ", r.err);
        return res;
    } else if (r.status != 200) {
        Str e = jsonstr(jsonget(jsonparse(perm, r.body).root, "error"));
        res.revoked = e == "invalid_grant";
        Buf b(perm);
        print(&b, "token request failed: HTTP status ");
        print(&b, (i64)r.status);
        if (e.len && safename(e)) {
            print(&b, " (");
            print(&b, e);
            print(&b, ")");
        }
        res.err = finish(&b);
        return res;
    }

    Token t = parsetoken(perm, r.body, os_time(app->os));
    if (!t.access.len || !t.refresh.len) {
        res.err = "token response lacks a token";
        return res;
    }
    res.t = t;
    return res;
}

// The token as of now, copied into a, for a request on any thread.
static Token tokennow(App *app, Arena *a)
{
    os_lock(&app->tokenlock);
    Token t = app->token;
    t.access  = clone(a, t.access);
    t.refresh = clone(a, t.refresh);
    t.userid  = clone(a, t.userid);
    os_unlock(&app->tokenlock);
    return t;
}

// Make t the token every thread uses from now on. A token too long to
// be one (each string at most 4 KiB) is taken as none.
static void tokenadopt(App *app, Token t)
{
    if (t.access.len>4096 || t.refresh.len>4096 || t.userid.len>4096) {
        t = {};
    }
    os_lock(&app->tokenlock);
    Arena *m = &app->tokenmem;
    m->beg = app->tokenbase;  // nothing outside the lock refers to it
    t.access  = clone(m, t.access);
    t.refresh = clone(m, t.refresh);
    t.userid  = clone(m, t.userid);
    app->token = t;
    os_unlock(&app->tokenlock);
}

enum : i64 {
    TOKEN_MARGIN = 5*60*1000,  // renew when this little is left
};

// Write token.json, retrying briefly, as a reader may have it open.
static b32 tokenwrite(App *app, Arena scratch, Str data)
{
    Str path = tokenpath(app, &scratch);
    for (i32 i = 0; i < 20; i++) {
        if (i) os_sleep(app->os, 50);
        if (savefile(app, scratch, path, data)) return 1;
    }
    return 0;
}

// Save a token that GOG just issued: the refresh token it replaced may
// no longer work, so this one must not be lost. Call under renewlock.
static b32 tokensave(App *app, Arena scratch, Token t)
{
    Str data = rendertoken(&scratch, t);
    b32 ok   = tokenwrite(app, scratch, data);
    app->unsaved = !ok;
    return ok;
}

// Renew the token, once for everyone. Threads of this process take turns,
// and one that finds the token already changed from the one that failed
// (seen) takes that. Then, under token.lock, it takes whatever token.json
// holds now if that isn't seen and is fresh, since another process just
// renewed it; otherwise it refreshes with the file's own refresh token
// (never one in memory, which may be stale) and saves the result before
// letting go of the lock. An older token is never written over a newer
// one, as every writer holds the lock and reads first. A token.json
// without a token signs this process out. The exception is a token this
// process got but couldn't save: while it is newer than the file's (and
// the file has one), it is saved again, and refreshed in its place. Returns null on success,
// else why not. c, if given, stops the wait for the lock, never a refresh.
static Str tokenrenew(App *app, Arena scratch, Str seen, Cancel *c)
{
    os_lock(&app->renewlock);
    i64   now = os_time(app->os);
    Token cur = tokennow(app, &scratch);
    if (seen.data && cur.access.len && cur.access!=seen && cur.expires-now>TOKEN_MARGIN) {
        os_unlock(&app->renewlock);
        return {};
    }
    if (c) {
        // Stopped while waiting behind another's refresh: none of its own
        os_lock(&c->lock);
        b32 stop = c->stop;
        os_unlock(&c->lock);
        if (stop) {
            os_unlock(&app->renewlock);
            return "cancelled";
        }
    }

    iz lock = tokenlock(app, scratch, c);
    if (lock == -1) {
        os_unlock(&app->renewlock);
        return "could not take token.lock";
    }
    Str   path = tokenpath(app, &scratch);
    Str   src  = os_read(app->os, &scratch, path, 1<<16);
    Token t    = parsetoken(&scratch, src, now);
    Str   err  = {};
    b32   have = src.data && t.access.len && t.refresh.len;
    if (app->unsaved) {
        if (cur.access.len && have && cur.expires>t.expires) {
            // The file's refresh token was spent on ours
            tokensave(app, scratch, cur);
            t   = cur;
            src = rendertoken(&scratch, cur);  // what to set aside, if it comes to that
        } else {
            // Another process saved a newer one, or signed out
            app->unsaved = 0;
        }
    }
    if (!have) {
        Token none = {};
        tokenadopt(app, none);
        err = "not signed in, run: magog login";
    } else if (t.access!=seen && t.expires-now>TOKEN_MARGIN) {
        tokenadopt(app, t);
    } else {
        TokenResult r = tokenrequest(app, &scratch, "refresh_token", t.refresh);
        if (r.revoked) {
            // Set aside, never lost: GOG no longer takes it
            Buf b(&scratch);
            print(&b, app->tokendir);
            print(&b, "/token-revoked-");
            print(&b, now);
            print(&b, ".json");
            Token none = {};
            tokenadopt(app, none);
            app->unsaved = 0;
            err = "GOG ended the session, run: magog login";
            Str aside = finish(&b);
            if (!src.data || !savefile(app, scratch, aside, src)) {
                err = "GOG ended the session, and token.json could not be set aside";
            } else if (!tokenwrite(app, scratch, "{}\n")) {
                err = "GOG ended the session, and token.json could not be cleared";
            }
        } else if (!r.t.access.len) {
            err = r.err;  // perhaps only for now: token.json is untouched
        } else {
            tokenadopt(app, r.t);  // in use even if it can't be saved
            if (!tokensave(app, scratch, r.t)) {
                err = "could not save the token";
            }
        }
    }
    os_fclose(app->os, lock);
    os_unlock(&app->renewlock);
    return err;
}

// Sign in with a login code, under token.lock like any renewal.
static Str tokenlogin(App *app, Arena scratch, Str code)
{
    os_lock(&app->renewlock);
    iz lock = tokenlock(app, scratch, 0);
    if (lock == -1) {
        os_unlock(&app->renewlock);
        return "could not take token.lock";
    }
    Str         err = {};
    TokenResult r   = tokenrequest(app, &scratch, "authorization_code", code);
    if (!r.t.access.len) {
        err = r.err;
    } else {
        tokenadopt(app, r.t);
        if (!tokensave(app, scratch, r.t)) {
            err = "could not save the token";
        }
    }
    os_fclose(app->os, lock);
    os_unlock(&app->renewlock);
    return err;
}

// Load the saved token. With renew, renew it now if it's about to
// expire, and report a missing one; requests renew it again as needed.
// 0 if there is none or it can't be renewed.
static b32 loadtoken(App *app, Arena *perm, b32 renew)
{
    Str path = tokenpath(app, perm);
    Str src  = os_read(app->os, perm, path, 1<<16);
    i64 now  = os_time(app->os);
    Token t  = parsetoken(perm, src, now);
    if (!src.data || !t.access.len) {
        if (renew) print(app->err, "magog: not signed in, run: magog login\n");
        return 0;
    }
    tokenadopt(app, t);
    if (renew && t.expires-now<TOKEN_MARGIN) {
        Str err = tokenrenew(app, *perm, t.access, 0);
        if (err.data && app->unsaved) {
            // Renewed, so usable: tokenflush tries the save again at exit
            print(app->err, "magog: could not save the renewed token, will retry\n");
        } else if (err.data) {
            print(app->err, "magog: could not renew the session: ");
            print(app->err, err);
            putbyte(app->err, '\n');
            return 0;
        }
    }
    return 1;
}

// Before exit: save a token renewed earlier that couldn't be saved then,
// if token.json still holds an older one. 0 if it is still unsaved.
static b32 tokenflush(App *app, Arena scratch)
{
    os_lock(&app->renewlock);
    if (!app->unsaved) {
        os_unlock(&app->renewlock);
        return 1;
    }
    iz lock = tokenlock(app, scratch, 0);
    if (lock != -1) {
        Token cur = tokennow(app, &scratch);
        Str   src = os_read(app->os, &scratch, tokenpath(app, &scratch), 1<<16);
        Token t   = parsetoken(&scratch, src, os_time(app->os));
        if (cur.access.len && t.access.len && t.refresh.len && cur.expires>t.expires) {
            tokensave(app, scratch, cur);
        } else {
            app->unsaved = 0;
        }
        os_fclose(app->os, lock);
    }
    b32 ok = !app->unsaved;
    os_unlock(&app->renewlock);
    return ok;
}


// Cached API requests
//
// Each response body is saved under cache/ named after its URL. A cached
// response younger than maxage is used without asking GOG; an older one
// is still used when GOG can't be reached.

enum : i64 {
    MINUTE = 60*1000,
    HOUR   = 60*MINUTE,
    MAXAGE  = 24*HOUR,    // before a game's details are fetched again
    LISTAGE = 5*MINUTE,   // the listing: a game just claimed shows next sync
};

// An authorized GET to embed.gog.com or api.gog.com, from any thread.
// Unless norenew, the token is renewed first when about to expire, and
// once more on a 401.
static HttpResp gogget(App *app, Arena *perm, Str url, iz maxbytes, Cancel *c)
{
    if (!goghost(url)) {
        HttpResp r = {};
        r.err = "refusing to send the token outside gog.com";
        return r;
    }
    HttpResp r = {};
    for (i32 attempt = 0; attempt < 2; attempt++) {
        Arena tmp = *perm;
        Token t   = tokennow(app, &tmp);
        if (!attempt && faultat(app->faults, "token")=="expire") {
            t.expires = 0;  // as if it ran out: renewed through the shared file
        }
        if (!app->norenew && t.access.len && t.expires-os_time(app->os)<TOKEN_MARGIN) {
            tokenrenew(app, tmp, t.access, c);
            t = tokennow(app, &tmp);
        }
        if (!t.access.len) {
            r = {};
            r.err = "not signed in";
            return r;
        }
        Buf h(&tmp);
        print(&h, "Authorization: Bearer ");
        print(&h, t.access);
        print(&h, "\r\n");
        HttpReq req  = {};
        req.method   = "GET";
        req.url      = url;
        req.headers  = finish(&h);
        // The response goes past the token and headers, which the retry
        // below still compares and renews with
        perm->beg = tmp.beg;
        perm->end = tmp.end>perm->end ? tmp.end : perm->end;
        __atomic_fetch_add(&app->requests, 1, __ATOMIC_RELAXED);
        r = fetch(app->os, perm, req, maxbytes, c);
        if (r.err.data || r.status!=401 || attempt || app->norenew) {
            return r;
        }
        // Retry with a new token, even one renewed but not saved, in
        // scratch past the response, which may yet be returned
        Arena past = *perm;
        tokenrenew(app, past, t.access, c);
        Token n = tokennow(app, &past);
        if (!n.access.len || n.access==t.access) {
            return r;
        }
    }
    return r;
}

enum : i64 {
    CACHE_ONLY = -1,      // a maxage: read the cache, never ask GOG
};

enum : iz {
    API_MAX = (iz)1<<23,  // bytes of one API response
};

// A cached API response. err explains a failure, or the stale copy used
// in its place, as "URL: why", with no newline.
struct Cached {
    Str body;   // null on failure
    Str err;
    i64 mtime;  // of the body: when GOG sent it
    i32 status; // GOG's HTTP status when it failed, else 0
    b32 fresh;  // just fetched
};

// A GOG API response, a JSON object, from the cache when younger than
// maxage (always with CACHE_ONLY, never asking GOG), else from GOG, else
// a stale copy.
// Callable from any thread: it prints nothing.
static Cached cachedget(App *app, Arena *perm, Str url, i64 maxage, Cancel *c)
{
    Cached r    = {};
    Str    path = cachepath(app, perm, url);
    Stat   st   = os_stat(app->os, *perm, path);
    i64    now  = os_time(app->os);
    if (st.exists && (maxage==CACHE_ONLY || now-st.mtime<maxage)) {
        r.body  = os_read(app->os, perm, path, API_MAX);
        r.mtime = st.mtime;
        if (r.body.data || maxage==CACHE_ONLY) return r;
    } else if (maxage == CACHE_ONLY) {
        return r;
    }

    HttpResp h = gogget(app, perm, url, API_MAX, c);
    if (!h.err.data && h.status==200) {
        // Every API magog reads answers with an object: anything else (an
        // error page, a cut-off body) is a failure, and never cached
        Arena   t   = *perm;
        JsonDoc doc = jsonparse(&t, h.body);
        if (doc.root->type == JSON_OBJECT) {
            savefile(app, *perm, path, h.body);
            r.body  = h.body;
            r.mtime = now;
            r.fresh = 1;
            return r;
        }
        h.err = "not a JSON object";
    }

    r.status = h.err.data ? 0 : h.status;
    Buf b(perm);
    print(&b, url);
    print(&b, ": ");
    if (h.err.data) {
        print(&b, h.err);
    } else {
        print(&b, "HTTP status ");
        print(&b, (i64)h.status);
    }
    if (st.exists) {
        print(&b, " (using stale cache)");
    }
    r.err = finish(&b);
    if (st.exists) {
        r.body  = os_read(app->os, perm, path, API_MAX);
        r.mtime = st.mtime;
    }
    return r;
}

// One page of the owned products list, counting from 1.
static Str listingurl(Arena *a, i64 page)
{
    Buf u(a);
    print(&u, "https://embed.gog.com/account/getFilteredProducts"
              "?mediaType=1&sortBy=title&page=");
    print(&u, page);
    return finish(&u);
}

// A product in the catalog: for a DLC, links to the games it requires.
static Str v2gameurl(Arena *a, i64 id)
{
    Buf u(a);
    print(&u, "https://api.gog.com/v2/games/");
    print(&u, id);
    return finish(&u);
}

static Str detailsurl(Arena *a, i64 id)
{
    Buf u(a);
    print(&u, "https://embed.gog.com/account/gameDetails/");
    print(&u, id);
    print(&u, ".json");
    return finish(&u);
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

// An attribute of an element's start tag (the text between < and >),
// or null.
static Str tagattr(Arena *a, Str tag, Str name)
{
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

// An attribute of the first element of an XML document, or null.
static Str xmlattr(Arena *a, Str xml, Str name)
{
    return tagattr(a, cut(cut(xml, '<').tail, '>').head, name);
}

static b32 ishex32(Str s)
{
    if (s.len != 32) {
        return 0;
    }
    for (iz i = 0; i < s.len; i++) {
        u8 c = lowercase(s[i]);
        if (!digit(c) && (c<'a' || c>'f')) return 0;
    }
    return 1;
}


// Checksum XML
//
// <file name= available="1" notavailablemsg= md5= chunks= timestamp=
//       total_size=> then per chunk <chunk id= from= to= method="md5">
// with its MD5 as content, "to" inclusive, then </file>. Every chunk is
// 10 MiB except the last, and together they cover the file exactly.

enum : i64 {
    CHUNK_SIZE = 10<<20,
};

struct Chunk {
    i64 from;
    i64 to;    // inclusive
    Str md5;
};

struct Checksum {
    Str    name;
    Str    md5;
    Str    timestamp;  // when GOG built the file
    i64    size;
    Chunk *chunks;
    i32    nchunks;
    b32    offered;    // available="1"
    b32    valid;      // well formed, whether offered or not
    Str    err;        // null when valid and offered
};

static Checksum parsexml(Arena *a, Str xml)
{
    Checksum r = {};
    Str head = cut(cut(xml, '<').tail, '>').head;
    if (!startswith(head, "file ")) {
        r.err = "not a checksum XML";
        return r;
    }
    r.name      = tagattr(a, head, "name");
    r.md5       = tagattr(a, head, "md5");
    r.timestamp = tagattr(a, head, "timestamp");
    r.offered   = tagattr(a, head, "available") == "1";
    Int size    = parseint(tagattr(a, head, "total_size"));
    Int count   = parseint(tagattr(a, head, "chunks"));
    if (!r.name.len || !ishex32(r.md5) || !size.ok || size.val<0 ||
            !count.ok || count.val<0 || count.val>size.val/CHUNK_SIZE+2 ||
            count.val>xml.len/64) {  // each chunk takes more than 64 bytes
        r.err = "malformed checksum XML";
        return r;
    }
    r.size = size.val;
    if (!endswith(trimright(xml), "</file>")) {
        r.err = "truncated checksum XML";
        return r;
    }

    r.chunks = alloc<Chunk>(a, count.val);
    i64 next = 0;
    Str rest = cut(cut(xml, '>').tail, '<').tail;  // after <file ...>
    for (; startswith(rest, "chunk "); rest = cut(rest, '<').tail) {
        Cut tag = cut(rest, '>');
        Cut end = cut(tag.tail, '<');
        if (r.nchunks == count.val) {
            r.err = "more chunks than the checksum XML says";
            return r;
        }
        Int id   = parseint(tagattr(a, tag.head, "id"));
        Int from = parseint(tagattr(a, tag.head, "from"));
        Int to   = parseint(tagattr(a, tag.head, "to"));
        Str md5  = trim(end.head);
        if (!id.ok || id.val!=r.nchunks || !from.ok || !to.ok ||
                tagattr(a, tag.head, "method")!="md5" || !ishex32(md5) ||
                !startswith(end.tail, "/chunk>")) {
            r.err = "malformed chunk in checksum XML";
            return r;
        }
        if (from.val!=next || to.val<from.val || to.val>=r.size) {
            r.err = "chunks in checksum XML don't cover the file";
            return r;
        }
        Chunk *c = r.chunks + r.nchunks++;
        c->from = from.val;
        c->to   = to.val;
        c->md5  = md5;
        next    = to.val + 1;
        rest    = end.tail;
    }
    if (r.nchunks!=count.val || next!=r.size) {
        r.err = "chunks in checksum XML don't cover the file";
        return r;
    }
    for (i32 i = 0; i+1 < r.nchunks; i++) {
        if (r.chunks[i].to-r.chunks[i].from+1 != CHUNK_SIZE) {
            r.err = "unexpected chunk size in checksum XML";
            return r;
        }
    }
    if (r.nchunks && r.chunks[r.nchunks-1].to-r.chunks[r.nchunks-1].from+1 > CHUNK_SIZE) {
        r.err = "unexpected chunk size in checksum XML";
        return r;
    }
    r.valid = 1;
    if (!r.offered) {
        r.err = "GOG no longer offers this file";
    }
    return r;
}

// Keep a checksum XML by the MD5 of its file, never replacing one.
static void savexml(App *app, Arena scratch, Str md5, Str xml)
{
    Str path = xmlpath(app, &scratch, md5);
    if (!os_stat(app->os, scratch, path).exists) {
        savefile(app, scratch, path, xml);
    }
}

// Earlier versions kept the checksum XMLs under cache/files/, named after
// manualUrls and replaced on each resolve. Copy the valid ones into
// cache/xml/ once, leaving the originals.
static void importxmls(App *app, Arena scratch)
{
    Str done = concat(&scratch, app->datadir, "/cache/xml/imported");
    if (os_stat(app->os, scratch, done).exists) {
        return;
    }
    Str dir = concat(&scratch, app->datadir, "/cache/files");
    for (Dirent *e = os_list(app->os, &scratch, dir); e; e = e->next) {
        if (e->isdir || !endswith(e->name, ".xml")) {
            continue;
        }
        Arena    tmp = scratch;
        Str      xml = os_read(app->os, &tmp, join(&tmp, dir, e->name), 1<<22);
        Checksum c   = parsexml(&tmp, xml);
        if (xml.data && c.name.len && !c.err.data) {
            savexml(app, tmp, c.md5, xml);
        }
    }
    savefile(app, scratch, done, "");
}

// What resolving one manualUrl found.
struct Resolved {
    Str filename;
    Str md5;     // of the whole file, from the checksum XML
    i64 bytes;   // exact size, or -1 if unknown
    i32 chunks;  // in the checksum XML, of 10 MiB each
    Str built;   // the checksum XML's timestamp: when GOG built it
    Str err;     // why it could not be resolved
    b32 nameonly; // only the name is known: no size, MD5 or chunks
    b32 gone;     // GOG has no file to name (not ok): a 404, say
    b32 ok;
};

// One download to resolve, as GOG lists it.
struct ResolveJob {
    Str      url;      // manualUrl, relative to embed.gog.com
    Str      version;
    Str      size;     // as GOG states it
    b32      extra;
    b32      nameonly; // only its name: one request, no XML or HEAD
    Resolved r;
};

// The cached record of a download, if GOG still lists the same version
// and stated size.
static Resolved loadresolved(App *app, Arena *perm, Str url, Str version, Str size)
{
    Resolved r   = {};
    r.bytes      = -1;
    Str      src = os_read(app->os, perm, filecache(app, perm, url, ".json"), 1<<16);
    if (!src.data) {
        return r;
    }
    Json *j = jsonparse(perm, src).root;
    if (jsonstr(jsonget(j, "url")) != url) {
        return r;  // another manualUrl with the same cache file name
    }
    if (jsonstr(jsonget(j, "version"))!=version ||
            jsonstr(jsonget(j, "size"))!=size) {
        return r;  // GOG changed the file since
    }
    if (jsonbool(jsonget(j, "gone"), 0)) {
        r.gone = 1;
        r.err  = jsonstr(jsonget(j, "err"));
        return r;
    }
    r.nameonly = jsonbool(jsonget(j, "nameonly"), 0);
    r.filename = jsonstr(jsonget(j, "filename"));
    r.bytes    = jsonint(jsonget(j, "bytes"), -1);
    r.md5      = jsonstr(jsonget(j, "md5"));
    r.chunks   = (i32)jsonint(jsonget(j, "chunks"), 0);
    r.built    = jsonstr(jsonget(j, "built"));  // older records lack it
    r.ok       = safename(r.filename);
    return r;
}

static void saveresolved(App *app, Arena scratch, ResolveJob *job)
{
    Buf     b(&scratch);
    JsonOut w = {&b};
    putobject(&w);
    putstrkey(&w, "url",      job->url);
    putstrkey(&w, "version",  job->version);
    putstrkey(&w, "size",     job->size);
    if (job->r.gone) {
        putkey(&w, "gone");
        putbool(&w, 1);
        putstrkey(&w, "err", job->r.err);
    } else {
        putstrkey(&w, "filename", job->r.filename);
        putintkey(&w, "bytes",    job->r.bytes);
        putstrkey(&w, "md5",      job->r.md5);
        putintkey(&w, "chunks",   job->r.chunks);
        if (job->r.built.len) {
            putstrkey(&w, "built", job->r.built);
        }
        if (job->r.nameonly) {
            putkey(&w, "nameonly");
            putbool(&w, 1);
        }
    }
    putend(&w);
    putbyte(&b, '\n');
    Str path = filecache(app, &scratch, job->url, ".json");
    savefile(app, scratch, path, finish(&b));
}

// A full resolve that failed after the CDN named the file still names
// it for the name index: a name-only record, unless a record stands.
static void keepname(App *app, Arena scratch, ResolveJob *job, Resolved prev)
{
    if (prev.ok) {
        return;
    }
    ResolveJob k = *job;
    k.r          = {};
    k.r.filename = job->r.filename;
    k.r.bytes    = -1;
    k.r.nameonly = 1;
    k.r.ok       = 1;
    saveresolved(app, scratch, &k);
}

// Resolve one download, from the cache or the network. Results go in
// perm; errors are recorded in job->r.err. A name-only job never
// replaces a full record, and takes a recorded "gone" as its answer.
static void resolve(App *app, Arena *perm, Arena scratch, ResolveJob *job, b32 force, Cancel *cancel)
{
    Resolved prev = loadresolved(app, perm, job->url, job->version, job->size);
    if (job->nameonly && (prev.ok || (prev.gone && !force))) {
        job->r = prev;
        return;
    } else if (!force && prev.ok && !prev.nameonly) {
        job->r = prev;
        return;
    }

    Resolved *d = &job->r;
    *d       = {};
    d->bytes = -1;
    if (!startswith(job->url, "/") || startswith(job->url, "//")) {
        d->err = "unexpected manualUrl";
        return;
    }
    Str      url = concat(&scratch, "https://embed.gog.com", job->url);
    HttpResp r   = gogget(app, &scratch, url, 1<<16, cancel);
    if (!r.err.data && (r.status==403 || r.status==404 || r.status==410)) {
        // Definitive: GOG has no file here, or refuses this one, so
        // there is no name to know
        d->gone = 1;
        d->err  = r.status==403 ? Str{"GOG refuses this download (HTTP 403)"} :
                  r.status==404 ? Str{"GOG has no file here (HTTP 404)"}
                                : Str{"GOG has no file here (HTTP 410)"};
        saveresolved(app, scratch, job);
        return;
    } else if (r.err.data || r.status/100!=3 || !r.location.len) {
        if (r.err.data) {
            d->err = clone(perm, r.err);
        } else {
            Buf e(perm);
            print(&e, "no redirect to the CDN (HTTP ");
            print(&e, (i64)r.status);
            print(&e, ")");
            d->err = finish(&e);
        }
        return;
    }
    Str cdn = r.location;
    d->filename = urldecode(perm, urlbasename(cdn), 0);
    d->bytes    = -1;
    if (!safename(d->filename)) {
        d->filename = {};
        d->gone     = 1;
        d->err      = "the CDN gave an unusable file name";
        saveresolved(app, scratch, job);
        return;
    } else if (job->nameonly) {
        d->nameonly = 1;
        d->ok       = 1;
        saveresolved(app, scratch, job);
        return;
    }

    if (!job->extra) {
        HttpReq req  = {};
        req.method   = "GET";
        req.url      = concat(&scratch, cdn, ".xml");
        __atomic_fetch_add(&app->requests, 1, __ATOMIC_RELAXED);
        HttpResp x = fetch(app->os, &scratch, req, 1<<22, cancel);
        if (!x.err.data && x.status==200) {
            Checksum c = parsexml(&scratch, x.body);
            if (c.err.data) {
                d->err = c.err;
                keepname(app, scratch, job, prev);
                return;
            } else if (c.name != d->filename) {
                d->err = "the checksum XML names another file";
                keepname(app, scratch, job, prev);
                return;
            }
            d->bytes  = c.size;
            d->chunks = c.nchunks;
            d->md5    = clone(perm, c.md5);
            d->built  = clone(perm, c.timestamp);
            savexml(app, scratch, c.md5, x.body);
        } else if (x.err.data || x.status!=404) {
            // Only a 404 means GOG has no XML for it; anything else is
            // worth trying again later, so nothing is cached
            Buf e(perm);
            print(&e, "checksum XML: ");
            if (x.err.data) {
                print(&e, x.err);
            } else {
                print(&e, "HTTP status ");
                print(&e, (i64)x.status);
            }
            d->err = finish(&e);
            keepname(app, scratch, job, prev);
            return;
        }
    }

    if (d->bytes < 0) {
        HttpReq req  = {};
        req.method   = "HEAD";
        req.url      = cdn;
        req.raw      = 1;
        __atomic_fetch_add(&app->requests, 1, __ATOMIC_RELAXED);
        HttpResp h = fetch(app->os, &scratch, req, 1<<16, cancel);
        if (!h.err.data && h.status==200) {
            Int n = parseint(header(h.headers, "Content-Length"));
            d->bytes = n.ok ? n.val : -1;
        } else if (h.kind == HTTP_ECANCEL) {
            d->err = "stopped";
            return;
        }
        // A size known before isn't forgotten over a failed HEAD
        if (d->bytes<0 && prev.ok && prev.bytes>=0 && prev.filename==d->filename) {
            d->bytes = prev.bytes;
        }
    }

    d->ok = 1;
    saveresolved(app, scratch, job);
}

// Downloads: a file's signed CDN address, its checksum XML, and how to
// read the CDN's answers

// "bytes A-B/T" from a Content-Range header.
struct ContentRange {
    i64 beg;
    i64 end;    // inclusive
    i64 total;
    b32 ok;
};

static ContentRange parserange(Str v)
{
    ContentRange r = {};
    v = trim(v);
    if (!startswith(v, "bytes ")) {
        return r;
    }
    Cut a = cut(cuthead(v, 6), '-');
    Cut b = cut(a.tail, '/');
    Int beg   = parseint(a.head);
    Int end   = parseint(b.head);
    Int total = parseint(b.tail);
    r.ok    = a.ok && b.ok && beg.ok && end.ok && total.ok &&
              beg.val>=0 && end.val>=beg.val && total.val>end.val;
    r.beg   = beg.val;
    r.end   = end.val;
    r.total = total.val;
    return r;
}

// An HTTP date ("Sun, 06 Nov 1994 08:49:37 GMT") in epoch ms, or -1.
static i64 parsehttpdate(Str v)
{
    static char const months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    v = trim(v);
    Cut c = cut(v, ',');
    if (!c.ok) return -1;
    Str f[5] = {};
    Cut w = {{}, trim(c.tail), 1};
    for (i32 i = 0; i < 5; i++) {
        w = cut(trim(w.tail), ' ');
        f[i] = w.head;
    }
    Int day  = parseint(f[0]);
    Int year = parseint(f[2]);
    i32 mon  = 0;
    for (i32 m = 0; m < 12; m++) {
        mon = f[1]==Str{(u8 *)months+3*m, 3} ? m+1 : mon;
    }
    Cut hh = cut(f[3], ':');
    Cut mm = cut(hh.tail, ':');
    Int h  = parseint(hh.head);
    Int mi = parseint(mm.head);
    Int se = parseint(mm.tail);
    if (!day.ok || !year.ok || !mon || !h.ok || !mi.ok || !se.ok || f[4]!="GMT" ||
            day.val<1 || day.val>31 || year.val<1970 || year.val>9999 ||
            h.val<0 || h.val>23 || mi.val<0 || mi.val>59 || se.val<0 || se.val>60) {
        return -1;
    }
    i64 days = epochdays(year.val, mon, day.val);
    return ((days*24 + h.val)*60 + mi.val)*60000 + se.val*1000;
}

// How long a Retry-After header says to wait, in ms, or -1 if it can't
// be read: delta seconds, or an HTTP date relative to now.
static i64 retryafter(Str v, i64 now)
{
    Int n = parseint(trim(v));
    if (n.ok) {
        return n.val<0 ? -1 : n.val>86400 ? 86400*1000 : n.val*1000;
    }
    i64 at = parsehttpdate(v);
    return at<0 ? -1 : at>now ? at-now : 0;
}

// What identifies this version of a file at the CDN: its ETag, else its
// Last-Modified, else null.
static Str validator(Str headers)
{
    Str e = header(headers, "ETag");
    return e.len ? e : header(headers, "Last-Modified");
}

// How a failed request is handled.
enum : i32 {
    FAIL_NONE,       // it didn't fail
    FAIL_RETRY,      // transient: back off and try again
    FAIL_RESOLVE,    // the signed address expired: resolve it again
    FAIL_GONE,       // GOG no longer offers it
    FAIL_RANGE,      // 416: the file isn't what it was
    FAIL_HOLD,       // 429: wait as told
    FAIL_FATAL,      // trying again won't help
    FAIL_STOP,       // stopped by magog
};

static i32 httpclass(i32 status, i32 kind)
{
    switch (kind) {
    case HTTP_OK:       break;
    case HTTP_ECANCEL:  return FAIL_STOP;
    case HTTP_ETRUST:   return FAIL_FATAL;
    case HTTP_ECONNECT:
    case HTTP_EIO:      return FAIL_RETRY;
    default:            return FAIL_FATAL;
    }
    if (status/100==2 || status/100==3) {
        return FAIL_NONE;
    } else if (status==401 || status==403 || status==410) {
        return FAIL_RESOLVE;
    } else if (status == 404) {
        return FAIL_GONE;
    } else if (status == 416) {
        return FAIL_RANGE;
    } else if (status == 429) {
        return FAIL_HOLD;
    } else if (status==408 || status/100==5) {
        return FAIL_RETRY;
    }
    return FAIL_FATAL;
}

// A kept checksum XML, by the whole file's MD5.
static Checksum loadxml(App *app, Arena *perm, Str md5)
{
    Checksum c = {};
    if (!ishex32(md5)) {
        c.err = "no checksum XML";
        return c;
    }
    Str xml = os_read(app->os, perm, xmlpath(app, perm, md5), 1<<22);
    if (!xml.data) {
        c.err = "no checksum XML";
        return c;
    }
    c = parsexml(perm, xml);
    if (!c.err.data && !equalfold(c.md5, md5)) {
        c.err = "the checksum XML is for another file";
    }
    return c;
}

// A file's checksum XML beside it: ".xml" at the end of the path,
// before any query, so a signature in the query stays whole.
static Str xmlurl(Arena *a, Str url)
{
    iz i = 0;
    for (; i<url.len && url[i]!='?' && url[i]!='#'; i++) {}
    return concat(a, concat(a, takehead(url, i), ".xml"), cuthead(url, i));
}

// What the CDN says about a file just before downloading it.
struct Cdn {
    Str      url;        // signed: kept in the job's arena, never written
    Checksum xml;        // when hasxml
    b32      hasxml;
    i64      total;      // from HEAD's Content-Length, -1 if unknown
    Str      validator;  // from HEAD
    i32      status;     // of the step that failed
    i32      fail;       // FAIL_*
    Str      err;
    b32      ok;
};

static Cdn cdnfail(Cdn r, i32 status, i32 kind, Str err)
{
    r.status = status;
    r.fail   = httpclass(status, kind);
    r.fail   = r.fail==FAIL_NONE ? FAIL_FATAL : r.fail;
    r.err    = err;
    return r;
}

// Resolve manualurl to its signed CDN address, which must name filename,
// and fetch its checksum XML: through embed.gog.com with the token, then
// at most 3 more https redirects without it. Results go in perm.
static Cdn cdnresolve(App *app, Arena *perm, Arena scratch, Str manualurl, Str filename, Cancel *c)
{
    Cdn r = {};
    r.total = -1;
    if (!startswith(manualurl, "/") || startswith(manualurl, "//")) {
        return cdnfail(r, 0, HTTP_EINVALID, "unexpected manualUrl");
    }
    Str      url = concat(&scratch, "https://embed.gog.com", manualurl);
    HttpResp e   = gogget(app, &scratch, url, 1<<16, c);
    if (e.err.data) {
        return cdnfail(r, e.status, e.kind ? e.kind : HTTP_EINVALID, clone(perm, e.err));
    } else if (e.status == 401) {
        r = cdnfail(r, e.status, HTTP_OK, "GOG refused the sign-in: sign in again");
        r.fail = FAIL_FATAL;
        return r;
    } else if (e.status/100!=3 || !urlhost(e.location).len) {
        r = cdnfail(r, e.status, HTTP_OK, "no redirect to the CDN");
        r.fail = e.status/100==2 ? FAIL_FATAL : r.fail;
        return r;
    }

    // Further redirects, without the token
    Str cdn = e.location;
    for (i32 hop = 0;; hop++) {
        HttpReq req = {};
        req.method  = "HEAD";
        req.url     = cdn;
        req.raw     = 1;
        __atomic_fetch_add(&app->requests, 1, __ATOMIC_RELAXED);
        HttpResp h = fetch(app->os, &scratch, req, 1<<16, c);
        if (h.err.data) {
            return cdnfail(r, 0, h.kind, clone(perm, h.err));
        } else if (h.status/100 == 3) {
            if (hop==3 || !urlhost(h.location).len) {
                return cdnfail(r, h.status, HTTP_EINVALID, "too many redirects from the CDN");
            }
            cdn = h.location;
            continue;
        } else if (h.status != 200) {
            Buf b(perm);
            print(&b, "the CDN answered HTTP status ");
            print(&b, (i64)h.status);
            return cdnfail(r, h.status, HTTP_OK, finish(&b));
        }
        Int n = parseint(header(h.headers, "Content-Length"));
        r.total     = n.ok ? n.val : -1;
        r.validator = clone(perm, validator(h.headers));
        break;
    }
    if (urldecode(&scratch, urlbasename(cdn), 0) != filename) {
        return cdnfail(r, 0, HTTP_EINVALID, "the CDN names another file");
    }

    HttpReq req = {};
    req.method  = "GET";
    req.url     = xmlurl(&scratch, cdn);
    req.raw     = 1;
    __atomic_fetch_add(&app->requests, 1, __ATOMIC_RELAXED);
    HttpResp x = fetch(app->os, &scratch, req, 1<<22, c);
    if (!x.err.data && x.status==200) {
        Checksum k = parsexml(perm, clone(perm, x.body));
        if (!k.valid) {
            return cdnfail(r, 0, HTTP_EINVALID, k.err);
        } else if (k.name != filename) {
            return cdnfail(r, 0, HTTP_EINVALID, "the checksum XML names another file");
        }
        r.xml    = k;  // k.err set: no longer offered
        r.hasxml = 1;
        if (!k.err.data) {
            savexml(app, scratch, k.md5, x.body);
        }
    } else if (x.err.data || x.status!=404) {
        return cdnfail(r, x.status, x.err.data ? x.kind : HTTP_OK,
                       x.err.data ? clone(perm, x.err) : Str{"checksum XML unavailable"});
    }
    r.url = clone(perm, cdn);
    r.ok  = 1;
    return r;
}
