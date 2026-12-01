// Recycling and deleting old installers: the planner, paths, and the
// safefs operations

static TrashFile tfile(Str rel, u8 kind, i64 size, i32 links, u64 index)
{
    TrashFile f = {};
    f.rel       = rel;
    f.kind      = kind;
    f.preset    = TF_RECYCLE;
    f.result    = -2;
    f.id.volume = 7;
    f.id.index  = index;
    f.id.size   = size;
    f.id.links  = links;
    f.id.ok     = 1;
    return f;
}

static TrashInfo tbin(i64 capacity, i64 used, b32 nuke)
{
    TrashInfo b = {};
    b.capacity = capacity;
    b.used     = used;
    b.nuke     = nuke;
    b.maxpath  = 260;
    b.ok       = 1;
    return b;
}

// Each file's status, as letters: R recycle, D delete, B too big, L too
// long, N no bin, S suspect, C consent, M maybe, O not old, G gone.
static Str tstatus(Arena *a, TrashPlan *p)
{
    static u8 letters[] = "RDBLNSCMUOG";
    Buf b(a);
    for (iz i = 0; i < p->files.len; i++) {
        putbyte(&b, letters[p->files[i].status]);
    }
    return finish(&b);
}

static Slice<TrashFile> tfiles(Arena *a, TrashFile *fs, iz n)
{
    Slice<TrashFile> r = {};
    for (iz i = 0; i < n; i++) {
        r = push(a, r, fs[i]);
    }
    return r;
}

// trashplan with scratch past what the arguments allocated in a.
static TrashPlan tplan(Arena *a, Slice<TrashFile> files, TrashInfo bin, Str root, b32 del, b32 onlycopy)
{
    return trashplan(*a, files, bin, root, del, onlycopy);
}

static void test_trashplan(Test *t)
{
    Arena a = t->perm;

    // What fits what the bin has free, in order; the rest delete only
    {
        TrashFile fs[] = {
            tfile("g/a.exe", OLD_SUPERSEDED, 30, 1, 1),
            tfile("g/b.exe", OLD_SUPERSEDED, 50, 1, 2),
            tfile("g/c.exe", OLD_ARCHIVED,   20, 1, 3),
        };
        TrashPlan p = tplan(&a, tfiles(&a, fs, countof(fs)), tbin(100, 40, 0), "/lib", 0, 0);
        expect(t, "plan fits", tstatus(&a, &p), "RBR");
        expect(t, "plan fits counts",
               istr(&a, p.nrecycle==2 && p.binbytes==50 && p.binfreed==50 &&
                        p.ndelete==1 && p.delbytes==50 && !p.nrefused && !p.binwhy.data), "1");
        expect(t, "plan fits action", istr(&a, trashaction(p.files.data+1, 0)), "0");
        expect(t, "plan fits rest", istr(&a, trashaction(p.files.data+1, 1)), "2");
        expect(t, "plan fits recycle", istr(&a, trashaction(p.files.data+0, 1)), "1");
    }

    // Exactly what's free fits
    {
        TrashFile fs[] = {tfile("g/a.exe", OLD_SUPERSEDED, 60, 1, 1)};
        TrashPlan p = tplan(&a, tfiles(&a, fs, 1), tbin(100, 40, 0), "/lib", 0, 0);
        expect(t, "plan exact", tstatus(&a, &p), "R");
    }

    // A bin that deletes at once, or of unknown size, takes nothing
    {
        TrashFile fs[] = {tfile("g/a.exe", OLD_SUPERSEDED, 1, 1, 1)};
        TrashPlan p = tplan(&a, tfiles(&a, fs, 1), tbin(100, 0, 1), "/lib", 0, 0);
        expect(t, "plan nuke", tstatus(&a, &p), "N");
        expect(t, "plan nuke why", p.binwhy, "the Recycle Bin on this drive deletes at once");
        TrashFile gs[] = {tfile("g/a.exe", OLD_SUPERSEDED, 1, 1, 1)};
        p = tplan(&a, tfiles(&a, gs, 1), tbin(-1, -1, 0), "/lib", 0, 0);
        expect(t, "plan unknown", tstatus(&a, &p), "N");
        expect(t, "plan unknown why", istr(&a, p.binwhy.len > 0), "1");
        TrashFile hs[] = {tfile("g/a.exe", OLD_SUPERSEDED, 1, 1, 1)};
        TrashInfo none = {};
        none.capacity = 100;
        p = tplan(&a, tfiles(&a, hs, 1), none, "/lib", 0, 0);
        expect(t, "plan unidentified", tstatus(&a, &p), "N");
    }

    // Deleting needs no bin
    {
        TrashFile fs[] = {
            tfile("g/a.exe", OLD_SUPERSEDED, 30, 1, 1),
            tfile("g/b.exe", OLD_ONLYCOPY,   30, 1, 2),
        };
        TrashPlan p = tplan(&a, tfiles(&a, fs, 2), tbin(-1, -1, 1), "/lib", 1, 0);
        expect(t, "plan delete", tstatus(&a, &p), "DC");
        expect(t, "plan delete counts",
               istr(&a, p.ndelete==1 && p.delfreed==30 && p.nrefused==1 && !p.binwhy.data), "1");
    }

    // The only copy needs its own consent; sparse files never go
    {
        TrashFile fs[] = {
            tfile("g/a.exe", OLD_ONLYCOPY,   1, 1, 1),
            tfile("g/b.exe", OLD_SUPERSEDED, 1, 1, 2),
        };
        fs[1].id.sparse = 1;
        TrashPlan p = tplan(&a, tfiles(&a, fs, 2), tbin(100, 0, 0), "/lib", 0, 0);
        expect(t, "plan consent", tstatus(&a, &p), "CS");
        TrashFile gs[] = {
            tfile("g/a.exe", OLD_ONLYCOPY,   1, 1, 1),
            tfile("g/b.exe", OLD_SUPERSEDED, 1, 1, 2),
        };
        gs[1].sparse = 1;  // as the scan saw it
        p = tplan(&a, tfiles(&a, gs, 2), tbin(100, 0, 0), "/lib", 0, 1);
        expect(t, "plan onlycopy", tstatus(&a, &p), "RS");
        p = tplan(&a, p.files, tbin(100, 0, 0), "/lib", 0, 0);
        expect(t, "plan again", tstatus(&a, &p), "CS");
    }

    // Refusals stand
    {
        TrashFile fs[] = {
            tfile("g/a.exe", OLD_MAYBE,      1, 1, 1),
            tfile("g/b.exe", OLD_SUPERSEDED, 1, 1, 2),
            tfile("g/c.exe", OLD_SUPERSEDED, 1, 1, 3),
        };
        fs[0].preset = TF_MAYBE;
        fs[1].preset = TF_NOTOLD;
        fs[2].preset = TF_GONE;
        TrashPlan p = tplan(&a, tfiles(&a, fs, 3), tbin(100, 0, 0), "/lib", 1, 1);
        expect(t, "plan refusals", tstatus(&a, &p), "MOG");
        expect(t, "plan refusals counts", istr(&a, p.nrefused==3 && !p.ndelete), "1");
    }

    // The bin takes paths under MAX_PATH, with its terminator
    {
        Buf b(&a);
        print(&b, "g/");
        for (i32 i = 0; i < 252; i++) putbyte(&b, 'x');  // 4+1+2+252 = 259
        Str ok = finish(&b);
        Str no = concat(&a, ok, "x");
        TrashFile fs[] = {
            tfile(ok, OLD_SUPERSEDED, 1, 1, 1),
            tfile(no, OLD_SUPERSEDED, 1, 1, 2),
        };
        TrashPlan p = tplan(&a, tfiles(&a, fs, 2), tbin(100, 0, 0), "/lib", 0, 0);
        expect(t, "plan toolong", tstatus(&a, &p), "RL");

        // A trash folder (macOS, Linux): no size or path limit
        TrashInfo bin = tbin(-1, -1, 0);
        bin.nolimit = 1;
        bin.maxpath = 0;
        TrashFile gs[] = {
            tfile(no,        OLD_SUPERSEDED, (i64)1<<40, 1, 1),
            tfile("g/b.exe", OLD_SUPERSEDED, 1,          1, 2),
        };
        p = tplan(&a, tfiles(&a, gs, 2), bin, "/lib", 0, 0);
        expect(t, "plan nolimit", tstatus(&a, &p), "RR");
        expect(t, "plan nolimit why", istr(&a, !p.binwhy.data), "1");
    }

    // Hard links: bytes in the bin per item, freed on disk only when
    // every link goes
    {
        TrashFile fs[] = {
            tfile("g/old/2019-05-30/a-1.bin", OLD_ARCHIVED, 10, 2, 5),
            tfile("h/old/2020-01-01/b-1.bin", OLD_ARCHIVED, 20, 2, 6),
            tfile("h/old/2021-01-01/b-1.bin", OLD_ARCHIVED, 20, 2, 6),
        };
        TrashPlan p = tplan(&a, tfiles(&a, fs, 3), tbin(1000, 0, 0), "/lib", 0, 0);
        expect(t, "plan links", tstatus(&a, &p), "RRR");
        expect(t, "plan links bin", istr(&a, p.binbytes), "50");
        expect(t, "plan links freed", istr(&a, p.binfreed), "20");
    }
}

static void test_trashrel(Test *t)
{
    Arena a = t->perm;
    expect(t, "rel full", trashrel(&a, "F:/gog", "F:/gog/x/y.exe"), "x/y.exe");
    expect(t, "rel case", trashrel(&a, "F:/gog", "f:\\GOG\\x\\y.exe"), "x/y.exe");
    expect(t, "rel slash root", trashrel(&a, "F:/gog/", "F:/gog/x/y.exe"), "x/y.exe");
    expect(t, "rel relative", trashrel(&a, "F:/gog", "x\\old\\2019-05-30\\y.exe"),
           "x/old/2019-05-30/y.exe");
    expect(t, "rel prefix only", trashrel(&a, "F:/gog", "F:/gogs/x"), "F:/gogs/x");
}

static void test_fstrash(Test *t)
{
    Arena  a   = t->perm;
    App   *app = newapp(&a);
    Os    *os  = app->os;
    vput(os, "/lib/alpha/old.exe",                 "0123456789");
    vput(os, "/lib/alpha/two.exe",                 "0123456789");
    vput(os, "/lib/alpha/old/2019-05-30/a.exe",    "aaaa");
    vput(os, "/lib/alpha/old/nodate/a.exe",        "aaaa");
    vput(os, "/lib/alpha/!Temp/alpha/x.download",  "xx");
    vput(os, "/lib/top.exe",                       "tt");
    Fs *fs = fixfs(app, &a);
    os->bincap  = 1000;
    os->binused = 0;

    FileId id = os_fileid(os, a, "/lib/alpha/old.exe");
    expect(t, "trash unconfirmed", istr(&a, fstrash(fs, a, "alpha/old.exe", id)), "-1");
    expect(t, "trash unconfirmed why", fs->why, "not a file you confirmed");
    expect(t, "trash unconfirmed intact", istr(&a, os_stat(os, a, "/lib/alpha/old.exe").exists), "1");

    fsdoomed(fs, "alpha/old.exe", 1);
    FileId other = os_fileid(os, a, "/lib/alpha/two.exe");
    expect(t, "trash wrong file", istr(&a, fstrash(fs, a, "alpha/old.exe", other)),
           istr(&a, TRASH_NOTFILE));
    expect(t, "trash wrong intact", istr(&a, os_stat(os, a, "/lib/alpha/old.exe").exists), "1");
    // The confirmation was used up by that attempt
    expect(t, "trash used up", istr(&a, fstrash(fs, a, "alpha/old.exe", id)), "-1");

    fsdoomed(fs, "ALPHA/OLD.EXE", 1);  // folded
    expect(t, "trash ok", istr(&a, fstrash(fs, a, "alpha/old.exe", id)), istr(&a, TRASH_OK));
    expect(t, "trash gone", istr(&a, os_stat(os, a, "/lib/alpha/old.exe").exists), "0");
    expect(t, "trash bin", istr(&a, os->binused), "10");

    FileId arch = os_fileid(os, a, "/lib/alpha/old/2019-05-30/a.exe");
    fsdoomed(fs, "alpha/old/2019-05-30/a.exe", 1);
    expect(t, "trash archived", istr(&a, fstrash(fs, a, "alpha/old/2019-05-30/a.exe", arch)),
           istr(&a, TRASH_OK));

    // The rule: game folders and their old/<date>/ only
    Str refused[] = {"alpha/old/nodate/a.exe", "alpha/!Temp/alpha/x.download", "top.exe"};
    for (iz i = 0; i < countof(refused); i++) {
        Str    rel = refused[i];
        Str    at  = concat(&a, "/lib/", rel);
        FileId rid = os_fileid(os, a, at);
        fsdoomed(fs, rel, 1);
        expect(t, concat(&a, "trash rule ", rel), istr(&a, fstrash(fs, a, rel, rid)), "-1");
        fsdoomed(fs, rel, 1);
        expect(t, concat(&a, "delete rule ", rel), istr(&a, fsdeletefile(fs, a, rel, rid)), "0");
        expect(t, concat(&a, "rule intact ", rel),
               istr(&a, os_stat(os, a, at).exists), "1");
    }

    // Deleting for good
    expect(t, "delete unconfirmed", istr(&a, fsdeletefile(fs, a, "alpha/two.exe", other)), "0");
    fsdoomed(fs, "alpha/two.exe", 1);
    expect(t, "delete ok", istr(&a, fsdeletefile(fs, a, "alpha/two.exe", other)), "1");
    expect(t, "delete gone", istr(&a, os_stat(os, a, "/lib/alpha/two.exe").exists), "0");
    expect(t, "delete bin", istr(&a, os->binused), "14");
    expect(t, "trash logged", istr(&a, logcount(os, "ok")), "3");

    // Read-only refuses, confirmed or not
    {
        Arena  b    = t->perm;
        App   *app2 = newapp(&b);
        vput(app2->os, "/lib/alpha/old.exe", "0123456789");
        vmkdir(app2->os, "/lib");
        LibConfig c = {};
        c.root   = "/lib";
        c.rootid = os_fileid(app2->os, b, "/lib");
        Fs *ro = libfs(app2, &b, &c);
        app2->os->bincap = 1000;
        FileId rid = os_fileid(app2->os, b, "/lib/alpha/old.exe");
        fsdoomed(ro, "alpha/old.exe", 1);
        expect(t, "trash readonly", istr(&b, fstrash(ro, b, "alpha/old.exe", rid)), "-1");
        expect(t, "trash readonly calls", istr(&b, app2->os->mutations), "0");
    }
}
