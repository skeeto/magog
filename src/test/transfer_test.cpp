// Downloads over a fake CDN: the traces of JOB_FETCH, JOB_READBACK and
// JOB_DISCARD, with the requests each one made.

// An App over an existing test platform, as after a restart.
static App *xapp(Arena *a, Os *os)
{
    App *app = alloc<App>(a);
    app->os       = os;
    app->out      = newout(a, os, 1);
    app->err      = newout(a, os, 2);
    app->datadir  = os_datadir(os, a);
    app->tokendir = app->datadir;
    appinit(app, a);
    app->token.access  = "test";
    app->token.expires = I64MAX;
    return app;
}

struct XWorld {
    Arena  *a;
    Os     *os;
    App    *app;
    Fs     *fs;
    Engine *e;
    Str     body;
    Str     xml;
    Str     md5;
    VRoute *embed;
    VRoute *head;
    VRoute *xmlr;
    VRoute *cdn;
    Rec     rec;
    Str     err;
    i32     status;
    b32     stopped;
};

// The same pseudo-random bytes for a given length and seed, made once
// outside any arena: tests only read them.
static Str xbytes(Arena *, iz len, u32 seed)
{
    static Str  cached;
    static u32  cachedseed;
    if (cached.len==len && cachedseed==seed) {
        return cached;
    }
    Str r = {(u8 *)malloc((uz)len), len};
    u64 s = seed * 0x9e3779b97f4a7c15u + 1;
    for (iz i = 0; i < len; i++) {
        s = s*0x5851f42d4c957f2du + 1442695040888963407u;
        r.data[i] = (u8)(s >> 56);
    }
    cached     = r;
    cachedseed = seed;
    return r;
}

static Str xxml(Arena *a, Str name, Str body)
{
    i64 size = body.len;
    i64 n    = chunkcount(size);
    Buf b(a);
    print(&b, "<file name=\"");
    print(&b, name);
    print(&b, "\" available=\"1\" notavailablemsg=\"\" md5=\"");
    print(&b, md5hex(a, md5(body)));
    print(&b, "\" chunks=\"");
    print(&b, n);
    print(&b, "\" timestamp=\"2018-04-13 10:00:00\" total_size=\"");
    print(&b, size);
    print(&b, "\">\n");
    for (i64 i = 0; i < n; i++) {
        i64 from = i * CHUNK_SIZE;
        i64 len  = chunklen(size, i);
        print(&b, "\t<chunk id=\"");
        print(&b, i);
        print(&b, "\" from=\"");
        print(&b, from);
        print(&b, "\" to=\"");
        print(&b, from+len-1);
        print(&b, "\" method=\"md5\">");
        print(&b, md5hex(a, md5(takehead(cuthead(body, (iz)from), (iz)len))));
        print(&b, "</chunk>\n");
    }
    print(&b, "</file>\n");
    return finish(&b);
}

static Str const XCDN = "https://cdn.test/a/setup.exe?sig=1";

static void xrestart(XWorld *w, Str faults)
{
    if (w->e) {
        enginequit(w->e, *w->a);
    }
    w->app = xapp(w->a, w->os);
    vmkdir(w->os, "/lib");
    LibConfig c = {};
    c.root     = "/lib";
    c.rootid   = os_fileid(w->os, *w->a, "/lib");
    c.writable = 1;
    w->fs = libfs(w->app, w->a, &c);
    fsnewdir(w->fs, "alpha");
    if (faults.len) {
        w->fs->faults  = alloc<Faults>(w->a);
        *w->fs->faults = parsefaults(w->a, faults);
    }
    for (iz i = 0; i < w->rec.dirs.len; i++) {
        fscreated(w->fs, w->rec.dirs[i]);
    }
    i32 counts[POOL_COUNT] = {};
    counts[POOL_XFER] = 1;
    counts[POOL_BULK] = 1;
    counts[POOL_DISK] = 1;
    w->e = newengine(w->app, counts, 0);
}

// A world with one installer of size bytes, with an XML unless noxml.
static XWorld *xworld(Arena *a, iz size, b32 noxml)
{
    XWorld *w = alloc<XWorld>(a);
    w->a  = a;
    w->os = newos(a, (iz)112<<20);
    w->os->regionmax = (iz)48<<20;
    w->os->piece     = (iz)1<<20;
    xrestart(w, {});

    w->body = xbytes(a, size, 1);
    w->md5  = md5hex(a, md5(w->body));
    w->xml  = noxml ? Str{} : xxml(a, "setup.exe", w->body);

    w->embed = vroute(w->os, "GET", "https://embed.gog.com/downlink/file/1", 302, "");
    w->embed->location = XCDN;
    w->head  = vroute(w->os, "HEAD", XCDN, 200, w->body);
    w->head->autohead  = 1;
    w->head->validator = "\"v1\"";
    w->xmlr  = noxml ? vroute(w->os, "GET", "https://cdn.test/a/setup.exe.xml?sig=1", 404, "")
                     : vroute(w->os, "GET", "https://cdn.test/a/setup.exe.xml?sig=1", 200, w->xml);
    w->cdn   = vroute(w->os, "GET", XCDN, 200, w->body);
    w->cdn->ranges        = 1;
    w->cdn->ignoreifrange = 1;
    w->cdn->autohead      = 1;
    w->cdn->validator     = "\"v1\"";

    w->rec.item  = 7;
    w->rec.index = 0;
    w->rec.game  = 1;
    w->rec.file  = "setup.exe";
    w->rec.url   = "/downlink/file/1";
    w->rec.bytes = size;
    w->rec.md5   = noxml ? Str{} : w->md5;
    return w;
}

static void xjob(XWorld *w, i32 kind, i32 pool, i64 n0)
{
    JobSpec s = {};
    s.kind = kind;
    s.fs   = w->fs;
    s.s[0] = "alpha";
    s.s[1] = "alpha";
    s.n[0] = n0;
    s.ref  = newblob(w->app, renderrec(w->a, &w->rec));
    JobOut o = runone(w->e, w->a, pool, s);
    release(s.ref);
    w->status  = o.status;
    w->err     = o.err;
    w->stopped = o.stopped;
    b32 ok = 0;
    Rec r  = parserec(w->a, o.data, &ok);
    if (ok) {
        w->rec = r;
    }
}

static Str xoutname(i32 s)
{
    switch (s) {
    case OUT_DOWNLOADED: return "downloaded";
    case OUT_STAGED:     return "staged";
    case OUT_BADCHUNKS:  return "badchunks";
    case OUT_REISSUED:   return "reissued";
    case OUT_GONE:       return "gone";
    case OUT_HELD:       return "held";
    case OUT_BLOCKED:    return "blocked";
    case OUT_SPACE:      return "space";
    case OUT_FAILED:     return "failed";
    case OUT_DISCARDED:  return "discarded";
    }
    return "?";
}

static Str xfetch(XWorld *w)
{
    xjob(w, JOB_FETCH, POOL_XFER, 0);
    return xoutname(w->status);
}

static Str xreadback(XWorld *w)
{
    xjob(w, JOB_READBACK, POOL_BULK, 0);
    return xoutname(w->status);
}

// Only the CDN GETs of the requests logged since the last call.
static Str xgets(XWorld *w)
{
    Str  all = vreqs(w->os);
    Buf  b(w->a);
    for (Cut c = {{}, all, 1}; c.ok;) {
        c = cut(c.tail, '\n');
        if (startswith(c.head, "GET https://cdn.test/a/setup.exe ")) {
            print(&b, cuthead(c.head, 33));
            putbyte(&b, '\n');
        } else if (c.head == "GET https://cdn.test/a/setup.exe") {
            print(&b, "all\n");
        }
    }
    return finish(&b);
}

static void xdone(XWorld *w)
{
    enginequit(w->e, *w->a);
    w->e = 0;
}

static Str xtree(XWorld *w)
{
    return vtree(w->os, w->a, "/lib/alpha/");
}

// Stops the running fetch once a response body passes an offset.
struct XStop {
    Engine *e;
    iz      at;
    i32     why;
};

static void xstophook(Os *os, i32 event, iz arg)
{
    XStop *s = (XStop *)os->hookctx;
    if (event==HOOK_PIECE && s->e && arg>=s->at) {
        Pool *p = s->e->pools + POOL_XFER;
        if (p->workers[0].running) {
            stopjob(s->e, p->workers[0].running, s->why);
            s->e = 0;
        }
    }
}

static void test_transfer(Test *t)
{
    iz const SIZE = 2*CHUNK_SIZE + 1000;
    Str const RANGE_ALL = "bytes=0-20972519\n";

    // A clean download: one ranged GET, then read back and staged
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        expect(t, "xfer clean", xfetch(w), "downloaded");
        expect(t, "xfer clean gets", xgets(w), RANGE_ALL);
        expect(t, "xfer clean tree", xtree(w),
               "!Temp/\n!Temp/alpha/\n"
               "!Temp/alpha/setup.exe.download 20972520\n"
               "!Temp/alpha/setup.exe.state 23\n");
        expect(t, "xfer clean data", os_read(w->os, &a, "/lib/alpha/!Temp/alpha/setup.exe.download", SIZE) == w->body ? Str("same") : Str("differs"), "same");
        expect(t, "xfer clean state", md5hex(&a, md5(os_read(w->os, &a, "/lib/alpha/!Temp/alpha/setup.exe.state", 99))),
               md5hex(&a, md5("\x02\x03\x00\x00\x00" "\x02\x01\x00\x00\x00\x01" "\x02\x01\x00\x00\x00\x01" "\x02\x01\x00\x00\x00\x01")));
        expect(t, "xfer clean fetched", istr(&a, w->rec.fetched), "3");
        expect(t, "xfer clean dirs", istr(&a, w->rec.dirs.len), "3");
        Str xp = concat(&a, w->app->datadir, concat(&a, "/cache/xml/", concat(&a, w->md5, ".xml")));
        expect(t, "xfer clean xml kept", os_stat(w->os, a, xp).exists ? Str("kept") : Str("lost"), "kept");

        expect(t, "readback clean", xreadback(w), "staged");
        expect(t, "readback tree", xtree(w), "!Temp/\n!Temp/alpha/\n!Temp/alpha/setup.exe 20972520\n");
        expect(t, "readback md5", w->rec.gotmd5, w->md5);
        expect(t, "readback staged", sameid(w->rec.staged, os_fileid(w->os, a, "/lib/alpha/!Temp/alpha/setup.exe")) ? Str("own") : Str("lost"), "own");
        expect(t, "readback no state", w->rec.statefile.ok ? Str("kept") : Str("gone"), "gone");
        Str rec = os_read(w->os, &a, recpath(w->app, &a, 7, 0), 1<<16);
        b32 ok  = 0;
        Rec r   = parserec(&a, rec, &ok);
        expect(t, "readback recorded", sameid(r.staged, w->rec.staged) ? Str("yes") : Str("no"), "yes");

        expect(t, "discard", (xjob(w, JOB_DISCARD, POOL_DISK, 0), xoutname(w->status)), "discarded");
        expect(t, "discard tree", xtree(w), "");
        expect(t, "discard folder", os_stat(w->os, a, "/lib/alpha").exists ? Str("kept") : Str("gone"), "gone");
        xdone(w);
    }

    // Chunks ending part way through what the platform read, with and
    // without an XML: what the sink writes meanwhile never lands on the
    // bytes still to come, and its scratch doesn't grow per chunk
    for (i32 noxml = 0; noxml < 2; noxml++) {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, 3*CHUNK_SIZE + 1000, noxml);
        w->os->piece = (CHUNK_SIZE-16) / 6;  // chunk k ends 16k bytes into a piece
        Str name = noxml ? Str("xfer odd noxml") : Str("xfer odd");
        expect(t, name, xfetch(w), "downloaded");
        Str got = os_read(w->os, &a, "/lib/alpha/!Temp/alpha/setup.exe.download", 4*CHUNK_SIZE);
        expect(t, concat(&a, name, " data"), got==w->body ? Str("same") : Str("differs"), "same");
        expect(t, concat(&a, name, " fetched"), istr(&a, w->rec.fetched), "4");
        xdone(w);
    }

    // A connection reset in the middle of chunk 1: chunk 0 is kept
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        VStep   st[1] = {};
        st[0].cutat    = CHUNK_SIZE + 5000;
        w->cdn->steps  = st;
        w->cdn->nsteps = 1;
        expect(t, "xfer reset", xfetch(w), "downloaded");
        expect(t, "xfer reset gets", xgets(w), "bytes=0-20972519\nbytes=10485760-20972519\n");
        expect(t, "xfer reset fetched", istr(&a, w->rec.fetched), "3");
        expect(t, "xfer reset tries", istr(&a, w->rec.tries), "0");
        expect(t, "readback reset", xreadback(w), "staged");
        xdone(w);
    }

    // Paused part way, then resumed: only the chunks not done are asked
    // for, and a 200 to the resume is streamed, skipping them
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        XStop   s = {w->e, CHUNK_SIZE + (iz)(3<<20), STOP_PAUSE};
        w->os->hook    = xstophook;
        w->os->hookctx = &s;
        xfetch(w);
        w->os->hook = 0;
        expect(t, "xfer pause stopped", w->stopped ? Str("stopped") : Str("ran"), "stopped");
        expect(t, "xfer pause fetched", istr(&a, w->rec.fetched), "1");
        expect(t, "xfer pause kept", w->rec.part.ok && w->rec.statefile.ok ? Str("kept") : Str("lost"), "kept");
        ChunkStates c = statedecode(&a, os_read(w->os, &a, "/lib/alpha/!Temp/alpha/setup.exe.state", 99));
        expect(t, "xfer pause state", istr(&a, c.ok ? c.state[0]*100 + c.state[1]*10 + c.state[2] : -1), "200");
        vreqs(w->os);

        w->cdn->ranges = 0;  // a 200 from here on
        expect(t, "xfer resume 200", xfetch(w), "downloaded");
        expect(t, "xfer resume 200 gets", xgets(w), "bytes=10485760-20972519\n");
        expect(t, "xfer resume fetched", istr(&a, w->rec.fetched), "3");
        expect(t, "readback resume", xreadback(w), "staged");
        xdone(w);
    }

    // A crash after the second chunk, before any .state write: the
    // reopen checks the chunks by MD5, so only the third is fetched
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        xrestart(w, "exit@chunk:2");
        Jmp jb;
        w->os->exitjmp = &jb;
        volatile b32 crashed = 0;
        if (!testsetjmp(jb)) {
            xfetch(w);
        } else {
            crashed = 1;
        }
        w->os->exitjmp = 0;
        expect(t, "xfer crash", crashed ? Str("crashed") : Str("ran"), "crashed");
        expect(t, "xfer crash code", istr(&a, w->os->exitcode), "3");
        ChunkStates c = statedecode(&a, os_read(w->os, &a, "/lib/alpha/!Temp/alpha/setup.exe.state", 99));
        expect(t, "xfer crash state", istr(&a, c.ok ? c.state[0]*100 + c.state[1]*10 + c.state[2] : -1), "0");

        // The record on disk, as a restarted coordinator reads it
        b32 ok = 0;
        w->rec = parserec(&a, os_read(w->os, &a, recpath(w->app, &a, 7, 0), 1<<16), &ok);
        expect(t, "xfer crash recorded", ok && w->rec.part.ok && w->rec.statefile.ok ? Str("yes") : Str("no"), "yes");
        xrestart(w, {});
        vreqs(w->os);
        expect(t, "xfer crash resume", xfetch(w), "downloaded");
        expect(t, "xfer crash gets", xgets(w), "bytes=20971520-20972519\n");
        expect(t, "readback crash", xreadback(w), "staged");
        xdone(w);
    }

    // A chunk corrupted once in transit is fetched again; three times is
    // a failure, after checking that GOG didn't change the file
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        Str bad = clone(&a, w->body);
        bad.data[CHUNK_SIZE + 77] ^= 1;
        VStep st[1] = {};
        st[0].body     = bad;
        w->cdn->steps  = st;
        w->cdn->nsteps = 1;
        expect(t, "xfer corrupt once", xfetch(w), "downloaded");
        expect(t, "xfer corrupt once gets", xgets(w), "bytes=0-20972519\nbytes=10485760-20971519\n");
        expect(t, "readback corrupt once", xreadback(w), "staged");
        xdone(w);
    }
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        Str bad = clone(&a, w->body);
        bad.data[CHUNK_SIZE + 77] ^= 1;
        w->cdn->body = bad;
        expect(t, "xfer corrupt", xfetch(w), "failed");
        expect(t, "xfer corrupt err", w->err, "chunk 2 failed its checksum 3 times");
        expect(t, "xfer corrupt kept", istr(&a, w->rec.fetched), "2");
        xdone(w);
    }

    // An expired address (403) is resolved again
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        VStep st[1] = {};
        st[0].status   = 403;
        w->cdn->steps  = st;
        w->cdn->nsteps = 1;
        expect(t, "xfer 403", xfetch(w), "downloaded");
        expect(t, "xfer 403 resolves", istr(&a, w->embed->hits), "2");
        expect(t, "xfer 403 budget", w->rec.resolves[0] ? Str("counted") : Str("not"), "counted");
        xdone(w);
    }
    // ... at most 3 times an hour, then held
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        w->cdn->status = 403;
        expect(t, "xfer 403s", xfetch(w), "held");
        expect(t, "xfer 403s resolves", istr(&a, w->embed->hits), "4");
        expect(t, "xfer 403s held", istr(&a, w->rec.heldtill - w->os->now), istr(&a, HOUR));
        xdone(w);
    }

    // 416 with the same total: resolved again, then a failure
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        w->cdn->status  = 416;
        w->cdn->headers = "Content-Range: bytes */20972520\r\n";
        expect(t, "xfer 416", xfetch(w), "failed");
        expect(t, "xfer 416 err", w->err, "the CDN refuses this range");
        expect(t, "xfer 416 resolves", istr(&a, w->embed->hits), "2");
        xdone(w);
    }
    // ... with another total: GOG changed the file
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        w->cdn->status  = 416;
        w->cdn->headers = "Content-Range: bytes */99\r\n";
        expect(t, "xfer 416 reissue", xfetch(w), "reissued");
        expect(t, "xfer 416 reissue size", istr(&a, w->rec.bytes), "99");
        xdone(w);
    }

    // 429: held for as long as Retry-After says
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        w->cdn->status  = 429;
        w->cdn->headers = "Retry-After: 120\r\n";
        i64 t0 = w->os->now;
        expect(t, "xfer 429", xfetch(w), "held");
        expect(t, "xfer 429 till", istr(&a, w->rec.heldtill - t0), "120000");
        expect(t, "xfer 429 kept", w->rec.part.ok ? Str("kept") : Str("lost"), "kept");
        xdone(w);
    }

    // 503 forever: backing off, 8 tries, then a failure
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        w->cdn->status = 503;
        i64 t0 = w->os->now;
        expect(t, "xfer 503", xfetch(w), "failed");
        expect(t, "xfer 503 gets", istr(&a, w->cdn->hits), "9");
        i64 waited = w->os->now - t0;
        expect(t, "xfer 503 waited", waited>150000 && waited<400000 ? Str("backed off") : istr(&a, waited), "backed off");
        xdone(w);
    }

    // A refused certificate: no retry
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        VStep st[1] = {};
        st[0].err      = HTTP_ETRUST;
        w->cdn->steps  = st;
        w->cdn->nsteps = 1;
        expect(t, "xfer trust", xfetch(w), "failed");
        expect(t, "xfer trust gets", istr(&a, w->cdn->hits), "1");
        xdone(w);
    }

    // GOG changed the file before it was started: the new one is taken
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        w->rec.md5   = "0123456789abcdef0123456789abcdef";
        w->rec.bytes = 5;
        expect(t, "xfer changed", xfetch(w), "downloaded");
        expect(t, "xfer changed md5", w->rec.md5, w->md5);
        expect(t, "xfer changed size", istr(&a, w->rec.bytes), istr(&a, SIZE));
        xdone(w);
    }
    // ... after it was started: the partial is to discard
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        w->cdn->status = 503;
        xfetch(w);
        w->cdn->status = 200;
        w->rec.md5 = "0123456789abcdef0123456789abcdef";
        expect(t, "xfer reissued", xfetch(w), "reissued");
        expect(t, "xfer reissued md5", w->rec.md5, w->md5);
        expect(t, "xfer reissued discard", (xjob(w, JOB_DISCARD, POOL_DISK, 0), xoutname(w->status)), "discarded");
        expect(t, "xfer reissued tree", xtree(w), "");
        xdone(w);
    }

    // No XML: chunk MD5s recorded as they arrive; a changed validator at
    // the same host starts over from a full response
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 1);
        XStop   s = {w->e, CHUNK_SIZE + (iz)(3<<20), STOP_PAUSE};
        w->os->hook    = xstophook;
        w->os->hookctx = &s;
        xfetch(w);
        w->os->hook = 0;
        expect(t, "noxml pause", w->stopped ? Str("stopped") : Str("ran"), "stopped");
        expect(t, "noxml recorded", istr(&a, w->rec.chunkmd5s.len), "96");
        expect(t, "noxml validator", w->rec.validator, "\"v1\"");
        vreqs(w->os);
        w->cdn->validator  = "\"v2\"";
        w->head->validator = "\"v2\"";
        expect(t, "noxml changed", xfetch(w), "downloaded");
        expect(t, "noxml changed gets", xgets(w), "bytes=10485760-20972519\nall\n");
        expect(t, "readback noxml", xreadback(w), "staged");
        expect(t, "readback noxml md5", w->rec.gotmd5, w->md5);
        xdone(w);
    }
    // ... and a 32-hex ETag is the CDN's MD5, checked at the read-back
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 1);
        Str etag = concat(&a, concat(&a, "\"", w->md5), "\"");
        w->cdn->validator  = etag;
        w->head->validator = etag;
        expect(t, "noxml etag", xfetch(w), "downloaded");
        expect(t, "noxml etag cand", w->rec.candmd5, w->md5);
        expect(t, "readback etag", xreadback(w), "staged");
        xdone(w);
    }

    // Not enough free space: nothing is created
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        w->os->diskfree = SPACE_MARGIN + SIZE - 1;
        expect(t, "xfer space", xfetch(w), "space");
        expect(t, "xfer space tree", xtree(w), "!Temp/\n!Temp/alpha/\n");
        xdone(w);
    }
    // ... nor with the fault plan's diskfree=0
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        xrestart(w, "diskfree=0");
        expect(t, "xfer diskfree", xfetch(w), "space");
        xdone(w);
    }

    // A read-only folder: refused before anything is made
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        w->fs->writable = 0;
        expect(t, "xfer readonly", xfetch(w), "failed");
        expect(t, "xfer readonly err", w->err, "read-only");
        expect(t, "xfer readonly calls", istr(&a, w->os->mutations), "0");
        xdone(w);
    }

    // The CDN names another file
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        w->embed->location = "https://cdn.test/a/other.exe?sig=1";
        vroute(w->os, "HEAD", "https://cdn.test/a/other.exe?sig=1", 200, "x")->autohead = 1;
        expect(t, "xfer other name", xfetch(w), "failed");
        expect(t, "xfer other name err", w->err, "the CDN names another file");
        expect(t, "xfer other name tree", xtree(w), "");
        xdone(w);
    }

    // Another program's .download in the way: blocked, nothing touched
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        vput(w->os, "/lib/alpha/!Temp/alpha/setup.exe.download", "galaxy");
        expect(t, "xfer galaxy", xfetch(w), "blocked");
        expect(t, "xfer galaxy data", os_read(w->os, &a, "/lib/alpha/!Temp/alpha/setup.exe.download", 99), "galaxy");
        xdone(w);
    }

    // The read-back finds a chunk flipped on the disk: only it is
    // marked to fetch, and fetched
    {
        Arena   a = t->perm;
        XWorld *w = xworld(&a, SIZE, 0);
        xfetch(w);
        VFile *f = vfind(w->os, "/lib/alpha/!Temp/alpha/setup.exe.download", 0);
        f->node->data[2*CHUNK_SIZE + 3] ^= 0x40;
        expect(t, "readback bad", xreadback(w), "badchunks");
        vreqs(w->os);
        // The reopen checks MD5s again, so the flip is found there too
        expect(t, "readback bad fetch", xfetch(w), "downloaded");
        expect(t, "readback bad gets", xgets(w), "bytes=20971520-20972519\n");
        expect(t, "readback bad fetched", istr(&a, w->rec.fetched), "4");
        expect(t, "readback bad again", xreadback(w), "staged");
        xdone(w);
    }
}
