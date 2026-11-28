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
        {".hidden",                                1},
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

    // Length in UTF-16 units: 255 is the limit, astral characters count 2
    Buf b(&a);
    for (i32 i = 0; i < 255; i++) putbyte(&b, 'x');
    Str x255 = finish(&b);
    expect(t, "safename 255", istr(&a, safename(x255)), "1");
    expect(t, "safename 256", istr(&a, safename(concat(&a, x255, "x"))), "0");
    Str astral = concat(&a, takehead(x255, 253), "\xf0\x9f\x8e\xae");
    expect(t, "safename 253+2", istr(&a, safename(astral)), "1");
    astral = concat(&a, takehead(x255, 254), "\xf0\x9f\x8e\xae");
    expect(t, "safename 254+2", istr(&a, safename(astral)), "0");
    expect(t, "safename 2-byte", istr(&a, safename(concat(&a, takehead(x255, 254), "\xc3\xa9"))), "1");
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
    resolve(app, a, *a, &j, 1);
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

    Str cdn = "https://gog-cdn.example/token/setup_game_1.0.exe";
    Str xml = R"(<file name="setup_game_1.0.exe" available="1" md5="0123456789abcdef0123456789abcdef" chunks="1" total_size="777"></file>)";
    expect(t, "resolve ok", fixresolve(app, &a, cdn, xml, 0), "setup_game_1.0.exe 777");
    expect(t, "resolve extra", fixresolve(app, &a, cdn, {}, 1), "setup_game_1.0.exe 1234");
    expect(t, "resolve no xml", fixresolve(app, &a, cdn, {}, 0), "setup_game_1.0.exe 1234");

    Str other = R"(<file name="..\evil.exe" available="1" chunks="1" total_size="777"></file>)";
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
