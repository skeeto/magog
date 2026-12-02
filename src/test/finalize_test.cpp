// Placing finished sets: the finalize planner and its steps, a crash at
// every step, and the check and verify jobs.

struct FWorld {
    Arena  *a;
    Os     *os;
    App    *app;
    Fs     *fs;
    Engine *e;
    Item    it;
    i32     status;
    Str     err;
    Str     data;
};

static i64 const F_OLD = (i64)18046 * 86400000 + 12*3600000;  // 2019-05-30 noon

static void frestart(FWorld *w, Str faults)
{
    if (w->e) {
        enginequit(w->e);
    }
    w->app = xapp(w->a, w->os);
    LibConfig c = {};
    c.root     = "/lib";
    c.rootid   = os_fileid(w->os, *w->a, "/lib");
    c.writable = 1;
    w->fs = libfs(w->app, w->a, &c);
    fsnewdir(w->fs, "alpha");
    fscreated(w->fs, "alpha/!Temp");
    fscreated(w->fs, "alpha/!Temp/alpha");
    if (faults.len) {
        w->fs->faults  = alloc<Faults>(w->a);
        *w->fs->faults = parsefaults(w->a, faults);
    }
    i32 counts[POOL_COUNT] = {};
    counts[POOL_DISK] = 1;
    counts[POOL_BULK] = 1;
    w->e = newengine(w->app, counts, 0);
}

static FWorld *fworld(Arena *a)
{
    FWorld *w = alloc<FWorld>(a);
    w->a  = a;
    w->os = newos(a, (iz)64<<20);
    vmkdir(w->os, "/lib");
    frestart(w, {});
    w->it.id     = 9;
    w->it.state  = I_STAGED;
    w->it.game   = 1;
    w->it.title  = "Alpha";
    w->it.folder = "alpha";
    w->it.slug   = "alpha";
    w->it.setkey = "setup@2.0";
    return w;
}

// A member: what GOG offers now (routes and XML), and optionally a
// staged copy of it in !Temp.
static Member *fmember(FWorld *w, Str file, Str body, b32 staged)
{
    Arena *a   = w->a;
    Str    cdn = concat(a, concat(a, "https://cdn.test/a/", file), "?sig=1");
    Str    url = concat(a, "/downlink/", file);
    VRoute *e  = vroute(w->os, "GET", concat(a, "https://embed.gog.com", url), 302, "");
    e->location = cdn;
    vroute(w->os, "HEAD", cdn, 200, body)->autohead = 1;
    vroute(w->os, "GET", concat(a, concat(a, "https://cdn.test/a/", file), ".xml?sig=1"), 200,
           xxml(a, file, body));

    Member m = {};
    m.rec.item  = w->it.id;
    m.rec.index = (i32)w->it.members.len;
    m.rec.game  = 1;
    m.rec.file  = file;
    m.rec.url   = url;
    m.rec.bytes = body.len;
    m.rec.md5   = md5hex(a, md5(body));
    m.state     = M_TODO;
    if (staged) {
        vmkdir(w->os, "/lib/alpha/!Temp/alpha");
        Str    path = concat(a, "/lib/alpha/!Temp/alpha/", file);
        vput(w->os, path, body);
        m.state      = M_STAGED;
        m.rec.staged = os_fileid(w->os, *a, path);
        m.rec.gotmd5 = m.rec.md5;
        m.rec.dirs   = push(a, m.rec.dirs, Str("alpha"));
        m.rec.dirs   = push(a, m.rec.dirs, Str("alpha/!Temp"));
        m.rec.dirs   = push(a, m.rec.dirs, Str("alpha/!Temp/alpha"));
    }
    w->it.members = push(a, w->it.members, m);
    return w->it.members.data + w->it.members.len - 1;
}

// A file already in the game folder, written at a given time.
static FileId fhave(FWorld *w, Str file, Str body, i64 when)
{
    i64 now = w->os->now;
    w->os->now = when;
    Str path = concat(w->a, "/lib/alpha/", file);
    vput(w->os, path, body);
    w->os->now = now;
    return os_fileid(w->os, *w->a, path);
}

static Str fjob(FWorld *w, i32 kind, i64 n0)
{
    JobSpec s = {};
    s.kind = kind;
    s.fs   = w->fs;
    s.n[0] = n0;
    s.ref  = newblob(w->app, renderitem(w->a, &w->it, 1));
    JobOut o = runone(w->e, w->a, kind==JOB_CHECK ? POOL_BULK : POOL_DISK, s);
    release(s.ref);
    w->status = o.status;
    w->err    = o.err;
    w->data   = o.data;
    JsonDoc d = jsonparse(w->a, o.data);
    Json   *j = kind==JOB_FINALIZE ? jsonget(d.root, "item") : d.root;
    b32     ok = 0;
    if (d.ok && j->type==JSON_OBJECT) {
        Item it = readitem(w->a, j, &ok);
        if (ok) {
            w->it = it;
        }
    }
    switch (o.status) {
    case OUT_DONE:     return "done";
    case OUT_RECHECK:  return "recheck";
    case OUT_CHECKED:  return "checked";
    case OUT_VERIFIED: return "verified";
    case OUT_BLOCKED:  return "blocked";
    case OUT_FAILED:   return "failed";
    }
    return "?";
}

static Str ftree(FWorld *w)
{
    return vtree(w->os, w->a, "/lib/alpha/");
}

static Str fsame(FileId a, FileId b)
{
    return sameid(a, b) ? Str("same") : Str("other");
}

static void test_finalize(Test *t)
{
    // An item's saved form keeps what a paused fetch left in its partial
    {
        Arena   a = t->perm;
        FWorld *w = fworld(&a);
        Member *m = fmember(w, "setup.exe", "new!", 1);
        m->kept   = 20971520;
        b32  ok   = 1;
        Item it   = parseitem(&a, renderitem(&a, &w->it, 0), &ok);
        expect(t, "item kept", istr(&a, ok ? it.members[0].kept : -1), "20971520");
        m->kept   = 0;
        it        = parseitem(&a, renderitem(&a, &w->it, 0), &ok);
        expect(t, "item kept none", istr(&a, ok ? it.members[0].kept : -1), "0");
        enginequit(w->e);
    }

    // A new file: placed, and the folders its fetch made removed
    {
        Arena   a = t->perm;
        FWorld *w = fworld(&a);
        Member *m = fmember(w, "setup.exe", "new!", 1);
        FileId  id = m->rec.staged;
        expect(t, "final new", fjob(w, JOB_FINALIZE, 1), "done");
        expect(t, "final new tree", ftree(w), "setup.exe 4\n");
        expect(t, "final new id", fsame(os_fileid(w->os, a, "/lib/alpha/setup.exe"), id), "same");
        expect(t, "final new placed", memberstates[w->it.members[0].state], "placed");
        JsonDoc vd = jsonparse(&a, w->data);
        Json   *v  = jsonat(jsonget(vd.root, "verified"), 0);
        expect(t, "final new verified", jsonstr(jsonget(v, "md5")), md5hex(&a, md5("new!")));
        enginequit(w->e);
    }

    // Folders stay while another item of the game is queued
    {
        Arena   a = t->perm;
        FWorld *w = fworld(&a);
        fmember(w, "setup.exe", "new!", 1);
        expect(t, "final keepdirs", fjob(w, JOB_FINALIZE, 0), "done");
        expect(t, "final keepdirs tree", ftree(w), "!Temp/\n!Temp/alpha/\nsetup.exe 4\n");
        enginequit(w->e);
    }

    // A same-name reissue: the old copy into old/<its date>/
    {
        Arena   a   = t->perm;
        FWorld *w   = fworld(&a);
        FileId  old = fhave(w, "setup.exe", "old", F_OLD);
        Member *m   = fmember(w, "setup.exe", "new!", 1);
        FileId  id  = m->rec.staged;
        expect(t, "final reissue", fjob(w, JOB_FINALIZE, 1), "done");
        expect(t, "final reissue tree", ftree(w),
               "old/\nold/2019-05-30/\nold/2019-05-30/setup.exe 3\nsetup.exe 4\n");
        expect(t, "final reissue old", fsame(os_fileid(w->os, a, "/lib/alpha/old/2019-05-30/setup.exe"), old), "same");
        expect(t, "final reissue new", fsame(os_fileid(w->os, a, "/lib/alpha/setup.exe"), id), "same");
        enginequit(w->e);
    }

    // A set whose exe was reissued: its verified-identical part links
    // into the old set, which stays complete
    {
        Arena   a   = t->perm;
        FWorld *w   = fworld(&a);
        fhave(w, "setup.exe", "old", F_OLD - 86400000);
        FileId  bin = fhave(w, "setup-1.bin", "bin", F_OLD);
        fmember(w, "setup.exe", "new!", 1);
        Member *k   = fmember(w, "setup-1.bin", "bin", 0);
        k->check    = 1;
        expect(t, "final check", fjob(w, JOB_CHECK, 0), "checked");
        expect(t, "final check keep", memberstates[w->it.members[1].state], "keep");
        expect(t, "final check id", fsame(w->it.members[1].rec.staged, bin), "same");
        expect(t, "final set", fjob(w, JOB_FINALIZE, 1), "done");
        expect(t, "final set tree", ftree(w),
               "old/\nold/2019-05-30/\nold/2019-05-30/setup-1.bin 3 x2\n"
               "old/2019-05-30/setup.exe 3\nsetup-1.bin 3 x2\nsetup.exe 4\n");
        expect(t, "final set link", fsame(os_fileid(w->os, a, "/lib/alpha/old/2019-05-30/setup-1.bin"), bin), "same");
        enginequit(w->e);
    }

    // A present part that differs is never kept
    {
        Arena   a = t->perm;
        FWorld *w = fworld(&a);
        fhave(w, "setup-1.bin", "BIN", F_OLD);
        Member *k = fmember(w, "setup-1.bin", "bin", 0);
        k->check  = 1;
        expect(t, "final check differs", fjob(w, JOB_CHECK, 0), "checked");
        expect(t, "final check todo", memberstates[w->it.members[0].state], "todo");
        enginequit(w->e);
    }

    // The same file already in place: the staged copy is dropped
    {
        Arena   a    = t->perm;
        FWorld *w    = fworld(&a);
        FileId  have = fhave(w, "setup.exe", "same", F_OLD);
        fmember(w, "setup.exe", "same", 1);
        expect(t, "final duplicate", fjob(w, JOB_FINALIZE, 1), "done");
        expect(t, "final duplicate tree", ftree(w), "setup.exe 4\n");
        expect(t, "final duplicate kept", fsame(os_fileid(w->os, a, "/lib/alpha/setup.exe"), have), "same");
        enginequit(w->e);
    }

    // The one in place replaced after the plan was saved: the staged copy
    // isn't dropped on the strength of a comparison with another file
    {
        Arena   a = t->perm;
        FWorld *w = fworld(&a);
        fhave(w, "setup.exe", "same", F_OLD);
        Member *m      = fmember(w, "setup.exe", "same", 1);
        FileId  staged = m->rec.staged;
        Item    before = w->it;
        frestart(w, "exit@step:1");
        Jmp jb;
        w->os->exitjmp = &jb;
        volatile b32 crashed = 0;
        if (!testsetjmp(jb)) {
            fjob(w, JOB_FINALIZE, 1);
        } else {
            crashed = 1;
        }
        w->os->exitjmp = 0;
        expect(t, "final replaced crashed", istr(&a, crashed), "1");
        VFile *v = vfind(w->os, "/lib/alpha/setup.exe", 0);
        v->node = newnode(w->os);  // another program's, alike
        vsetdata(w->os, v->node, "same");
        frestart(w, {});
        w->it = before;
        expect(t, "final replaced", fjob(w, JOB_FINALIZE, 1), "blocked");
        FileId s = os_fileid(w->os, a, Str("/lib/alpha/!Temp/alpha/setup.exe"));
        expect(t, "final replaced staged kept", fsame(s, staged), "same");
        enginequit(w->e);
    }

    // A reissue beside a staged part identical to the one in place: that
    // part is dropped from !Temp and linked into the old set too
    {
        Arena   a   = t->perm;
        FWorld *w   = fworld(&a);
        fhave(w, "setup.exe", "old", F_OLD - 86400000);
        FileId  bin = fhave(w, "setup-1.bin", "bin", F_OLD);
        fmember(w, "setup.exe", "new!", 1);
        fmember(w, "setup-1.bin", "bin", 1);
        expect(t, "final droplink", fjob(w, JOB_FINALIZE, 1), "done");
        expect(t, "final droplink tree", ftree(w),
               "old/\nold/2019-05-30/\nold/2019-05-30/setup-1.bin 3 x2\n"
               "old/2019-05-30/setup.exe 3\nsetup-1.bin 3 x2\nsetup.exe 4\n");
        expect(t, "final droplink id", fsame(os_fileid(w->os, a, "/lib/alpha/old/2019-05-30/setup-1.bin"), bin), "same");
        enginequit(w->e);
    }

    // old/<date>/ taken already: -2
    {
        Arena   a = t->perm;
        FWorld *w = fworld(&a);
        fhave(w, "setup.exe", "old", F_OLD);
        vmkdir(w->os, "/lib/alpha/old");
        vmkdir(w->os, "/lib/alpha/old/2019-05-30");
        fmember(w, "setup.exe", "new!", 1);
        expect(t, "final collision", fjob(w, JOB_FINALIZE, 1), "done");
        expect(t, "final collision tree", ftree(w),
               "old/\nold/2019-05-30/\nold/2019-05-30-2/\nold/2019-05-30-2/setup.exe 3\nsetup.exe 4\n");
        enginequit(w->e);
    }

    // GOG changed a part since it was fetched: nothing is touched
    {
        Arena   a = t->perm;
        FWorld *w = fworld(&a);
        fhave(w, "setup.exe", "old", F_OLD);
        Member *m = fmember(w, "setup.exe", "new!", 1);
        m->rec.gotmd5 = "0123456789abcdef0123456789abcdef";
        m->rec.md5    = m->rec.gotmd5;
        Str before = ftree(w);
        expect(t, "final recheck", fjob(w, JOB_FINALIZE, 1), "recheck");
        expect(t, "final recheck changed", w->it.members[0].changed ? Str("changed") : Str("same"), "changed");
        expect(t, "final recheck tree", ftree(w), before);
        expect(t, "final recheck calls", istr(&a, w->os->mutations), "0");
        enginequit(w->e);
    }

    // A kept part changed after it was checked: blocked before any step
    {
        Arena   a = t->perm;
        FWorld *w = fworld(&a);
        fhave(w, "setup.exe", "old", F_OLD);
        fhave(w, "setup-1.bin", "bin", F_OLD);
        fmember(w, "setup.exe", "new!", 1);
        Member *k = fmember(w, "setup-1.bin", "bin", 0);
        k->check  = 1;
        fjob(w, JOB_CHECK, 0);
        fhave(w, "setup-1.bin", "bin", F_OLD + 5000);  // touched
        expect(t, "final kept changed", fjob(w, JOB_FINALIZE, 1), "blocked");
        expect(t, "final kept changed err", w->err, "setup-1.bin changed since it was checked");
        enginequit(w->e);
    }

    // A crash before every step, then a run again: the same tree, the
    // same files, and no network once the plan is saved
    Str   clean    = {};
    Arena cleanmem = carve(&t->perm, 1<<16);  // outlives each world
    for (i32 n = 1;; n++) {
        Arena   a   = t->perm;
        FWorld *w   = fworld(&a);
        fhave(w, "setup.exe", "old", F_OLD - 86400000);
        FileId  bin = fhave(w, "setup-1.bin", "bin", F_OLD);
        Member *m   = fmember(w, "setup.exe", "new!", 1);
        FileId  id  = m->rec.staged;
        Member *k   = fmember(w, "setup-1.bin", "bin", 0);
        k->check    = 1;
        fjob(w, JOB_CHECK, 0);
        FileId  old = os_fileid(w->os, a, "/lib/alpha/setup.exe");

        Item  before = w->it;
        Buf   fb(&a);
        print(&fb, "exit@step:");
        print(&fb, (i64)n);
        frestart(w, finish(&fb));
        Jmp jb;
        w->os->exitjmp = &jb;
        volatile b32 crashed = 0;
        if (!testsetjmp(jb)) {
            fjob(w, JOB_FINALIZE, 1);
        } else {
            crashed = 1;
        }
        w->os->exitjmp = 0;
        if (!crashed) {
            expect(t, "final crash steps", istr(&a, n-1), "7");
            expect(t, "final crash clean", ftree(w), clean);
            enginequit(w->e);
            break;
        }

        // GOG changes the exe now: the saved plan goes on regardless
        i32 hits = w->os->requests;
        frestart(w, {});
        w->it = before;
        vroute(w->os, "GET", "https://cdn.test/a/setup.exe.xml?sig=1", 200,
               xxml(&a, "setup.exe", "newer"));
        Buf nb(&a);
        print(&nb, "final crash ");
        print(&nb, (i64)n);
        Str name = finish(&nb);
        expect(t, name, fjob(w, JOB_FINALIZE, 1), "done");
        expect(t, concat(&a, name, " tree"), ftree(w),
               "old/\nold/2019-05-30/\nold/2019-05-30/setup-1.bin 3 x2\n"
               "old/2019-05-30/setup.exe 3\nsetup-1.bin 3 x2\nsetup.exe 4\n");
        expect(t, concat(&a, name, " new"), fsame(os_fileid(w->os, a, "/lib/alpha/setup.exe"), id), "same");
        expect(t, concat(&a, name, " old"), fsame(os_fileid(w->os, a, "/lib/alpha/old/2019-05-30/setup.exe"), old), "same");
        expect(t, concat(&a, name, " link"), fsame(os_fileid(w->os, a, "/lib/alpha/old/2019-05-30/setup-1.bin"), bin), "same");
        expect(t, concat(&a, name, " offline"), istr(&a, w->os->requests - hits), "0");
        Arena cm = cleanmem;
        clean = clone(&cm, ftree(w));
        enginequit(w->e);
    }

    // Verify: a file's MD5s, and how many chunks differ from its XML
    {
        Arena   a = t->perm;
        FWorld *w = fworld(&a);
        Str body  = xbytes(&a, 2*CHUNK_SIZE + 1000, 1);
        Str md5s  = md5hex(&a, md5(body));
        Str xml   = xxml(&a, "setup.exe", body);
        savexml(w->app, a, md5s, xml);
        Str flip  = clone(&a, body);
        flip.data[CHUNK_SIZE + 9] ^= 1;
        vmkdir(w->os, "/lib/alpha");
        vput(w->os, "/lib/alpha/setup.exe", flip);
        JobSpec s = {};
        s.kind = JOB_VERIFY;
        s.fs   = w->fs;
        s.s[0] = "alpha/setup.exe";
        s.s[1] = md5s;
        JobOut o = runone(w->e, &a, POOL_BULK, s);
        expect(t, "verify bad", istr(&a, o.n[0]), "1");
        expect(t, "verify chunks", istr(&a, o.n[1]), "3");
        JsonDoc d = jsonparse(&a, o.data);
        expect(t, "verify md5", jsonstr(jsonget(d.root, "md5")), md5hex(&a, md5(flip)));
        expect(t, "verify path", jsonstr(jsonget(d.root, "path")), "alpha/setup.exe");
        enginequit(w->e);
    }
}
