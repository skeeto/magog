// The data folder's write guard

static void test_config(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);  // datadir is /data

    static struct { Str path; b32 want; } cases[] = {
        {"/data/token.json",           1},
        {"/data/cache/files/x.json",   1},
        {"/data",                      0},
        {"/data/",                     0},
        {"/datax/token.json",          0},
        {"/data/../token.json",        0},
        {"/data/cache/../../x",        0},
        {"/data/./x",                  0},
        {"/data//x",                   0},
        {"/data/cache/",               0},
        {"/data/a\\..\\..\\x",         0},
        {"/data/C:/x",                 0},
        {"F:/gog/x",                   0},
        {"",                           0},
    };
    for (iz i = 0; i < countof(cases); i++) {
        Str name = concat(&a, "indatadir ", cases[i].path);
        expect(t, name, istr(&a, indatadir(app, cases[i].path)), istr(&a, cases[i].want));
    }

    // A refused write reaches neither os_mkdirs nor os_write
    b32 ok = savefile(app, a, "/data/../gog/x.exe", "x");
    expect(t, "savefile refused", istr(&a, ok), "0");
    expect(t, "savefile wrote nothing", istr(&a, app->os->files!=0), "0");
    ok = savefile(app, a, "/data/cache/x.json", "{}");
    expect(t, "savefile ok", istr(&a, ok), "1");
    Str got = os_read(app->os, &a, "/data/cache/x.json", 100);
    expect(t, "savefile wrote", got, "{}");
}
