// The coordinator over a small library and a fake CDN: adding sets from
// the view, the whole path to a placed set, a reissue with a checked
// sibling, a crash and the reconcile after it, pause, remove, de-dup,
// and queue.json across a restart.

struct QWorld {
    Arena     *a;
    Os        *os;
    App       *app;
    Fs        *fs;
    Engine    *e;
    QueueTask *q;
    Library    lib;
    Scan       scan;
    View       view;
    Arena      viewmem;  // each qview's, reused
};

// A file GOG offers: its record, its XML, and the CDN's routes for it.
static void qfile(QWorld *w, Str url, Str version, Str slug, Str name, Str body)
{
    Arena     *m = &w->os->mem;
    Str        sum = md5hex(m, md5(body));
    ResolveJob j = {};
    j.url        = url;
    j.version    = version;
    j.size       = "1 MB";
    j.r.filename = name;
    j.r.bytes    = body.len;
    j.r.md5      = sum;
    j.r.ok       = 1;
    saveresolved(w->app, carve(w->a, 1<<20), &j);
    vput(w->os, xmlpath(w->app, m, sum), xxml(m, name, body));

    Str cdn = concat(m, concat(m, concat(m, concat(m, "https://cdn.test/", slug), "/"), name), "?sig=1");
    Str xml = concat(m, concat(m, concat(m, concat(m, "https://cdn.test/", slug), "/"), name), ".xml?sig=1");
    VRoute *e = vroute(w->os, "GET", concat(m, "https://embed.gog.com", url), 302, "");
    e->location = cdn;
    VRoute *h = vroute(w->os, "HEAD", cdn, 200, body);
    h->autohead  = 1;
    h->validator = "\"v1\"";
    vroute(w->os, "GET", xml, 200, xxml(m, name, body));
    VRoute *g = vroute(w->os, "GET", cdn, 200, body);
    g->ranges        = 1;
    g->ignoreifrange = 1;
    g->autohead      = 1;
    g->validator     = "\"v1\"";
}

// A new process: App, folder, engine and coordinator, with the queue
// loaded. The old ones are abandoned, as a crash would leave them.
static void qrestart(QWorld *w, Str faults)
{
    w->app = xapp(w->a, w->os);
    LibConfig c = {};
    c.root     = "/lib";
    c.rootid   = os_fileid(w->os, *w->a, "/lib");
    c.writable = 1;
    w->fs = libfs(w->app, w->a, &c);
    if (faults.len) {
        w->fs->faults  = alloc<Faults>(w->a);
        *w->fs->faults = parsefaults(w->a, faults);
    }
    i32 counts[POOL_COUNT] = {};
    counts[POOL_XFER] = 2;
    counts[POOL_BULK] = 1;
    counts[POOL_DISK] = 1;
    w->e = newengine(w->app, counts, 0);
    w->q = newqueue(w->app, w->e, w->fs, w->a);
    queueload(w->q);
}

// Shut down cleanly: every region back.
static void qstop(QWorld *w)
{
    w->q->quitting = 1;
    enginequit(w->e);
    endqueue(w->q);
}

static void qview(QWorld *w)
{
    if (!w->viewmem.beg) {
        w->viewmem = carve(w->a, (iz)48<<20);
    }
    Arena a       = w->viewmem;
    Arena scratch = carve(&a, (iz)4<<20);
    w->lib  = fixbuild(w->app, &a);
    Filter none = {};
    w->scan = scanfolder(w->os, &a, scratch, &w->lib, &none, "/lib");
    ViewFilter flt = defaultfilter(&a);
    w->view = computeview(&a, &w->lib, &w->scan, &flt);
}

static Str const Q_ALPHA = "/downloads/alpha/en1installer0";
static Str const Q_ALPHA1= "/downloads/alpha/en1installer1";
static Str const Q_BETA  = "/downloads/beta/en1installer0";

static QWorld *qworld(Arena *a)
{
    QWorld *w = alloc<QWorld>(a);
    w->a  = a;
    w->os = newos(a, (iz)256<<20);
    w->os->regionmax = (iz)48<<20;
    w->os->piece     = (iz)1<<20;
    vmkdir(w->os, "/lib");
    w->app = xapp(a, w->os);
    fixlisting(w->app,
        R"({"id":1,"slug":"alpha","title":"Alpha"},)"
        R"({"id":2,"slug":"beta","title":"Beta"})"
    );
    fixdetails(w->app, 1, R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/alpha/en1installer0","name":"Alpha","version":"2","size":"1 MB"},)"
        R"({"manualUrl":"/downloads/alpha/en1installer1","name":"Alpha","version":"2","size":"1 MB"}]}]],)"
        R"("extras":[],"dlcs":[]})");
    fixdetails(w->app, 2, R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/beta/en1installer0","name":"Beta","version":"1","size":"1 MB"}]}]],)"
        R"("extras":[],"dlcs":[]})");
    return w;
}

// Pump until nothing runs and nothing waits, or steps run out. Held
// items are waited for on the fake clock.
static i32 qrun(QWorld *w, i32 steps)
{
    i32 i = 0;
    for (; i < steps; i++) {
        queuefeed(w->q);
        if (!w->q->t.pending) {
            i64 at = queuewake(w->q, 1);
            if (!at) {
                break;
            }
            i64 now = os_time(w->os);
            w->os->now += at>now ? at-now : 1;
            continue;
        }
        enginepump(w->e, 0);
    }
    queuefeed(w->q);
    return i;
}

// Pump until nothing runs, leaving the fake clock alone, so held
// items stay held.
static void qsettle(QWorld *w)
{
    for (i32 i = 0; i < 1000; i++) {
        queuefeed(w->q);
        if (!w->q->t.pending) {
            break;
        }
        enginepump(w->e, 0);
    }
    queuefeed(w->q);
}

static Slice<i32> qsets(QWorld *w, Str url)
{
    Slice<i32> r = {};
    for (iz fi = 0; fi < w->lib.files.len; fi++) {
        if (w->lib.files[fi].url == url) {
            r = push(w->a, r, w->lib.files[fi].set);
        }
    }
    return r;
}

static Str qstates(QWorld *w)
{
    Buf b(w->a);
    for (iz i = 0; i < w->q->items.len; i++) {
        Item *it = w->q->items.data + i;
        if (i) putbyte(&b, ' ');
        print(&b, it->id);
        putbyte(&b, ':');
        print(&b, itemstates[it->state]);
        putbyte(&b, '(');
        for (iz k = 0; k < it->members.len; k++) {
            if (k) putbyte(&b, ',');
            print(&b, memberstates[it->members[k].state]);
        }
        putbyte(&b, ')');
        if (it->why.len) {
            print(&b, " why=");
            print(&b, it->why);
        }
    }
    return finish(&b);
}

static Str addstr(Arena *a, AddSum s)
{
    Buf b(a);
    print(&b, (i64)s.items);   print(&b, " items ");
    print(&b, (i64)s.files);   print(&b, " files ");
    print(&b, s.bytes);        print(&b, " bytes ");
    print(&b, (i64)s.checks);  print(&b, " checks ");
    print(&b, (i64)s.queued);  print(&b, " queued ");
    print(&b, (i64)s.resumed); print(&b, " resumed");
    return finish(&b);
}

static Str qsame(Os *os, Arena *a, Str path, Str want)
{
    Str got = os_read(os, a, path, (iz)64<<20);
    if (!got.data) return "missing";
    return got==want ? Str{"same"} : Str{"differs"};
}

// The MD5 of a file, or "missing".
static Str qmd5(QWorld *w, Arena *a, Str path)
{
    Arena t = *a;
    Str   d = os_read(w->os, &t, path, (iz)64<<20);
    if (!d.data) return "missing";
    Md5Sum h = md5(d);  // before a allocates over d
    return md5hex(a, h);
}

// Galaxy's partial of Beta, as Galaxy leaves one: allocated at full
// size, chunk 0 done, chunk 1 written but only marked in progress, chunk
// 2 not started (zeros). Returns the .download's MD5.
static Str qgalaxy(QWorld *w, Arena *a, Str body)
{
    Arena t   = *a;
    i64   c2  = 2 * CHUNK_SIZE;
    u8   *dl  = alloc<u8>(&t, body.len);  // zero past chunk 1
    copybytes(dl, body.data, (iz)c2);
    Str download = {dl, body.len};
    static u8 const st[] = {
        2, 3, 0, 0, 0,
        2, 1, 0, 0, 0, 1,
        1, 1, 0, 0, 0, 1,
        0, 1, 0, 0, 0, 0,
    };
    vput(w->os, "/lib/beta/!Temp/beta/setup_beta.exe.download", download);
    vput(w->os, "/lib/beta/!Temp/beta/setup_beta.exe.state", Str{(u8 *)st, countof(st)});
    return clone(a, md5hex(&t, md5(download)));
}

static Str qlooks(QWorld *w)
{
    Buf b(w->a);
    for (iz i = 0; i < w->q->looks.len; i++) {
        AdoptLook *l = w->q->looks.data + i;
        print(&b, l->status==OUT_ADOPTED ? Str{"adopted"} :
                  l->status==OUT_GALAXY  ? Str{"galaxy"}  :
                  l->status==OUT_BLOCKED ? Str{"blocked"} : Str{"other"});
        for (iz k = 0; k < l->it.members.len; k++) {
            if (l->it.members[k].note.len) {
                print(&b, ": ");
                print(&b, l->it.members[k].note);
            }
        }
        if (l->err.len) {
            print(&b, " err=");
            print(&b, l->err);
        }
    }
    return finish(&b);
}

static void test_adopt(Test *t)
{
    Str const DL = "/lib/beta/!Temp/beta/setup_beta.exe.download";
    Str const ST = "/lib/beta/!Temp/beta/setup_beta.exe.state";

    // A look changes nothing; adopting fetches only what Galaxy lacks
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 21<<20, 6);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        Str dl = qgalaxy(w, &a, body);
        qrestart(w, {});
        qview(w);
        expect(t, "adopt galaxy cat", catcodes(&a, &w->view, 1), "In Galaxy");
        AddSum s = queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        expect(t, "adopt skipped", istr(&a, s.galaxy), "1");

        i32 before = w->os->mutations;
        expect(t, "adopt look starts", istr(&a, queueadoptlook(w->q, &w->view, qsets(w, Q_BETA))), "1");
        qrun(w, 50);
        expect(t, "adopt look", qlooks(w),
               "adopted: Galaxy's partial: 1 of 3 chunks done, 1 in progress; "
               "2 of 2 match GOG's checksums; 1 chunk to fetch");
        expect(t, "adopt look changes nothing", istr(&a, w->os->mutations - before), "0");
        expect(t, "adopt look download", qmd5(w, &a, DL), dl);
        expect(t, "adopt look queue", qstates(w), "");

        s = queueadopt(w->q, &w->view, qsets(w, Q_BETA));
        expect(t, "adopt add", istr(&a, s.adopted), "1");
        expect(t, "adopt saved", find(os_read(w->os, &a, queuepath(w->app, &a), 1<<20), "\"adopt\":true")>=0 ? Str("adopt") : Str("not"), "adopt");
        vreqs(w->os);
        qrun(w, 300);
        expect(t, "adopt done", qstates(w), "1:done(placed)");
        expect(t, "adopt file", qsame(w->os, &a, "/lib/beta/setup_beta.exe", body), "same");
        Rec r = w->q->items[0].members[0].rec;
        expect(t, "adopt fetched", istr(&a, r.fetched), "1");
        expect(t, "adopt adopted", istr(&a, r.adopted), "1");
        expect(t, "adopt state gone", os_fileid(w->os, a, ST).ok ? Str("left") : Str("gone"), "gone");
        qstop(w);
    }

    // Galaxy running: the look and the adoption wait, changing nothing
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 21<<20, 6);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        Str dl = qgalaxy(w, &a, body);
        qrestart(w, {});
        qview(w);
        w->os->running = "GalaxyClient.exe";
        queueadoptlook(w->q, &w->view, qsets(w, Q_BETA));
        qsettle(w);
        expect(t, "adopt look galaxy", qlooks(w), "galaxy err=Galaxy is running (GalaxyClient.exe): close it first");
        i32 before = w->os->mutations;
        queueadopt(w->q, &w->view, qsets(w, Q_BETA));
        before = w->os->mutations;  // queue.json and nothing else
        qsettle(w);
        expect(t, "adopt held", qstates(w), "1:held(todo) why=Galaxy is running (GalaxyClient.exe): close it first");
        expect(t, "adopt held changes nothing", istr(&a, w->os->mutations - before), "0");
        expect(t, "adopt held download", qmd5(w, &a, DL), dl);
        w->os->running = {};
        qrun(w, 300);
        expect(t, "adopt after galaxy", qstates(w), "1:done(placed)");
        expect(t, "adopt after galaxy file", qsame(w->os, &a, "/lib/beta/setup_beta.exe", body), "same");
        qstop(w);
    }

    // Removing an adopted item leaves Galaxy's files where they are
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 21<<20, 6);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        Str dl = qgalaxy(w, &a, body);
        Str st = qmd5(w, &a, ST);
        qrestart(w, {});
        qview(w);
        queueadopt(w->q, &w->view, qsets(w, Q_BETA));
        for (i32 i = 0; i < 40 && w->q->items[0].members[0].adopt; i++) {
            queuefeed(w->q);
            enginepump(w->e, 0);
        }
        expect(t, "adopt remove taken", istr(&a, w->q->items[0].members[0].rec.adopted), "1");
        expect(t, "adopt remove", queueremove(w->q, w->q->items[0].id), Str{});
        qrun(w, 50);
        expect(t, "adopt removed", qstates(w), "");
        expect(t, "adopt removed download", qmd5(w, &a, DL), dl);
        expect(t, "adopt removed state", qmd5(w, &a, ST), st);
        qstop(w);
    }

    // GOG changed the file since Galaxy began it: blocked, partial kept
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 21<<20, 6);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        Str dl = qgalaxy(w, &a, body);
        qrestart(w, {});
        qview(w);
        queueadopt(w->q, &w->view, qsets(w, Q_BETA));
        for (i32 i = 0; i < 40 && w->q->items[0].members[0].adopt; i++) {
            queuefeed(w->q);
            enginepump(w->e, 0);
        }
        Str rebuilt = xbytes(&a, 3<<20, 7);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", rebuilt);  // newest routes win
        qrun(w, 100);
        expect(t, "adopt reissue", qstates(w), concat(&a, "1:blocked(todo) why=", ADOPTED_CHANGED));
        expect(t, "adopt reissue kept", qmd5(w, &a, DL), dl);
        qstop(w);
    }

    // Galaxy running, and its file in Beta's !Temp: Beta waits, Alpha not
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 3<<20, 8);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        Str exe   = xbytes(&a, 3<<20, 9);
        qfile(w, Q_ALPHA, "2", "alpha", "setup_alpha.exe", exe);
        Str bin   = xbytes(&a, 2<<20, 10);
        qfile(w, Q_ALPHA1, "2", "alpha", "setup_alpha-1.bin", bin);
        vput(w->os, "/lib/beta/!Temp/beta/other.bin.download", "x");
        qrestart(w, {});
        qview(w);
        w->os->running = "GalaxyCommunication.exe";
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        queueadd(w->q, &w->view, qsets(w, Q_ALPHA), 0);
        qsettle(w);
        expect(t, "gate held", qstates(w),
               "1:held(todo) why=waiting for Galaxy to close (GalaxyCommunication.exe is running) "
               "2:done(placed,placed)");
        expect(t, "gate nothing made", os_fileid(w->os, a, "/lib/beta/setup_beta.exe").ok ? Str("made") : Str("none"), "none");
        w->os->running = {};
        qrun(w, 300);
        expect(t, "gate released", qstates(w), "1:done(placed) 2:done(placed,placed)");
        qstop(w);
    }
}

// Wing Commander II's 35th Anniversary Edition: its !Temp paths pass
// 240 characters, its placed ones don't.
// A queue.json that is there but can't be read is never taken for no
// queue, which the next save would replace
static void test_queueunread(Test *t)
{
    Arena   a = t->perm;
    QWorld *w = qworld(&a);
    Str     p = queuepath(w->app, &a);
    vmkdir(w->os, p);  // present, yet no file to read
    i32 counts[POOL_COUNT] = {};
    counts[POOL_XFER] = 1;
    counts[POOL_BULK] = 1;
    counts[POOL_DISK] = 1;
    LibConfig c = {};
    c.root     = "/lib";
    c.rootid   = os_fileid(w->os, a, "/lib");
    c.writable = 1;
    w->fs = libfs(w->app, &a, &c);
    w->e  = newengine(w->app, counts, 0);
    w->q  = newqueue(w->app, w->e, w->fs, &a);
    expect(t, "queue unreadable", queueload(w->q), "queue.json could not be read");
    expect(t, "queue unreadable into", istr(&a, queuedinto(w->app, a, "alpha")), "1");
    enginequit(w->e);
}

static void test_longpath(Test *t)
{
    Arena  a = t->perm;
    Str    g = "wing_commander_ii_vengeance_of_the_kilrathi_35th_anniversary_edition_base";
    Member m = {};
    m.rec.file  = "setup_wing_commandertm_ii_vengeance_of_the_kilrathi_35th_anniversary_edition_v1.0_(95103).exe";
    m.rec.item  = 12;
    Item   it = {};
    it.folder = g;
    it.slug   = g;
    LongPath p = longestpath(&a, "G:/gog", &it, &m, PATH_BUDGET);
    expect(t, "longpath fits", p.path.data ? p.path : Str("fits"), "fits");
    p = longestpath(&a, "G:/gog", &it, &m, 180);
    expect(t, "longpath budget", istr(&a, p.limit), "180");
    Buf b(&a);
    for (i32 i = 0; i < 400; i++) putbyte(&b, 'x');  // past safename's
    it.folder = it.slug = finish(&b);
    m.rec.file = concat(&a, takehead(it.slug, 200), ".exe");
    p = longestpath(&a, "G:/gog", &it, &m, 1<<20);
    expect(t, "longpath temp", istr(&a, p.limit), istr(&a, TEMP_BUDGET));
}

static void test_bytesleft(Test *t)
{
    Arena  a = t->perm;
    Member ms[6] = {};
    for (i32 i = 0; i < 6; i++) {
        ms[i].rec.bytes = 100;
    }
    ms[0].job = 1;  ms[0].jobkind = JOB_FETCH;    ms[0].done = 30;    // 70
    ms[1].state = M_TODO;  ms[1].kept = 40;                           // 60
    ms[2].state = M_DOWNLOADED;  ms[2].job = 2;  ms[2].jobkind = JOB_READBACK;
    ms[3].state = M_STAGED;
    ms[4].state = M_TODO;                                             // paused
    ms[5].state = M_TODO;                                             // failed
    Item its[3] = {};
    its[0].state   = I_ACTIVE;
    its[0].members = {ms, 4, 4};
    its[1].state   = I_PAUSED;
    its[1].paused  = 1;
    its[1].members = {ms+4, 1, 1};
    its[2].state   = I_FAILED;
    its[2].members = {ms+5, 1, 1};
    expect(t, "left", istr(&a, bytesleft({its, 3, 3})), "130");
    its[0].state = I_QUEUED;
    ms[0]        = {};
    ms[0].rec.bytes = 100;
    expect(t, "left queued", istr(&a, bytesleft({its, 3, 3})), "160");
}

// verify.log read incrementally: only appended whole lines, the latest
// record per file, and a replaced log noticed.
static Str vlookup(Arena *a, VerifyLog *v, Str rel)
{
    Verified *f = upsert(&v->map, verifykey(a, "F:/gog", rel, 10, 5), 0);
    if (!f) return "none";
    return concat(a, concat(a, takehead(f->md5, 1), "@"), istr(a, f->t));
}

static void test_verifylog(Test *t)
{
    Arena  a       = t->perm;
    App   *app     = newapp(&a);
    Str    path    = concat(&a, app->datadir, "/verify.log");
    Arena  perm    = carve(&a, 1<<20);
    Arena  scratch = carve(&a, VERIFY_ROOM);
    Str    rec[]   = {
        R"({"root":"F:/gog","path":"a/x.exe","md5":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","size":10,"mtime":5,"t":1})" "\n",
        R"({"root":"F:/gog","path":"A/X.exe","md5":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","size":10,"mtime":5,"t":2})" "\n",
        R"({"root":"F:/gog","path":"b/y.exe","md5":"cccccccccccccccccccccccccccccccc","size":10,"mtime":5,"t":3})" "\n",
        R"({"root":"F:/gog","path":"c/z.exe","md5":"dddddddddddddddddddddddddddddddd","size":10,"mtime":5,"t":4})",
    };
    VerifyLog v = {};
    expect(t, "verifylog missing", istr(&a, readverified(app, &perm, scratch, &v)), "1");
    expect(t, "verifylog missing map", vlookup(&a, &v, "a/x.exe"), "none");

    Str text = rec[0];
    vput(app->os, path, text);
    expect(t, "verifylog first", istr(&a, readverified(app, &perm, scratch, &v)), "1");
    expect(t, "verifylog first x", vlookup(&a, &v, "a/x.exe"), "a@1");
    byte *mark = perm.beg;

    // The same file again, another, and a line still being written
    text = concat(&a, concat(&a, concat(&a, text, rec[1]), rec[2]), rec[3]);
    vput(app->os, path, text);
    expect(t, "verifylog tail", istr(&a, readverified(app, &perm, scratch, &v)), "1");
    expect(t, "verifylog tail x", vlookup(&a, &v, "a/x.exe"), "b@2");
    expect(t, "verifylog tail y", vlookup(&a, &v, "b/y.exe"), "c@3");
    expect(t, "verifylog tail partial", vlookup(&a, &v, "c/z.exe"), "none");
    expect(t, "verifylog tail offset", istr(&a, v.offset), istr(&a, text.len - rec[3].len));
    iz grew = perm.beg - mark;
    expect(t, "verifylog tail kept", istr(&a, grew>0 && grew<1024), "1");  // y only

    text = concat(&a, text, "\n");
    vput(app->os, path, text);
    expect(t, "verifylog done", istr(&a, readverified(app, &perm, scratch, &v)), "1");
    expect(t, "verifylog done z", vlookup(&a, &v, "c/z.exe"), "d@4");
    expect(t, "verifylog done offset", istr(&a, v.offset), istr(&a, text.len));

    // Replaced by a shorter log: read again from the start
    vput(app->os, path, rec[2]);
    expect(t, "verifylog replaced", istr(&a, readverified(app, &perm, scratch, &v)), "0");
    perm = carve(&a, 1<<20);
    v    = {};
    expect(t, "verifylog reread", istr(&a, readverified(app, &perm, scratch, &v)), "1");
    expect(t, "verifylog reread x", vlookup(&a, &v, "a/x.exe"), "none");
    expect(t, "verifylog reread y", vlookup(&a, &v, "b/y.exe"), "c@3");
}

// A verify.log record for a file, as verifyrecord writes them.
static Str vrecord(Arena *a, Str rel, i64 t)
{
    Buf b(a);
    print(&b, "{\"t\":");
    print(&b, t);
    print(&b, ",\"root\":\"F:/gog\",\"path\":\"");
    print(&b, rel);
    print(&b, "\",\"size\":10,\"mtime\":5,\"md5\":\"0123456789abcdef0123456789abcdef\"}\n");
    return finish(&b);
}

// verify.log compacted to each file's latest record, verbatim and in
// order, only once enough of it is superseded, from what the reader
// already counted.
static Str compacted(App *app, VerifyLog *v, Arena *perm, Arena scr)
{
    if (!readverified(app, perm, scr, v)) return "stale";
    return istr(perm, compactverified(app, v));
}

static void test_compactverified(Test *t)
{
    Arena  a    = t->perm;
    App   *app  = newapp(&a);
    Str    path = concat(&a, app->datadir, "/verify.log");
    Arena  perm = carve(&a, 1<<20);
    Arena  scr  = carve(&a, VERIFY_ROOM);

    VerifyLog v = {};
    expect(t, "compact missing", compacted(app, &v, &perm, scr), "0");

    Buf few(&a);
    for (i32 i = 0; i < 10; i++) {
        print(&few, vrecord(&a, "a/x.exe", i));
    }
    vput(app->os, path, finish(&few));
    expect(t, "compact few", compacted(app, &v, &perm, scr), "0");
    expect(t, "compact few counted", istr(&a, v.dropped), "9");
    expect(t, "compact few kept", istr(&a, os_read(app->os, &a, path, 1<<20).len), istr(&a, few.len));

    // Three passes over 1,000 files, junk among them, a record whose
    // name differs only in case, and a last line still being written
    Buf log(&a, 1<<20);
    Buf want(&a, 1<<20);
    for (i32 pass = 0; pass < 3; pass++) {
        for (i32 i = 0; i < 1000; i++) {
            Arena s   = a;
            Str   rel = concat(&s, concat(&s, "g", istr(&s, i)), "/setup.exe");
            Str   rec = vrecord(&s, rel, pass);
            print(&log, rec);
            if (pass == 2) print(&want, rec);
            if (i%200 == 0) print(&log, "not json\n");
        }
    }
    Str upper = vrecord(&a, "G7/SETUP.EXE", 3);
    print(&log, upper);
    print(&log, "{\"t\":4,\"root\"");
    Str text = finish(&log);
    vput(app->os, path, text);

    perm = carve(&a, 1<<20);
    v    = {};
    VerifyLog other = {};  // another reader, before the rewrite
    Arena     operm = carve(&a, 1<<20);
    expect(t, "compact other", istr(&a, readverified(app, &operm, scr, &other)), "1");
    expect(t, "compact dropped", compacted(app, &v, &perm, scr), "2016");  // 2000 + 15 + g7

    // The last pass, less g7 (superseded by its upper-case record), then
    // that record and the unfinished line
    Str got  = os_read(app->os, &a, path, 1<<22);
    Str last = finish(&want);
    Str g7   = vrecord(&a, "g7/setup.exe", 2);
    iz  at   = find(last, g7);
    Str exp  = concat(&a, takehead(last, at), cuthead(last, at+g7.len));
    exp = concat(&a, concat(&a, exp, upper), "{\"t\":4,\"root\"");
    expect(t, "compact text", got==exp ? Str("same") : got, "same");

    // The compacting reader is up to date with the new log; another
    // reads it again
    expect(t, "compact current", istr(&a, readverified(app, &perm, scr, &v)), "1");
    expect(t, "compact lines", istr(&a, v.lines), "1000");
    Verified *f = upsert(&v.map, verifykey(&a, "F:/gog", "g7/setup.exe", 10, 5), 0);
    expect(t, "compact latest", f ? istr(&a, f->t) : Str("none"), "3");
    f = upsert(&v.map, verifykey(&a, "F:/gog", "g999/setup.exe", 10, 5), 0);
    expect(t, "compact latest other", f ? istr(&a, f->t) : Str("none"), "2");
    expect(t, "compact other stale", istr(&a, readverified(app, &operm, scr, &other)), "0");
    expect(t, "compact again", compacted(app, &v, &perm, scr), "0");

    // Appended to after the rewrite, then compacted again: the records
    // kept the first time moved, and are found where they now are
    Buf more(&a, 1<<20);
    print(&more, got);
    print(&more, "\n");  // the unfinished line ends, unreadable
    Buf want2(&a, 1<<20);
    for (i32 pass = 4; pass < 7; pass++) {
        for (i32 i = 500; i < 1000; i++) {
            Arena s   = a;
            Str   rel = concat(&s, concat(&s, "g", istr(&s, i)), "/setup.exe");
            Str   rec = vrecord(&s, rel, pass);
            print(&more, rec);
            if (pass == 6) print(&want2, rec);
        }
    }
    vput(app->os, path, finish(&more));
    expect(t, "compact second", compacted(app, &v, &perm, scr), "1501");  // 1500 + 1
    Str got2 = os_read(app->os, &a, path, 1<<22);
    iz  half = find(exp, vrecord(&a, "g500/setup.exe", 2));
    Str exp2 = concat(&a, concat(&a, takehead(exp, half), upper), finish(&want2));
    expect(t, "compact second text", got2==exp2 ? Str("same") : got2, "same");
    expect(t, "compact regions", istr(&a, app->regions), "0");
}

static void test_queue(Test *t)
{
    // Finalize's recheck can't reach GOG: held, then placed once it can,
    // not left failed until someone retries (review #81)
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 1<<20, 9);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qrestart(w, "503@recheck:1");
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        qrun(w, 300);
        expect(t, "queue recheck held", qstates(w), "1:done(placed)");
        expect(t, "queue recheck file", qsame(w->os, &a, "/lib/beta/setup_beta.exe", body), "same");
        qstop(w);
    }

    // One file name in one folder from three sets (here versions): the
    // same file is fetched once, and another at that name blocks
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        fixdetails(w->app, 2, R"({"downloads":[)"
            R"(["English",{"windows":[{"manualUrl":"/downloads/beta/en1installer0","name":"Beta","version":"1","size":"1 MB"}]}],)"
            R"(["German",{"windows":[{"manualUrl":"/downloads/beta/de1installer0","name":"Beta","version":"2","size":"1 MB"}]}],)"
            R"(["French",{"windows":[{"manualUrl":"/downloads/beta/fr1installer0","name":"Beta","version":"3","size":"1 MB"}]}]],)"
            R"("extras":[],"dlcs":[]})");
        Str body  = xbytes(&a, 1<<20, 7);
        Str other = xbytes(&a, 1<<20, 8);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qfile(w, "/downloads/beta/de1installer0", "2", "beta", "setup_beta.exe", body);
        qfile(w, "/downloads/beta/fr1installer0", "3", "beta", "setup_beta.exe", other);
        qrestart(w, {});
        qview(w);
        AddSum en = queueadd(w->q, &w->view, qsets(w, Q_BETA), 1);
        expect(t, "queue samename en", addstr(&a, en), "1 items 1 files 1048576 bytes 0 checks 0 queued 0 resumed");
        AddSum de = queueadd(w->q, &w->view, qsets(w, "/downloads/beta/de1installer0"), 1);
        expect(t, "queue samename de", addstr(&a, de), "0 items 0 files 0 bytes 0 checks 1 queued 0 resumed");
        AddSum fr = queueadd(w->q, &w->view, qsets(w, "/downloads/beta/fr1installer0"), 1);
        expect(t, "queue samename fr", concat(&a, addstr(&a, fr), istr(&a, fr.blocked)),
               "1 items 0 files 0 bytes 0 checks 0 queued 0 resumed1");
        expect(t, "queue samename states", qstates(w),
               "1:queued(todo) 2:blocked(todo) why=setup_beta.exe is queued at another size or checksum");
        qstop(w);
    }

    // A file left to another item: removing that one blocks this one,
    // which would otherwise finish without it; and while an item is
    // being removed, nothing is left to it
    for (i32 removing = 0; removing < 2; removing++) {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        fixdetails(w->app, 2, R"({"downloads":[)"
            R"(["English",{"windows":[{"manualUrl":"/downloads/beta/en1installer0","name":"Beta","version":"1","size":"1 MB"}]}],)"
            R"(["German",{"windows":[{"manualUrl":"/downloads/beta/de1installer0","name":"Beta","version":"2","size":"1 MB"},)"
            R"({"manualUrl":"/downloads/beta/de1installer1","name":"Beta","version":"2","size":"1 MB"}]}]],)"
            R"("extras":[],"dlcs":[]})");
        Str body = xbytes(&a, 1<<20, 7);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qfile(w, "/downloads/beta/de1installer0", "2", "beta", "setup_beta.exe", body);
        qfile(w, "/downloads/beta/de1installer1", "2", "beta", "setup_beta-1.bin", xbytes(&a, 1<<20, 9));
        qrestart(w, {});
        w->q->paused = 1;  // nothing runs: only the bookkeeping
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 1);
        if (removing) {
            expect(t, "queue shares remove first", queueremove(w->q, 1), Str{});
        }
        AddSum de = queueadd(w->q, &w->view, qsets(w, "/downloads/beta/de1installer0"), 1);
        Item  *it = itembyid(w->q, 2);
        if (!removing) {
            expect(t, "queue shares files", istr(&a, de.files), "1");
            expect(t, "queue shares id", istr(&a, it && it->shares.len==1 ? it->shares[0] : 0), "1");
            expect(t, "queue shares remove", queueremove(w->q, 1), Str{});
            expect(t, "queue shares blocked", it ? it->why : Str{},
                   "item 1 was fetching some of its files and was removed: remove this and add it again");
        } else {
            expect(t, "queue shares removing", it ? it->why : Str{},
                   "setup_beta.exe is being removed from the queue: add this again after");
        }
        qstop(w);
    }

    // Beta is missing: queued, fetched, read back, placed, recorded
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 12<<20, 4);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qrestart(w, {});
        qview(w);
        AddSum s = queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        expect(t, "queue add", addstr(&a, s), "1 items 1 files 12582912 bytes 0 checks 0 queued 0 resumed");
        expect(t, "queue add saved", os_read(w->os, &a, queuepath(w->app, &a), 1<<20).len>0 ? Str("saved") : Str("not"), "saved");
        AddSum again = queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        expect(t, "queue add dedup", addstr(&a, again), "0 items 0 files 0 bytes 0 checks 1 queued 0 resumed");
        qrun(w, 200);
        expect(t, "queue beta", qstates(w), "1:done(placed)");
        expect(t, "queue beta file", qsame(w->os, &a, "/lib/beta/setup_beta.exe", body), "same");
        expect(t, "queue beta temp gone", os_list(w->os, &a, "/lib/beta/!Temp") ? Str("left") : Str("gone"), "gone");
        Str vlog = os_read(w->os, &a, concat(&a, w->app->datadir, "/verify.log"), 1<<20);
        expect(t, "queue beta verify.log", cut(vlog, '\n').ok && cut(vlog, '"').ok ? Str("one") : vlog, "one");

        // A finished item keeps a stale view from queueing it again
        AddSum stale = queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        expect(t, "queue add stale", addstr(&a, stale), "0 items 0 files 0 bytes 0 checks 1 queued 0 resumed");

        // queue.json across a restart: the done item, and the next id
        qstop(w);
        expect(t, "queue regions", istr(&a, w->app->regions), "0");
        qrestart(w, {});
        expect(t, "queue reload", qstates(w), "1:done(placed)");
        expect(t, "queue reload next", istr(&a, w->q->next), "2");
        expect(t, "queue clear", istr(&a, queuecleardone(w->q)), "1");
        queuefeed(w->q);
        qrestart(w, {});
        expect(t, "queue cleared", qstates(w), "");
        expect(t, "queue cleared next", istr(&a, w->q->next), "2");
    }

    // Alpha's exe was rebuilt at another size; its -1.bin matches in size
    // and is checked: identical, so kept, and linked into old/<date>/
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str exe   = xbytes(&a, 3<<20, 2);
        qfile(w, Q_ALPHA, "2", "alpha", "setup_alpha.exe", exe);
        Str bin   = xbytes(&a, 12<<20, 3);
        qfile(w, Q_ALPHA1, "2", "alpha", "setup_alpha-1.bin", bin);
        Str oldexe = xbytes(&a, (3<<20) - 7, 5);
        VFile *ov = vput(w->os, "/lib/alpha/setup_alpha.exe", oldexe);
        ov->node->mtime = (i64)18046 * 86400000;  // 2019-05-30
        VFile *ob = vput(w->os, "/lib/alpha/setup_alpha-1.bin", bin);
        ob->node->mtime = (i64)18017 * 86400000;  // 2019-05-01
        qrestart(w, {});
        qview(w);
        AddSum s = queueadd(w->q, &w->view, qsets(w, Q_ALPHA), 0);
        expect(t, "queue reissue add", addstr(&a, s), "1 items 1 files 3145728 bytes 1 checks 0 queued 0 resumed");
        expect(t, "queue reissue checking", qstates(w), "1:checking(todo,todo)");
        qrun(w, 300);
        expect(t, "queue reissue", qstates(w), "1:done(placed,keep)");
        expect(t, "queue reissue new", qsame(w->os, &a, "/lib/alpha/setup_alpha.exe", exe), "same");
        expect(t, "queue reissue old", qsame(w->os, &a, "/lib/alpha/old/2019-05-30/setup_alpha.exe", oldexe), "same");
        FileId kept = os_fileid(w->os, a, "/lib/alpha/setup_alpha-1.bin");
        FileId link = os_fileid(w->os, a, "/lib/alpha/old/2019-05-30/setup_alpha-1.bin");
        expect(t, "queue reissue link", sameid(kept, link) ? Str("linked") : Str("not"), "linked");
        qstop(w);
    }

    // A crash after the first chunk: the next process reconciles, then
    // fetches only what is left
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 21<<20, 4);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qrestart(w, "exit@chunk:1");
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        Jmp jb;
        w->os->exitjmp = &jb;
        volatile b32 crashed = 0;
        if (!testsetjmp(jb)) {
            qrun(w, 200);
        } else {
            crashed = 1;
        }
        w->os->exitjmp = 0;
        expect(t, "queue crash", crashed ? Str("crashed") : Str("ran"), "crashed");
        qrestart(w, {});
        expect(t, "queue crash reload", qstates(w), "1:queued(todo)");
        vreqs(w->os);
        qrun(w, 300);
        expect(t, "queue crash done", qstates(w), "1:done(placed)");
        expect(t, "queue crash file", qsame(w->os, &a, "/lib/beta/setup_beta.exe", body), "same");
        Rec r = w->q->items[0].members[0].rec;
        expect(t, "queue crash fetched", istr(&a, r.fetched), "2");  // of 3
        qstop(w);
    }

    // Staged, but the record of it lost: a crash between the stage and
    // the save after it, or Galaxy finishing magog's partial in !Temp.
    // Reconcile hashes the file, with both read-ahead pieces (review #25).
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 31<<20, 5);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qrestart(w, "exit@chunk:1");
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        Jmp jb;
        w->os->exitjmp = &jb;
        volatile b32 crashed = 0;
        if (!testsetjmp(jb)) {
            qrun(w, 200);
        } else {
            crashed = 1;
        }
        w->os->exitjmp = 0;
        expect(t, "queue lost stage crash", crashed ? Str("crashed") : Str("ran"), "crashed");
        Str part   = "/lib/beta/!Temp/beta/setup_beta.exe.download";
        Str staged = "/lib/beta/!Temp/beta/setup_beta.exe";
        expect(t, "queue lost stage partial", vfind(w->os, part, 0) ? Str("found") : Str("missing"), "found");
        vput(w->os, part, body);
        expect(t, "queue lost stage move", istr(&a, os_move(w->os, a, part, staged, {})), "1");
        qrestart(w, {});
        qrun(w, 300);
        expect(t, "queue lost stage done", qstates(w), "1:done(placed)");
        expect(t, "queue lost stage file", qsame(w->os, &a, "/lib/beta/setup_beta.exe", body), "same");
        qstop(w);
    }

    // The same, but the staged file can't be read while reconciling (held
    // by another program): the record stays, and the item waits rather
    // than forgetting its own file and fetching it again (review #80)
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 31<<20, 5);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qrestart(w, "exit@chunk:1");
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        Jmp jb;
        w->os->exitjmp = &jb;
        volatile b32 crashed = 0;
        if (!testsetjmp(jb)) {
            qrun(w, 200);
        } else {
            crashed = 1;
        }
        w->os->exitjmp = 0;
        expect(t, "queue unread stage crash", crashed ? Str("crashed") : Str("ran"), "crashed");
        Str part   = "/lib/beta/!Temp/beta/setup_beta.exe.download";
        Str staged = "/lib/beta/!Temp/beta/setup_beta.exe";
        vput(w->os, part, body);
        expect(t, "queue unread stage move", istr(&a, os_move(w->os, a, part, staged, {})), "1");
        iz lock = os_lockfile(w->os, a, staged);
        qrestart(w, {});
        qsettle(w);
        expect(t, "queue unread stage held", qstates(w), "1:held(todo) why=setup_beta.exe: could not open it");
        os_fclose(w->os, lock);
        qrun(w, 300);
        expect(t, "queue unread stage done", qstates(w), "1:done(placed)");
        expect(t, "queue unread stage file", qsame(w->os, &a, "/lib/beta/setup_beta.exe", body), "same");
        qstop(w);
    }

    // Galaxy finished magog's partial and moved it into the game folder,
    // as it did on F:/gog: after a crash (reconcile) or a pause (the next
    // read-back, or the next fetch of a partial), the file there is
    // checked against GOG's checksums and kept, or, if it doesn't match,
    // fetched anew with the other archived
    for (i32 n = 0; n < 6; n++) {
        i32 mode   = n % 3;  // 0 crash, 1 paused downloaded, 2 paused partial
        b32 paused = mode != 0;
        b32 bad    = n >= 3;
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 31<<20, 4);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qrestart(w, paused ? Str{} : Str{"exit@chunk:1"});
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        if (paused) {
            for (i32 i = 0; i < 40 && !w->q->items[0].members[0].rec.part.ok; i++) {
                queuefeed(w->q);
                enginepump(w->e, 0);
            }
            queuepause(w->q, 1);
            qrun(w, 100);
            expect(t, "queue galaxy paused", qstates(w), "1:paused(downloaded)");
            if (mode == 2) {
                // As if paused before its last chunk: it reopens the part
                Member *m = w->q->items[0].members.data;
                m->state  = M_TODO;
            }
        } else {
            Jmp jb;
            w->os->exitjmp = &jb;
            volatile b32 crashed = 0;
            if (!testsetjmp(jb)) {
                qrun(w, 200);
            } else {
                crashed = 1;
            }
            w->os->exitjmp = 0;
            expect(t, "queue galaxy crash", crashed ? Str("crashed") : Str("ran"), "crashed");
        }

        // Galaxy: the rest written in place, renamed in !Temp, then into
        // the game folder, and !Temp/beta deleted with the .state
        Str    dl   = "/lib/beta/!Temp/beta/setup_beta.exe.download";
        Str    fin  = "/lib/beta/setup_beta.exe";
        FileId part = os_fileid(w->os, a, dl);
        expect(t, "queue galaxy part", part.ok ? Str("ok") : Str("none"), "ok");
        Str data = clone(&a, body);
        data.data[CHUNK_SIZE+5] ^= (u8)bad;
        iz fd = os_fopen(w->os, a, dl, FOPEN_UPDATE);
        os_fwrite(w->os, fd, data, 0);
        os_fclose(w->os, fd);
        os_move(w->os, a, dl, "/lib/beta/!Temp/beta/setup_beta.exe", part);
        os_move(w->os, a, "/lib/beta/!Temp/beta/setup_beta.exe", fin, part);
        os_remove(w->os, a, "/lib/beta/!Temp/beta/setup_beta.exe.state", {});
        os_rmdir(w->os, a, "/lib/beta/!Temp/beta");
        i64 before = w->q->items[0].members[0].rec.fetched;

        if (paused) {
            queuepause(w->q, 0);
        } else {
            qrestart(w, {});
        }
        qrun(w, 300);
        Rec r = w->q->items[0].members[0].rec;
        expect(t, "queue galaxy file", qsame(w->os, &a, fin, body), "same");
        expect(t, "queue galaxy temp", os_stat(w->os, a, "/lib/beta/!Temp").exists ? Str("left") : Str("gone"), "gone");
        if (!bad) {
            expect(t, "queue galaxy kept", qstates(w), "1:done(keep)");
            expect(t, "queue galaxy no fetch", istr(&a, r.fetched - before), "0");
            expect(t, "queue galaxy same id", sameid(os_fileid(w->os, a, fin), part) ? Str("same") : Str("other"), "same");

            // A sidecar left from before the check (reconcile saved it
            // with staged cleared) never replaces what only the queue
            // recorded about a kept member (review #134)
            Rec stale    = r;
            stale.staged = {};
            stale.mtime  = 0;
            stale.gotmd5 = {};
            saverec(w->app, a, &stale);
            qrestart(w, {});
            Rec now = w->q->items[0].members[0].rec;
            expect(t, "queue galaxy kept staged", sameid(now.staged, r.staged) ? Str("same") : Str("lost"), "same");
            expect(t, "queue galaxy kept mtime", istr(&a, now.mtime==r.mtime && r.mtime), "1");
            expect(t, "queue galaxy kept md5", now.gotmd5==r.gotmd5 && r.gotmd5.len ? Str("same") : Str("lost"), "same");
        } else {
            expect(t, "queue galaxy refetched", qstates(w), "1:done(placed)");
            expect(t, "queue galaxy fetched", istr(&a, r.fetched - before), "4");
            Dirent *old  = os_list(w->os, &a, "/lib/beta/old");
            Str     kept = old ? concat(&a, concat(&a, "/lib/beta/old/", old->name), "/setup_beta.exe") : Str{};
            expect(t, "queue galaxy archived", old ? qsame(w->os, &a, kept, data) : Str("none"), "same");
        }
        qstop(w);
    }

    // A crash at each step of placing (one file: one step), or of the
    // sweep after it (!Temp/beta, then !Temp): the next process finishes
    // the saved plan instead of fetching again, then sweeps
    for (i32 n = 1; n <= 3; n++) {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 1<<20, 6);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        Buf fb(&a);
        print(&fb, n==1 ? Str("exit@step:1") : n==2 ? Str("exit@sweep:1") : Str("exit@sweep:2"));
        qrestart(w, finish(&fb));
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        Jmp jb;
        w->os->exitjmp = &jb;
        volatile b32 crashed = 0;
        if (!testsetjmp(jb)) {
            qrun(w, 200);
        } else {
            crashed = 1;
        }
        w->os->exitjmp = 0;
        expect(t, "queue step crash", crashed ? Str("crashed") : Str("ran"), "crashed");
        if (n >= 2) {
            // The sweep's leftovers come back from queue.json alone
            Str qj = os_read(w->os, &a, queuepath(w->app, &a), 1<<20);
            b32 has = 0;
            for (iz i = 0; !has && i+10 <= qj.len; i++) {
                has = Str{qj.data+i, 10} == "\"leftover\"";
            }
            expect(t, "queue sweep crash saved", istr(&a, has), "1");
        }
        qrestart(w, {});
        qrun(w, 300);
        expect(t, "queue step crash done", qstates(w), "1:done(placed)");
        expect(t, "queue step crash file", qsame(w->os, &a, "/lib/beta/setup_beta.exe", body), "same");
        Rec r = w->q->items[0].members[0].rec;
        expect(t, "queue step crash fetched once", istr(&a, r.fetched), "1");
        expect(t, "queue step crash temp", os_stat(w->os, a, "/lib/beta/!Temp").isdir ? Str("left") : Str("gone"), "gone");
        qstop(w);
    }

    // Pause stops the download and keeps it; resume finishes it
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 31<<20, 4);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qrestart(w, {});
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        for (i32 i = 0; i < 40 && !w->q->items[0].members[0].rec.part.ok; i++) {
            queuefeed(w->q);
            enginepump(w->e, 0);
        }
        queuepause(w->q, 1);
        qrun(w, 100);
        expect(t, "queue paused", qstates(w), "1:paused(downloaded)");
        expect(t, "queue paused partial", os_stat(w->os, a, "/lib/beta/!Temp/beta/setup_beta.exe.download").exists ? Str("kept") : Str("gone"), "kept");
        expect(t, "queue paused saved", cut(os_read(w->os, &a, queuepath(w->app, &a), 1<<20), 'p').ok ? Str("saved") : Str("not"), "saved");
        queuepause(w->q, 0);
        qrun(w, 300);
        expect(t, "queue resumed", qstates(w), "1:done(placed)");
        qstop(w);
    }

    // Remove discards the partial and the folders it made, then the item
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 31<<20, 4);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qrestart(w, {});
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        for (i32 i = 0; i < 40 && !w->q->items[0].members[0].rec.part.ok; i++) {
            queuefeed(w->q);
            enginepump(w->e, 0);
        }
        expect(t, "queue remove", queueremove(w->q, 1).data ? Str("refused") : Str("ok"), "ok");
        qrun(w, 100);
        expect(t, "queue removed", qstates(w), "");
        expect(t, "queue removed folder", os_stat(w->os, a, "/lib/beta").exists ? Str("left") : Str("gone"), "gone");
        qstop(w);
    }

    // A quit while removing: the removal is saved, and the next run
    // finishes it rather than downloading the item again (review #73).
    // (0: right away; 1: its discard queued, not yet run)
    for (i32 feeds = 0; feeds < 2; feeds++) {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 31<<20, 4);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qrestart(w, {});
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        for (i32 i = 0; i < 40 && !w->q->items[0].members[0].rec.part.ok; i++) {
            queuefeed(w->q);
            enginepump(w->e, 0);
        }
        expect(t, "queue quit removing", queueremove(w->q, 1).data ? Str("refused") : Str("ok"), "ok");
        for (i32 i = 0; i < feeds; i++) {
            queuefeed(w->q);
        }
        qstop(w);
        if (w->app->actlogok) {
            os_fclose(w->os, w->app->actlog);  // as the process exits
        }
        qrestart(w, {});
        qrun(w, 300);
        expect(t, "queue quit removed", qstates(w), "");
        expect(t, "queue quit removed folder", os_stat(w->os, a, "/lib/beta").exists ? Str("left") : Str("gone"), "gone");
        qstop(w);
    }

    // A finished item stops its set being queued again only while its
    // files are still in place, and only in its own library (review #74)
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 2<<20, 7);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qrestart(w, {});
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        qrun(w, 300);
        expect(t, "queue redo done", qstates(w), "1:done(placed)");
        AddSum s = queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        expect(t, "queue redo stale view", istr(&a, s.items), "0");
        expect(t, "queue redo gone", istr(&a, os_remove(w->os, a, "/lib/beta/setup_beta.exe", {})), "1");
        qview(w);
        s = queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        expect(t, "queue redo removed", istr(&a, s.items), "1");
        qrun(w, 300);
        expect(t, "queue redo again", qstates(w), "1:done(placed) 2:done(placed)");
        expect(t, "queue redo file", qsame(w->os, &a, "/lib/beta/setup_beta.exe", body), "same");
        qstop(w);

        // Another library's queue, all finished: none of it loads here
        Str path = queuepath(w->app, &a);
        Str text = os_read(w->os, &a, path, 1<<20);
        iz  at   = find(text, "\"root\":\"/lib\"");
        expect(t, "queue redo root", istr(&a, at>=0), "1");
        Str moved = concat(&a, concat(&a, Str{text.data, at}, "\"root\":\"/lib2\""),
                           Str{text.data+at+13, text.len-at-13});
        vput(w->os, path, moved);
        qrestart(w, {});
        expect(t, "queue redo foreign", qstates(w), "");
        qstop(w);
    }

    // After a restart, removal is accepted before and during the
    // reconcile, and waits for it before discarding
    // (2: the old process still holds actions.log, so nothing can be
    // removed: it blocks, its files still recorded, never orphaned)
    for (i32 during = 0; during < 3; during++) {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 31<<20, 4);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qrestart(w, {});
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        for (i32 i = 0; i < 40 && !w->q->items[0].members[0].rec.part.ok; i++) {
            queuefeed(w->q);
            enginepump(w->e, 0);
        }
        queuepause(w->q, 1);
        qrun(w, 100);
        qstop(w);
        if (w->app->actlogok && during<2) {
            os_fclose(w->os, w->app->actlog);  // as the process exits
        }
        qrestart(w, {});
        if (during == 1) {
            queuefeed(w->q);  // starts the reconcile
        }
        Str names[] = {"queue remove unreconciled", "queue remove reconciling", "queue remove refused"};
        Str name = names[during];
        expect(t, name, queueremove(w->q, 1).data ? Str("refused") : Str("ok"), "ok");
        qrun(w, 200);
        if (during < 2) {
            expect(t, concat(&a, name, " gone"), qstates(w), "");
            expect(t, concat(&a, name, " folder"), os_stat(w->os, a, "/lib/beta").exists ? Str("left") : Str("gone"), "gone");
        } else {
            Item *it = w->q->items.data;
            expect(t, concat(&a, name, " blocked"), it->state==I_BLOCKED && !it->removing ? Str("blocked") : qstates(w), "blocked");
            expect(t, concat(&a, name, " recorded"), it->members[0].rec.part.ok ? Str("recorded") : Str("forgotten"), "recorded");
            expect(t, concat(&a, name, " partial"), os_stat(w->os, a, "/lib/beta/!Temp/beta/setup_beta.exe.download").exists ? Str("kept") : Str("gone"), "kept");
        }
        qstop(w);
    }

    // A discard (a reissue's, say) that can't remove the partial blocks
    // the item instead of fetching over it, and runs again on Retry
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 31<<20, 4);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qrestart(w, {});
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        for (i32 i = 0; i < 40 && !w->q->items[0].members[0].rec.part.ok; i++) {
            queuefeed(w->q);
            enginepump(w->e, 0);
        }
        queuepause(w->q, 1);
        qrun(w, 100);
        qstop(w);
        App *old = w->app;  // its process still holds actions.log
        qrestart(w, {});
        qrun(w, 100);       // reconciled while paused
        Member *m = w->q->items[0].members.data;
        FileId  was = m->rec.part;
        m->discard = 1;
        m->state   = M_TODO;
        queuepause(w->q, 0);
        qrun(w, 200);
        Item *it = w->q->items.data;
        m = it->members.data;
        expect(t, "queue discard refused", it->state==I_BLOCKED ? Str("blocked") : qstates(w), "blocked");
        expect(t, "queue discard pending", m->discard ? Str("pending") : Str("dropped"), "pending");
        expect(t, "queue discard kept", sameid(m->rec.part, was) ? Str("same") : Str("changed"), "same");
        os_fclose(w->os, old->actlog);  // that process exits
        w->app->actlogok = 0;
        expect(t, "queue discard retry", queueretry(w->q, 1) ? Str("ok") : Str("refused"), "ok");
        qrun(w, 300);
        expect(t, "queue discard retried", qstates(w), "1:done(placed)");
        qstop(w);
    }

    // A removal where one member's partial can't go is called off; the
    // member whose files went is fetched again, so Retry finishes it
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str exe   = xbytes(&a, 3<<20, 6);
        Str bin   = xbytes(&a, 31<<20, 7);
        qfile(w, Q_ALPHA,  "2", "alpha", "setup_alpha.exe", exe);
        qfile(w, Q_ALPHA1, "2", "alpha", "setup_alpha-1.bin", bin);
        qrestart(w, {});
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_ALPHA), 0);
        Item *it = w->q->items.data;
        expect(t, "queue split members", it->members.len==2 ? Str("2") : Str("not 2"), "2");
        for (i32 i = 0; i < 200; i++) {
            Member *m0 = it->members.data;
            b32 binpart = os_stat(w->os, a, "/lib/alpha/!Temp/alpha/setup_alpha-1.bin.download").exists;
            if (m0->state>=M_DOWNLOADED && !m0->job && binpart) break;
            queuefeed(w->q);
            enginepump(w->e, 0);
        }
        queuepause(w->q, 1);
        qrun(w, 100);
        it = w->q->items.data;
        expect(t, "queue split ready", it->members[0].state>=M_DOWNLOADED && it->members[1].rec.part.ok ? Str("ready") : qstates(w), "ready");
        iz hold = os_fopen(w->os, a, "/lib/alpha/!Temp/alpha/setup_alpha-1.bin.download", FOPEN_UPDATE);
        expect(t, "queue split hold", hold!=-1 ? Str("held") : Str("not held"), "held");
        expect(t, "queue split remove", queueremove(w->q, 1).data ? Str("refused") : Str("ok"), "ok");
        qrun(w, 200);
        it = w->q->items.data;
        expect(t, "queue split blocked", it->state==I_BLOCKED && !it->removing ? Str("blocked") : qstates(w), "blocked");
        expect(t, "queue split refetch", it->members[0].state==M_TODO && !it->members[0].discard ? Str("todo") : qstates(w), "todo");
        expect(t, "queue split kept", it->members[1].rec.part.ok && it->members[1].discard ? Str("kept") : qstates(w), "kept");
        os_fclose(w->os, hold);
        queuepause(w->q, 0);
        expect(t, "queue split retry", queueretry(w->q, 1) ? Str("ok") : Str("refused"), "ok");
        qrun(w, 600);
        expect(t, "queue split done", qstates(w), "1:done(placed,placed)");
        expect(t, "queue split exe", qsame(w->os, &a, "/lib/alpha/setup_alpha.exe", exe), "same");
        expect(t, "queue split bin", qsame(w->os, &a, "/lib/alpha/setup_alpha-1.bin", bin), "same");
        qstop(w);
    }

    // Removing one of two items in one folder ends, while the other is
    // paused: the folders it made are swept, then made again for that one
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        qfile(w, Q_ALPHA,  "2", "alpha", "setup_alpha.exe", xbytes(&a, 31<<20, 4));
        qfile(w, Q_ALPHA1, "2", "alpha", "alpha_bonus.exe", xbytes(&a, 31<<20, 5));
        qrestart(w, {});
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_ALPHA), 0);
        queueadd(w->q, &w->view, qsets(w, Q_ALPHA1), 0);
        expect(t, "queue shared items", w->q->items.len==2 ? Str("2") : Str("not 2"), "2");
        for (i32 i = 0; i < 40 && !w->q->items[0].members[0].rec.part.ok; i++) {
            queuefeed(w->q);
            enginepump(w->e, 0);
        }
        queueitempause(w->q, 2, 1);
        expect(t, "queue shared remove", queueremove(w->q, 1).data ? Str("refused") : Str("ok"), "ok");
        i32 steps = qrun(w, 400);
        expect(t, "queue shared removed", qstates(w), "2:paused(todo)");
        expect(t, "queue shared settles", steps<400 ? Str("yes") : Str("no"), "yes");
        // Nothing at work in alpha meanwhile: swept, and made again later
        expect(t, "queue shared folder", os_stat(w->os, a, "/lib/alpha").exists ? Str("kept") : Str("gone"), "gone");
        // ...and that one removes them when it finishes, across a restart
        qstop(w);
        os_fclose(w->os, w->app->actlog);  // that process exits
        qrestart(w, {});
        queueitempause(w->q, 2, 0);
        qrun(w, 600);
        expect(t, "queue shared heir", qstates(w), "2:done(placed)");
        expect(t, "queue shared heir temp", os_stat(w->os, a, "/lib/alpha/!Temp").exists ? Str("left") : Str("gone"), "gone");
        qstop(w);
    }

    // Two items fetching into one folder at once: the first to finish
    // leaves its folders, swept once the other is done
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str small = xbytes(&a, 1<<20, 4);
        Str big   = xbytes(&a, 31<<20, 5);
        qfile(w, Q_ALPHA,  "2", "alpha", "setup_alpha.exe", small);
        qfile(w, Q_ALPHA1, "2", "alpha", "alpha_bonus.exe", big);
        qrestart(w, {});
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_ALPHA), 0);
        queueadd(w->q, &w->view, qsets(w, Q_ALPHA1), 0);
        i32 handed = 0;
        for (i32 i = 0; i < 600 && w->q->items[1].state!=I_DONE; i++) {
            queuefeed(w->q);
            enginepump(w->e, 0);
            handed |= w->q->items[0].state==I_DONE && w->q->items[1].state!=I_DONE &&
                      w->q->leftover.len;
        }
        qrun(w, 200);  // the sweep once both are done
        expect(t, "queue together swept", istr(&a, w->q->leftover.len), "0");
        expect(t, "queue together", qstates(w), "1:done(placed) 2:done(placed)");
        expect(t, "queue together handed", istr(&a, handed), "1");
        expect(t, "queue together small", qsame(w->os, &a, "/lib/alpha/setup_alpha.exe", small), "same");
        expect(t, "queue together big", qsame(w->os, &a, "/lib/alpha/alpha_bonus.exe", big), "same");
        expect(t, "queue together temp", os_stat(w->os, a, "/lib/alpha/!Temp").exists ? Str("left") : Str("gone"), "gone");
        qstop(w);
    }

    // A sweep safefs refuses (alpha not allowed) is parked, not retried
    // on a timer, and doesn't keep beta's from running
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        qrestart(w, {});
        Str dirs[] = {"alpha", "alpha/!Temp", "alpha/!Temp/alpha",
                      "beta", "beta/!Temp", "beta/!Temp/beta"};
        for (i32 i = 0; i < 6; i++) {
            vmkdir(w->os, concat(&a, "/lib/", dirs[i]));
        }
        for (i32 i = 0; i < 6; i++) {
            if (i%3 == 0) continue;  // game folders: not leftovers here
            Str p = concat(&a, "/lib/", dirs[i]);
            addleftover(w->q, i<3 ? Str("alpha") : Str("beta"), dirs[i],
                        os_fileid(w->os, a, p));
            fscreated(w->fs, dirs[i]);
        }
        w->fs->limited = 1;
        *upsert(&w->fs->only, Str("beta"), &a) = 1;
        qrun(w, 100);
        Buf b(&a);
        for (iz i = 0; i < w->q->leftover.len; i++) {
            print(&b, w->q->leftover[i].dir);
            print(&b, w->q->leftover[i].due ? Str(" due ") : Str(" parked "));
        }
        expect(t, "queue sweep refused", finish(&b), "alpha/!Temp parked alpha/!Temp/alpha parked ");
        expect(t, "queue sweep refused kept", os_stat(w->os, a, "/lib/alpha/!Temp/alpha").exists ? Str("kept") : Str("gone"), "kept");
        expect(t, "queue sweep other", os_stat(w->os, a, "/lib/beta/!Temp").exists ? Str("left") : Str("gone"), "gone");
        expect(t, "queue sweep no timer", istr(&a, w->q->leftover[0].heldtill), "0");
        qstop(w);
    }

    // While Galaxy runs, magog's own empty folders are swept all the same
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 1<<20, 6);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qrestart(w, {});
        qview(w);
        w->os->running = "GalaxyClient.exe";
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        qsettle(w);
        expect(t, "queue sweep galaxy", qstates(w), "1:done(placed)");
        expect(t, "queue sweep galaxy swept", istr(&a, w->q->leftover.len), "0");
        expect(t, "queue sweep galaxy temp", os_stat(w->os, a, "/lib/beta/!Temp").exists ? Str("left") : Str("gone"), "gone");
        qstop(w);
    }

    // ... but not in a game folder whose !Temp holds something of
    // Galaxy's: that one waits for Galaxy to close
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        qrestart(w, {});
        Str dirs[] = {"alpha", "alpha/!Temp", "alpha/!Temp/alpha",
                      "beta", "beta/!Temp", "beta/!Temp/beta"};
        for (i32 i = 0; i < 6; i++) {
            vmkdir(w->os, concat(&a, "/lib/", dirs[i]));
        }
        vput(w->os, "/lib/beta/!Temp/beta/setup_beta.exe.download", "x");
        for (i32 j = 0; j < 6; j++) {
            i32 i = (j+3) % 6;  // beta's first: alpha's never wait on it
            if (i%3 == 0) continue;
            Str p = concat(&a, "/lib/", dirs[i]);
            addleftover(w->q, i<3 ? Str("alpha") : Str("beta"), dirs[i],
                        os_fileid(w->os, a, p));
            fscreated(w->fs, dirs[i]);
        }
        w->os->running = "GalaxyClient.exe";
        qsettle(w);
        Buf b(&a);
        for (iz i = 0; i < w->q->leftover.len; i++) {
            print(&b, w->q->leftover[i].dir);
            print(&b, w->q->leftover[i].due ? Str(" due ") : Str(" parked "));
        }
        expect(t, "queue sweep galaxy held", finish(&b), "beta/!Temp due beta/!Temp/beta due ");
        expect(t, "queue sweep galaxy alpha", os_stat(w->os, a, "/lib/alpha/!Temp").exists ? Str("left") : Str("gone"), "gone");
        expect(t, "queue sweep galaxy beta", os_stat(w->os, a, "/lib/beta/!Temp/beta").exists ? Str("kept") : Str("gone"), "kept");
        expect(t, "queue sweep galaxy timer", w->q->leftover[0].heldtill>0 ? Str("set") : Str("none"), "set");
        w->os->running = {};
        os_remove(w->os, a, "/lib/beta/!Temp/beta/setup_beta.exe.download", {});
        qrun(w, 100);
        expect(t, "queue sweep galaxy closed", istr(&a, w->q->leftover.len), "0");
        qstop(w);
    }

    // ... nor ever a folder at a path magog made that isn't the one it
    // made: Galaxy may have made it anew, to download into. It is theirs,
    // and the !Temp holding it stays. The identities survive a restart.
    // Without a recorded identity, a sweep waits for Galaxy to close.
    for (i32 n = 0; n < 2; n++) {
        b32     known = n == 0;
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        qrestart(w, {});
        Str dirs[] = {"alpha/!Temp", "alpha/!Temp/alpha"};
        vmkdir(w->os, "/lib/alpha");
        for (i32 i = 0; i < 2; i++) {
            Str d = concat(&a, "/lib/", dirs[i]);
            vmkdir(w->os, d);
            addleftover(w->q, "alpha", dirs[i], known ? os_fileid(w->os, a, d) : FileId{});
            fscreated(w->fs, dirs[i]);
        }
        queuesave(w->q);
        qrestart(w, {});
        b32 saved = w->q->leftover.len==2 && w->q->leftover[1].id.ok==known;
        expect(t, "queue sweep id saved", saved ? Str("same") : Str("lost"), "same");
        os_rmdir(w->os, a, "/lib/alpha/!Temp/alpha");
        vmkdir(w->os, "/lib/alpha/!Temp/alpha");  // Galaxy's now
        w->os->running = "GalaxyClient.exe";
        qsettle(w);
        Str left = os_stat(w->os, a, "/lib/alpha/!Temp/alpha").exists ? Str("kept") : Str("gone");
        expect(t, "queue sweep remade kept", left, "kept");
        if (known) {
            // !Temp holds theirs now: given up, not swept again
            expect(t, "queue sweep remade theirs", istr(&a, w->q->leftover.len), "0");
        } else {
            expect(t, "queue sweep unknown held", w->q->leftover.len==2 && w->q->leftover[0].heldtill>0 ? Str("held") : Str("not held"), "held");
        }
        w->os->running = {};
        qrun(w, 100);
        // Galaxy closed: still theirs if known; by path, as before, if not
        left = os_stat(w->os, a, "/lib/alpha/!Temp/alpha").exists ? Str("kept") : Str("gone");
        expect(t, "queue sweep remade closed", left, known ? Str("kept") : Str("gone"));
        qstop(w);
    }

    // A set in a game folder the allowlist leaves out is never queued
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        qfile(w, Q_ALPHA, "2", "alpha", "setup_alpha.exe", xbytes(&a, 1<<20, 4));
        qrestart(w, {});
        qview(w);
        w->fs->limited = 1;
        *upsert(&w->fs->only, Str("beta"), &a) = 1;
        AddSum s = queueadd(w->q, &w->view, qsets(w, Q_ALPHA), 0);
        expect(t, "queue outside", istr(&a, s.outside), "1");
        expect(t, "queue outside items", istr(&a, w->q->items.len), "0");
        *upsert(&w->fs->only, Str("alpha"), &a) = 1;
        s = queueadd(w->q, &w->view, qsets(w, Q_ALPHA), 0);
        expect(t, "queue outside allowed", istr(&a, s.items), "1");
        qstop(w);
    }

    // The only other item in the folder is removed while one finalizes
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        qfile(w, Q_ALPHA,  "2", "alpha", "setup_alpha.exe", xbytes(&a, 1<<20, 4));
        qfile(w, Q_ALPHA1, "2", "alpha", "alpha_bonus.exe", xbytes(&a, 1<<20, 5));
        qrestart(w, {});
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_ALPHA), 0);
        queueadd(w->q, &w->view, qsets(w, Q_ALPHA1), 0);
        queueitempause(w->q, 2, 1);
        i32 fin = 0;
        for (i32 i = 0; i < 600 && !fin; i++) {
            queuefeed(w->q);
            fin = w->q->items[0].job && w->q->items[0].jobkind==JOB_FINALIZE;
            if (!fin) enginepump(w->e, 0);
        }
        expect(t, "queue lone finalize", istr(&a, fin), "1");
        expect(t, "queue lone remove", queueremove(w->q, 2).data ? Str("refused") : Str("ok"), "ok");
        qrun(w, 300);
        expect(t, "queue lone done", qstates(w), "1:done(placed)");
        expect(t, "queue lone temp", os_stat(w->os, a, "/lib/alpha/!Temp").exists ? Str("left") : Str("gone"), "gone");
        qstop(w);
    }

    // Adding a set again while it is being removed counts it apart;
    // a planned item is kept until its plan runs, unless it stopped
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 31<<20, 4);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qrestart(w, {});
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        for (i32 i = 0; i < 40 && !w->q->items[0].members[0].rec.part.ok; i++) {
            queuefeed(w->q);
            enginepump(w->e, 0);
        }
        Item *it = w->q->items.data;
        it->planned = 1;
        it->state   = I_STAGED;
        expect(t, "queue remove planned", queueremove(w->q, 1).data ? Str("refused") : Str("ok"), "refused");
        it->state   = I_BLOCKED;
        expect(t, "queue remove planned blocked", queueremove(w->q, 1).data ? Str("refused") : Str("ok"), "ok");
        AddSum r = queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        expect(t, "queue add removing", r.removing==1 ? Str("1") : Str("not 1"), "1");
        expect(t, "queue add removing items", w->q->items.len==1 ? Str("1") : Str("not 1"), "1");
        qrun(w, 100);
        expect(t, "queue add removing gone", qstates(w), "");
        qstop(w);
    }

    // The CDN says wait: held, then fetched on its own
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 3<<20, 4);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        qrestart(w, "429@cdn:1");
        qview(w);
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        for (i32 i = 0; i < 40 && w->q->items[0].state!=I_HELD; i++) {
            queuefeed(w->q);
            enginepump(w->e, 0);
        }
        expect(t, "queue held", istr(&a, w->q->items[0].state), istr(&a, I_HELD));
        qrun(w, 300);
        expect(t, "queue held done", qstates(w), "1:done(placed)");
        qstop(w);
    }

    // The view with marks: Verify finds another build at the same size
    // (a reissue, then queued and placed with the old copy kept), Ignore
    // takes files and games out, and the queue's own partial is Partial
    {
        Arena   a = t->perm;
        QWorld *w = qworld(&a);
        Str body  = xbytes(&a, 3<<20, 4);
        qfile(w, Q_BETA, "1", "beta", "setup_beta.exe", body);
        Str exe   = xbytes(&a, 3<<20, 2);
        qfile(w, Q_ALPHA, "2", "alpha", "setup_alpha.exe", exe);
        Str bin   = xbytes(&a, 12<<20, 3);
        qfile(w, Q_ALPHA1, "2", "alpha", "setup_alpha-1.bin", bin);
        Str flipped = clone(&a, exe);
        flipped.data[12345] ^= 1;
        VFile *fv = vput(w->os, "/lib/alpha/setup_alpha.exe", flipped);
        fv->node->mtime = (i64)18046 * 86400000;
        VFile *bv = vput(w->os, "/lib/alpha/setup_alpha-1.bin", bin);
        bv->node->mtime = (i64)18017 * 86400000;
        qrestart(w, {});
        qview(w);
        expect(t, "marks before", catcodes(&a, &w->view, 0), "OK,OK");

        LibFile *f = &w->lib.files[w->lib.games[0].file];
        expect(t, "marks verify start", istr(&a, queueverify(w->q, "alpha/setup_alpha.exe", f->md5, "Alpha")), "1");
        qrun(w, 50);
        expect(t, "marks verify note", w->q->verifies[0].note, "another build than GOG's");
        Marks mk = {};
        mk.verified = loadverified(w->app, &a);
        ViewFilter flt = defaultfilter(&a);
        View v = computeview(&a, &w->lib, &w->scan, &flt, &mk);
        expect(t, "marks verified", catcodes(&a, &v, 0), "Reissue,Unverified");

        Slice<i32> sets = qsets(w, Q_ALPHA);
        AddSum s = queueadd(w->q, &v, sets, 0);
        expect(t, "marks reissue add", addstr(&a, s), "1 items 1 files 3145728 bytes 1 checks 0 queued 0 resumed");
        qrun(w, 300);
        expect(t, "marks reissue", qstates(w), "1:done(placed,keep)");
        expect(t, "marks reissue new", qsame(w->os, &a, "/lib/alpha/setup_alpha.exe", exe), "same");
        expect(t, "marks reissue old", qsame(w->os, &a, "/lib/alpha/old/2019-05-30/setup_alpha.exe", flipped), "same");

        // No MD5 from GOG: nothing to compare, so neither ok nor differs
        queueverify(w->q, "alpha/setup_alpha.exe", {}, "Alpha");
        qrun(w, 50);
        Verify *nv = &w->q->verifies[w->q->verifies.len-1];
        expect(t, "marks verify unknown", nv->note, "GOG lists no MD5");
        expect(t, "marks verify unknown flag", istr(&a, nv->unknown && !nv->match), "1");

        // Ignore: a file, then a whole game
        Config c = {};
        c.ignore = push(&a, c.ignore, Str("2:setup_beta.exe"));
        mk = {};
        mk.ignored = ignoremarks(&c, &a);
        v = computeview(&a, &w->lib, &w->scan, &flt, &mk);
        expect(t, "marks ignored file", catcodes(&a, &v, 1), "Ignored");
        expect(t, "marks ignored missing", istr(&a, v.counts[VIEW_MISSING]), "0");
        c.ignore = {};
        c.ignore = push(&a, c.ignore, Str("g:2"));
        mk.ignored = ignoremarks(&c, &a);
        v = computeview(&a, &w->lib, &w->scan, &flt, &mk);
        expect(t, "marks ignored game", istr(&a, v.counts[VIEW_ALL]), "1");
        flt.showignored = 1;
        v = computeview(&a, &w->lib, &w->scan, &flt, &mk);
        expect(t, "marks shown ignored", istr(&a, v.counts[VIEW_ALL]), "2");
        flt.showignored = 0;

        // Beta fetched but not yet read back: its .download is Partial
        queueadd(w->q, &w->view, qsets(w, Q_BETA), 0);
        for (i32 i = 0; i < 40 && w->q->items[1].members[0].state!=M_DOWNLOADED; i++) {
            queuefeed(w->q);
            enginepump(w->e, 0);
        }
        queuepause(w->q, 1);
        qrun(w, 50);
        qview(w);
        mk = {};
        mk.owned = queuemarks(w->q, &a);
        v = computeview(&a, &w->lib, &w->scan, &flt, &mk);
        expect(t, "marks partial", catcodes(&a, &v, 1), "Partial");
        expect(t, "marks partial updates", istr(&a, (v.games[1].views >> VIEW_UPDATES) & 1), "1");
        View nomarks = computeview(&a, &w->lib, &w->scan, &flt);
        expect(t, "marks galaxy", catcodes(&a, &nomarks, 1), "In Galaxy");
        AddSum again = queueadd(w->q, &v, qsets(w, Q_BETA), 0);
        expect(t, "marks partial resumes", addstr(&a, again), "0 items 0 files 0 bytes 0 checks 1 queued 0 resumed");

        // Done and placed, but seen by the scan from before: still
        // magog's partial, never Galaxy's, until the next scan
        queuepause(w->q, 0);
        qrun(w, 300);
        expect(t, "marks done", qstates(w), "1:done(placed,keep) 2:done(placed)");
        mk = {};
        mk.owned = queuemarks(w->q, &a);
        v = computeview(&a, &w->lib, &w->scan, &flt, &mk);
        expect(t, "marks done stale scan", catcodes(&a, &v, 1), "Partial");
        qstop(w);
    }
    test_adopt(t);
    test_verifylog(t);
    test_compactverified(t);
}
