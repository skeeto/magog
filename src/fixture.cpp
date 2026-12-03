// magog fixture DIR: a synthetic library and folder, for testing the
// window without GOG or a real download folder (Debug builds only)
//
// DIR, in the temporary folder and empty or missing, gets:
//   DIR/data  a data folder whose cache holds a listing, gameDetails,
//             resolved records and checksum XMLs, and a config.json
//             naming DIR/lib, as if synced
//   DIR/lib   game folders, every view's case among them, and the
//             .magog-fixture marker, which keeps the folder read-only
//             and makes the window open it only with --fixture
//   DIR/inst  installed games' folders, registered in the data folder's
//             registry.json, which --fixture reads in place of the
//             registry: offline, Galaxy's, a leftover, a DLC, and a
//             game outside the library
// Then: magog --datadir DIR/data --fixture
//
// Its files are filled with nothing (zeros), and small, except one
// sparse file, the case the scan calls suspect. This file is the one
// outside safefs.cpp and config.cpp that creates files and folders, so
// it refuses any folder outside the temporary folder, any link on the
// way, and a folder already holding anything.
//
// This is free and unencumbered software released into the public domain.

enum : u8 {
    FIX_NONE,     // not in the folder
    FIX_SAME,     // in the folder, the size GOG lists
    FIX_OTHER,    // in the folder, another size: a reissue
    FIX_PARTIAL,  // Galaxy's partial, a third done
    FIX_SPARSE,   // a sparse file of the listed size
};

struct FixGame {
    Str title;
    b32 hidden;
};

struct FixFile {
    i32 game;
    Str dlc;       // the DLC's title, empty for the game's own
    Str os;        // empty for an extra
    Str lang;
    Str name;      // as GOG names it
    Str version;
    Str filename;
    i64 bytes;     // -1: never resolved
    u8  local;
    Str built;     // the XML's timestamp, empty for no XML
};

// Local files GOG doesn't list, beside the listed ones
struct FixLocal {
    Str path;      // below DIR/lib
    i64 bytes;
};

static FixGame fixgames[] = {
    {"Ashen Reach", 0},            // 0: a reissued part, its set unverified
    {"The Brass Lantern", 0},      // 1: never downloaded
    {"Cinder Vale", 0},            // 2: a new part beside an old one
    {"Drowned Choir", 0},          // 3: never resolved
    {"Ember Saga", 0},             // 4: a new version, the old only copy
    {"Frostmark", 0},              // 5: current, with a superseded older
    {"Gilded Isle", 0},            // 6: no English: German counts
    {"Hollow Crown", 0},           // 7: Galaxy's partial
    {"Iron Meridian", 0},          // 8: a sparse file
    {"Jade Harbor", 1},            // 9: hidden on GOG, never downloaded
    {"Kestrel Run", 0},            // 10: a new DLC
    {"Lantern Deep", 0},
    {"Moss & Marrow", 0},
    {"Northwind Ledger", 0},
    {"Obsidian Tide", 0},
    {"Pale Orchard", 0},
    {"Quillwick", 0},
    {"Rook and Reliquary", 0},
    {"Saltglass", 0},
    {"Tallow Street", 0},
    {"Umber Fields", 0},
    {"Vesper Line", 0},
    {"Willow Engine", 0},
    {"Xanadu Freight", 0},
    {"Yarrow: A Herbal Mystery", 0},
    {"Zephyr Courts", 0},
    {"Amber Signal", 0},
    {"Bellwether", 0},
    {"Copper Psalm", 0},
    {"Dusk Cartographer", 0},
    {"Eider Isle", 0},
};

static FixFile fixfiles[] = {
    {0, {}, "windows", "English", "Ashen Reach", "1.4.2", "setup_ashen_reach_1.4.2_(71230).exe",
        1400000, FIX_SAME, "2024-06-02 14:05:11"},
    {0, {}, "windows", "English", "Ashen Reach", "1.4.2", "setup_ashen_reach_1.4.2_(71230)-1.bin",
        4194304, FIX_OTHER, "2024-06-02 14:05:11"},
    {0, {}, "windows", "English", "Ashen Reach", "1.4.2", "setup_ashen_reach_1.4.2_(71230)-2.bin",
        2100000, FIX_SAME, "2024-06-02 14:05:11"},
    {0, {}, "linux", "English", "Ashen Reach", "1.4.2", "ashen_reach_1_4_2_71230.sh",
        6000000, FIX_NONE, {}},
    {0, {}, "windows", "Deutsch", "Ashen Reach", "1.4.2", "setup_ashen_reach_1.4.2_(german)_(71230).exe",
        1400000, FIX_NONE, "2024-06-02 14:05:11"},
    {0, {}, "windows", "English", "Ashen Reach patch", "1.4.2", "patch_ashen_reach_1.4.1_to_1.4.2.exe",
        300000, FIX_NONE, "2024-06-02 14:05:11"},
    {0, {}, {}, {}, "Manual", "", "ashen_reach_manual.pdf", 2400000, FIX_NONE, {}},
    {0, {}, {}, {}, "Soundtrack", "", "ashen_reach_ost.zip", 3000000, FIX_SAME, {}},

    {1, {}, "windows", "English", "The Brass Lantern", "2.1", "setup_the_brass_lantern_2.1.exe",
        3200000, FIX_NONE, "2023-11-20 09:30:00"},
    {1, {}, {}, {}, "Wallpapers", "", "the_brass_lantern_wallpapers.zip", 800000, FIX_NONE, {}},

    {2, {}, "windows", "English", "Cinder Vale", "0.9.8", "setup_cinder_vale_0.9.8.exe",
        900000, FIX_SAME, "2022-04-11 18:00:02"},
    {2, {}, "windows", "English", "Cinder Vale", "0.9.8", "setup_cinder_vale_0.9.8-1.bin",
        5000000, FIX_NONE, "2022-04-11 18:00:02"},

    {3, {}, "windows", "English", "Drowned Choir", "1.2", "setup_drowned_choir_1.2.exe",
        -1, FIX_NONE, {}},

    {4, {}, "windows", "English", "Ember Saga", "2.0.3", "setup_ember_saga_2.0.3.exe",
        2500000, FIX_NONE, "2025-01-15 12:00:00"},

    {5, {}, "windows", "English", "Frostmark", "3.1", "setup_frostmark_3.1.exe",
        1800000, FIX_SAME, "2021-08-30 07:45:10"},

    {6, {}, "windows", "Deutsch", "Gilded Isle", "1.0", "setup_gilded_isle_1.0_(german).exe",
        1100000, FIX_SAME, "2020-02-02 02:02:02"},
    {6, {}, "windows", "fran\xc3\xa7" "ais", "Gilded Isle", "1.0", "setup_gilded_isle_1.0_(french).exe",
        1100000, FIX_NONE, "2020-02-02 02:02:02"},

    {7, {}, "windows", "English", "Hollow Crown", "1.5", "setup_hollow_crown_1.5.exe",
        25000000, FIX_PARTIAL, "2024-09-09 09:09:09"},

    {8, {}, "windows", "English", "Iron Meridian", "1.0", "setup_iron_meridian_1.0.exe",
        50000000, FIX_SPARSE, "2019-12-24 16:20:00"},

    {9, {}, "windows", "English", "Jade Harbor", "1.1", "setup_jade_harbor_1.1.exe",
        700000, FIX_NONE, "2018-05-05 05:05:05"},

    {10, {}, "windows", "English", "Kestrel Run", "1.0", "setup_kestrel_run_1.0.exe",
        1200000, FIX_SAME, "2023-03-03 10:10:10"},
    {10, "Kestrel Run: Night Shift", "windows", "English", "Kestrel Run: Night Shift", "1.0",
        "setup_kestrel_run_night_shift_1.0.exe", 600000, FIX_NONE, "2023-07-07 10:10:10"},
};

static FixLocal fixlocals[] = {
    {"drowned_choir/setup_drowned_choir_1.2.exe", 1000000},
    {"ember_saga/setup_ember_saga_1.9.exe", 2300000},
    {"frostmark/setup_frostmark_3.0.exe", 1750000},
    {"old_mods/mod_pack.exe", 120000},
};

static Str fixslug(Arena *a, Str title)
{
    Buf b(a, title.len);
    b32 sep = 0;
    for (iz i = 0; i < title.len; i++) {
        u8 c = title[i];
        if (alnum(c)) {
            if (sep && b.len) putbyte(&b, '_');
            putbyte(&b, (u8)(c>='A' && c<='Z' ? c+32 : c));
            sep = 0;
        } else {
            sep = 1;
        }
    }
    return finish(&b);
}

// GOG's stated size: "1 MB", "25 MB".
static Str fixsize(Arena *a, i64 bytes)
{
    Buf b(a, 16);
    i64 mb = bytes<0 ? 1 : (bytes+500000)/1000000;
    print(&b, mb ? mb : 1);
    print(&b, " MB");
    return finish(&b);
}

static Str fixurl(Arena *a, Str slug, FixFile *f, i32 index)
{
    Buf b(a, 64);
    print(&b, "/downloads/");
    print(&b, slug);
    putbyte(&b, '/');
    if (!f->os.len) {
        print(&b, (i64)index);  // an extra: a number
    } else {
        print(&b, find(f->name, "patch")<0 ? Str("en1installer") : Str("en1patch"));
        print(&b, (i64)index);
    }
    return finish(&b);
}

static Str fixmd5(Arena *a, Str filename)
{
    Buf b(a, 32);
    printhex(&b, hash(filename), 16);
    printhex(&b, hash(concat(a, filename, "#")), 16);
    return finish(&b);
}

static void fixentry(JsonOut *w, Arena *a, Str slug, FixFile *f, i32 index)
{
    putobject(w);
    putstrkey(w, "manualUrl", fixurl(a, slug, f, index));
    putstrkey(w, "name", f->name);
    if (f->os.len) {
        putstrkey(w, "version", f->version);
    } else {
        putstrkey(w, "type", "manuals");
    }
    putstrkey(w, "size", fixsize(a, f->bytes));
    putend(w);
}

// A product's gameDetails: its files by language and OS, extras, DLCs.
static void fixproduct(JsonOut *w, Arena *a, Str slug, i32 game, Str dlc)
{
    putobject(w);
    if (dlc.len) {
        putstrkey(w, "title", dlc);
    }
    putkey(w, "downloads");
    putarray(w);
    Str langs[8] = {};  // in order of appearance
    i32 nlang    = 0;
    for (i32 i = 0; i < countof(fixfiles); i++) {
        FixFile *f = fixfiles + i;
        if (f->game!=game || f->dlc!=dlc || !f->os.len) continue;
        b32 seen = 0;
        for (i32 k = 0; k < nlang; k++) seen |= langs[k] == f->lang;
        if (!seen) langs[nlang++] = f->lang;
    }
    static Str oses[] = {"windows", "mac", "linux"};
    for (i32 l = 0; l < nlang; l++) {
        putarray(w);
        putstr(w, langs[l]);
        putobject(w);
        for (i32 o = 0; o < countof(oses); o++) {
            b32 any = 0;
            for (i32 i = 0; i < countof(fixfiles); i++) {
                FixFile *f = fixfiles + i;
                if (f->game!=game || f->dlc!=dlc || f->os!=oses[o] || f->lang!=langs[l]) {
                    continue;
                }
                if (!any) {
                    putkey(w, oses[o]);
                    putarray(w);
                    any = 1;
                }
                fixentry(w, a, slug, f, i);
            }
            if (any) putend(w);
        }
        putend(w);
        putend(w);
    }
    putend(w);
    putkey(w, "extras");
    putarray(w);
    for (i32 i = 0; i < countof(fixfiles); i++) {
        FixFile *f = fixfiles + i;
        if (f->game==game && !f->dlc.len && !dlc.len && !f->os.len) {
            fixentry(w, a, slug, f, i);
        }
    }
    putend(w);
    putkey(w, "dlcs");
    putarray(w);
    if (!dlc.len) {
        for (i32 i = 0; i < countof(fixfiles); i++) {
            FixFile *f = fixfiles + i;
            b32 first = 1;
            for (i32 k = 0; k < i; k++) {
                first &= !(fixfiles[k].game==game && fixfiles[k].dlc==f->dlc);
            }
            if (f->game==game && f->dlc.len && first) {
                fixproduct(w, a, slug, game, f->dlc);
            }
        }
    }
    putend(w);
    putend(w);
}

// Filler games, past the listed cases: an installer and a manual each,
// every fourth not downloaded.
static i64 fillbytes(i32 game, i32 which)
{
    u64 h = hash(fixgames[game].title) + (u64)which;
    return which ? 100000 + (i64)(h % 400000) : 200000 + (i64)(h % 1800000);
}

static Str fixfilename(Arena *a, Str slug, i32 which)
{
    return which ? concat(a, slug, "_manual.pdf")
                 : concat(a, concat(a, "setup_", slug), "_1.0.exe");
}

static b32 fixwrite(Os *os, Arena scratch, Str path, i64 bytes, b32 sparse, Str data)
{
    Str dir = path;
    for (; dir.len && dir[dir.len-1]!='/'; dir.len--) {}
    if (!os_mkdirs(os, scratch, cuttail(dir, 1))) {
        return 0;
    }
    iz f = os_fopen(os, scratch, path, FOPEN_CREATE);
    if (f < 0) {
        return 0;
    }
    b32 ok = 1;
    if (sparse) {
        ok &= os_fsparse(os, f);
    }
    if (data.len) {
        ok &= os_fwrite(os, f, data, 0);
    } else {
        ok &= os_fsetsize(os, f, bytes);
    }
    os_fclose(os, f);
    return ok;
}

static void fixrecord(App *app, Arena scratch, Str url, Str version, Str size,
                      Str filename, i64 bytes, Str md5, i32 chunks)
{
    ResolveJob j = {};
    j.url        = url;
    j.version    = version;
    j.size       = size;
    j.r.filename = filename;
    j.r.bytes    = bytes;
    j.r.md5      = md5;
    j.r.chunks   = chunks;
    j.r.ok       = 1;
    saveresolved(app, scratch, &j);
}

static Str fixxmldoc(Arena *a, Str filename, i64 bytes, Str md5, Str built)
{
    i64 csize  = (i64)10<<20;
    i32 chunks = (i32)((bytes + csize - 1) / csize);
    Buf b(a, 256 + 96*(iz)chunks);
    print(&b, "<file name=\"");
    print(&b, filename);
    print(&b, "\" available=\"1\" notavailablemsg=\"\" md5=\"");
    print(&b, md5);
    print(&b, "\" chunks=\"");
    print(&b, (i64)chunks);
    print(&b, "\" timestamp=\"");
    print(&b, built);
    print(&b, "\" total_size=\"");
    print(&b, bytes);
    print(&b, "\">\n");
    for (i32 c = 0; c < chunks; c++) {
        i64 from = c * csize;
        i64 to   = (from+csize<bytes ? from+csize : bytes) - 1;
        print(&b, "\t<chunk id=\"");
        print(&b, (i64)c);
        print(&b, "\" from=\"");
        print(&b, from);
        print(&b, "\" to=\"");
        print(&b, to);
        print(&b, "\" method=\"md5\">");
        print(&b, fixmd5(a, concat(a, filename, Str{(u8 *)&c, 4})));
        print(&b, "</chunk>\n");
    }
    print(&b, "</file>\n");
    return finish(&b);
}

static i32 fixfail(App *app, Str what, Str path)
{
    print(app->err, "magog: fixture: ");
    print(app->err, what);
    print(app->err, path);
    putbyte(app->err, '\n');
    return 1;
}

// Installed games, for the Installed view: registrations in
// DIR/data/registry.json, which the window reads under --fixture in
// place of the registry, and their folders in DIR/inst.
enum : u8 {
    FIXI_OFFLINE,  // installed from an offline installer
    FIXI_GALAXY,   // installed by Galaxy (its marker file)
    FIXI_GONE,     // a Galaxy leftover: the folder is gone
    FIXI_OUTSIDE,  // a game outside the library
};

struct FixInst {
    i32 game;      // -1: a game outside the library
    b32 dlc;       // the game's DLC, in its folder
    Str ver;
    Str date;
    u8  how;
};

static FixInst fixinsts[] = {
    { 5, 0, "3.1",   "2025-03-01 10:00:00", FIXI_OFFLINE},  // current
    { 4, 0, "1.9",   "2024-02-14 20:15:00", FIXI_OFFLINE},  // newer not downloaded
    {10, 0, "0.9",   "2023-04-01 12:00:00", FIXI_OFFLINE},  // upgrade ready
    {10, 1, "1.0",   "2023-08-01 12:00:00", FIXI_OFFLINE},  // its DLC
    {18, 0, "1.0",   "2022-11-11 11:11:11", FIXI_OFFLINE},  // current
    { 2, 0, "0.9.8", "2022-05-01 08:00:00", FIXI_GALAXY},
    { 7, 0, "1.5",   "2024-10-01 09:00:00", FIXI_GONE},
    {-1, 0, "2.2",   "2021-01-01 00:00:00", FIXI_OUTSIDE},
};

static Str fixwin(Arena *a, Str path)
{
    Str r = clone(a, path);
    for (iz i = 0; i < r.len; i++) {
        r[i] = r[i]=='/' ? '\\' : r[i];
    }
    return r;
}

static b32 fixinstalls(App *app, Arena a, Str dir)
{
    Os     *os     = app->os;
    Str     galaxy = concat(&a, dir, "/inst/Galaxy");
    Arena   ba     = carve(&a, (iz)1<<20);  // the JSON grows apart from t
    Buf     b(&ba);
    JsonOut w = {&b};
    putobject(&w);
    putkey(&w, "SOFTWARE\\GOG.com\\GalaxyClient\\paths");
    putobject(&w);
    putstrkey(&w, "client", fixwin(&a, galaxy));
    putend(&w);
    for (i32 i = 0; i < countof(fixinsts); i++) {
        Arena    t  = a;
        FixInst *fi = fixinsts + i;
        b32      in = fi->game >= 0;
        i64      id = !in ? 1207669999 : fi->dlc ? 1207670000+fi->game : 1207660000+fi->game;
        Str title = !in ? Str("Unlisted Wonder") : fixgames[fi->game].title;
        Str name  = fi->dlc ? concat(&t, title, ": Night Shift") : title;
        Str path  = fi->how==FIXI_OFFLINE || fi->how==FIXI_OUTSIDE
                  ? concat(&t, concat(&t, dir, "/inst/GOG Games/"), title)
                  : concat(&t, concat(&t, galaxy, "/Games/"), title);
        Str unins = concat(&t, path, fi->dlc ? Str("/unins001.exe") : Str("/unins000.exe"));
        Str sid   = idkey(&t, id);
        Str exe   = concat(&t, fixslug(&t, title), ".exe");

        putkey(&w, concat(&t, "SOFTWARE\\GOG.com\\Games\\", sid));
        putobject(&w);
        putstrkey(&w, "gameID", sid);
        putstrkey(&w, "gameName", name);
        putstrkey(&w, "path", fixwin(&t, path));
        putstrkey(&w, "exe", fixwin(&t, concat(&t, concat(&t, path, "/"), exe)));
        putstrkey(&w, "ver", fi->ver);
        putstrkey(&w, "installer_language", "english");
        putstrkey(&w, "lang_code", "en-US");
        putstrkey(&w, "INSTALLDATE", fi->date);
        putstrkey(&w, "uninstallCommand", fixwin(&t, unins));
        if (fi->dlc) {
            putstrkey(&w, "dependsOn", idkey(&t, 1207660000+fi->game));
        }
        putend(&w);
        putkey(&w, concat(&t, concat(&t,
            "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\", sid), "_is1"));
        putobject(&w);
        putstrkey(&w, "UninstallString", concat(&t, concat(&t, "\"", fixwin(&t, unins)), "\""));
        putstrkey(&w, "InstallLocation", concat(&t, fixwin(&t, path), "\\"));
        putstrkey(&w, "DisplayVersion", fi->ver);
        putintkey(&w, "EstimatedSize", 2048);
        putend(&w);

        if (fi->how == FIXI_GONE) {
            continue;
        }
        Buf     ib(&t);
        JsonOut iw = {&ib};
        putobject(&iw);
        putstrkey(&iw, "gameId", sid);
        putstrkey(&iw, "name", name);
        putkey(&iw, "playTasks");
        putarray(&iw);
        if (!fi->dlc) {
            putobject(&iw);
            putstrkey(&iw, "category", "game");
            putkey(&iw, "isPrimary");
            putbool(&iw, 1);
            putstrkey(&iw, "name", title);
            putstrkey(&iw, "path", exe);
            putstrkey(&iw, "type", "FileTask");
            putend(&iw);
        }
        putend(&iw);
        putend(&iw);
        Str info = concat(&t, concat(&t, concat(&t, path, "/goggame-"), sid), ".info");
        b32 ok   = fixwrite(os, t, info, 0, 0, finish(&ib)) &&
                   fixwrite(os, t, unins, 0, 0, {}) &&
                   (fi->dlc || fixwrite(os, t, concat(&t, concat(&t, path, "/"), exe), 0, 0, {}));
        if (fi->how == FIXI_GALAXY) {
            Str mark = concat(&t, path, "/goggame-galaxyFileList.ini");
            Str list = concat(&t, concat(&t, "[", sid), "]\r\nfiles_counter=0\r\n");
            ok = ok && fixwrite(os, t, mark, 0, 0, list);
        }
        if (!ok) {
            fixfail(app, "could not make ", path);
            return 0;
        }
    }
    putend(&w);
    putbyte(&b, '\n');
    Str reg   = finish(&b);
    Str rpath = concat(&a, app->datadir, "/registry.json");
    if (!savefile(app, a, rpath, reg)) {
        fixfail(app, "could not write ", rpath);
        return 0;
    }
    return 1;
}

// Play an installer for the window's tests under --fixture: register id
// at target in the fixture's registry.json (replacing what it had), as
// GOG's setup would, with an uninstaller and a .info, and a DLC's
// dependsOn base. Only below the temporary folder. 0 on failure.
static b32 fixinstall(App *app, Arena a, Str target, i64 id, i64 base, Str name, Str ver)
{
    Os *os  = app->os;
    Str tmp = os_tempdir(os, &a);
    if (!belowdir(target, tmp)) {
        return 0;
    }
    Str     rpath = concat(&a, app->datadir, "/registry.json");
    JsonDoc doc   = jsonparse(&a, os_read(os, &a, rpath, 1<<24));
    Str     sid   = idkey(&a, id);
    Str     gkey  = concat(&a, "SOFTWARE\\GOG.com\\Games\\", sid);
    Str     ikey  = concat(&a, concat(&a,
        "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\", sid), "_is1");
    Str     unins = concat(&a, target, base ? Str("/unins001.exe") : Str("/unins000.exe"));

    Arena   ba = carve(&a, (iz)1<<20);  // the JSON grows apart from a
    Buf     b(&ba);
    JsonOut w = {&b};
    putobject(&w);
    for (Json *m = doc.root ? doc.root->child : 0; m; m = m->next) {
        if (!equalfold(m->key, gkey) && !equalfold(m->key, ikey)) {
            putkey(&w, m->key);
            putjson(&w, m);
        }
    }
    putkey(&w, gkey);
    putobject(&w);
    putstrkey(&w, "gameID", sid);
    putstrkey(&w, "gameName", name);
    putstrkey(&w, "path", fixwin(&a, target));
    putstrkey(&w, "ver", ver);
    putstrkey(&w, "installer_language", "english");
    putstrkey(&w, "lang_code", "en-US");
    {
        // Now, as setup writes it: a reinstall is told by its date. To
        // the millisecond, since a test may install twice in a second.
        Arena t  = a;
        i64   ms = os_time(os);
        Buf   d(&t, 32);
        printiso(&d, ms);
        d.len--;  // no Z
        putbyte(&d, '.');
        printpad(&d, ms%1000, 3);
        Str date = finish(&d);
        date.data[10] = ' ';
        putstrkey(&w, "INSTALLDATE", date);
    }
    putstrkey(&w, "uninstallCommand", fixwin(&a, unins));
    if (base) {
        putstrkey(&w, "dependsOn", idkey(&a, base));
    }
    putend(&w);
    putkey(&w, ikey);
    putobject(&w);
    putstrkey(&w, "UninstallString", concat(&a, concat(&a, "\"", fixwin(&a, unins)), "\""));
    putstrkey(&w, "InstallLocation", concat(&a, fixwin(&a, target), "\\"));
    putstrkey(&w, "DisplayVersion", ver);
    putintkey(&w, "EstimatedSize", 2048);
    putend(&w);
    putend(&w);
    putbyte(&b, '\n');

    Str exe  = concat(&a, fixslug(&a, name), ".exe");
    Str info = concat(&a, concat(&a, concat(&a, target, "/goggame-"), sid), ".info");
    Buf     ib(&a);
    JsonOut iw = {&ib};
    putobject(&iw);
    putstrkey(&iw, "gameId", sid);
    putstrkey(&iw, "name", name);
    putkey(&iw, "playTasks");
    putarray(&iw);
    if (!base) {
        putobject(&iw);
        putstrkey(&iw, "category", "game");
        putkey(&iw, "isPrimary");
        putbool(&iw, 1);
        putstrkey(&iw, "name", name);
        putstrkey(&iw, "path", exe);
        putstrkey(&iw, "type", "FileTask");
        putend(&iw);
    }
    putend(&iw);
    putend(&iw);
    // Over an install, as an upgrade, its files are already there
    Str gexe = concat(&a, concat(&a, target, "/"), exe);
    return (os_stat(os, a, info).exists  || fixwrite(os, a, info, 0, 0, finish(&ib))) &&
           (os_stat(os, a, unins).exists || fixwrite(os, a, unins, 0, 0, {})) &&
           (base || os_stat(os, a, gexe).exists || fixwrite(os, a, gexe, 0, 0, {})) &&
           savefile(app, a, rpath, finish(&b));
}

// Play an older GOG setup run unattended under --fixture: Amber
// Signal's stops at its license page, as Banished's (Inno 5.5.9) does,
// and logs so. Whether exe is that setup and it stopped (its log in
// the data folder).
static b32 fixstopsilent(App *app, Arena a, Str exe, Str log)
{
    if (!endswith(exe, "/setup_amber_signal_1.0.exe") ||
            !belowdir(log, app->datadir)) {
        return 0;
    }
    Str s = "Current Page: Welcome\r\n"
            "Failed to proceed to next wizard page; aborting.\r\n";
    return fixwrite(app->os, a, log, 0, 0, s);
}

// Play an uninstaller for the window's tests under --fixture: id's
// registration leaves the fixture's registry.json, and its folder stays,
// as GOG's uninstaller leaves it when saved games are kept. Only below
// the temporary folder. 0 on failure.
static b32 fixuninstall(App *app, Arena a, Str target, i64 id)
{
    Os *os  = app->os;
    Str tmp = os_tempdir(os, &a);
    if (!belowdir(target, tmp)) {
        return 0;
    }
    Str     rpath = concat(&a, app->datadir, "/registry.json");
    JsonDoc doc   = jsonparse(&a, os_read(os, &a, rpath, 1<<24));
    Str     sid   = idkey(&a, id);
    Str     gkey  = concat(&a, "SOFTWARE\\GOG.com\\Games\\", sid);
    Str     ikey  = concat(&a, concat(&a,
        "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\", sid), "_is1");
    if (!doc.root) {
        return 0;
    }
    Arena   ba = carve(&a, (iz)1<<20);  // the JSON grows apart from a
    Buf     b(&ba);
    JsonOut w = {&b};
    putobject(&w);
    for (Json *m = doc.root->child; m; m = m->next) {
        if (!equalfold(m->key, gkey) && !equalfold(m->key, ikey)) {
            putkey(&w, m->key);
            putjson(&w, m);
        }
    }
    putend(&w);
    putbyte(&b, '\n');
    return savefile(app, a, rpath, finish(&b));
}

static i32 cmdfixture(App *app, Arena a, Slice<Str> args)
{
    if (args.len != 3) {
        print(app->err, "usage: magog fixture DIR (a new folder in the temporary folder)\n");
        return 1;
    }
    Os *os  = app->os;
    Str dir = clone(&a, args[2]);
    for (iz i = 0; i < dir.len; i++) {
        dir[i] = dir[i]=='\\' ? '/' : dir[i];
    }
    for (; dir.len>1 && dir[dir.len-1]=='/'; dir.len--) {}
    Str tmp = os_tempdir(os, &a);
    if (!belowdir(dir, tmp)) {
        return fixfail(app, "only below the temporary folder, ", tmp);
    } else if (os_haslink(os, a, dir, tmp.len)) {
        return fixfail(app, "a link is on the way to ", dir);
    } else if (os_list(os, &a, dir)) {
        return fixfail(app, "not empty: ", dir);
    }
    Str lib = concat(&a, dir, "/lib");

    // From here on the data folder is the fixture's
    app->datadir  = concat(&a, dir, "/data");
    app->tokendir = app->datadir;
    if (!makedatadir(app, a)) {
        return fixfail(app, "could not make ", app->datadir);
    }

    // The listing, in one page
    Buf     lb(&a);
    JsonOut lw = {&lb};
    putobject(&lw);
    putintkey(&lw, "totalPages", 1);
    putkey(&lw, "products");
    putarray(&lw);
    for (i32 g = 0; g < countof(fixgames); g++) {
        Arena t = a;
        putobject(&lw);
        putintkey(&lw, "id", 1207660000 + g);
        putstrkey(&lw, "title", fixgames[g].title);
        putstrkey(&lw, "slug", fixslug(&t, fixgames[g].title));
        putstrkey(&lw, "image", "");
        putintkey(&lw, "updates", 0);
        putkey(&lw, "isHidden");
        putbool(&lw, fixgames[g].hidden);
        putend(&lw);
    }
    putend(&lw);
    putend(&lw);
    Str listing = finish(&lb);
    Str lpath   = cachepath(app, &a, listingurl(&a, 1));
    if (!savefile(app, a, lpath, listing)) {
        return fixfail(app, "could not write ", lpath);
    }

    // Details, records and XMLs
    for (i32 g = 0; g < countof(fixgames); g++) {
        Arena t    = a;
        Str   slug = fixslug(&t, fixgames[g].title);
        Buf     db(&t);
        JsonOut dw = {&db};
        if (g < 11) {
            fixproduct(&dw, &t, slug, g, {});
        } else {
            putobject(&dw);
            putkey(&dw, "downloads");
            putarray(&dw);
            putarray(&dw);
            putstr(&dw, "English");
            putobject(&dw);
            putkey(&dw, "windows");
            putarray(&dw);
            putobject(&dw);
            putstrkey(&dw, "manualUrl", concat(&t, concat(&t, "/downloads/", slug), "/en1installer0"));
            putstrkey(&dw, "name", fixgames[g].title);
            putstrkey(&dw, "version", "1.0");
            putstrkey(&dw, "size", fixsize(&t, fillbytes(g, 0)));
            putend(&dw);
            putend(&dw);
            putend(&dw);
            putend(&dw);
            putend(&dw);
            putkey(&dw, "extras");
            putarray(&dw);
            putobject(&dw);
            putstrkey(&dw, "manualUrl", concat(&t, concat(&t, "/downloads/", slug), "/1"));
            putstrkey(&dw, "name", "Manual");
            putstrkey(&dw, "type", "manuals");
            putstrkey(&dw, "size", fixsize(&t, fillbytes(g, 1)));
            putend(&dw);
            putend(&dw);
            putkey(&dw, "dlcs");
            putarray(&dw);
            putend(&dw);
            putend(&dw);
        }
        putbyte(&db, '\n');
        Str dpath = cachepath(app, &t, detailsurl(&t, 1207660000 + g));
        if (!savefile(app, t, dpath, finish(&db))) {
            return fixfail(app, "could not write ", dpath);
        }
    }

    for (i32 i = 0; i < countof(fixfiles); i++) {
        Arena          t    = a;
        FixFile *f    = fixfiles + i;
        Str            slug = fixslug(&t, fixgames[f->game].title);
        Str            url  = fixurl(&t, slug, f, i);
        Str            name = f->filename;
        if (f->bytes < 0) {
            continue;  // never resolved
        }
        Str md5    = f->built.len ? fixmd5(&t, name) : Str{};
        i32 chunks = 0;
        if (f->built.len) {
            Str xml = fixxmldoc(&t, name, f->bytes, md5, f->built);
            Str xp  = xmlpath(app, &t, md5);
            chunks  = (i32)((f->bytes + ((i64)10<<20) - 1) / ((i64)10<<20));
            if (!savefile(app, t, xp, xml)) {
                return fixfail(app, "could not write the XML of ", name);
            }
        }
        Str sz = fixsize(&t, f->bytes);
        fixrecord(app, t, url, f->os.len ? f->version : Str(""), sz,
                  name, f->bytes, md5, chunks);

        Str path = concat(&t, concat(&t, concat(&t, lib, "/"), slug), concat(&t, "/", name));
        b32 ok   = 1;
        switch (f->local) {
        case FIX_NONE:  break;
        case FIX_SAME:  ok = fixwrite(os, t, path, f->bytes, 0, {}); break;
        case FIX_OTHER: ok = fixwrite(os, t, path, f->bytes - 194304, 0, {}); break;
        case FIX_SPARSE:
            ok = fixwrite(os, t, path, f->bytes, 1, {});
            ok = ok && os_stat(os, t, path).exists && os_fileid(os, t, path).sparse;
            break;
        case FIX_PARTIAL: {
            Str temp = concat(&t, concat(&t, concat(&t, lib, "/"), slug),
                              concat(&t, "/!Temp/", slug));
            Str dl   = concat(&t, concat(&t, temp, "/"), concat(&t, name, ".download"));
            Str st   = concat(&t, concat(&t, temp, "/"), concat(&t, name, ".state"));
            u8  states[64] = {};
            for (i32 c = 0; c < chunks && c < countof(states); c++) {
                states[c] = c < (chunks+2)/3 ? CHUNK_DONE : CHUNK_TODO;
            }
            Str enc = stateencode(&t, states, chunks);
            ok = fixwrite(os, t, dl, f->bytes, 0, {}) &&
                 fixwrite(os, t, st, 0, 0, enc);
        } break;
        }
        if (!ok) {
            return fixfail(app, "could not make ", path);
        }
    }

    for (i32 g = 11; g < countof(fixgames); g++) {
        for (i32 which = 0; which < 2; which++) {
            Arena t     = a;
            Str   slug  = fixslug(&t, fixgames[g].title);
            Str   url   = concat(&t, concat(&t, "/downloads/", slug), which ? Str("/1") : Str("/en1installer0"));
            Str   name  = fixfilename(&t, slug, which);
            i64   bytes = fillbytes(g, which);
            Str   md5   = which ? Str{} : fixmd5(&t, name);
            if (!which) {
                Str xml = fixxmldoc(&t, name, bytes, md5, "2022-10-10 10:10:10");
                Str xp  = xmlpath(app, &t, md5);
                savefile(app, t, xp, xml);
            }
            Str sz = fixsize(&t, bytes);
            fixrecord(app, t, url, which ? Str("") : Str("1.0"), sz,
                      name, bytes, md5, which ? 0 : 1);
            if (g%4 != 3) {
                Str path = concat(&t, concat(&t, concat(&t, lib, "/"), slug), concat(&t, "/", name));
                if (!fixwrite(os, t, path, bytes, 0, {})) {
                    return fixfail(app, "could not make ", path);
                }
            }
        }
    }

    for (i32 i = 0; i < countof(fixlocals); i++) {
        Arena t    = a;
        Str   path = concat(&t, concat(&t, lib, "/"), fixlocals[i].path);
        if (!fixwrite(os, t, path, fixlocals[i].bytes, 0, {})) {
            return fixfail(app, "could not make ", path);
        }
    }
    Str marker = concat(&a, lib, "/.magog-fixture");
    if (!fixwrite(os, a, marker, 0, 0, "magog fixture: read-only, open with --fixture\n")) {
        return fixfail(app, "could not make ", marker);
    }

    if (!fixinstalls(app, a, dir)) {
        return 1;
    }

    LibConfig lc = {};
    lc.root = lib;
    Config c = {};
    c.libs = push(&a, c.libs, lc);
    if (!saveconfig(app, a, c)) {
        return fixfail(app, "could not write ", configpath(app, &a));
    }

    print(app->out, "magog: fixture in ");
    print(app->out, dir);
    print(app->out, "\n  magog --datadir ");
    print(app->out, app->datadir);
    print(app->out, " --fixture\n  magog status ");
    print(app->out, lib);
    print(app->out, " --datadir ");
    print(app->out, app->datadir);
    putbyte(app->out, '\n');
    return 0;
}
