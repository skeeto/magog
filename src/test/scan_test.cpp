// Scanning a fake download folder against a fake library

static Str scanstatus(i32 s)
{
    static Str names[] = {"ok", "missing", "size", "partial", "unknown"};
    return names[s];
}

// Every file of a game with its state, then its old files.
static Str renderscan(Arena *a, Scan *s, i32 game)
{
    Library  *lib = s->lib;
    Game     *g   = &lib->games[game];
    GameScan *gs  = s->games + game;
    Buf b(a);
    print(&b, gs->folder   ? Str("folder")    : Str("nofolder"));
    print(&b, gs->complete ? Str(" complete") : Str(""));
    print(&b, gs->allnamed ? Str(" named")    : Str(""));
    putbyte(&b, '\n');
    for (i32 k = 0; k < g->nfile; k++) {
        LibFile   *f  = &lib->files[g->file+k];
        FileState *fs = s->files + g->file + k;
        print(&b, f->resolved ? f->filename : f->url);
        putbyte(&b, ' ');
        print(&b, scanstatus(fs->status));
        if (!fs->wanted) print(&b, " unwanted");
        if (fs->status == FILE_PARTIAL) {
            if (fs->download && fs->partial.hasstate) {
                putbyte(&b, ' ');
                print(&b, (i64)fs->partial.done);
                putbyte(&b, '/');
                print(&b, (i64)fs->partial.chunks);
            } else if (fs->download) {
                print(&b, " nostate");
            } else {
                print(&b, " staged");
            }
        }
        putbyte(&b, '\n');
    }
    for (iz k = 0; k < gs->old.len; k++) {
        print(&b, "old ");
        print(&b, gs->old[k].name);
        putbyte(&b, '\n');
    }
    for (iz k = 0; k < gs->elsewhere.len; k++) {
        OldFile *e = &gs->elsewhere[k];
        print(&b, "listed ");
        print(&b, e->name);
        print(&b, " by ");
        print(&b, (i64)e->lister);
        print(&b, e->samesize ? Str(" same\n") : Str(" other\n"));
    }
    return finish(&b);
}

static Str nbytes(Arena *a, iz n)
{
    Str s = {alloc<u8>(a, n), n};
    return s;
}

static void test_scan(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    Arena tmp = carve(&a, 1<<20);

    fixlisting(app,
        R"({"id":1,"slug":"alpha","title":"Alpha"},)"
        R"({"id":2,"slug":"beta","title":"Beta"},)"
        R"({"id":3,"slug":"gamma","title":"Gamma"},)"
        R"({"id":4,"slug":"delta","title":"Delta"})"
    );
    fixdetails(app, 4,
        R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/delta/en1installer0","name":"Delta","version":"1","size":"1 MB"}]}]],)"
        R"("extras":[],"dlcs":[]})"
    );
    fixfile(app, tmp, "/downloads/delta/en1installer0", "1", "1 MB", "setup_delta.exe", -1);
    fixdetails(app, 1,
        R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/alpha/en1installer0","name":"Alpha","version":"1","size":"1 MB"},)"
        R"({"manualUrl":"/downloads/alpha/en1installer1","name":"Alpha","version":"1","size":"1 MB"},)"
        R"({"manualUrl":"/downloads/alpha/en1installer2","name":"Alpha","version":"1","size":"1 MB"}],)"
        R"("linux":[{"manualUrl":"/downloads/alpha/en3installer0","name":"Alpha","version":"1","size":"1 MB"}]}],)"
        R"(["Deutsch",{"windows":[{"manualUrl":"/downloads/alpha/de1installer0","name":"Alpha","version":"1","size":"1 MB"}]}]],)"
        R"("extras":[{"manualUrl":"/downloads/alpha/10","name":"Manual","type":"manuals","size":"1 MB"}],"dlcs":[]})"
    );
    fixdetails(app, 2,
        R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/beta/en1installer0","name":"Beta","version":"1","size":"1 MB"}]}]],)"
        R"("extras":[],"dlcs":[]})"
    );
    fixdetails(app, 3,
        R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/gamma/en1installer0","name":"Gamma","version":"1","size":"1 MB"},)"
        R"({"manualUrl":"/downloads/gamma/en1installer1","name":"Gamma","version":"1","size":"1 MB"},)"
        R"({"manualUrl":"/downloads/gamma/en1installer2","name":"Gamma","version":"1","size":"1 MB"}]}]],)"
        R"("extras":[],"dlcs":[]})"
    );
    fixfile(app, tmp, "/downloads/alpha/en1installer0", "1", "1 MB", "setup_alpha.exe", 100);
    fixfile(app, tmp, "/downloads/alpha/en1installer1", "1", "1 MB", "setup_alpha-1.bin", 200);
    // en1installer2 was never resolved
    fixfile(app, tmp, "/downloads/alpha/en3installer0", "1", "1 MB", "alpha.sh", 300);
    fixfile(app, tmp, "/downloads/alpha/de1installer0", "1", "1 MB", "setup_alpha_de.exe", 100);
    fixfile(app, tmp, "/downloads/alpha/10", "", "1 MB", "alpha_manual.pdf", 50);
    fixfile(app, tmp, "/downloads/beta/en1installer0", "1", "1 MB", "setup_beta.exe", 10);
    fixfile(app, tmp, "/downloads/gamma/en1installer0", "1", "1 MB", "setup_gamma.exe", 10);
    fixfile(app, tmp, "/downloads/gamma/en1installer1", "1", "1 MB", "setup_gamma-1.bin", 30);
    fixfile(app, tmp, "/downloads/gamma/en1installer2", "1", "1 MB", "setup_gamma-2.bin", 30);

    vput(os, "/lib/alpha/setup_alpha.exe", nbytes(&a, 100));
    vput(os, "/lib/alpha/setup_alpha-1.bin", nbytes(&a, 150));
    vput(os, "/lib/alpha/setup_alpha_1.0.exe", nbytes(&a, 99));
    vput(os, "/lib/alpha/readme.txt", nbytes(&a, 9));
    vput(os, "/lib/alpha/ALPHA_MANUAL.PDF", nbytes(&a, 50));
    vput(os, "/lib/alpha/OLDER.EXE", nbytes(&a, 5));
    vput(os, "/lib/alpha/Setup_Gamma.exe", nbytes(&a, 10));
    vput(os, "/lib/alpha/setup_gamma-1.bin", nbytes(&a, 31));
    vput(os, "/lib/Delta/SETUP_DELTA.EXE", nbytes(&a, 5));
    vmkdir(os, "/lib/alpha/!Temp");
    vput(os, "/lib/stray/whatever.exe", nbytes(&a, 1));

    // Gamma: one part in place, one partial with its state, and one
    // finished in !Temp but never moved
    static u8 state[] = {
        0x02, 0x03, 0x00, 0x00, 0x00,
        0x02, 0x01, 0x00, 0x00, 0x00, 0x01,
        0x01, 0x01, 0x00, 0x00, 0x00, 0x01,
        0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
    };
    vput(os, "/lib/gamma/setup_gamma.exe", nbytes(&a, 10));
    vput(os, "/lib/gamma/!Temp/gamma/setup_gamma-1.bin.download", nbytes(&a, 30));
    vput(os, "/lib/gamma/!Temp/gamma/setup_gamma-1.bin.state", {state, countof(state)});
    vput(os, "/lib/gamma/!Temp/gamma/setup_gamma-2.bin", nbytes(&a, 30));

    Library lib = fixbuild(app, &a);
    Filter  flt = {};
    flt.oses  = push(&a, flt.oses, Str("windows"));
    flt.langs = push(&a, flt.langs, Str("English"));
    Scan s = scanfolder(os, &a, tmp, &lib, &flt, "/lib");

    expect(t, "scan listed", istr(&a, s.listed), "1");
    expect(t, "scan alpha", renderscan(&a, &s, 0),
        "folder\n"
        "setup_alpha.exe ok\n"
        "setup_alpha-1.bin size\n"
        "/downloads/alpha/en1installer2 unknown\n"
        "alpha.sh missing unwanted\n"
        "setup_alpha_de.exe missing unwanted\n"
        "alpha_manual.pdf ok\n"
        "old OLDER.EXE\n"
        "old setup_alpha_1.0.exe\n"
        "listed setup_gamma-1.bin by 2 other\n"
        "listed Setup_Gamma.exe by 2 same\n"
    );
    expect(t, "scan beta", renderscan(&a, &s, 1),
        "nofolder named\n"
        "setup_beta.exe missing\n"
    );
    expect(t, "scan gamma", renderscan(&a, &s, 2),
        "folder named\n"
        "setup_gamma.exe ok\n"
        "setup_gamma-1.bin partial 1/3\n"
        "setup_gamma-2.bin partial staged\n"
    );
    expect(t, "scan delta", renderscan(&a, &s, 3),
        "folder named\n"
        "setup_delta.exe unknown\n"
    );
    Buf strays(&a);
    for (iz i = 0; i < s.strays.len; i++) {
        print(&strays, s.strays[i]);
        putbyte(&strays, ' ');
    }
    expect(t, "scan strays", finish(&strays), "stray ");

    Scan none = scanfolder(os, &a, tmp, &lib, &flt, "/nowhere");
    expect(t, "scan unlisted", istr(&a, none.listed), "0");

    vmkdir(os, "/emptylib");
    Scan empty = scanfolder(os, &a, tmp, &lib, &flt, "/emptylib");
    expect(t, "scan empty listed", istr(&a, empty.listed), "1");
}
