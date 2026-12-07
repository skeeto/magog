// View model over a fake library and folder: categories, the counts on
// the view tabs, what the actions take, pills, rows and selection.

static Str catcodes(Arena *a, View *v, i32 game)
{
    Library *lib = v->lib;
    Game    *g   = &lib->games[game];
    Buf b(a, 128);
    for (i32 k = 0; k < g->nfile; k++) {
        i32 fi = g->file + k;
        if (k) putbyte(&b, ',');
        print(&b, v->wanted[fi] ? catnames[v->cat[fi]] : Str("-"));
    }
    return finish(&b);
}

static Str gamelist(Arena *a, View *v, Slice<i32> games)
{
    Buf b(a, 128);
    for (iz i = 0; i < games.len; i++) {
        if (i) putbyte(&b, ' ');
        print(&b, v->lib->games[games[i]].slug);
    }
    return finish(&b);
}

static Str countstr(Arena *a, View *v)
{
    Buf b(a, 64);
    for (i32 i = 0; i < VIEW_COUNT; i++) {
        if (i) putbyte(&b, ' ');
        print(&b, (i64)v->counts[i]);
    }
    return finish(&b);
}

static Str sumstr(Arena *a, ActionSum s)
{
    Buf b(a, 96);
    print(&b, (i64)s.games);  print(&b, " games ");
    print(&b, (i64)s.sets);   print(&b, " sets ");
    print(&b, (i64)s.files);  print(&b, " files ");
    print(&b, s.bytes);       print(&b, " bytes ");
    print(&b, (i64)s.galaxy); print(&b, " galaxy ");
    print(&b, (i64)s.unresolved);
    print(&b, " unresolved");
    return finish(&b);
}

static Str rowstr(Arena *a, View *v, Slice<Row> rows)
{
    static char const kinds[] = "GSPFLOXH";
    Buf b(a, 256);
    for (iz i = 0; i < rows.len; i++) {
        Row *r = &rows[i];
        if (i) putbyte(&b, ' ');
        putbyte(&b, (u8)kinds[r->kind]);
        if (r->kind==ROW_PART || r->kind==ROW_FILE) {
            putbyte(&b, ':');
            print(&b, v->lib->files[r->file].filename);
        }
        if (r->last) putbyte(&b, '.');
    }
    return finish(&b);
}

static b32 expandall(void *, i32)
{
    return 1;
}

static b32 expandalpha(void *, i32 game)
{
    return game == 0;
}

static b32 selectedset(void *ctx, i32 set)
{
    i32 *sel = (i32 *)ctx;
    return sel[0]==set || sel[1]==set;
}

static void fixxml(App *app, Arena scratch, Str url, Str version, Str size,
                   Str filename, i64 bytes, Str md5, Str built)
{
    ResolveJob j = {};
    j.url        = url;
    j.version    = version;
    j.size       = size;
    j.r.filename = filename;
    j.r.bytes    = bytes;
    j.r.md5      = md5;
    j.r.ok       = 1;
    saveresolved(app, scratch, &j);
    Buf x(&scratch, 256);
    print(&x, "<file name=\"");
    print(&x, filename);
    print(&x, "\" available=\"1\" md5=\"");
    print(&x, md5);
    print(&x, "\" timestamp=\"");
    print(&x, built);
    print(&x, "\">\n</file>\n");
    vput(app->os, xmlpath(app, &app->os->mem, md5), finish(&x));
}

static void test_view(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    Arena tmp = carve(&a, 1<<20);

    fixlisting(app,
        R"({"id":1,"slug":"alpha","title":"Alpha"},)"
        R"({"id":2,"slug":"beta","title":"Beta"},)"
        R"({"id":3,"slug":"gamma","title":"Gamma"},)"
        R"({"id":4,"slug":"delta","title":"Delta"},)"
        R"({"id":5,"slug":"eps","title":"Epsilon"},)"
        R"({"id":6,"slug":"zeta","title":"Zeta"},)"
        R"({"id":7,"slug":"eta","title":"Eta"},)"
        R"({"id":8,"slug":"theta","title":"Theta"},)"
        R"({"id":9,"slug":"iota","title":"Iota"},)"
        R"({"id":10,"slug":"kappa","title":"Kappa","isHidden":true})"
    );
    struct {
        i64  id;
        Str  json;
    } details[] = {
        {1, R"({"downloads":[["English",{"windows":[)"
            R"({"manualUrl":"/downloads/alpha/en1installer0","name":"Alpha","version":"2","size":"1 MB"},)"
            R"({"manualUrl":"/downloads/alpha/en1installer1","name":"Alpha","version":"2","size":"1 MB"},)"
            R"({"manualUrl":"/downloads/alpha/en1patch1","name":"Alpha patch","version":"2","size":"1 MB"}],)"
            R"("linux":[{"manualUrl":"/downloads/alpha/en3installer0","name":"Alpha","version":"2","size":"1 MB"}]}],)"
            R"(["Deutsch",{"windows":[{"manualUrl":"/downloads/alpha/de1installer0","name":"Alpha","version":"2","size":"1 MB"}]}]],)"
            R"("extras":[{"manualUrl":"/downloads/alpha/10","name":"Manual","type":"manuals","size":"1 MB"}],"dlcs":[]})"},
        {2, R"({"downloads":[["English",{"windows":[)"
            R"({"manualUrl":"/downloads/beta/en1installer0","name":"Beta","version":"1","size":"1 MB"}]}]],)"
            R"("extras":[],"dlcs":[]})"},
        {3, R"({"downloads":[["English",{"windows":[)"
            R"({"manualUrl":"/downloads/gamma/en1installer0","name":"Gamma","version":"1","size":"1 MB"},)"
            R"({"manualUrl":"/downloads/gamma/en1installer1","name":"Gamma","version":"1","size":"1 MB"}]}]],)"
            R"("extras":[],"dlcs":[]})"},
        {4, R"({"downloads":[["English",{"windows":[)"
            R"({"manualUrl":"/downloads/delta/en1installer0","name":"Delta","version":"1","size":"1 MB"}]}]],)"
            R"("extras":[],"dlcs":[]})"},
        {5, R"({"downloads":[["English",{"windows":[)"
            R"({"manualUrl":"/downloads/eps/en1installer0","name":"Epsilon","version":"2.0","size":"1 MB"}]}]],)"
            R"("extras":[],"dlcs":[]})"},
        {6, R"({"downloads":[["English",{"windows":[)"
            R"({"manualUrl":"/downloads/zeta/en1installer0","name":"Zeta","version":"1","size":"1 MB"}]}]],)"
            R"("extras":[],"dlcs":[]})"},
        {7, R"({"downloads":[["Deutsch",{"windows":[)"
            R"({"manualUrl":"/downloads/eta/de1installer0","name":"Eta","version":"1","size":"1 MB"}]}],)"
            R"(["français",{"windows":[)"
            R"({"manualUrl":"/downloads/eta/fr1installer0","name":"Eta","version":"1","size":"1 MB"}]}]],)"
            R"("extras":[],"dlcs":[]})"},
        {8, R"({"downloads":[["English",{"windows":[)"
            R"({"manualUrl":"/downloads/theta/en1installer0","name":"Theta","version":"1","size":"1 MB"}]}]],)"
            R"("extras":[],"dlcs":[]})"},
        {9, R"({"downloads":[["English",{"windows":[)"
            R"({"manualUrl":"/downloads/iota/en1installer0","name":"Iota","version":"1","size":"1 MB"}]}]],)"
            R"("extras":[],"dlcs":[]})"},
        {10, R"({"downloads":[["English",{"windows":[)"
            R"({"manualUrl":"/downloads/kappa/en1installer0","name":"Kappa","version":"1","size":"1 MB"}]}]],)"
            R"("extras":[],"dlcs":[]})"},
    };
    for (i32 i = 0; i < countof(details); i++) {
        fixdetails(app, details[i].id, details[i].json);
    }
    fixfile(app, tmp, "/downloads/alpha/en1installer0", "2", "1 MB", "setup_alpha.exe", 100);
    fixxml(app, tmp, "/downloads/alpha/en1installer1", "2", "1 MB", "setup_alpha-1.bin", 200,
           "0123456789abcdef0123456789abcdef", "2021-01-08 23:33:41");
    fixfile(app, tmp, "/downloads/alpha/en1patch1", "2", "1 MB", "patch_alpha.exe", 9);
    fixfile(app, tmp, "/downloads/alpha/en3installer0", "2", "1 MB", "alpha.sh", 300);
    fixfile(app, tmp, "/downloads/alpha/de1installer0", "2", "1 MB", "setup_alpha_de.exe", 100);
    fixfile(app, tmp, "/downloads/alpha/10", "", "1 MB", "alpha_manual.pdf", 50);
    fixfile(app, tmp, "/downloads/beta/en1installer0", "1", "1 MB", "setup_beta.exe", 10);
    fixfile(app, tmp, "/downloads/gamma/en1installer0", "1", "1 MB", "setup_gamma.exe", 10);
    fixfile(app, tmp, "/downloads/gamma/en1installer1", "1", "1 MB", "setup_gamma-1.bin", 30);
    fixfile(app, tmp, "/downloads/delta/en1installer0", "1", "1 MB", "setup_delta.exe", -1);
    fixfile(app, tmp, "/downloads/eps/en1installer0", "2.0", "1 MB", "setup_eps_2.0.exe", 20);
    fixfile(app, tmp, "/downloads/zeta/en1installer0", "1", "1 MB", "setup_zeta.exe", 40);
    fixfile(app, tmp, "/downloads/eta/de1installer0", "1", "1 MB", "setup_eta_de.exe", 5);
    fixfile(app, tmp, "/downloads/eta/fr1installer0", "1", "1 MB", "setup_eta_fr.exe", 5);
    fixfile(app, tmp, "/downloads/theta/en1installer0", "1", "1 MB", "setup_theta.exe", 30);
    fixfile(app, tmp, "/downloads/iota/en1installer0", "1", "1 MB", "setup_iota.exe", 10);
    fixfile(app, tmp, "/downloads/kappa/en1installer0", "1", "1 MB", "setup_kappa.exe", 7);

    vput(os, "/lib/alpha/setup_alpha.exe", nbytes(&a, 100));
    VFile *reissued = vput(os, "/lib/alpha/setup_alpha-1.bin", nbytes(&a, 150));
    reissued->node->mtime = epochdays(2018, 2, 13) * 86400000;
    vput(os, "/lib/gamma/setup_gamma.exe", nbytes(&a, 10));
    vput(os, "/lib/delta/setup_delta.exe", nbytes(&a, 3));
    VFile *older = vput(os, "/lib/eps/setup_eps_1.0.exe", nbytes(&a, 18));
    older->node->mtime = epochdays(2019, 5, 30) * 86400000;
    vput(os, "/lib/zeta/setup_zeta.exe", nbytes(&a, 40));
    vput(os, "/lib/zeta/setup_zeta_0.9.exe", nbytes(&a, 39));
    vput(os, "/lib/eta/setup_eta_de.exe", nbytes(&a, 5));
    // A game whose only old file is one magog archived
    vput(os, "/lib/eta/old/2019-05-30/setup_eta_de.exe", nbytes(&a, 4));
    vput(os, "/lib/theta/!Temp/theta/setup_theta.exe.download", nbytes(&a, 30));
    VFile *sparse = vput(os, "/lib/iota/setup_iota.exe", nbytes(&a, 10));
    sparse->node->sparse = 1;
    vput(os, "/lib/stray/whatever.exe", nbytes(&a, 1));

    Library    lib  = fixbuild(app, &a);
    Filter     none = {};
    Scan       s    = scanfolder(os, &a, tmp, &lib, &none, "/lib");
    ViewFilter flt  = defaultfilter(&a);
    View       v    = computeview(&a, &lib, &s, &flt);

    expect(t, "view.named", istr(&a, v.named), "1");
    expect(t, "view.cat.alpha", catcodes(&a, &v, 0), "Unverified,Reissue,-,-,-,New");
    expect(t, "view.cat.beta", catcodes(&a, &v, 1), "New");
    expect(t, "view.cat.gamma", catcodes(&a, &v, 2), "OK,New version");
    expect(t, "view.cat.delta", catcodes(&a, &v, 3), "Unresolved");
    expect(t, "view.cat.eps", catcodes(&a, &v, 4), "New version");
    expect(t, "view.cat.zeta", catcodes(&a, &v, 5), "OK");
    expect(t, "view.cat.eta.fallback", catcodes(&a, &v, 6), "OK,-");
    expect(t, "view.cat.theta", catcodes(&a, &v, 7), "In Galaxy");
    expect(t, "view.cat.iota", catcodes(&a, &v, 8), "Suspect");
    expect(t, "view.counts", countstr(&a, &v), "4 3 2 0 10 3");

    Slice<i32> upd = viewgames(&a, &v, VIEW_UPDATES, "", SORT_TITLE, 0);
    expect(t, "view.updates", gamelist(&a, &v, upd), "alpha eps gamma theta");
    expect(t, "view.updates.sum", sumstr(&a, actionsum(&v, upd, VIEW_UPDATES)),
           "3 games 3 sets 3 files 250 bytes 1 galaxy 0 unresolved");
    Slice<i32> byfetch = viewgames(&a, &v, VIEW_UPDATES, "", SORT_FETCH, 1);
    expect(t, "view.sort.fetch", gamelist(&a, &v, byfetch), "alpha gamma eps theta");
    Slice<i32> titledesc = viewgames(&a, &v, VIEW_UPDATES, "", SORT_TITLE, 1);
    expect(t, "view.sort.titledesc", gamelist(&a, &v, titledesc), "theta gamma eps alpha");

    Slice<i32> miss = viewgames(&a, &v, VIEW_MISSING, "", SORT_TITLE, 0);
    expect(t, "view.missing", gamelist(&a, &v, miss), "alpha beta kappa");
    expect(t, "view.missing.sum", sumstr(&a, actionsum(&v, miss, VIEW_MISSING)),
           "3 games 3 sets 3 files 67 bytes 0 galaxy 0 unresolved");
    // The CLI's selectors take what the views' actions count
    {
        Arena      u    = a;
        Slice<Str> sels = {};
        sels = push(&u, sels, Str("updates"));
        sels = push(&u, sels, Str("missing"));
        Picked p = pick(app, &u, &v, sels);
        expect(t, "view.pick.sets", istr(&u, p.sets.len), "6");
        expect(t, "view.pick.ok", istr(&u, p.ok), "1");
    }
    Slice<i32> down = viewgames(&a, &v, VIEW_DOWNLOADED, "", SORT_TITLE, 0);
    expect(t, "view.downloaded", gamelist(&a, &v, down), "eta zeta");

    // Search: title or slug, any case; counts ignore it, actions don't
    Slice<i32> et = viewgames(&a, &v, VIEW_ALL, " ET ", SORT_TITLE, 0);
    expect(t, "view.search", gamelist(&a, &v, et), "beta eta theta zeta");
    Slice<i32> eps = viewgames(&a, &v, VIEW_UPDATES, "EPS", SORT_TITLE, 0);
    expect(t, "view.search.slug", gamelist(&a, &v, eps), "eps");
    expect(t, "view.search.sum", sumstr(&a, actionsum(&v, eps, VIEW_UPDATES)),
           "1 games 1 sets 1 files 20 bytes 0 galaxy 0 unresolved");

    // Old files: Superseded first, then Only copy, then strays
    Slice<i32> oldg = viewgames(&a, &v, VIEW_OLD, "", SORT_TITLE, 0);
    Slice<Row> oldr = viewrows(&a, &v, VIEW_OLD, oldg, expandall, 0, SORT_TITLE, 0);
    expect(t, "view.old.rows", rowstr(&a, &v, oldr), "H O H O H O H X");
    expect(t, "view.old.count", istr(&a, v.counts[VIEW_OLD]), "3");
    expect(t, "view.old.heads", concat(&a, istr(&a, oldr[0].index), concat(&a, ",",
           concat(&a, istr(&a, oldr[2].index), concat(&a, ",", istr(&a, oldr[4].index))))), "0,3,1");
    expect(t, "view.old.first", lib.games[oldr[1].game].slug, "zeta");
    expect(t, "view.old.kinds", concat(&a, oldnames[v.old[0].kind],
                                       concat(&a, ",", oldnames[v.old[1].kind])),
           "Superseded,Replaced");

    // Pills and the second line
    expect(t, "view.pill.alpha", gamepill(&a, &v, 0).text, "Update \xc2\xb7 1 set");
    expect(t, "view.pill.beta", gamepill(&a, &v, 1).text, "Not downloaded");
    expect(t, "view.pill.delta", gamepill(&a, &v, 3).text, "Unresolved");
    expect(t, "view.pill.zeta", gamepill(&a, &v, 5).text, "Downloaded");
    expect(t, "view.pill.theta", gamepill(&a, &v, 7).text, "In Galaxy");
    expect(t, "view.pill.iota", gamepill(&a, &v, 8).text, "Suspect");
    expect(t, "view.yours.alpha", yoursline(&a, &v, 0, 0),
           "yours: file date 2018-02-13 \xe2\x86\x92 GOG lists 2 (built 2021-01-08)");
    expect(t, "view.yours.eps", yoursline(&a, &v, 4, 0),
           "yours: file date 2019-05-30 \xe2\x86\x92 GOG lists 2.0");

    // Rows of an expanded game: its set and parts, then its extra
    Slice<i32> all  = viewgames(&a, &v, VIEW_ALL, "", SORT_TITLE, 0);
    Slice<Row> rows = viewrows(&a, &v, VIEW_ALL, all, expandalpha, 0, SORT_TITLE, 0);
    expect(t, "view.rows.len", istr(&a, rows.len), "14");
    Slice<Row> head = {rows.data, 5, 5};
    expect(t, "view.rows.alpha", rowstr(&a, &v, head),
           "G S P:setup_alpha.exe P:setup_alpha-1.bin F:alpha_manual.pdf.");
    expect(t, "view.setline", setline(&a, &v, rows[1].set),
           "Installer set \xc2\xb7 Windows \xc2\xb7 English \xc2\xb7 2 \xc2\xb7 2 files");

    // Tri-state over a game's fetchable sets
    i32 instset = rows[1].set;
    i32 manset  = rows[4].set;
    i32 sel[2]  = {-1, -1};
    expect(t, "view.check.none", istr(&a, gamecheck(&v, 0, selectedset, sel)), "0");
    sel[0] = instset;
    expect(t, "view.check.some", istr(&a, gamecheck(&v, 0, selectedset, sel)), "1");
    sel[1] = manset;
    expect(t, "view.check.all", istr(&a, gamecheck(&v, 0, selectedset, sel)), "2");
    expect(t, "view.checkable.ok", istr(&a, setcheckable(&v, v.setbeg[5])), "0");

    // Filters: no hidden games, patches and Linux on
    ViewFilter f2 = flt;
    f2.hidden = 0;
    View v2 = computeview(&a, &lib, &s, &f2);
    expect(t, "view.counts.nohidden", countstr(&a, &v2), "4 2 2 0 9 3");
    ViewFilter f3 = flt;
    f3.patches       = 1;
    f3.os[OS_LINUX]  = 1;
    View v3 = computeview(&a, &lib, &s, &f3);
    expect(t, "view.cat.alpha.more", catcodes(&a, &v3, 0), "Unverified,Reissue,New,New,-,New");
    // All languages
    ViewFilter f4 = flt;
    f4.langs = {};
    View v4 = computeview(&a, &lib, &s, &f4);
    expect(t, "view.cat.eta.all", catcodes(&a, &v4, 6), "OK,New");
    expect(t, "view.counts.alllangs", countstr(&a, &v4), "4 4 1 0 10 3");

    // Installed games: whatever the languages, ignore marks or ignored
    // downloads, but following the hidden filter
    Installs ins = {};
    {
        struct { i64 id, base; Str ver, lang, code; i32 kind; b32 present; } regs[] = {
            {3,  0, "1",   "english", "en-US", INST_OFFLINE, 1},  // gamma: current
            {4,  0, "1",   "english", "en-US", INST_OFFLINE, 0},  // delta: gone
            {5,  0, "1.0", "english", "",      INST_OFFLINE, 1},  // eps: 2.0 missing
            {6,  0, "0.9", "english", "en-US", INST_OFFLINE, 1},  // zeta: 1 here
            {7,  0, "1",   "german",  "de-DE", INST_GALAXY,  1},  // eta: Galaxy's
            {9,  0, "0",   "english", "en-US", INST_OFFLINE, 1},  // iota: ignored
            {10, 0, "1",   "english", "en-US", INST_OFFLINE, 1},  // kappa: hidden
            {60, 6, "0.9", "english", "en-US", INST_OFFLINE, 1},  // zeta's DLC
            {99, 0, "1",   "english", "en-US", INST_OFFLINE, 1},  // not listed
        };
        for (i32 i = 0; i < countof(regs); i++) {
            Install in = {};
            in.id      = regs[i].id;
            in.base    = regs[i].base;
            in.ver     = regs[i].ver;
            in.lang    = regs[i].lang;
            in.code    = regs[i].code;
            in.kind    = regs[i].kind;
            in.present = regs[i].present;
            in.path    = "C:/GOG Games/X";
            in.uninst  = "C:/GOG Games/X/unins000.exe";
            in.date    = i==3 ? Str("2026-01-02 03:04:05") : Str("2025-01-01 00:00:00");
            ins.list = push(&a, ins.list, in);
        }
    }
    Marks im = {};
    im.inst = &ins;
    *upsert(&im.ignored, "g:9", &a) = 1;
    View vi = computeview(&a, &lib, &s, &flt, &im);
    expect(t, "view.installed.count", istr(&a, vi.counts[VIEW_INSTALLED]), "6");
    Slice<i32> ig = viewgames(&a, &vi, VIEW_INSTALLED, "", SORT_STATUS, 1);
    expect(t, "view.installed.bystatus", gamelist(&a, &vi, ig), "zeta eps gamma iota kappa eta");
    Slice<i32> bydate = viewgames(&a, &vi, VIEW_INSTALLED, "", SORT_BUILT, 1);
    expect(t, "view.installed.bydate", lib.games[bydate[0]].slug, "zeta");
    expect(t, "view.installed.pills", concat(&a, concat(&a, concat(&a,
           instpill(&vi, 5).text, ","), concat(&a, instpill(&vi, 2).text, ",")),
           concat(&a, instpill(&vi, 6).text, concat(&a, ",", instpill(&vi, 4).text))),
           "Upgrade available,Installed,Installed by Galaxy,Installed");
    expect(t, "view.installed.line.zeta", instline(&a, &vi, 5),
           "installed 0.9 \xe2\x86\x92 GOG lists 1 \xc2\xb7 1 DLC");
    expect(t, "view.installed.line.eps", instline(&a, &vi, 4),
           "installed 1.0 \xe2\x86\x92 GOG lists 2.0 (not downloaded)");
    expect(t, "view.installed.line.gamma", instline(&a, &vi, 2), "C:\\GOG Games\\X");
    expect(t, "view.installed.chip", concat(&a, instchip(&vi, 2), concat(&a, ",",
           concat(&a, instchip(&vi, 6), concat(&a, ",", instchip(&vi, 1))))),
           "Installed,Installed by Galaxy,");
    // Ignored and Galaxy's get no verdict; another language none either
    expect(t, "view.installed.verdicts", concat(&a, concat(&a,
           istr(&a, vi.games[8].upset), ","), concat(&a, istr(&a, vi.games[6].upset),
           concat(&a, ",", istr(&a, vi.games[2].upgrade)))), "-1,-1,0");
    expect(t, "view.installed.sum", sumstr(&a, actionsum(&vi, ig, VIEW_INSTALLED)),
           "1 games 1 sets 1 files 40 bytes 0 galaxy 0 unresolved");
    // The ignored game is in no other view, Installed aside
    expect(t, "view.installed.ignored", istr(&a, vi.games[8].views), "8");
    ViewFilter fh = flt;
    fh.hidden = 0;
    View vh = computeview(&a, &lib, &s, &fh, &im);
    expect(t, "view.installed.nohidden", istr(&a, vh.counts[VIEW_INSTALLED]), "5");
    // Installed in German, where only English is listed: no verdict
    ins.list[3].lang = "german";
    ins.list[3].code = "de-DE";
    View vg = computeview(&a, &lib, &s, &flt, &im);
    expect(t, "view.installed.otherlang", istr(&a, vg.games[5].upset), "-1");
    ins.list[3].lang = "english";
    ins.list[3].code = "en-US";

    // GOG lists older installers by build ("(gog-4)"); they register the
    // version in their file name
    i32      zs = vi.games[5].upset;
    LibFile *zf = &lib.files[lib.members[lib.sets[zs].member]];
    Str      zn = zf->filename;
    struct { Str name, ver, want; } names[] = {
        {"setup_zeta_0.9.exe",         "0.9", "1"},
        {"setup_zeta_0.9_(12345).exe", "0.9", "1"},
        {"setup_zeta_10.9.exe",        "0.9", "0"},
        {"setup_zeta_0.9.1.exe",       "0.9", "0"},
        {"setup_zeta_0.9.exe",         "",    "0"},
        {"",                           "0.9", "0"},
    };
    for (i32 i = 0; i < countof(names); i++) {
        zf->filename = names[i].name;
        expect(t, concat(&a, "view.installed.byname.", names[i].name),
               istr(&a, setversion(&lib, zs, names[i].ver)), names[i].want);
    }
    zf->filename = "setup_zeta_0.9.exe";
    View vn = computeview(&a, &lib, &s, &flt, &im);
    expect(t, "view.installed.byname.verdict", concat(&a, concat(&a,
           istr(&a, vn.games[5].upgrade), ","), instpill(&vn, 5).text), "0,Installed");
    zf->filename = zn;
}

// DLCs beside old base installers stay New, a complete DLC set doesn't
// supersede an old base installer, and a Galaxy part inside a taken set
// is reported as left to Galaxy.
static void test_viewdlc(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    Arena tmp = carve(&a, 1<<20);

    fixlisting(app,
        R"({"id":1,"slug":"omega","title":"Omega"},)"
        R"({"id":2,"slug":"psi","title":"Psi"})"
    );
    fixdetails(app, 1,
        R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/omega/en1installer0","name":"Omega","version":"2","size":"1 MB"}]}]],)"
        R"("extras":[],"dlcs":[)"
        R"({"title":"Omega Bonus","downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/omega_bonus/en1installer0","name":"Omega Bonus","version":"2","size":"1 MB"}]}]],"extras":[],"dlcs":[]},)"
        R"({"title":"Omega Extra","downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/omega_extra/en1installer0","name":"Omega Extra","version":"2","size":"1 MB"}]}]],"extras":[],"dlcs":[]}]})"
    );
    fixdetails(app, 2,
        R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/psi/en1installer0","name":"Psi","version":"2","size":"1 MB"},)"
        R"({"manualUrl":"/downloads/psi/en1installer1","name":"Psi","version":"2","size":"1 MB"}]}]],)"
        R"("extras":[],"dlcs":[]})"
    );
    fixfile(app, tmp, "/downloads/omega/en1installer0", "2", "1 MB", "setup_omega_2.exe", 10);
    fixfile(app, tmp, "/downloads/omega_bonus/en1installer0", "2", "1 MB", "setup_omega_bonus.exe", 20);
    fixfile(app, tmp, "/downloads/omega_extra/en1installer0", "2", "1 MB", "setup_omega_extra.exe", 30);
    fixfile(app, tmp, "/downloads/psi/en1installer0", "2", "1 MB", "setup_psi.exe", 40);
    fixfile(app, tmp, "/downloads/psi/en1installer1", "2", "1 MB", "setup_psi-1.bin", 50);

    vput(os, "/lib/omega/setup_omega_1.exe", nbytes(&a, 9));
    vput(os, "/lib/omega/setup_omega_bonus.exe", nbytes(&a, 20));
    vput(os, "/lib/psi/setup_psi_1.exe", nbytes(&a, 39));
    vput(os, "/lib/psi/!Temp/psi/setup_psi-1.bin.download", nbytes(&a, 50));

    Library    lib  = fixbuild(app, &a);
    Filter     none = {};
    Scan       s    = scanfolder(os, &a, tmp, &lib, &none, "/lib");
    ViewFilter flt  = defaultfilter(&a);
    View       v    = computeview(&a, &lib, &s, &flt);

    expect(t, "viewdlc.cat.omega", catcodes(&a, &v, 0), "New version,OK,New");
    expect(t, "viewdlc.cat.psi", catcodes(&a, &v, 1), "New version,In Galaxy");

    Slice<i32> upd = viewgames(&a, &v, VIEW_UPDATES, "", SORT_TITLE, 0);
    expect(t, "viewdlc.updates.sum", sumstr(&a, actionsum(&v, upd, VIEW_UPDATES)),
           "2 games 2 sets 2 files 50 bytes 1 galaxy 0 unresolved");
    Slice<i32> miss = viewgames(&a, &v, VIEW_MISSING, "", SORT_TITLE, 0);
    expect(t, "viewdlc.missing.sum", sumstr(&a, actionsum(&v, miss, VIEW_MISSING)),
           "1 games 1 sets 1 files 30 bytes 0 galaxy 0 unresolved");

    // Omega's base set is missing: its old installer is the only copy
    expect(t, "viewdlc.old.omega", oldnames[v.old[0].kind], "Only copy");
}

// Extras by the language their names give and by audio format.
static void test_viewextras(Test *t)
{
    Arena      a   = t->perm;
    ViewFilter flt = defaultfilter(&a);
    Library    lib = {};
    static struct { Str name; Str file; b32 want; } const cases[] = {
        {"manual (PL)",        "",                 0},
        {"manual (EN, PL)",    "",                 1},
        {"Making Of - ENG",    "",                 1},
        {"Making Of - DE",     "",                 0},
        {"manual (37 pages)",  "",                 1},
        {"soundtrack (FLAC)",  "",                 0},
        {"soundtrack (MP3)",   "",                 1},
        {"Soundtrack",         "game_ost_flac.zip",0},
        {"Soundtrack",         "game_ost.zip",     1},
        {"soundtrack (FLAC and MP3)", "",          1},
        {"Soundtrack (WAV)",   "",                 0},
        {"Soundtrack (OGG)",   "",                 1},
        {"Soundtrack (WAV, MP3)", "",              1},
    };
    flt.flac = 0;
    flt.wav  = 0;
    for (i32 i = 0; i < countof(cases); i++) {
        LibFile f  = {};
        f.kind     = KIND_EXTRA;
        f.os       = OS_NONE;
        f.name     = cases[i].name;
        f.filename = cases[i].file;
        b32 got = kindwanted(&flt, &lib, &f) && langwanted(&flt, {}, &f);
        expect(t, concat(&a, "view.extras: ", cases[i].name), istr(&a, got),
               istr(&a, cases[i].want));
    }

    // A game in German alone wants German extras, not English ones
    LibFile de = {};
    de.kind = KIND_EXTRA;
    de.name = "manual (DE)";
    expect(t, "view.extras.fallback", istr(&a, langwanted(&flt, "Deutsch", &de)), "1");
    de.name = "manual (EN)";
    expect(t, "view.extras.fallback.en", istr(&a, langwanted(&flt, "Deutsch", &de)), "0");

    // All languages takes them all
    flt.langs = {};
    de.name   = "manual (PL)";
    expect(t, "view.extras.all", istr(&a, langwanted(&flt, {}, &de)), "1");
}

// Speeds average over the window: bursts and stalls within it even out,
// and a restart starts it over.
static void test_rate(Test *t)
{
    Arena a = t->perm;
    Rate  r = {};
    expect(t, "rate empty", istr(&a, rateof(&r)), "0");

    // Ten ticks a second, alternating 2 MB and nothing: 10 MB/s
    i64 now = 1000000, bytes = 0;
    for (i32 i = 0; i < 20; i++) {
        now   += 100000;
        bytes += i%2 ? 0 : 2000000;
        rateadd(&r, now, bytes);
    }
    expect(t, "rate too soon", istr(&a, rateof(&r)), "0");
    for (i32 i = 0; i < 20; i++) {
        now   += 100000;
        bytes += i%2 ? 0 : 2000000;
        rateadd(&r, now, bytes);
    }
    i64 burst = rateof(&r);
    expect(t, "rate bursts", istr(&a, burst>9500000 && burst<10500000), "1");

    // A minute at 1 MB/s, then a two-second stall: still about 1 MB/s
    for (i32 i = 0; i < 600; i++) {
        now   += 100000;
        bytes += 100000;
        rateadd(&r, now, bytes);
    }
    expect(t, "rate steady", istr(&a, rateof(&r)), "1000000");
    for (i32 i = 0; i < 20; i++) {
        now += 100000;
        rateadd(&r, now, bytes);
    }
    expect(t, "rate stall", istr(&a, rateof(&r)/100000), "9");

    // Unfocused ticks, half a second apart, keep the same window
    for (i32 i = 0; i < 120; i++) {
        now   += 500000;
        bytes += 1000000;
        rateadd(&r, now, bytes);
    }
    expect(t, "rate slow ticks", istr(&a, rateof(&r)), "2000000");

    // Bytes going back: a new window
    rateadd(&r, now+100000, 5);
    expect(t, "rate restart", istr(&a, rateof(&r)), "0");
}
