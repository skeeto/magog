// Building the library from a fake cache: installer sets and the name
// index

// The listing, one page of products given as a JSON array's elements.
static void fixlisting(App *app, Str products)
{
    Arena *m    = &app->os->mem;
    Str    body = concat(m, "{\"totalPages\":1,\"products\":[", products);
    body = concat(m, body, "]}");
    vput(app->os, cachepath(app, m, listingurl(m, 1)), body);
}

static void fixdetails(App *app, i64 id, Str json)
{
    Arena *m = &app->os->mem;
    vput(app->os, cachepath(app, m, detailsurl(m, id)), json);
}

// A resolved record, as sync saves it.
static void fixfile(App *app, Arena scratch, Str url, Str version, Str size,
                    Str filename, i64 bytes)
{
    ResolveJob j = {};
    j.url        = url;
    j.version    = version;
    j.size       = size;
    j.r.filename = filename;
    j.r.bytes    = bytes;
    j.r.ok       = 1;
    saveresolved(app, scratch, &j);
}

// One download entry of a gameDetails JSON.
static Str fixentry(Arena *a, Str url, Str name, Str version, Str size)
{
    Buf b(a, 256);
    print(&b, "{\"manualUrl\":\"");
    print(&b, url);
    print(&b, "\",\"name\":\"");
    print(&b, name);
    print(&b, "\",\"version\":\"");
    print(&b, version);
    print(&b, "\",\"size\":\"");
    print(&b, size);
    print(&b, "\"}");
    return finish(&b);
}

// A game's sets, one per line: key, members' file names, and "!" when
// noted.
static Str rendersets(Arena *a, Library *lib, i32 game)
{
    Buf b(a);
    for (iz i = 0; i < lib->sets.len; i++) {
        FileSet *s = &lib->sets[i];
        if (s->game != game) continue;
        print(&b, s->key);
        print(&b, s->note ? Str(" ! ") : Str(" : "));
        for (i32 k = 0; k < s->nmember; k++) {
            LibFile *f = &lib->files[lib->members[s->member+k]];
            if (k) putbyte(&b, ',');
            print(&b, f->resolved ? f->filename : f->url);
            if (f->set!=(i32)i || f->part!=k) print(&b, "?");
        }
        putbyte(&b, '\n');
    }
    return finish(&b);
}

static Library fixbuild(App *app, Arena *perm)
{
    Arena scratch = carve(perm, (iz)32<<20);
    return buildlibrary(app, perm, scratch, I64MAX);
}

static void test_pagepath(Test *t)
{
    static struct { Str url, want; } cases[] = {
        {"/en/game/wing_commander_35th_anniversary_edition",
         "/en/game/wing_commander_35th_anniversary_edition"},
        {"/en/game/x-com_2.0", "/en/game/x-com_2.0"},
        {"",                    "(null)"},
        {"/",                   "(null)"},
        {"//evil.example/x",    "(null)"},
        {"en/game/x",           "(null)"},
        {"https://gog.com/x",   "(null)"},
        {"/en/game/x?y=1",      "(null)"},
        {"/en/game/x@y",        "(null)"},
        {"/en/game/x y",        "(null)"},
    };
    for (iz i = 0; i < countof(cases); i++) {
        Str got = pagepath(cases[i].url);
        expect(t, concat(&t->perm, "pagepath ", cases[i].url),
               got.data ? got : Str("(null)"), cases[i].want);
    }
}

static void test_sets(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Arena tmp = carve(&a, 1<<20);

    fixlisting(app,
        R"({"id":1,"slug":"witcher_2","title":"The Witcher 2"},)"
        R"({"id":2,"slug":"titan_quest","title":"Titan Quest"},)"
        R"({"id":3,"slug":"odd","title":"Odd Sets"})"
    );

    // Witcher 2: an exe with bins for Windows; for macOS a .pkg with
    // GameData pieces sharing no stem, held together by "(Part N of M)",
    // listed out of order and partly in lowercase.
    struct { Str url, name, file; } w2[] = {
        {"/downloads/witcher_2/en1installer0", "The Witcher 2 (Part 1 of 3)", "setup_witcher_2.exe"},
        {"/downloads/witcher_2/en1installer1", "The Witcher 2 (Part 2 of 3)", "setup_witcher_2-1.bin"},
        {"/downloads/witcher_2/en1installer2", "The Witcher 2 (Part 3 of 3)", "setup_witcher_2-2.bin"},
        {"/downloads/witcher_2/en2installer0", "The Witcher 2 (Part 1 of 4)", "witcher2.pkg"},
        {"/downloads/witcher_2/en2installer2", "The Witcher 2 (part 3 of 4)", "GameData_1_ab"},
        {"/downloads/witcher_2/en2installer1", "The Witcher 2 (Part 2 of 4)", "GameData_1_aa"},
        {"/downloads/witcher_2/en2installer3", "The Witcher 2 Part 4 of 4",   "GameData_1_ac"},
    };
    Buf d(&a);
    print(&d, R"({"downloads":[["English",{"windows":[)");
    for (i32 i = 0; i < 7; i++) {
        if (i == 3) print(&d, R"(],"mac":[)");
        else if (i) putbyte(&d, ',');
        print(&d, fixentry(&a, w2[i].url, w2[i].name, "3.5", "1 GB"));
        fixfile(app, tmp, w2[i].url, "3.5", "1 GB", w2[i].file, 100);
    }
    print(&d, R"(]}]],"extras":[)");
    print(&d, R"j({"manualUrl":"/downloads/witcher_2/7001","name":"Soundtrack (Part 1 of 2)","type":"audio","size":"1 GB"},)j");
    print(&d, R"j({"manualUrl":"/downloads/witcher_2/7002","name":"Soundtrack (Part 2 of 2)","type":"audio","size":"1 GB"},)j");
    print(&d, R"({"manualUrl":"/downloads/witcher_2/7003","name":"Manual","type":"manuals","size":"5 MB"}],"dlcs":[]})");
    fixdetails(app, 1, finish(&d));
    fixfile(app, tmp, "/downloads/witcher_2/7001", "", "1 GB", "w2_ost_part_1.zip", 100);
    fixfile(app, tmp, "/downloads/witcher_2/7002", "", "1 GB", "w2_ost_part_2.zip", 100);
    fixfile(app, tmp, "/downloads/witcher_2/7003", "", "5 MB", "w2_manual.pdf", 100);

    // Titan Quest: patches one per step, and one multi-part, beside the
    // installer, and a DLC with its own slug whose files share the folder
    struct { Str url, file; } tq[] = {
        {"/downloads/titan_quest/en1installer0", "setup_tq.exe"},
        {"/downloads/titan_quest/en1patch0",     "patch_tq_1.0_to_1.1.exe"},
        {"/downloads/titan_quest/en1patch1",     "patch_tq_1.1_to_1.2.exe"},
        {"/downloads/titan_quest/en1patch2",     "patch_tq_big.exe"},
        {"/downloads/titan_quest/en1patch3",     "patch_tq_big-1.bin"},
    };
    d = Buf(&a);
    print(&d, R"({"downloads":[["English",{"windows":[)");
    for (i32 i = 0; i < 5; i++) {
        if (i) putbyte(&d, ',');
        print(&d, fixentry(&a, tq[i].url, "Titan Quest", "1.2", "1 GB"));
        fixfile(app, tmp, tq[i].url, "1.2", "1 GB", tq[i].file, 100);
    }
    print(&d, R"(]}]],"extras":[],"dlcs":[{"title":" Ragnarok ","downloads":[["English",{"windows":[)");
    print(&d, fixentry(&a, "/downloads/tq_ragnarok/en1installer0", "Ragnarok", "1.0", "2 GB"));
    print(&d, R"(]}]],"extras":[],"dlcs":[]}]})");
    fixdetails(app, 2, finish(&d));
    fixfile(app, tmp, "/downloads/tq_ragnarok/en1installer0", "1.0", "2 GB", "setup_ragnarok.exe", 100);

    // Odd: a gap, bins without their exe, versions and languages apart,
    // an unresolved file, and part names that disagree with the stems
    struct { Str lang, url, name, ver, file; } odd[] = {
        {"English", "/downloads/odd/en1installer0", "Gap",          "1", "gap.exe"},
        {"English", "/downloads/odd/en1installer1", "Gap",          "1", "gap-1.bin"},
        {"English", "/downloads/odd/en1installer2", "Gap",          "1", "gap-3.bin"},
        {"English", "/downloads/odd/en1installer3", "Headless",     "1", "headless-1.bin"},
        {"English", "/downloads/odd/en1installer4", "Headless",     "1", "headless-2.bin"},
        {"English", "/downloads/odd/en1installer5", "Split",        "1", "split.exe"},
        {"English", "/downloads/odd/en1installer6", "Split",        "2", "split-1.bin"},
        {"English", "/downloads/odd/en1installer7", "Lost",         "1", ""},
        {"English", "/downloads/odd/en1installer8", "Odd (Part 1 of 3)", "1", "named.exe"},
        {"English", "/downloads/odd/en1installer9", "Odd (Part 2 of 3)", "1", "named-1.bin"},
        {"Deutsch", "/downloads/odd/de1installer0", "Gap",          "1", "gap.exe"},
        {"Deutsch", "/downloads/odd/de1installer1", "Gap",          "1", "gap-1.bin"},
    };
    d = Buf(&a);
    print(&d, R"({"downloads":[["English",{"windows":[)");
    for (i32 i = 0; i < countof(odd); i++) {
        if (i == 10) print(&d, R"(]}],["Deutsch",{"windows":[)");
        else if (i) putbyte(&d, ',');
        print(&d, fixentry(&a, odd[i].url, odd[i].name, odd[i].ver, "1 GB"));
        if (odd[i].file.len) {
            fixfile(app, tmp, odd[i].url, odd[i].ver, "1 GB", odd[i].file, 100);
        }
    }
    print(&d, R"(]}]],"extras":[],"dlcs":[]})");
    fixdetails(app, 3, finish(&d));

    Library lib = fixbuild(app, &a);
    expect(t, "sets games", istr(&a, lib.games.len), "3");
    expect(t, "sets missing", istr(&a, lib.missing), "0");

    expect(t, "sets witcher 2", rendersets(&a, &lib, 0),
        "setup_witcher_2@3.5 : setup_witcher_2.exe,setup_witcher_2-1.bin,setup_witcher_2-2.bin\n"
        "witcher2.pkg@3.5 : witcher2.pkg,GameData_1_aa,GameData_1_ab,GameData_1_ac\n"
        "w2_ost@ : w2_ost_part_1.zip,w2_ost_part_2.zip\n"
        "w2_manual.pdf@ : w2_manual.pdf\n"
    );

    expect(t, "sets titan quest", rendersets(&a, &lib, 1),
        "setup_tq.exe@1.2 : setup_tq.exe\n"
        "patch_tq_1.0_to_1.1.exe@1.2 : patch_tq_1.0_to_1.1.exe\n"
        "patch_tq_1.1_to_1.2.exe@1.2 : patch_tq_1.1_to_1.2.exe\n"
        "patch_tq_big@1.2 : patch_tq_big.exe,patch_tq_big-1.bin\n"
        "setup_ragnarok.exe@1.0 : setup_ragnarok.exe\n"
    );
    Game *tqg = &lib.games[1];
    expect(t, "titan quest products", istr(&a, tqg->nproduct), "2");
    Product *dlc = &lib.products[tqg->product+1];
    expect(t, "dlc title", dlc->title, "Ragnarok");
    expect(t, "dlc slug", dlc->slug, "tq_ragnarok");
    expect(t, "dlc game", istr(&a, dlc->game), "1");
    Buf kinds(&a);
    for (i32 k = 0; k < tqg->nfile; k++) {
        print(&kinds, (i64)lib.files[tqg->file+k].kind);
    }
    expect(t, "titan quest kinds", finish(&kinds), "011110");

    expect(t, "sets odd", rendersets(&a, &lib, 2),
        "gap@1 ! gap.exe,gap-1.bin,gap-3.bin\n"
        "headless@1 ! headless-1.bin,headless-2.bin\n"
        "split.exe@1 : split.exe\n"
        "split-1.bin@2 ! split-1.bin\n"
        "/downloads/odd/en1installer7@1 : /downloads/odd/en1installer7\n"
        "named@1 ! named.exe,named-1.bin\n"
        "gap@1 : gap.exe,gap-1.bin\n"
    );
}

static void test_names(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Arena tmp = carve(&a, 1<<20);

    // Fallout and Fallout Classic list the same names, a manual at
    // different sizes; Master of Magic lists one .sh twice
    fixlisting(app,
        R"({"id":10,"slug":"fallout","title":"Fallout"},)"
        R"({"id":11,"slug":"fallout_classic","title":"Fallout Classic"},)"
        R"({"id":12,"slug":"master_of_magic","title":"Master of Magic"})"
    );
    fixdetails(app, 10,
        R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/fallout/en1installer0","name":"Fallout","version":"1.2","size":"500 MB"}]}]],)"
        R"("extras":[{"manualUrl":"/downloads/fallout/100","name":"manual","type":"manuals","size":"7 MB"}],"dlcs":[]})"
    );
    fixdetails(app, 11,
        R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/fallout_classic/en1installer0","name":"Fallout","version":"2.1.0.18","size":"600 MB"}]}]],)"
        R"("extras":[{"manualUrl":"/downloads/fallout_classic/200","name":"manual","type":"manuals","size":"7 MB"}],"dlcs":[]})"
    );
    fixdetails(app, 12,
        R"({"downloads":[["English",{"linux":[)"
        R"({"manualUrl":"/downloads/master_of_magic/en3installer0","name":"Master of Magic","version":"1.31","size":"40 MB"}]}]],)"
        R"("extras":[{"manualUrl":"/downloads/master_of_magic/300","name":"Linux installer","type":"game add-ons","size":"40 MB"}],"dlcs":[]})"
    );
    fixfile(app, tmp, "/downloads/fallout/en1installer0", "1.2", "500 MB", "setup_fallout_1.2.exe", 500);
    fixfile(app, tmp, "/downloads/fallout/100", "", "7 MB", "fallout_manual.zip", 7476613);
    fixfile(app, tmp, "/downloads/fallout_classic/en1installer0", "2.1.0.18", "600 MB", "setup_fallout_2.1.0.18.exe", 600);
    fixfile(app, tmp, "/downloads/fallout_classic/200", "", "7 MB", "fallout_manual.zip", 7570685);
    fixfile(app, tmp, "/downloads/master_of_magic/en3installer0", "1.31", "40 MB", "master_of_magic.sh", 40);
    fixfile(app, tmp, "/downloads/master_of_magic/300", "", "40 MB", "master_of_magic.sh", 40);

    Library lib = fixbuild(app, &a);

    // Each name's files as game:bytes
    struct { Str name; Str want; } cases[] = {
        {"FALLOUT_MANUAL.ZIP",         "0:7476613 1:7570685"},
        {"setup_fallout_2.1.0.18.exe", "1:600"},
        {"Setup_Fallout_1.2.EXE",      "0:500"},
        {"master_of_magic.sh",         "2:40 2:40"},
        {"nothing.exe",                ""},
    };
    for (iz i = 0; i < countof(cases); i++) {
        Slice<i32> hits = lookupname(&lib, a, cases[i].name);
        Buf b(&a);
        for (iz k = 0; k < hits.len; k++) {
            LibFile *f = &lib.files[hits[k]];
            if (k) putbyte(&b, ' ');
            print(&b, (i64)f->game);
            putbyte(&b, ':');
            print(&b, f->bytes);
        }
        expect(t, concat(&a, "lookupname ", cases[i].name), finish(&b), cases[i].want);
    }

    // The alias is two files, two sets, of different kinds
    expect(t, "alias sets", rendersets(&a, &lib, 2),
        "master_of_magic.sh@1.31 : master_of_magic.sh\n"
        "master_of_magic.sh@ : master_of_magic.sh\n"
    );
    expect(t, "names complete", lib.named ? Str("named") : Str("not"), "named");

    // Fallout's folder holding Fallout Classic's manual, at the size
    // that one lists: that file, never a reissue of Fallout's
    struct { i64 size; Str want; } manuals[] = {
        {7570685, "Listed elsewhere"},
        {7476613, "OK"},
        {7000000, "Reissue"},
    };
    for (iz i = 0; i < countof(manuals); i++) {
        Arena  s = a;
        VFile *f = vput(app->os, "/lib/fallout/fallout_manual.zip", "");
        f->node->len = manuals[i].size;  // only listed, never read
        Filter flt = {};
        Scan   sc  = scanfolder(app->os, &s, tmp, &lib, &flt, "/lib");
        ViewFilter vf = defaultfilter(&s);
        View   v   = computeview(&s, &lib, &sc, &vf);
        i32    fi  = lib.games[0].file + 1;  // fallout_manual.zip
        expect(t, concat(&s, "shared name ", manuals[i].want), catnames[v.cat[fi]], manuals[i].want);
        if (i == 0) {
            expect(t, "shared name not an update", istr(&s, (v.games[0].views>>VIEW_UPDATES) & 1), "0");
        }
    }
}

// Name-only records: one request, never over a full record, replaced by
// a full resolve; a 404 is settled as "gone".
static void test_nameonly(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Arena tmp = carve(&a, 1<<20);
    Str   cdn = "https://cdn.gog.com/x/setup_beta_1.0.exe?sig=1";
    app->token.access  = "test";
    app->token.expires = I64MAX;
    VRoute *rt = vroute(app->os, "GET", "https://embed.gog.com/downloads/beta/en1installer0", 302, "");
    rt->location = cdn;

    ResolveJob j = {};
    j.url      = "/downloads/beta/en1installer0";
    j.version  = "1.0";
    j.size     = "1 MB";
    j.nameonly = 1;
    i32 before = app->requests;
    resolve(app, &a, tmp, &j, 0, 0);
    expect(t, "nameonly ok", j.r.ok&&j.r.nameonly ? Str("ok") : Str("not"), "ok");
    expect(t, "nameonly one request", istr(&a, app->requests - before), "1");
    expect(t, "nameonly name", j.r.filename, "setup_beta_1.0.exe");
    Resolved r = loadresolved(app, &a, j.url, j.version, j.size);
    expect(t, "nameonly saved", r.ok&&r.nameonly&&r.bytes<0 ? Str("ok") : Str("not"), "ok");

    // A second name-only job finds it; a version change doesn't
    before = app->requests;
    resolve(app, &a, tmp, &j, 0, 0);
    expect(t, "nameonly cached", istr(&a, app->requests - before), "0");
    Resolved v2 = loadresolved(app, &a, j.url, "1.1", j.size);
    expect(t, "nameonly version", v2.ok ? Str("ok") : Str("stale"), "stale");

    // 404: gone, and a name-only job takes that as settled
    vroute(app->os, "GET", "https://embed.gog.com/downloads/beta/en1installer1", 404, "");
    ResolveJob g = j;
    g.url = "/downloads/beta/en1installer1";
    g.r   = {};
    resolve(app, &a, tmp, &g, 0, 0);
    expect(t, "nameonly 404", g.r.gone&&!g.r.ok ? Str("gone") : Str("not"), "gone");
    before = app->requests;
    g.r = {};
    resolve(app, &a, tmp, &g, 0, 0);
    expect(t, "nameonly gone settled", istr(&a, app->requests - before), "0");
}

static Str joinerrs(Arena *a, Slice<Str> errs)
{
    Buf b(a);
    for (iz i = 0; i < errs.len; i++) {
        if (i) putbyte(&b, '|');
        print(&b, errs[i]);
    }
    return finish(&b);
}

// Bodies that aren't GOG's JSON objects (an error page, a cut-off or
// foreign body): a listing page ends nothing and fails the listing
// whole; a game's details count as missing; and neither is cached when
// it arrives (review #49, #50)
// A file's build date comes from its record, or from its checksum XML
// for a record saved before records held it.
static void test_recbuilt(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Arena tmp = carve(&a, 1<<20);
    fixlisting(app, R"({"id":1,"slug":"alpha","title":"Alpha"})");
    Str urls[] = {"/downloads/alpha/en1installer0", "/downloads/alpha/en1installer1"};
    Buf d(&tmp, 1024);
    print(&d, R"({"downloads":[["English",{"windows":[)");
    print(&d, fixentry(&tmp, urls[0], "Alpha", "1", "1 MB"));
    print(&d, ",");
    print(&d, fixentry(&tmp, urls[1], "Alpha", "1", "1 MB"));
    print(&d, R"(]}]],"extras":[],"dlcs":[]})");
    fixdetails(app, 1, finish(&d));

    Str md5[] = {"0123456789abcdef0123456789abcdef", "fedcba9876543210fedcba9876543210"};
    ResolveJob j = {};
    j.url        = urls[0];
    j.version    = "1";
    j.size       = "1 MB";
    j.r.filename = "setup_alpha_1.exe";
    j.r.bytes    = 1000;
    j.r.md5      = md5[0];
    j.r.built    = "2020-05-06 07:08:09";
    j.r.ok       = 1;
    saveresolved(app, tmp, &j);  // and no XML
    j.url        = urls[1];
    j.r.filename = "setup_alpha_1-1.bin";
    j.r.md5      = md5[1];
    j.r.built    = {};
    saveresolved(app, tmp, &j);
    vput(app->os, xmlpath(app, &app->os->mem, md5[1]),
         "<file name=\"setup_alpha_1-1.bin\" md5=\"fedcba9876543210fedcba9876543210\" "
         "timestamp=\"2021-02-03 04:05:06\">\n</file>\n");

    Library lib = fixbuild(app, &a);
    expect(t, "recbuilt files", istr(&a, (i32)lib.files.len), "2");
    if (lib.files.len == 2) {
        expect(t, "recbuilt record", lib.files[0].built, "2020-05-06 07:08:09");
        expect(t, "recbuilt xml", lib.files[1].built, "2021-02-03 04:05:06");
    }
}

static void test_badbodies(Test *t)
{
    Arena  a   = t->perm;
    App   *app = newapp(&a);
    Arena *m   = &app->os->mem;
    Str    p1  = cachepath(app, m, listingurl(m, 1));
    Str    p2  = cachepath(app, m, listingurl(m, 2));
    Str    one = R"({"id":10,"slug":"fallout","title":"Fallout"})";

    vput(app->os, p1, concat(&a, concat(&a, R"({"totalPages":2,"products":[)", one), "]}"));
    vput(app->os, p2, "<html>Service temporarily unavailable</html>");
    Library lib = fixbuild(app, &a);
    expect(t, "bad page ok", istr(&a, lib.ok), "0");
    expect(t, "bad page games", istr(&a, lib.games.len), "0");
    expect(t, "bad page err", joinerrs(&a, lib.errs),
           concat(&a, listingurl(&a, 2), ": not a listing"));

    vput(app->os, p1, concat(&a, concat(&a, R"({"products":[)", one), "]}"));
    lib = fixbuild(app, &a);
    expect(t, "no total ok", istr(&a, lib.ok), "0");

    vput(app->os, p1, R"({"totalPages":0,"products":[]})");
    lib = fixbuild(app, &a);
    expect(t, "empty listing", istr(&a, lib.ok && !lib.games.len && !lib.errs.len), "1");

    vput(app->os, p1, concat(&a, concat(&a, R"({"totalPages":1,"products":[)", one), "]}"));
    Str bodies[] = {"<html>Bad gateway</html>", "[]", R"({"downloads":[["Eng)"};
    for (iz i = 0; i < countof(bodies); i++) {
        fixdetails(app, 10, bodies[i]);
        lib = fixbuild(app, &a);
        Str name = concat(&a, "bad details ", bodies[i]);
        expect(t, name, istr(&a, lib.ok && lib.games.len==1 && lib.games[0].nodetails &&
                                 lib.missing==1 && !lib.named), "1");
        expect(t, concat(&a, name, " err"), joinerrs(&a, lib.errs),
               concat(&a, detailsurl(&a, 10), ": not a game's details"));
    }

    // Fetched: refused and never cached, so the next sync asks again
    app->token.access  = "test";
    app->token.expires = I64MAX;
    Str url = detailsurl(&a, 20);
    vroute(app->os, "GET", url, 200, "<html>Maintenance</html>");
    Cached c = cachedget(app, &a, url, 0, 0);
    expect(t, "fetched bad body", c.body.data ? Str("body") : Str("none"), "none");
    expect(t, "fetched bad err", c.err, concat(&a, url, ": not a JSON object"));
    Str path = cachepath(app, &a, url);
    expect(t, "fetched bad cached", istr(&a, os_stat(app->os, a, path).exists), "0");
}
