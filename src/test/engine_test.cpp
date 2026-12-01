// The engine with its workers stepped by hand: outcomes, stops, quit,
// snapshots; the token shared through token.json and token.lock; and
// magog sync over fake routes.

struct Tally {
    Task   t;
    Arena *perm;
    i32    n;
    i32    ok;
    i32    stopped;
    Str    lasterr;
};

static void tallydone(Task *t, JobDone *d)
{
    Tally *y = (Tally *)t;
    y->n++;
    y->ok      += d->out.ok;
    y->stopped += d->out.stopped;
    y->lasterr  = keep(y->perm, d->out.err);
    release(d->out.snap);
}

static Engine *testengine(App *app, Arena *, i32 net)
{
    i32 counts[POOL_COUNT] = {};
    counts[POOL_NET]  = net;
    counts[POOL_DISK] = 1;
    counts[POOL_AUX]  = 1;
    return newengine(app, counts, 0);
}

static JobSpec waitspec(i64 ms)
{
    JobSpec s = {};
    s.kind = JOB_WAIT;
    s.n[0] = ms;
    return s;
}

static void pumpall(Engine *e)
{
    while (enginepump(e, 0)) {}
}

// What a test hook does, at the given event once count reaches at.
struct HookPlan {
    Engine *e;
    u64     stop;     // stop this job
    i32     event;
    iz      at;       // a piece offset, or a count of sleeps
    i32     count;
    iz      lock;     // let go of this lock handle, unless -1
    Str     path;     // and write this file first
    Str     data;
};

static void testhook(Os *os, i32 event, iz arg)
{
    HookPlan *h = (HookPlan *)os->hookctx;
    if (event != h->event) {
        return;
    }
    b32 now = event==HOOK_PIECE ? arg>=h->at : ++h->count==h->at;
    if (!now) {
        return;
    }
    if (h->stop) {
        stopjob(h->e, h->stop, STOP_USER);
        h->stop = 0;
    }
    if (h->lock != -1) {
        vput(os, h->path, h->data);
        os_fclose(os, h->lock);
        h->lock = -1;
    }
}

static void test_engine(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    app->token.access  = "test";
    app->token.expires = I64MAX;

    {
        // Ten jobs on three workers
        Engine *e = testengine(app, &a, 3);
        Tally   y = {};
        y.perm = &a;
        addtask(e, &y.t, tallydone);
        for (i32 i = 0; i < 10; i++) {
            enqueue(e, &y.t, POOL_NET, waitspec(0));
        }
        pumpall(e);
        expect(t, "engine ran", istr(&a, y.n), "10");
        expect(t, "engine ok", istr(&a, y.ok), "10");
        expect(t, "engine pending", istr(&a, y.t.pending), "0");
        enginequit(e, a);
        expect(t, "engine regions freed", istr(&a, app->regions), "0");
        // All but the engine's own, which is kept for the process
        expect(t, "engine os regions", istr(&a, os->regions), "1");
    }

    {
        // A job stopped while queued never runs
        Engine *e = testengine(app, &a, 1);
        Tally   y = {};
        y.perm = &a;
        addtask(e, &y.t, tallydone);
        u64 id1 = enqueue(e, &y.t, POOL_NET, waitspec(0));
        u64 id2 = enqueue(e, &y.t, POOL_NET, waitspec(0));
        enqueue(e, &y.t, POOL_NET, waitspec(0));
        expect(t, "stop queued", istr(&a, stopjob(e, id2, STOP_USER)), "1");
        expect(t, "stop queued settled", istr(&a, y.n), "1");
        expect(t, "stop queued stopped", istr(&a, y.stopped), "1");
        pumpall(e);
        expect(t, "stop queued rest", istr(&a, y.n), "3");
        expect(t, "stop queued ok", istr(&a, y.ok), "2");
        expect(t, "stop finished", istr(&a, stopjob(e, id1, STOP_USER)), "0");
        enginequit(e, a);
        expect(t, "stop queued regions", istr(&a, app->regions), "0");
    }

    {
        // A stop that lands after its job ended can't reach the next
        Engine *e = testengine(app, &a, 1);
        Worker *w = e->pools[POOL_NET].workers;
        Tally   y = {};
        y.perm = &a;
        addtask(e, &y.t, tallydone);
        u64 ida = enqueue(e, &y.t, POOL_NET, waitspec(0));
        expect(t, "stale step", istr(&a, workerstep(w)), istr(&a, STEP_RAN));
        __atomic_store_n(&w->stopid, ida, __ATOMIC_RELEASE);
        os_cancel(os, &w->cancel);
        os_signal(&w->stop);
        enqueue(e, &y.t, POOL_NET, waitspec(1000));
        i64 before = os->now;
        workerstep(w);
        pumpall(e);
        expect(t, "stale stop ignored", istr(&a, y.ok), "2");
        expect(t, "stale stop slept", istr(&a, os->now-before), "1000");
        enginequit(e, a);
    }

    {
        // Stopped part way through a response
        Str url = "https://embed.gog.com/account/big";
        Buf body(&a);
        for (i32 i = 0; i < 100000; i++) putbyte(&body, 'x');
        vroute(os, "GET", url, 200, finish(&body));
        os->piece = 1000;
        Engine  *e = testengine(app, &a, 1);
        Tally    y = {};
        y.perm = &a;
        addtask(e, &y.t, tallydone);
        HookPlan h = {};
        h.lock  = -1;
        h.e     = e;
        h.event = HOOK_PIECE;
        h.at    = 4000;
        os->hook    = testhook;
        os->hookctx = &h;
        JobSpec s = {};
        s.kind = JOB_API;
        s.s[0] = url;
        h.stop = enqueue(e, &y.t, POOL_NET, s);
        pumpall(e);
        expect(t, "stop request", istr(&a, y.stopped), "1");
        expect(t, "stop request err", y.lasterr, "stopped");
        Str cache = cachepath(app, &a, url);
        expect(t, "stop request not cached", istr(&a, os_stat(os, a, cache).exists), "0");
        os->hook  = 0;
        os->piece = 0;
        os->routes = 0;
        enginequit(e, a);
    }

    {
        // Stopped while sleeping
        Engine  *e = testengine(app, &a, 1);
        Tally    y = {};
        y.perm = &a;
        addtask(e, &y.t, tallydone);
        HookPlan h = {};
        h.lock  = -1;
        h.e     = e;
        h.event = HOOK_SLEEP;
        h.at    = 1;
        os->hook    = testhook;
        os->hookctx = &h;
        i64 before = os->now;
        h.stop = enqueue(e, &y.t, POOL_NET, waitspec(10000));
        pumpall(e);
        expect(t, "stop sleep", istr(&a, y.stopped), "1");
        expect(t, "stop sleep early", istr(&a, os->now-before), "0");
        os->hook = 0;
        enginequit(e, a);
    }

    {
        // Quit with jobs queued that hold snapshots
        Engine *e = testengine(app, &a, 2);
        Tally   y = {};
        y.perm = &a;
        addtask(e, &y.t, tallydone);
        for (i32 i = 0; i < 5; i++) {
            Snapshot *b = newblob(app, "data");
            JobSpec   s = waitspec(0);
            s.ref = b;
            enqueue(e, &y.t, POOL_NET, s);
            release(b);
        }
        enginepump(e, 0);
        expect(t, "quit ran one", istr(&a, y.ok), "1");
        enginequit(e, a);
        expect(t, "quit outcomes", istr(&a, y.n), "5");
        expect(t, "quit stopped", istr(&a, y.stopped), "4");
        expect(t, "quit regions", istr(&a, app->regions), "0");
        b32 all = 1;
        for (i32 pi = 0; pi < POOL_COUNT; pi++) {
            all &= e->pools[pi].stopped == e->pools[pi].nworkers;
        }
        expect(t, "quit every worker", istr(&a, all), "1");
        expect(t, "quit refuses", istr(&a, enqueue(e, &y.t, POOL_NET, waitspec(0))), "0");
    }

    {
        // A scan holds its library, released in either order
        for (i32 order = 0; order < 2; order++) {
            Snapshot *l = newsnapshot(app, SNAP_LIBRARY, 1<<20);
            Snapshot *s = newsnapshot(app, SNAP_SCAN, 1<<20);
            s->base = retain(l);
            release(order ? s : l);
            expect(t, "snapshot one released", istr(&a, app->regions), order ? "1" : "2");
            release(order ? l : s);
            expect(t, "snapshot both released", istr(&a, app->regions), "0");
        }
    }

    {
        // One job at a time
        Engine *e = testengine(app, &a, 1);
        JobOut  o = runone(e, &a, POOL_AUX, waitspec(5));
        expect(t, "runone", istr(&a, o.ok), "1");
        enginequit(e, a);
    }

    // One engine per data folder
    iz l1 = enginelock(app, a);
    iz l2 = enginelock(app, a);
    expect(t, "engine.lock", istr(&a, l1!=-1), "1");
    expect(t, "engine.lock held", istr(&a, l2), "-1");
    os_fclose(os, l1);
}


static Str authurl(Arena *a, Str refresh)
{
    Buf u(a);
    print(&u, "https://auth.gog.com/token?client_id=");
    print(&u, CLIENT_ID);
    print(&u, "&client_secret=");
    print(&u, CLIENT_SECRET);
    print(&u, "&grant_type=refresh_token&refresh_token=");
    print(&u, urlencode(a, refresh));
    return finish(&u);
}

static Str tokenjson(Arena *a, Str access, Str refresh, i64 expires)
{
    Token k = {};
    k.access  = access;
    k.refresh = refresh;
    k.userid  = "u";
    k.expires = expires;
    return rendertoken(a, k);
}

static Token testtoken(Str access, Str refresh, i64 expires)
{
    Token k = {};
    k.access  = access;
    k.refresh = refresh;
    k.userid  = "u";
    k.expires = expires;
    return k;
}

static void test_token(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    vmkdir(os, "/data");
    Str path  = "/data/token.json";
    Str fresh = R"({"access_token":"new","refresh_token":"r2","expires_in":3600,"user_id":"u"})";

    // Another process renewed it: taken from token.json, with no request
    vput(os, path, tokenjson(&a, "newer", "r9", os->now+HOUR));
    tokenadopt(app, testtoken("old", "r1", os->now+1000));
    expect(t, "renew adopts", tokenrenew(app, a, "old", 0), "");
    expect(t, "renew adopts token", app->token.access, "newer");
    expect(t, "renew adopts no request", istr(&a, os->requests), "0");

    // About to expire: one refresh for every thread
    vput(os, path, tokenjson(&a, "old", "r1", os->now+1000));
    tokenadopt(app, testtoken("old", "r1", os->now+1000));
    VRoute *r = vroute(os, "GET", authurl(&a, "r1"), 200, fresh);
    expect(t, "renew refresh", tokenrenew(app, a, "old", 0), "");
    expect(t, "renew refresh token", app->token.access, "new");
    expect(t, "renew refresh saved",
           parsetoken(&a, os_read(os, &a, path, 1<<16), os->now).refresh, "r2");
    expect(t, "renew again", tokenrenew(app, a, "old", 0), "");
    expect(t, "renew once", istr(&a, r->hits), "1");

    // token.lock held by another process, which renews meanwhile
    vput(os, path, tokenjson(&a, "old", "r1", os->now+1000));
    tokenadopt(app, testtoken("old", "r1", os->now+1000));
    r->hits = 0;
    HookPlan h = {};
    h.event = HOOK_SLEEP;
    h.at    = 3;
    h.lock  = os_lockfile(os, a, "/data/token.lock");
    h.path  = path;
    h.data  = tokenjson(&a, "other", "r5", os->now+HOUR);
    os->hook    = testhook;
    os->hookctx = &h;
    expect(t, "renew waits", tokenrenew(app, a, "old", 0), "");
    expect(t, "renew waits token", app->token.access, "other");
    expect(t, "renew waits no request", istr(&a, r->hits), "0");
    os->hook = 0;

    // Never let go: gives up, and never refreshes without the lock
    tokenadopt(app, testtoken("other", "r5", os->now));
    iz  held   = os_lockfile(os, a, "/data/token.lock");
    i64 before = os->now;
    expect(t, "renew gives up", tokenrenew(app, a, "other", 0), "could not take token.lock");
    expect(t, "renew gave up late", istr(&a, os->now-before >= TOKEN_WAIT), "1");
    os_fclose(os, held);

    // GOG refuses the grant: set aside, signed out
    Str old = tokenjson(&a, "old", "r1", os->now+1000);
    vput(os, path, old);
    tokenadopt(app, testtoken("old", "r1", os->now+1000));
    os->routes = 0;
    vroute(os, "GET", authurl(&a, "r1"), 400, R"({"error":"invalid_grant"})");
    Buf aside(&a);
    print(&aside, "/data/token-revoked-");
    print(&aside, os->now);
    print(&aside, ".json");
    Str asidepath = finish(&aside);
    expect(t, "revoked", tokenrenew(app, a, "old", 0), "GOG ended the session, run: magog login");
    expect(t, "revoked blank", os_read(os, &a, path, 1<<16), "{}\n");
    expect(t, "revoked aside", os_read(os, &a, asidepath, 1<<16), old);
    expect(t, "revoked signed out", app->token.access, "");

    // A failure that may pass leaves token.json alone
    vput(os, path, old);
    tokenadopt(app, testtoken("old", "r1", os->now+1000));
    os->routes = 0;
    vroute(os, "GET", authurl(&a, "r1"), 503, "busy");
    expect(t, "renew 503", tokenrenew(app, a, "old", 0), "token request failed: HTTP status 503");
    expect(t, "renew 503 untouched", os_read(os, &a, path, 1<<16), old);
    expect(t, "renew 503 token", app->token.access, "old");

    // Signed out elsewhere: no request
    vput(os, path, "{}\n");
    i32 reqs = os->requests;
    expect(t, "renew signed out", tokenrenew(app, a, "old", 0), "not signed in, run: magog login");
    expect(t, "renew signed out no request", istr(&a, os->requests-reqs), "0");
    expect(t, "renew signed out token", app->token.access, "");

    // The save fails once after GOG answered: kept, and saved on a retry
    vput(os, path, old);
    tokenadopt(app, testtoken("old", "r1", os->now+1000));
    os->routes = 0;
    vroute(os, "GET", authurl(&a, "r1"), 200, fresh);
    os->failwrite = os->writes + 1;
    expect(t, "renew save retried", tokenrenew(app, a, "old", 0), "");
    expect(t, "renew save token", app->token.access, "new");
    expect(t, "renew save saved",
           parsetoken(&a, os_read(os, &a, path, 1<<16), os->now).refresh, "r2");
    os->failwrite = 0;

    // The save never works: the new token is used, and the next renewal
    // saves it, then refreshes with its refresh token, not the file's
    // spent one
    vput(os, path, old);
    tokenadopt(app, testtoken("old", "r1", os->now+1000));
    os->routes = 0;
    VRoute *r1 = vroute(os, "GET", authurl(&a, "r1"), 200, fresh);
    VRoute *r2 = vroute(os, "GET", authurl(&a, "r2"), 200,
        R"({"access_token":"new2","refresh_token":"r3","expires_in":3600,"user_id":"u"})");
    os->failwrite  = os->writes + 1;
    os->nfailwrite = 1000;
    expect(t, "unsaved", tokenrenew(app, a, "old", 0), "could not save the token");
    expect(t, "unsaved token", app->token.access, "new");
    expect(t, "unsaved file", os_read(os, &a, path, 1<<16), old);
    os->failwrite = os->nfailwrite = 0;
    expect(t, "unsaved renew", tokenrenew(app, a, "new", 0), "");
    expect(t, "unsaved renew token", app->token.access, "new2");
    expect(t, "unsaved renew grants", istr(&a, r1->hits*10 + r2->hits), "11");
    expect(t, "unsaved renew saved",
           parsetoken(&a, os_read(os, &a, path, 1<<16), os->now).refresh, "r3");
    expect(t, "unsaved cleared", istr(&a, app->unsaved), "0");

    // Unsaved, but another process saved a newer token since: that one
    vput(os, path, old);
    tokenadopt(app, testtoken("old", "r1", os->now+1000));
    os->routes = 0;
    vroute(os, "GET", authurl(&a, "r1"), 200, fresh);
    os->failwrite  = os->writes + 1;
    os->nfailwrite = 1000;
    expect(t, "unsaved again", tokenrenew(app, a, "old", 0), "could not save the token");
    os->failwrite = os->nfailwrite = 0;
    vput(os, path, tokenjson(&a, "theirs", "r7", os->now+2*HOUR));
    expect(t, "unsaved theirs", tokenrenew(app, a, "new", 0), "");
    expect(t, "unsaved theirs token", app->token.access, "theirs");
    expect(t, "unsaved theirs cleared", istr(&a, app->unsaved), "0");

    // A 401 after a renewal that couldn't be saved: retried anyway
    vput(os, path, old);
    tokenadopt(app, testtoken("old", "r1", os->now+HOUR));
    os->routes = 0;
    vroute(os, "GET", authurl(&a, "r1"), 200, fresh);
    VRoute *api = vroute(os, "GET", "https://embed.gog.com/x", 401, "");
    os->failwrite  = os->writes + 1;
    os->nfailwrite = 1000;
    HttpResp g = gogget(app, &a, "https://embed.gog.com/x", 1<<10, 0);
    os->failwrite = os->nfailwrite = 0;
    expect(t, "401 retried", istr(&a, api->hits), "2");
    expect(t, "401 status", istr(&a, g.status), "401");
    app->unsaved = 0;

    // Revoked, and token.json can't be cleared: said so
    vput(os, path, old);
    tokenadopt(app, testtoken("old", "r1", os->now+1000));
    os->routes = 0;
    vroute(os, "GET", authurl(&a, "r1"), 400, R"({"error":"invalid_grant"})");
    os->failwrite  = os->writes + 2;  // after the copy set aside
    os->nfailwrite = 1000;
    expect(t, "revoked uncleared", tokenrenew(app, a, "old", 0),
           "GOG ended the session, and token.json could not be cleared");
    os->failwrite = os->nfailwrite = 0;
    expect(t, "revoked uncleared signed out", app->token.access, "");

    // Unsaved, then signed out by deleting token.json: stays signed out
    vput(os, path, old);
    tokenadopt(app, testtoken("old", "r1", os->now+1000));
    os->routes = 0;
    vroute(os, "GET", authurl(&a, "r1"), 200, fresh);
    os->failwrite  = os->writes + 1;
    os->nfailwrite = 1000;
    tokenrenew(app, a, "old", 0);
    os->failwrite = os->nfailwrite = 0;
    vput(os, path, "{}\n");
    expect(t, "unsaved signed out", tokenrenew(app, a, "new", 0), "not signed in, run: magog login");
    expect(t, "unsaved signed out file", os_read(os, &a, path, 1<<16), "{}\n");
    expect(t, "unsaved signed out token", app->token.access, "");

    // Unsaved, then revoked: the unsaved token is what's set aside
    vput(os, path, old);
    tokenadopt(app, testtoken("old", "r1", os->now+1000));
    os->routes = 0;
    vroute(os, "GET", authurl(&a, "r1"), 200, fresh);
    vroute(os, "GET", authurl(&a, "r2"), 400, R"({"error":"invalid_grant"})");
    os->failwrite  = os->writes + 1;
    os->nfailwrite = 1000;
    tokenrenew(app, a, "old", 0);
    os->failwrite = os->nfailwrite = 0;
    os->now += 1;
    Buf aside2(&a);
    print(&aside2, "/data/token-revoked-");
    print(&aside2, os->now);
    print(&aside2, ".json");
    Str aside2path = finish(&aside2);
    expect(t, "unsaved revoked", tokenrenew(app, a, "new", 0), "GOG ended the session, run: magog login");
    expect(t, "unsaved revoked aside",
           parsetoken(&a, os_read(os, &a, aside2path, 1<<16), os->now).refresh, "r2");
    expect(t, "unsaved revoked blank", os_read(os, &a, path, 1<<16), "{}\n");

    // A startup renewal that can't be saved goes on, saved at exit
    vput(os, path, old);
    os->routes = 0;
    vroute(os, "GET", authurl(&a, "r1"), 200, fresh);
    os->failwrite  = os->writes + 1;
    os->nfailwrite = 1000;
    expect(t, "load unsaved", istr(&a, loadtoken(app, &a, 1)), "1");
    expect(t, "load unsaved token", app->token.access, "new");
    expect(t, "load unsaved flush fails", istr(&a, tokenflush(app, a)), "0");
    os->failwrite = os->nfailwrite = 0;
    expect(t, "load unsaved flush", istr(&a, tokenflush(app, a)), "1");
    expect(t, "load unsaved flushed",
           parsetoken(&a, os_read(os, &a, path, 1<<16), os->now).refresh, "r2");
    flush(app->err);
    os->err.len   = 0;

    // A first sign-in makes the data folder for token.lock
    App *b = newapp(&a);
    iz   l = tokenlock(b, a, 0);
    expect(t, "token.lock makes the folder", istr(&a, l!=-1), "1");
    os_fclose(b->os, l);
}


// Routes for a two-game library: Alpha (flagged as updated) with an
// installer and an extra, and Beta with an installer.
static void syncroutes(App *app, Arena *a, b32 alphaflag, b32 betaflag)
{
    Os *os = app->os;
    Buf l(a);
    print(&l, R"({"totalPages":1,"products":[{"id":1,"slug":"alpha","title":"Alpha","updates":)");
    print(&l, (i64)alphaflag);
    print(&l, R"(},{"id":2,"slug":"beta","title":"Beta","updates":)");
    print(&l, (i64)betaflag);
    print(&l, "}]}");
    vroute(os, "GET", listingurl(a, 1), 200, finish(&l));
    vroute(os, "GET", "https://embed.gog.com/user/data/games", 200, R"({"owned":[1,2]})");
    vroute(os, "GET", detailsurl(a, 1), 200,
        R"({"downloads":[["English",{"windows":[{"manualUrl":"/downloads/alpha/en1installer0","name":"Alpha","version":"1.0","size":"1 MB"}]}]],)"
        R"("extras":[{"manualUrl":"/downloads/alpha/100","name":"Manual","type":"manuals","size":"1 MB"}],"dlcs":[]})");
    vroute(os, "GET", detailsurl(a, 2), 200,
        R"({"downloads":[["English",{"windows":[{"manualUrl":"/downloads/beta/en1installer0","name":"Beta","version":"2.0","size":"2 MB"}]}]],)"
        R"("extras":[],"dlcs":[]})");

    struct { Str url; Str name; i64 size; b32 extra; } files[] = {
        {"/downloads/alpha/en1installer0", "setup_alpha.exe", 777, 0},
        {"/downloads/alpha/100",           "alpha_manual.zip", 0, 1},
        {"/downloads/beta/en1installer0",  "setup_beta.exe", 888, 0},
    };
    for (iz i = 0; i < countof(files); i++) {
        Str     cdn = concat(a, "https://cdn.example/x/", files[i].name);
        VRoute *r   = vroute(os, "GET", concat(a, "https://embed.gog.com", files[i].url), 302, "");
        r->location = cdn;
        if (files[i].extra) {
            VRoute *h = vroute(os, "HEAD", cdn, 200, "");
            h->headers = "Content-Length: 1234\r\n";
        } else {
            vroute(os, "GET", concat(a, cdn, ".xml"), 200, fixxml(a, files[i].name, files[i].size));
        }
    }
    vroute(os, "GET", "https://api.gog.com/products?ids=1,2", 200,
        R"([{"id":1,"images":{"icon":"//img.example/1.png"}},)"
        R"({"id":2,"images":{"icon":"","sidebarIcon2x":"//img.example/2s.png"}}])");
}

// Run a sync, returning its status and what it printed.
static Str runsyncf(App *app, Arena *a, i32 *status, Filter *f)
{
    Os *os = app->os;
    os->err.len   = 0;
    app->requests = 0;
    Engine   *e = testengine(app, a, 2);
    SyncTask *s = startsync(e, a, app->err, f, 0, 0);
    runtask(e, &s->t);
    enginequit(e, *a);
    flush(app->err);
    *status = s->status;
    return clone(a, contents(&os->err));
}

static Str runsync(App *app, Arena *a, i32 *status)
{
    Filter *f = alloc<Filter>(a);
    f->langs = push(a, f->langs, Str{"English"});
    return runsyncf(app, a, status, f);
}

// A fresh app, signed in, with an empty data folder.
static App *syncapp(Arena *a)
{
    App *app = newapp(a);
    vmkdir(app->os, "/data");
    vput(app->os, "/data/token.json", tokenjson(a, "test", "r1", I64MAX/2));
    tokenadopt(app, testtoken("test", "r1", I64MAX/2));
    return app;
}

static void test_sync(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    vmkdir(os, "/data");
    vput(os, "/data/token.json", tokenjson(&a, "test", "r1", I64MAX/2));
    tokenadopt(app, testtoken("test", "r1", I64MAX/2));
    syncroutes(app, &a, 1, 0);

    // Everything fetched: Alpha is flagged, so marked, then cleared
    i32 status = -1;
    Str got = runsync(app, &a, &status);
    expect(t, "sync first", got,
           "library: 2 games\n"
           "details: 4 requests so far\n"
           "3/3\n"
           "done, 11 requests, 0 failed\n");
    expect(t, "sync first status", istr(&a, status), "0");
    expect(t, "sync icons", os_read(os, &a, "/data/cache/icons.json", 1<<20),
           "{\"1\":\"https://img.example/1.png\",\"2\":\"https://img.example/2s.png\"}\n");
    Buf mk(&a);
    print(&mk, "{\"marks\":{\"1\":{\"seen\":");
    print(&mk, os->now);
    print(&mk, ",\"cleared\":");
    print(&mk, os->now);
    print(&mk, "}}}\n");
    expect(t, "sync marks cleared", os_read(os, &a, "/data/cache/pending.json", 1<<20), finish(&mk));
    Resolved rec = loadresolved(app, &a, "/downloads/beta/en1installer0", "2.0", "2 MB");
    expect(t, "sync resolved", rec.filename, "setup_beta.exe");
    expect(t, "sync resolved bytes", istr(&a, rec.bytes), "888");
    expect(t, "sync regions", istr(&a, app->regions), "0");

    // An hour later: details from the cache, the listing fetched again
    // (GOG cleared Alpha's flag when its details were fetched)
    os->now += HOUR;
    os->routes = 0;
    syncroutes(app, &a, 0, 0);
    got = runsync(app, &a, &status);
    expect(t, "sync cached", got,
           "library: 2 games\n"
           "details: 2 requests so far\n"
           "3/3\n"
           "done, 4 requests, 0 failed\n");

    // Two days later Beta is flagged, and its checksum XML fails: its
    // record stands and its mark stays
    os->now += 48*HOUR;
    os->routes = 0;
    syncroutes(app, &a, 0, 1);
    for (VRoute *r = os->routes; r; r = r->next) {
        if (endswith(r->url, "setup_beta.exe.xml")) r->status = 503;
    }
    got = runsync(app, &a, &status);
    expect(t, "sync kept", got,
           "library: 2 games\n"
           "details: 4 requests so far\n"
           "3/3\n"
           "magog: /downloads/beta/en1installer0: checksum XML: HTTP status 503 (kept the cached record)\n"
           "done, 9 requests, 0 failed\n");
    expect(t, "sync kept status", istr(&a, status), "0");
    Str pending = os_read(os, &a, "/data/cache/pending.json", 1<<20);
    Json *m2 = jsonget(jsonget(jsonparse(&a, pending).root, "marks"), "2");
    expect(t, "sync mark stays", istr(&a, jsonint(jsonget(m2, "seen"), 0) > jsonint(jsonget(m2, "cleared"), 0)), "1");
    expect(t, "sync mark pruned", istr(&a, jsonget(jsonget(jsonparse(&a, pending).root, "marks"), "1")->type), istr(&a, JSON_MISSING));

    // No listing at all: stop before anything else
    App *b = newapp(&a);
    vmkdir(b->os, "/data");
    vput(b->os, "/data/token.json", tokenjson(&a, "test", "r1", I64MAX/2));
    tokenadopt(b, testtoken("test", "r1", I64MAX/2));
    vroute(b->os, "GET", listingurl(&a, 1), 503, "busy");
    got = runsync(b, &a, &status);
    expect(t, "sync no listing", got,
           "magog: https://embed.gog.com/account/getFilteredProducts?mediaType=1&sortBy=title&page=1: HTTP status 503\n");
    expect(t, "sync no listing status", istr(&a, status), "1");

    // An icon URL that fills icons.json's first 4 KiB buffer to a byte
    // short, so the buffer grows just before the second key is written
    App *c = syncapp(&a);
    syncroutes(c, &a, 0, 0);
    Buf longurl(&a);
    for (i32 i = 0; i < 4068; i++) putbyte(&longurl, (u8)('a' + i%26));
    Str  tail = finish(&longurl);
    Buf  ib(&a);
    Buf  want(&a);
    print(&ib, "[");
    print(&want, "{");
    for (i32 id = 1; id <= 2; id++) {
        print(&ib, id>1 ? Str(",") : Str(""));
        print(&ib, "{\"id\":");
        print(&ib, (i64)id);
        print(&ib, ",\"images\":{\"icon\":\"//img.example/");
        print(&ib, tail);
        print(&ib, "\"}}");
        print(&want, id>1 ? Str(",") : Str(""));
        print(&want, "\"");
        print(&want, (i64)id);
        print(&want, "\":\"https://img.example/");
        print(&want, tail);
        print(&want, "\"");
    }
    print(&ib, "]");
    print(&want, "}\n");
    for (VRoute *r = c->os->routes; r; r = r->next) {
        if (startswith(r->url, "https://api.gog.com/products")) r->body = finish(&ib);
    }
    runsync(c, &a, &status);
    expect(t, "sync long icons", os_read(c->os, &a, "/data/cache/icons.json", 1<<20), finish(&want));

    // A filter leaving out a flagged game's extra: it is resolved anyway,
    // then the mark cleared; Beta's is still filtered
    App *d = syncapp(&a);
    syncroutes(d, &a, 1, 0);
    Filter *f = alloc<Filter>(&a);
    f->noextras = 1;
    f->oses     = push(&a, f->oses, Str{"mac"});
    got = runsyncf(d, &a, &status, f);
    expect(t, "sync filtered", got,
           "library: 2 games\n"
           "details: 4 requests so far\n"
           "2/2\n"
           "done, 9 requests, 0 failed\n");
    expect(t, "sync filtered resolved", istr(&a,
           loadresolved(d, &a, "/downloads/alpha/100", "", "1 MB").bytes), "1234");
    expect(t, "sync filtered not resolved", istr(&a,
           loadresolved(d, &a, "/downloads/beta/en1installer0", "2.0", "2 MB").bytes), "-1");
    pending = os_read(d->os, &a, "/data/cache/pending.json", 1<<20);
    Json *m1 = jsonget(jsonget(jsonparse(&a, pending).root, "marks"), "1");
    expect(t, "sync filtered mark cleared",
           istr(&a, jsonint(jsonget(m1, "seen"), 0) == jsonint(jsonget(m1, "cleared"), 0)), "1");
}

// The trash check's refetch: a game with a download GOG has nothing
// behind (404) is checked, while one whose download fails is not, and
// says why.
static void test_syncrefetch(Test *t)
{
    Arena a   = t->perm;
    App  *app = syncapp(&a);
    Os   *os  = app->os;
    syncroutes(app, &a, 0, 0);
    for (VRoute *r = os->routes; r; r = r->next) {
        if (endswith(r->url, "/downloads/alpha/100")) r->status = 404;
        if (endswith(r->url, "/downloads/beta/en1installer0")) r->status = 503;
    }
    Filter *f = alloc<Filter>(&a);
    f->langs  = push(&a, f->langs, Str{"English"});
    Engine   *e = testengine(app, &a, 2);
    SyncTask *s = startsync(e, &a, app->err, f, 0, 1);
    *upsert(&s->refetch, Str{"1"}, &a) = 1;
    *upsert(&s->refetch, Str{"2"}, &a) = 1;
    s->nrefetch = 2;
    runtask(e, &s->t);
    enginequit(e, a);
    flush(app->err);
    os->err.len = 0;
    expect(t, "refetch not all", istr(&a, s->refetchok), "0");
    expect(t, "refetch gone checked", istr(&a, upsert(&s->refetched, Str{"1"}, 0) != 0), "1");
    expect(t, "refetch failed unchecked", istr(&a, upsert(&s->refetched, Str{"2"}, 0) != 0), "0");
    Str *why = upsert(&s->refetchwhy, Str{"2"}, 0);
    expect(t, "refetch failed why", why ? *why : Str{"(none)"},
           "/downloads/beta/en1installer0: no redirect to the CDN (HTTP 503)");
    expect(t, "refetch first error", istr(&a, s->firsterr.len > 0), "1");
}

// A game whose installers are in none of the filter's languages: the
// view falls back to its first, and so does the sync, which resolves
// them rather than leaving them "Unresolved" for good (review #47)
static void test_synclang(Test *t)
{
    Arena a   = t->perm;
    App  *app = syncapp(&a);
    syncroutes(app, &a, 0, 0);
    vroute(app->os, "GET", detailsurl(&a, 2), 200,
        R"({"downloads":[["Deutsch",{"windows":[{"manualUrl":"/downloads/beta/en1installer0","name":"Beta","version":"2.0","size":"2 MB"}]}],)"
        R"(["Fran\u00e7ais",{"windows":[{"manualUrl":"/downloads/beta/fr1installer0","name":"Beta","version":"2.0","size":"2 MB"}]}]],)"
        R"("extras":[],"dlcs":[]})");
    i32 status = -1;
    runsync(app, &a, &status);
    expect(t, "synclang status", istr(&a, status), "0");
    Resolved de = loadresolved(app, &a, "/downloads/beta/en1installer0", "2.0", "2 MB");
    expect(t, "synclang fallback", istr(&a, de.ok && de.bytes==888), "1");
    Resolved fr = loadresolved(app, &a, "/downloads/beta/fr1installer0", "2.0", "2 MB");
    expect(t, "synclang not the second", istr(&a, fr.ok), "0");
}

// A DLC given since the last sync: neither the listing nor its game's
// flag says so, but the owned products do, so its game's details are
// refetched at once, and its files resolved.
static void test_syncdlc(Test *t)
{
    Arena a   = t->perm;
    App  *app = syncapp(&a);
    Os   *os  = app->os;
    syncroutes(app, &a, 0, 0);
    i32 status = -1;
    runsync(app, &a, &status);
    expect(t, "dlc owned saved", os_read(os, &a, "/data/cache/owned.json", 1<<20),
           "{\"owned\":[1,2]}\n");

    // An hour later Alpha's details are still fresh, but product 3, a
    // DLC requiring it, is owned now; its lookup fails first
    Str dlc = R"({"downloads":[["English",{"windows":[{"manualUrl":"/downloads/alpha/en1installer0","name":"Alpha","version":"1.0","size":"1 MB"}]}]],)"
              R"("extras":[],"dlcs":[{"title":"Alpha DLC","downloads":[["English",{"windows":[)"
              R"({"manualUrl":"/downloads/alpha_dlc/en1installer0","name":"Alpha DLC","version":"1.0","size":"1 MB"}]}]],"extras":[]}]})";
    os->now += HOUR;
    for (VRoute *r = os->routes; r; r = r->next) {
        if (endswith(r->url, "/user/data/games")) r->body = R"({"owned":[1,2,3]})";
        if (r->url == detailsurl(&a, 1)) r->body = dlc;
    }
    VRoute *v2 = vroute(os, "GET", "https://api.gog.com/v2/games/3", 503, "");
    VRoute *cdn = vroute(os, "GET", "https://embed.gog.com/downloads/alpha_dlc/en1installer0", 302, "");
    cdn->location = "https://cdn.example/x/setup_alpha_dlc.exe";
    vroute(os, "GET", "https://cdn.example/x/setup_alpha_dlc.exe.xml", 200, fixxml(&a, "setup_alpha_dlc.exe", 555));
    Str got = runsync(app, &a, &status);
    expect(t, "dlc lookup failed", got,
           "library: 2 games\n"
           "magog: https://api.gog.com/v2/games/3: HTTP status 503\n"
           "details: 3 requests so far\n"
           "3/3\n"
           "done, 5 requests, 0 failed\n");
    expect(t, "dlc not settled", os_read(os, &a, "/data/cache/owned.json", 1<<20),
           "{\"owned\":[1,2]}\n");

    // Then it answers: Alpha's details are refetched, the DLC's file named
    v2->status = 200;
    v2->body   = R"({"_links":{"requiresGames":[{"href":"https://api.gog.com/v2/games/1?locale=en-US"}]}})";
    os->now += MINUTE;
    got = runsync(app, &a, &status);
    expect(t, "dlc found", got,
           "library: 2 games\n"
           "details: 2 requests so far\n"
           "3/3\n"
           "done, 6 requests, 0 failed\n");
    expect(t, "dlc resolved", istr(&a,
           loadresolved(app, &a, "/downloads/alpha_dlc/en1installer0", "1.0", "1 MB").bytes), "555");
    expect(t, "dlc settled", os_read(os, &a, "/data/cache/owned.json", 1<<20),
           "{\"owned\":[1,2,3]}\n");

    // And is known from then on. Product 4, gone from the catalog
    // (404), settles quietly.
    os->now += HOUR;
    for (VRoute *r = os->routes; r; r = r->next) {
        if (endswith(r->url, "/user/data/games")) r->body = R"({"owned":[1,2,3,4]})";
    }
    got = runsync(app, &a, &status);
    expect(t, "dlc known", got,
           "library: 2 games\n"
           "details: 3 requests so far\n"
           "3/3\n"
           "done, 5 requests, 0 failed\n");
    expect(t, "dlc gone settled", os_read(os, &a, "/data/cache/owned.json", 1<<20),
           "{\"owned\":[1,2,3,4]}\n");
}
