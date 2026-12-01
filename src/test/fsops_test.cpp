// Changes under a library folder (safefs.cpp), over the fake file system

static b32 lesspath(VFile **a, VFile **b)
{
    return compare((*a)->path, (*b)->path) < 0;
}

// Every file and explicit directory below prefix, sorted, one per line:
// path, then size and link count for files, or "/" for directories.
static Str vtree(Os *os, Arena *a, Str prefix)
{
    Slice<VFile *> fs = {};
    for (VFile *f = os->files; f; f = f->next) {
        if (startswith(f->path, prefix)) {
            fs = push(a, fs, f);
        }
    }
    sort(fs.data, fs.len, lesspath, *a);
    Buf b(a);
    for (iz i = 0; i < fs.len; i++) {
        VFile *f = fs[i];
        print(&b, cuthead(f->path, prefix.len));
        if (f->node) {
            putbyte(&b, ' ');
            print(&b, (i64)f->node->len);
            if (f->node->links > 1) {
                print(&b, " x");
                print(&b, (i64)f->node->links);
            }
        } else {
            putbyte(&b, '/');
        }
        putbyte(&b, '\n');
    }
    return finish(&b);
}

// How many records of actions.log have this state.
static i64 logcount(Os *os, Str state)
{
    VFile *f = vfind(os, "/data/actions.log", 0);
    if (!f || !f->node) {
        return 0;
    }
    Str want = {};
    u8  tmp[64];
    Buf b  = {};
    b.data = tmp;
    b.cap  = countof(tmp);
    print(&b, "\"state\":\"");
    print(&b, state);
    putbyte(&b, '"');
    want = finish(&b);
    i64 n = 0;
    for (Str s = vdata(f->node); s.len;) {
        Cut c = cut(s, '\n');
        n += find(c.head, want) >= 0;
        s = c.tail;
    }
    return n;
}

// A writable library at /lib, with one game folder magog may create.
static Fs *fixfs(App *app, Arena *a)
{
    vmkdir(app->os, "/lib");
    LibConfig c = {};
    c.root     = "/lib";
    c.rootid   = os_fileid(app->os, *a, "/lib");
    c.writable = 1;
    Fs *fs = libfs(app, a, &c);
    fsnewdir(fs, "alpha");
    return fs;
}

// The whole life of a download, from a new game folder to its archived
// predecessor, with every step a single primitive.
static Str fsscenario(App *app, Arena *a, Fs *fs)
{
    Os *os = app->os;
    Buf b(a);
    Str partial = "alpha/!Temp/alpha/setup.exe.magog-1f";
    b32 ok = (os_stat(os, *a, "/lib/alpha").exists || fsmkdir(fs, *a, "alpha")) &&
             fsmkdir(fs, *a, "alpha/!Temp") &&
             fsmkdir(fs, *a, "alpha/!Temp/alpha");
    print(&b, ok ? Str("dirs\n") : Str("dirs failed\n"));
    if (!ok) return finish(&b);

    iz f = fscreate(fs, *a, partial);
    if (f == -1) {
        print(&b, "create failed\n");
        return finish(&b);
    }
    FileId id = os_ffileid(os, f);
    os_fsetsize(os, f, 6);
    os_fwrite(os, f, "abcdef", 0);
    os_fclose(os, f);
    iz st = fscreate(fs, *a, "alpha/!Temp/alpha/setup.exe.magog-1fs");
    if (st == -1) {
        print(&b, "state failed\n");
        return finish(&b);
    }
    FileId sid = os_ffileid(os, st);
    os_fclose(os, st);

    ok = fsstage(fs, *a, "alpha/!Temp/alpha/setup.exe.magog-1fs",
                 "alpha/!Temp/alpha/setup.exe.state", sid) &&
         fsstage(fs, *a, partial, "alpha/!Temp/alpha/setup.exe.download", id) &&
         fsstage(fs, *a, "alpha/!Temp/alpha/setup.exe.download",
                 "alpha/!Temp/alpha/setup.exe", id) &&
         fsremove(fs, *a, "alpha/!Temp/alpha/setup.exe.state", sid);
    print(&b, ok ? Str("staged\n") : Str("stage failed\n"));
    if (!ok) return finish(&b);

    // A same-name reissue: the old copy into old/<date>/, with its
    // unchanged sibling linked beside it
    FileId old = os_fileid(os, *a, "/lib/alpha/setup.exe");
    FileId bin = os_fileid(os, *a, "/lib/alpha/setup-1.bin");
    ok = fsmkdir(fs, *a, "alpha/old") &&
         fsmkdir(fs, *a, "alpha/old/2019-05-30") &&
         fsarchive(fs, *a, "alpha/setup.exe", "alpha/old/2019-05-30/setup.exe", old) &&
         fslink(fs, *a, "alpha/setup-1.bin", "alpha/old/2019-05-30/setup-1.bin", bin) &&
         fsplace(fs, *a, "alpha/!Temp/alpha/setup.exe", "alpha/setup.exe", id) &&
         fsrmdir(fs, *a, "alpha/!Temp/alpha") &&
         fsrmdir(fs, *a, "alpha/!Temp");
    print(&b, ok ? Str("placed\n") : Str("place failed\n"));
    return finish(&b);
}

static void test_fsops(Test *t)
{
    // Thousands of game folders marked in one run: past the first carve,
    // the marks go on in a region of their own, none lost
    {
        Arena  a   = t->perm;
        App   *app = newapp(&a);
        Fs    *fs  = fixfs(app, &a);
        i32    n   = 20000;
        for (i32 i = 0; i < n; i++) {
            Arena s = a;
            fsnewdir(fs, concat(&s, "Some_Fairly_Long_Game_Slug_Number_", istr(&s, i)));
        }
        i32 found = 0;
        for (i32 i = 0; i < n; i++) {
            Arena s = a;
            Str   k = concat(&s, "some_fairly_long_game_slug_number_", istr(&s, i));
            found += upsert(&fs->sh->newdirs, k, 0) ? 1 : 0;
        }
        expect(t, "fs many marks", istr(&a, found), istr(&a, n));
        expect(t, "fs many marks region", fs->sh->mem.region ? Str("grown") : Str("carve"), "grown");
    }

    // Read-only: every operation refused, nothing changed, all logged
    {
        Arena  a   = t->perm;
        App   *app = newapp(&a);
        Os    *os  = app->os;
        vput(os, "/lib/alpha/setup.exe", "old");
        vput(os, "/lib/alpha/setup-1.bin", "bin");
        LibConfig c = {};
        c.root   = "/lib";
        c.rootid = os_fileid(os, a, "/lib");
        Fs *fs = libfs(app, &a, &c);
        fsnewdir(fs, "alpha");
        Str before = vtree(os, &a, "/lib/");
        expect(t, "fs readonly", fsscenario(app, &a, fs), "dirs failed\n");
        FileId any = {};
        any.ok = 1;
        fsremove(fs, a, "alpha/setup.exe", os_fileid(os, a, "/lib/alpha/setup.exe"));
        fsplace(fs, a, "alpha/!Temp/alpha/x", "alpha/x", any);
        expect(t, "fs readonly tree", vtree(os, &a, "/lib/"), before);
        expect(t, "fs readonly calls", istr(&a, os->mutations), "0");
        expect(t, "fs readonly refused", istr(&a, logcount(os, "refused")), "3");
        expect(t, "fs readonly begins", istr(&a, logcount(os, "begin")), "0");
    }

    // Writable: the whole scenario, each primitive logged before it ran
    {
        Arena  a   = t->perm;
        App   *app = newapp(&a);
        Os    *os  = app->os;
        vput(os, "/lib/alpha/setup.exe", "old");
        vput(os, "/lib/alpha/setup-1.bin", "bin");
        Fs *fs = fixfs(app, &a);
        expect(t, "fs scenario", fsscenario(app, &a, fs), "dirs\nstaged\nplaced\n");
        expect(t, "fs scenario tree", vtree(os, &a, "/lib/"),
               "alpha/\n"
               "alpha/old/\n"
               "alpha/old/2019-05-30/\n"
               "alpha/old/2019-05-30/setup-1.bin 3 x2\n"
               "alpha/old/2019-05-30/setup.exe 3\n"
               "alpha/setup-1.bin 3 x2\n"
               "alpha/setup.exe 6\n");
        expect(t, "fs scenario data", os_read(os, &a, "/lib/alpha/old/2019-05-30/setup.exe", 9), "old");
        expect(t, "fs scenario calls", istr(&a, os->mutations), istr(&a, logcount(os, "begin")));
        expect(t, "fs scenario ok", istr(&a, logcount(os, "ok")), istr(&a, logcount(os, "begin")));
        expect(t, "fs scenario synced", istr(&a, os->syncs), istr(&a, 2*logcount(os, "begin")));
    }

    // A fault at every step: the failing primitive changes nothing, its
    // failure is logged, and nothing after it runs
    for (i32 n = 1;; n++) {
        Arena  a   = t->perm;
        App   *app = newapp(&a);
        Os    *os  = app->os;
        vput(os, "/lib/alpha/setup.exe", "old");
        vput(os, "/lib/alpha/setup-1.bin", "bin");
        Fs *fs = fixfs(app, &a);
        os->failat = n;
        Str got = fsscenario(app, &a, fs);
        if (os->mutations < n) {
            expect(t, "fs fault count", istr(&a, n), "16");
            break;
        }
        Str name = concat(&a, "fs fault ", istr(&a, n));
        expect(t, concat(&a, name, " stops"), istr(&a, os->mutations), istr(&a, n));
        expect(t, concat(&a, name, " fails"), istr(&a, logcount(os, "fail")), "1");
        expect(t, concat(&a, name, " begins"), istr(&a, logcount(os, "begin")), istr(&a, n));
        expect(t, concat(&a, name, " old kept"),
               os_read(os, &a, "/lib/alpha/setup.exe", 9).len ||
               os_read(os, &a, "/lib/alpha/old/2019-05-30/setup.exe", 9).len ? Str("1") : Str("0"),
               "1");
        (void)got;
    }

    // Galaxy's !Temp paths name the game three times: past the budget
    // of placed files, which still holds
    {
        Arena  a   = t->perm;
        App   *app = newapp(&a);
        Os    *os  = app->os;
        Fs    *fs  = fixfs(app, &a);
        Str    g   = "wing_commander_ii_vengeance_of_the_kilrathi_35th_anniversary_edition_base";
        Str    tmp = concat(&a, concat(&a, g, "/!Temp/"), g);
        Buf    b(&a);
        print(&b, "setup_wing_commandertm_ii_vengeance_of_the_kilrathi_35th_anniversary_edition_v1.0_(95103)");
        while (b.len < 170) putbyte(&b, 'x');
        print(&b, ".exe");
        Str    lng = finish(&b);  // placed, past 240
        Str    exe = "setup_wing_commandertm_ii_vengeance_of_the_kilrathi_35th_anniversary_edition_v1.0_(95103).exe";
        fsnewdir(fs, g);
        // Each path is made before the call: an argument's allocation
        // and the by-value copy of a are unsequenced
        Str gtemp = concat(&a, g, "/!Temp");
        b32 ok = fsmkdir(fs, a, g) && fsmkdir(fs, a, gtemp) && fsmkdir(fs, a, tmp);
        expect(t, "fs long dirs", istr(&a, ok), "1");
        Str part = concat(&a, concat(&a, tmp, "/"), concat(&a, exe, ".magog-1m0"));
        iz  f    = fscreate(fs, a, part);
        expect(t, "fs long temp", istr(&a, f != -1), "1");
        FileId id = f!=-1 ? os_ffileid(os, f) : FileId{};
        if (f != -1) os_fclose(os, f);
        Str download = concat(&a, concat(&a, tmp, "/"), concat(&a, exe, ".download"));
        expect(t, "fs long temp len", istr(&a, utf16len(concat(&a, "F:/gog/", download))), "263");
        Str tmpexe = concat(&a, concat(&a, tmp, "/"), exe);
        Str gexe   = concat(&a, concat(&a, g, "/"), exe);
        ok = fsstage(fs, a, part, download, id) &&
             fsstage(fs, a, download, tmpexe, id) &&
             fsplace(fs, a, tmpexe, gexe, id);
        expect(t, "fs long placed", istr(&a, ok), "1");
        Str lpart = concat(&a, concat(&a, tmp, "/"), concat(&a, lng, ".magog-2m0"));
        f = fscreate(fs, a, lpart);
        expect(t, "fs longer temp", istr(&a, f != -1), "1");
        id = f!=-1 ? os_ffileid(os, f) : FileId{};
        if (f != -1) os_fclose(os, f);
        Str staged = concat(&a, concat(&a, tmp, "/"), lng);
        Str sdown = concat(&a, staged, ".download");
        ok = fsstage(fs, a, lpart, sdown, id) &&
             fsstage(fs, a, sdown, staged, id);
        expect(t, "fs longer staged", istr(&a, ok), "1");
        Str glng = concat(&a, concat(&a, g, "/"), lng);
        ok = fsplace(fs, a, staged, glng, id);
        expect(t, "fs longer placed refused", istr(&a, ok), "0");
    }

    // Each operation's rule, and the containment checks before it
    {
        Arena  a   = t->perm;
        App   *app = newapp(&a);
        Os    *os  = app->os;
        vput(os, "/lib/alpha/setup.exe", "old");
        vput(os, "/lib/alpha/!Temp/alpha/f.exe", "new");
        vput(os, "/lib/alpha/!Temp/alpha/f.exe.download", "part");
        vput(os, "/lib/beta/setup.exe", "b");
        vmkdir(os, "/lib/alpha/old");
        Fs *fs = fixfs(app, &a);
        FileId id  = os_fileid(os, a, "/lib/alpha/!Temp/alpha/f.exe");
        FileId sid = os_fileid(os, a, "/lib/alpha/setup.exe");
        FileId none = {};
        struct { Str name; b32 got; } cases[] = {
            {"mkdir new top", fsmkdir(fs, a, "gamma")},
            {"mkdir deep", fsmkdir(fs, a, "alpha/sub")},
            {"mkdir bad date", fsmkdir(fs, a, "alpha/old/2019-5-30")},
            {"mkdir date -1", fsmkdir(fs, a, "alpha/old/2019-05-30-1")},
            {"mkdir dotdot", fsmkdir(fs, a, "alpha/../gamma")},
            {"mkdir empty", fsmkdir(fs, a, "alpha//!Temp")},
            {"mkdir device", fsmkdir(fs, a, "alpha/!Temp/con")},
            {"mkdir absolute", fsmkdir(fs, a, "/alpha/old")},
            {"mkdir backslash", fsmkdir(fs, a, "alpha\\old\\2019-05-30")},
            {"create exe", fscreate(fs, a, "alpha/!Temp/alpha/g.exe") != -1},
            {"create in folder", fscreate(fs, a, "alpha/g.exe.magog-1") != -1},
            {"create download", fscreate(fs, a, "alpha/!Temp/alpha/g.exe.download") != -1},
            {"update no id", fsupdate(fs, a, "alpha/!Temp/alpha/f.exe.download", none) != -1},
            {"update wrong id", fsupdate(fs, a, "alpha/!Temp/alpha/f.exe.download", sid) != -1},
            {"remove no id", fsremove(fs, a, "alpha/!Temp/alpha/f.exe.download", none)},
            {"remove installer", fsremove(fs, a, "alpha/setup.exe", sid)},
            {"stage rename", fsstage(fs, a, "alpha/!Temp/alpha/f.exe", "alpha/!Temp/alpha/g.exe", id)},
            {"place other name", fsplace(fs, a, "alpha/!Temp/alpha/f.exe", "alpha/g.exe", id)},
            {"place other game", fsplace(fs, a, "alpha/!Temp/alpha/f.exe", "beta/f.exe", id)},
            {"place onto file", fsplace(fs, a, "alpha/!Temp/alpha/f.exe", "alpha/f.exe", sid)},
            {"place no id", fsplace(fs, a, "alpha/!Temp/alpha/f.exe", "alpha/f.exe", none)},
            {"archive rename", fsarchive(fs, a, "alpha/setup.exe", "alpha/old/2019-05-30/x.exe", sid)},
            {"archive no date", fsarchive(fs, a, "alpha/setup.exe", "alpha/old/setup.exe", sid)},
            {"link no id", fslink(fs, a, "alpha/setup.exe", "alpha/old/2019-05-30/setup.exe", none)},
            {"rmdir not created", fsrmdir(fs, a, "alpha/old")},
            {"rmdir game", fsrmdir(fs, a, "alpha")},
        };
        Str got = {};
        for (iz i = 0; i < countof(cases); i++) {
            if (cases[i].got) {
                got = concat(&a, got, concat(&a, cases[i].name, "\n"));
            }
        }
        expect(t, "fs rules allowed", got, "");
        expect(t, "fs rules calls", istr(&a, os->mutations), "2");  // the two id checks
        expect(t, "fs rules data", os_read(os, &a, "/lib/alpha/!Temp/alpha/f.exe", 9), "new");

        // An existing target is never replaced, even by a right move
        vput(os, "/lib/alpha/f.exe", "mine");
        expect(t, "fs no replace", istr(&a, fsplace(fs, a, "alpha/!Temp/alpha/f.exe", "alpha/f.exe", id)), "0");
        expect(t, "fs no replace keeps", os_read(os, &a, "/lib/alpha/f.exe", 9), "mine");
    }

    // A link below the root, a moved root, an allowlist, a long path
    {
        Arena  a   = t->perm;
        App   *app = newapp(&a);
        Os    *os  = app->os;
        vput(os, "/lib/alpha/setup.exe", "old");
        Fs *fs = fixfs(app, &a);
        vfind(os, "/lib/alpha", 1)->reparse = 1;
        expect(t, "fs link", istr(&a, fsmkdir(fs, a, "alpha/!Temp")), "0");
        vfind(os, "/lib/alpha", 0)->reparse = 0;
        expect(t, "fs unlinked", istr(&a, fsmkdir(fs, a, "alpha/!Temp")), "1");

        fs->limited = 1;
        expect(t, "fs empty allowlist", istr(&a, fsmkdir(fs, a, "alpha/old")), "0");
        *upsert(&fs->only, Str{"beta"}, &a) = 1;
        expect(t, "fs allowlist", istr(&a, fsmkdir(fs, a, "alpha/old")), "0");
        fs->limited = 0;
        fs->only    = 0;

        Str  slug = {};
        for (i32 i = 0; i < 24; i++) slug = concat(&a, slug, "slugslug10");
        fsnewdir(fs, slug);
        expect(t, "fs long", istr(&a, fsmkdir(fs, a, slug)), "0");

        fs->rootid.index++;
        expect(t, "fs root moved", istr(&a, fsmkdir(fs, a, "alpha/old")), "0");
        expect(t, "fs refusals", istr(&a, logcount(os, "refused")), "5");
    }

    // The data folder in the library, and no log to write to
    {
        Arena  a   = t->perm;
        App   *app = newapp(&a);
        Os    *os  = app->os;
        vmkdir(os, "/data");
        LibConfig c = {};
        c.root     = "/";
        c.rootid   = os_fileid(os, a, "/");
        c.writable = 1;
        expect(t, "fs datadir inside", istr(&a, libfs(app, &a, &c)->writable), "0");
        c.root = "lib";
        expect(t, "fs relative root", istr(&a, libfs(app, &a, &c)->writable), "0");

        Fs *fs = fixfs(app, &a);
        vmkdir(os, "/data/actions.log");  // can't be opened as a log
        expect(t, "fs no log", istr(&a, fsmkdir(fs, a, "alpha")), "0");
        expect(t, "fs no log calls", istr(&a, os->mutations), "0");
    }

    // Identity, not spelling: a root through . or .., a root that holds
    // the data folder under another name, and a root replaced by a new
    // folder of the same name
    {
        Arena  a   = t->perm;
        App   *app = newapp(&a);
        Os    *os  = app->os;
        vmkdir(os, "/lib");
        vmkdir(os, "/data");
        LibConfig c = {};
        c.root     = "/lib/../lib";
        c.rootid   = os_fileid(os, a, "/lib");
        c.writable = 1;
        expect(t, "fs dotdot root", istr(&a, libfs(app, &a, &c)->writable), "0");
        c.root = "/lib/.";
        expect(t, "fs dot root", istr(&a, libfs(app, &a, &c)->writable), "0");
        c.root = "/LIB~1";
        expect(t, "fs short root", istr(&a, libfs(app, &a, &c)->writable), "0");
        c.root = "/lib";
        expect(t, "fs plain root", istr(&a, libfs(app, &a, &c)->writable), "1");

        app->datadir = "/lib/sub/data";  // the root holds it, though textually
        c.root       = "/LIB/";           // spelled differently
        vmkdir(os, "/lib/sub");
        expect(t, "fs holds datadir", istr(&a, libfs(app, &a, &c)->writable), "0");
        app->datadir = "/data";

        Fs *fs = libfs(app, &a, &c);
        fsnewdir(fs, "alpha");
        expect(t, "fs before replace", istr(&a, fsmkdir(fs, a, "alpha")), "1");
        os_rmdir(os, a, "/lib/alpha");
        os_rmdir(os, a, "/lib/sub");
        os_rmdir(os, a, "/lib");
        vmkdir(os, "/lib");
        expect(t, "fs root replaced", istr(&a, fsmkdir(fs, a, "alpha")), "0");
    }

    // Sharing: an open writer or lock blocks moves, removals, links and
    // other writers, and a failed log write changes nothing
    {
        Arena  a   = t->perm;
        App   *app = newapp(&a);
        Os    *os  = app->os;
        vput(os, "/lib/alpha/f.exe", "data");
        Fs *fs = fixfs(app, &a);
        FileId id = os_fileid(os, a, "/lib/alpha/f.exe");
        iz w = os_fopen(os, a, "/lib/alpha/f.exe", FOPEN_UPDATE);
        expect(t, "fs share writer", istr(&a, w >= 0), "1");
        expect(t, "fs share 2nd writer", istr(&a, os_fopen(os, a, "/lib/alpha/f.exe", FOPEN_UPDATE)), "-1");
        expect(t, "fs share move", istr(&a, os_move(os, a, "/lib/alpha/f.exe", "/lib/alpha/g.exe", id)), "0");
        expect(t, "fs share remove", istr(&a, os_remove(os, a, "/lib/alpha/f.exe", id)), "0");
        expect(t, "fs share link", istr(&a, os_hardlink(os, a, "/lib/alpha/f.exe", "/lib/alpha/h.exe")), "0");
        iz r = os_fopen(os, a, "/lib/alpha/f.exe", FOPEN_READ);
        expect(t, "fs share reader", istr(&a, r >= 0), "1");
        os_fclose(os, r);
        os_fclose(os, w);
        expect(t, "fs share closed", istr(&a, os_hardlink(os, a, "/lib/alpha/f.exe", "/lib/alpha/h.exe")), "1");

        iz l = os_logopen(os, a, "/data/x.log");
        expect(t, "fs share no folder", istr(&a, l), "-1");
        vmkdir(os, "/data");
        l = os_logopen(os, a, "/data/x.log");
        expect(t, "fs share 2nd log", istr(&a, os_logopen(os, a, "/data/x.log")), "-1");
        os_fclose(os, l);
        iz k = os_lockfile(os, a, "/data/lock");
        expect(t, "fs share locked read", istr(&a, os_fopen(os, a, "/data/lock", FOPEN_READ)), "-1");
        os_fclose(os, k);

        i32 before = os->mutations;
        os->failio = os->ioops + 1;  // the begin record's append
        expect(t, "fs log fails", istr(&a, fsmkdir(fs, a, "alpha/old")), "0");
        expect(t, "fs log fails calls", istr(&a, os->mutations - before), "0");
        expect(t, "fs log fails tree", istr(&a, vexists(os, "/lib/alpha/old")), "0");
        os->failio = 0;

        u8 *buf = (u8 *)alloc<u8>(&a, 8192);
        buf += 4096 - (uz)buf%4096;
        iz u = os_fopen(os, a, "/lib/alpha/f.exe", FOPEN_UNBUFFERED);
        expect(t, "fs unbuffered odd", istr(&a, os_fread(os, u, buf, 100, 0)), "-1");
        expect(t, "fs unbuffered short", istr(&a, os_fread(os, u, buf, 4096, 0)), "4");
        os_fclose(os, u);
    }
}
