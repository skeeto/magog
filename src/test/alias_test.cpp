// Folder aliases: a game's other folders, guesses for strays, and the
// config that keeps them

static Str renderaliasscan(Arena *a, Scan *s, i32 game)
{
    Library  *lib = s->lib;
    Game     *g   = &lib->games[game];
    GameScan *gs  = s->games + game;
    Buf b(a);
    print(&b, gs->folder ? gs->dirname : Str("nofolder"));
    print(&b, gs->aliased ? Str(" aliased") : Str(""));
    print(&b, gs->guessed ? Str(" guessed") : Str(""));
    for (iz k = 0; k < gs->others.len; k++) {
        print(&b, " +");
        print(&b, gs->others[k]);
    }
    putbyte(&b, '\n');
    for (i32 k = 0; k < g->nfile; k++) {
        LibFile   *f  = &lib->files[g->file+k];
        FileState *fs = s->files + g->file + k;
        print(&b, f->filename);
        putbyte(&b, ' ');
        print(&b, scanstatus(fs->status));
        if (fs->elsewhere) print(&b, " elsewhere");
        putbyte(&b, ' ');
        print(&b, filerel(a, lib, s, g->file+k));
        putbyte(&b, '\n');
    }
    for (iz k = 0; k < gs->old.len; k++) {
        print(&b, "old ");
        if (gs->old[k].dir.len) {
            print(&b, gs->old[k].dir);
            putbyte(&b, '/');
        }
        print(&b, gs->old[k].name);
        putbyte(&b, '\n');
    }
    return finish(&b);
}

static void test_scanalias(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    Arena tmp = carve(&a, 1<<20);

    fixlisting(app,
        R"({"id":1,"slug":"alpha","title":"Alpha"},)"
        R"({"id":2,"slug":"beta","title":"Beta"},)"
        R"({"id":3,"slug":"gamma","title":"Gamma"},)"
        R"({"id":4,"slug":"delta_force","title":"Delta Force"})"
    );
    fixdetails(app, 1,
        R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/alpha/en1installer0","name":"Alpha","version":"1","size":"1 MB"},)"
        R"({"manualUrl":"/downloads/alpha/en1installer1","name":"Alpha","version":"1","size":"1 MB"},)"
        R"({"manualUrl":"/downloads/alpha/en1installer2","name":"Alpha","version":"1","size":"1 MB"}]}]],)"
        R"("extras":[],"dlcs":[]})"
    );
    fixdetails(app, 2,
        R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/beta/en1installer0","name":"Beta","version":"1","size":"1 MB"}]}]],)"
        R"("extras":[],"dlcs":[]})"
    );
    fixdetails(app, 3,
        R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/gamma/en1installer0","name":"Gamma","version":"1","size":"1 MB"}]}]],)"
        R"("extras":[],"dlcs":[]})"
    );
    fixdetails(app, 4,
        R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/delta/en1installer0","name":"Delta","version":"1","size":"1 MB"}]}]],)"
        R"("extras":[],"dlcs":[]})"
    );
    fixfile(app, tmp, "/downloads/alpha/en1installer0", "1", "1 MB", "setup_alpha.exe", 100);
    fixfile(app, tmp, "/downloads/alpha/en1installer1", "1", "1 MB", "setup_alpha-1.bin", 200);
    fixfile(app, tmp, "/downloads/alpha/en1installer2", "1", "1 MB", "setup_alpha-2.bin", 300);
    fixfile(app, tmp, "/downloads/beta/en1installer0", "1", "1 MB", "setup_beta.exe", 10);
    fixfile(app, tmp, "/downloads/gamma/en1installer0", "1", "1 MB", "setup_gamma.exe", 20);
    fixfile(app, tmp, "/downloads/delta/en1installer0", "1", "1 MB", "setup_delta.exe", 30);

    // Alpha: its slug folder, and two others; the first holding a name
    // wins, and a name in the slug folder beats both
    vput(os, "/lib/alpha/setup_alpha.exe", nbytes(&a, 100));
    vput(os, "/lib/Alpha_Old/setup_alpha.exe", nbytes(&a, 99));
    vput(os, "/lib/Alpha_Old/setup_alpha-1.bin", nbytes(&a, 150));
    vput(os, "/lib/Alpha_Old/setup_alpha_0.9.exe", nbytes(&a, 5));
    vput(os, "/lib/alpha2/setup_alpha-1.bin", nbytes(&a, 200));
    vput(os, "/lib/alpha2/setup_alpha-2.bin", nbytes(&a, 300));
    // Beta: only an alias folder, its write target
    vput(os, "/lib/bb/setup_beta.exe", nbytes(&a, 10));
    // Gamma: a stray holding only its files is a guess
    vput(os, "/lib/gammas/setup_gamma.exe", nbytes(&a, 1));
    vput(os, "/lib/gammas/readme.txt", nbytes(&a, 1));
    // Files of two games: no guess
    vput(os, "/lib/mixed/setup_beta.exe", nbytes(&a, 1));
    vput(os, "/lib/mixed/setup_gamma.exe", nbytes(&a, 1));
    vmkdir(os, "/lib/delta");

    Library lib = fixbuild(app, &a);
    Filter  flt = {};
    Slice<Alias> as = parsealiases(&a,
        "1 alpha_old\n"   // matched ignoring case, kept as on disk
        "1 alpha2\n"
        "1 alpha\n"       // its own slug folder: nothing more
        "2 bb\n"
        "2 Alpha\n"       // another game's own folder: never
        "99 bb\n"         // no such game
        "3 nowhere\n"     // no such folder
        "3 ..\n"          // never an unsafe name
        "bad line\n"
    );
    expect(t, "aliases parsed", istr(&a, as.len), "8");
    Scan s = scanfolder(os, &a, tmp, &lib, &flt, "/lib", as);

    expect(t, "alias alpha", renderaliasscan(&a, &s, 0),
        "alpha +Alpha_Old +alpha2\n"
        "setup_alpha.exe ok alpha/setup_alpha.exe\n"
        "setup_alpha-1.bin size elsewhere Alpha_Old/setup_alpha-1.bin\n"
        "setup_alpha-2.bin ok elsewhere alpha2/setup_alpha-2.bin\n"
        "old Alpha_Old/setup_alpha_0.9.exe\n"
    );
    expect(t, "alias beta", renderaliasscan(&a, &s, 1),
        "bb aliased\n"
        "setup_beta.exe ok bb/setup_beta.exe\n"
    );
    expect(t, "alias gamma", renderaliasscan(&a, &s, 2),
        "nofolder guessed\n"
        "setup_gamma.exe missing gamma/setup_gamma.exe\n"
    );
    Buf strays(&a);
    for (iz i = 0; i < s.strays.len; i++) {
        print(&strays, s.strays[i]);
        Guess *gu = strayguess(&s, s.strays[i]);
        if (gu) {
            putbyte(&strays, '=');
            print(&strays, lib.games[gu->game].slug);
        }
        putbyte(&strays, ' ');
    }
    expect(t, "alias strays", finish(&strays), "delta mixed gammas=gamma ");

    // The view: another build in another folder is shown, never fetched
    ViewFilter vf = defaultfilter(&a);
    View       v  = computeview(&a, &lib, &s, &vf);
    i32        f1 = lib.games[0].file + 1;
    expect(t, "alias another build", catnames[v.cat[f1]], "Another build");
    expect(t, "alias another build fetch", istr(&a, fetchable(v.cat[f1])), "0");
    expect(t, "alias elsewhere ok", catnames[v.cat[f1+1]], "OK");

    // Without aliases, as before
    Scan p = scanfolder(os, &a, tmp, &lib, &flt, "/lib");
    expect(t, "no alias beta", renderaliasscan(&a, &p, 1),
        "nofolder guessed\n"
        "setup_beta.exe missing beta/setup_beta.exe\n"
    );
}

static void test_aliasconfig(Test *t)
{
    Arena a = t->perm;
    Config c = parseconfig(&a,
        R"({"libraries":[{"root":"F:/gog","aliases":{"homm3":1207658787,"x":0,"":5}}]})");
    expect(t, "config aliases", istr(&a, c.libs.len ? c.libs[0].aliases.len : -1), "1");
    Str out = renderconfig(&a, c);
    Config d = parseconfig(&a, out);
    expect(t, "config aliases again", renderaliases(&a, d.libs[0].aliases), "1207658787 homm3\n");
    expect(t, "rootaliases", rootaliases(&a, &d, "f:\\GOG\\"), "1207658787 homm3\n");
    expect(t, "rootaliases other", rootaliases(&a, &d, "F:/gog2"), "");

    // At most ALIAS_BYTES: a job always has room for them
    Slice<Alias> as = {};
    Str long_ = {alloc<u8>(&a, 200), 200};
    for (iz i = 0; i < long_.len; i++) long_[i] = 'a';
    iz n = 0;
    for (; aliasroom(as, long_); n++) {
        Alias al = {};
        al.folder = long_;
        al.game   = n + 1;
        as = push(&a, as, al);
    }
    expect(t, "aliasroom", istr(&a, n == ALIAS_BYTES/222), "1");
    expect(t, "aliases fit", istr(&a, renderaliases(&a, as).len <= ALIAS_BYTES), "1");
}

static void test_suggest(Test *t)
{
    Arena a = t->perm;
    expect(t, "squash", squash(&a, "Heroes_3 HD!"), "heroes3hd");
    expect(t, "likeness same", istr(&a, likeness(a, "abcd", "abcd")), "100");
    expect(t, "likeness none", istr(&a, likeness(a, "abcd", "wxyz")), "0");
    expect(t, "likeness short", istr(&a, likeness(a, "a", "a")), "100");

    App *app = newapp(&a);
    Os  *os  = app->os;
    Arena tmp = carve(&a, 1<<20);
    fixlisting(app,
        R"({"id":1,"slug":"heroes_of_might_and_magic_3_complete_edition","title":"Heroes of Might and Magic 3: Complete"},)"
        R"({"id":2,"slug":"master_of_magic_classic","title":"Master of Magic Classic"},)"
        R"({"id":3,"slug":"master_of_orion","title":"Master of Orion"},)"
        R"({"id":4,"slug":"owlboy","title":"Owlboy"})"
    );
    for (i64 id = 1; id <= 4; id++) {
        fixdetails(app, id, R"({"downloads":[],"extras":[],"dlcs":[]})");
    }
    vmkdir(os, "/lib/master_of_orion");
    vmkdir(os, "/lib/master_of_magic");
    vmkdir(os, "/lib/owlboy_soundtrack");
    Library lib = fixbuild(app, &a);
    Filter  flt = {};
    Scan    s   = scanfolder(os, &a, tmp, &lib, &flt, "/lib");
    Slice<Suggestion> m = suggestgames(&a, &lib, &s, "master_of_magic", 3);
    expect(t, "suggest magic", m.len ? lib.games[m[0].game].slug : Str(""), "master_of_magic_classic");
    Slice<Suggestion> o = suggestgames(&a, &lib, &s, "owlboy_soundtrack", 3);
    Buf b(&a);
    for (iz i = 0; i < o.len; i++) {
        print(&b, lib.games[o[i].game].slug);
        putbyte(&b, ' ');
    }
    expect(t, "suggest owlboy", finish(&b), "owlboy ");
    // Games with a folder are never suggested
    Slice<Suggestion> r = suggestgames(&a, &lib, &s, "master_of_orion2", 3);
    b32 orion = 0;
    for (iz i = 0; i < r.len; i++) {
        orion |= lib.games[r[i].game].slug == "master_of_orion";
    }
    expect(t, "suggest no folder", istr(&a, orion), "0");
}
