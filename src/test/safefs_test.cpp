// Names from GOG that become paths

static void test_safename(Test *t)
{
    Arena a = t->perm;

    static struct { Str name; b32 want; } cases[] = {
        {"setup_tropico_4_1.06.345_(19959)-1.bin", 1},
        {"GameData_1_aa",                          1},
        {"fallout_manual.zip",                     1},
        {"caf\xc3\xa9.zip",                        1},  // é
        {"\xf0\x9f\x8e\xae.zip",                   1},  // U+1F3AE
        {"\xf8\x90\x80\x80",                       0},  // no such lead byte
        {"\xfc\x8f\xbf\xbf",                       0},
        {".hidden",                                1},
        {"SETUP_~1.EXE",                           0},  // an 8.3 alias
        {"PROGRA~12",                              0},
        {"tilde~x.zip",                            1},
        {"end~",                                   1},
        {"con.txt.bak",                            0},
        {"console.exe",                            1},
        {"com10",                                  1},
        {"",                                       0},
        {".",                                      0},
        {"..",                                     0},
        {"a/b",                                    0},
        {"a\\b",                                   0},
        {"..\\x.exe",                              0},
        {"c:x",                                    0},
        {"x?",                                     0},
        {"x*",                                     0},
        {"x<y",                                    0},
        {"x>y",                                    0},
        {"x|y",                                    0},
        {"x\"y",                                   0},
        {"x\ty",                                   0},
        {"x\x7fy",                                 0},
        {"trailing.",                              0},
        {"trailing ",                              0},
        {"CON",                                    0},
        {"con.exe",                                0},
        {"Nul",                                    0},
        {"aux .txt",                               0},
        {"COM1",                                   0},
        {"lpt9.bin",                               0},
        {"COM\xc2\xb9",                            0},
        {"conin$",                                 0},
        {"CONOUT$.log",                            0},
        {"bad\xff",                                0},  // stray byte
        {"\xc0\xaf",                               0},  // overlong "/"
        {"\xed\xa0\x80",                           0},  // surrogate
        {"\xf4\x90\x80\x80",                       0},  // past U+10FFFF
        {"\xc3",                                   0},  // cut short
    };
    for (iz i = 0; i < countof(cases); i++) {
        Str name = concat(&a, "safename ", cases[i].name);
        expect(t, name, istr(&a, safename(cases[i].name)), istr(&a, cases[i].want));
    }

    // Length: 255 UTF-16 units (astral characters count 2) and 255 bytes
    Buf b(&a);
    for (i32 i = 0; i < 255; i++) putbyte(&b, 'x');
    Str x255 = finish(&b);
    expect(t, "safename 255", istr(&a, safename(x255)), "1");
    expect(t, "safename 256", istr(&a, safename(concat(&a, x255, "x"))), "0");
    Str astral = concat(&a, takehead(x255, 251), "\xf0\x9f\x8e\xae");
    expect(t, "safename 251+2", istr(&a, safename(astral)), "1");
    astral = concat(&a, takehead(x255, 252), "\xf0\x9f\x8e\xae");
    expect(t, "safename 256 bytes", istr(&a, safename(astral)), "0");
    astral = concat(&a, takehead(x255, 254), "\xf0\x9f\x8e\xae");
    expect(t, "safename 254+2", istr(&a, safename(astral)), "0");
    Str two = concat(&a, takehead(x255, 253), "\xc3\xa9");
    expect(t, "safename 2-byte", istr(&a, safename(two)), "1");
    two = concat(&a, takehead(x255, 254), "\xc3\xa9");
    expect(t, "safename 2-byte over", istr(&a, safename(two)), "0");
}

// Resolving a manualUrl through fake routes. Returns the result as
// "filename bytes" or "err: why".
static Str fixresolve(App *app, Arena *a, Str cdn, Str xml, b32 extra)
{
    Str url = "/downloads/game/en1installer0";
    VRoute *r = vroute(app->os, "GET", concat(a, "https://embed.gog.com", url), 302, "");
    r->location = clone(&app->os->mem, cdn);
    if (xml.data) {
        vroute(app->os, "GET", concat(a, cdn, ".xml"), 200, xml);
    }
    VRoute *h = vroute(app->os, "HEAD", cdn, 200, "");
    h->headers = "Content-Length: 1234\r\n";

    ResolveJob j = {};
    j.url     = url;
    j.version = "1";
    j.size    = "1 KB";
    j.extra   = extra;
    resolve(app, a, carve(a, (iz)16<<20), &j, 1, 0);
    app->os->routes = 0;

    Buf b(a);
    if (j.r.err.data) {
        print(&b, "err: ");
        print(&b, j.r.err);
    } else {
        print(&b, j.r.filename);
        putbyte(&b, ' ');
        print(&b, j.r.bytes);
    }
    return finish(&b);
}

static void test_resolvenames(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    app->token.access = "test";
    app->token.expires = I64MAX;

    Str cdn = "https://gog-cdn.example/token/setup_game_1.0.exe";
    Str xml = fixxml(&a, "setup_game_1.0.exe", 777);
    expect(t, "resolve ok", fixresolve(app, &a, cdn, xml, 0), "setup_game_1.0.exe 777");
    expect(t, "resolve extra", fixresolve(app, &a, cdn, {}, 1), "setup_game_1.0.exe 1234");
    expect(t, "resolve no xml", fixresolve(app, &a, cdn, {}, 0), "setup_game_1.0.exe 1234");

    Str other = fixxml(&a, "evil.exe", 777);
    expect(t, "resolve xml names another", fixresolve(app, &a, cdn, other, 0),
           "err: the checksum XML names another file");

    Str bad[] = {
        "https://gog-cdn.example/token/..%2F..%2Fevil.exe",
        "https://gog-cdn.example/token/..%5Cevil.exe",
        "https://gog-cdn.example/token/con.exe",
        "https://gog-cdn.example/token/",
        "https://gog-cdn.example/token/x%00.exe",
    };
    for (iz i = 0; i < countof(bad); i++) {
        Str name = concat(&a, "resolve unsafe ", bad[i]);
        expect(t, name, fixresolve(app, &a, bad[i], {}, 1),
               "err: the CDN gave an unusable file name");
    }

    // A cached record with an unsafe name is not trusted
    Arena tmp = a;
    fixfile(app, tmp, "/downloads/game/en1installer1", "1", "1 KB", "../evil.exe", 5);
    Resolved r = loadresolved(app, &a, "/downloads/game/en1installer1", "1", "1 KB");
    expect(t, "loadresolved unsafe", istr(&a, r.ok), "0");
    fixfile(app, tmp, "/downloads/game/en1installer2", "1", "1 KB", "fine.exe", 5);
    r = loadresolved(app, &a, "/downloads/game/en1installer2", "1", "1 KB");
    expect(t, "loadresolved safe", istr(&a, r.ok), "1");
}

// Checksum XMLs while resolving: only a 404 means there is none, and
// they're kept by MD5, never replaced
static void test_resolvexml(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    app->token.access = "test";
    app->token.expires = I64MAX;

    Str cdn = "https://gog-cdn.example/token/setup_game_1.0.exe";
    Str got = fixresolve(app, &a, cdn, {}, 0);  // no route: 404
    expect(t, "xml 404", got, "setup_game_1.0.exe 1234");
    Str rec = filecache(app, &a, "/downloads/game/en1installer0", ".json");
    expect(t, "xml 404 cached", istr(&a, os_stat(os, a, rec).exists), "1");

    os->files = 0;
    vroute(os, "GET", concat(&a, cdn, ".xml"), 503, "busy");
    VRoute *r = vroute(os, "GET", "https://embed.gog.com/downloads/game/en1installer0", 302, "");
    r->location = cdn;
    ResolveJob j = {};
    j.url = "/downloads/game/en1installer0";
    resolve(app, &a, carve(&a, (iz)16<<20), &j, 1, 0);
    expect(t, "xml 503", j.r.err, "checksum XML: HTTP status 503");
    expect(t, "xml 503 not ok", istr(&a, j.r.ok), "0");
    // Not cached as a full record, only its name for the name index
    Resolved rk = loadresolved(app, &a, j.url, j.version, j.size);
    expect(t, "xml 503 name only", rk.ok&&rk.nameonly&&rk.bytes<0 ? Str("name") : Str("other"), "name");
    os->routes = 0;

    // Kept under its MD5; an existing one stays
    Str xml = fixxml(&a, "setup_game_1.0.exe", 777);
    Str kept = xmlpath(app, &a, "ffffffffffffffffffffffffffffffff");
    vput(os, kept, "earlier");
    got = fixresolve(app, &a, cdn, xml, 0);
    expect(t, "xml resolved", got, "setup_game_1.0.exe 777");
    expect(t, "xml not replaced", os_read(os, &a, kept, 1<<20), "earlier");
    os->files = 0;
    fixresolve(app, &a, cdn, xml, 0);
    expect(t, "xml kept", os_read(os, &a, kept, 1<<20), xml);
    Str old = filecache(app, &a, "/downloads/game/en1installer0", ".xml");
    expect(t, "xml not by url", istr(&a, os_stat(os, a, old).exists), "0");

    // The one-time import of XMLs kept the old way, skipping broken ones
    os->files = 0;
    Str x1 = fixxml(&a, "one.exe", 100);
    Str x2 = swapstr(&a, fixxml(&a, "two.exe", 100), "ffffffffffffffffffffffffffffffff",
                     "22222222222222222222222222222222");
    vput(os, "/data/cache/files/_downloads_a_en1installer0.xml", x1);
    vput(os, "/data/cache/files/_downloads_b_en1installer0.xml", x2);
    vput(os, "/data/cache/files/_downloads_c_en1installer0.xml", "<file broken");
    vput(os, "/data/cache/files/_downloads_c_en1installer0.json", "{}");
    importxmls(app, a);
    expect(t, "import 1", os_read(os, &a, kept, 1<<20), x1);
    Str k2 = xmlpath(app, &a, "22222222222222222222222222222222");
    expect(t, "import 2", os_read(os, &a, k2, 1<<20), x2);
    iz n = 0;
    for (Dirent *e = os_list(os, &a, "/data/cache/xml"); e; e = e->next) n++;
    expect(t, "import count", istr(&a, n), "3");  // and the marker
    expect(t, "import left originals", istr(&a, os_stat(os, a, "/data/cache/files/_downloads_a_en1installer0.xml").exists), "1");

    // Only once
    vput(os, "/data/cache/files/_downloads_d_en1installer0.xml",
         swapstr(&a, x1, "ffffffffffffffffffffffffffffffff", "33333333333333333333333333333333"));
    importxmls(app, a);
    Str k3 = xmlpath(app, &a, "33333333333333333333333333333333");
    expect(t, "import once", istr(&a, os_stat(os, a, k3).exists), "0");
}

// Cache file names fold '/' and '_' together, so a record must say
// which manualUrl it belongs to
static void test_resolvedurl(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Arena tmp = a;
    fixfile(app, tmp, "/downloads/a_b/en1installer0", "1", "1 KB", "ab.exe", 5);
    Resolved r = loadresolved(app, &a, "/downloads/a/b/en1installer0", "1", "1 KB");
    expect(t, "loadresolved other url", istr(&a, r.ok), "0");
    r = loadresolved(app, &a, "/downloads/a_b/en1installer0", "1", "1 KB");
    expect(t, "loadresolved own url", istr(&a, r.ok), "1");
}
