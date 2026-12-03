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

    // A root's identity round-trips whatever its top bit
    Config c = {};
    LibConfig l = {};
    l.root          = "F:/gog";
    l.writable      = 1;
    l.rootid.volume = 0x8000000000000001u;
    l.rootid.index  = ~(u64)0;
    l.rootid.ok     = 1;
    c.libs = push(&a, c.libs, l);
    Config back = parseconfig(&a, renderconfig(&a, c));
    b32 same = back.libs.len==1 && back.libs[0].rootid.ok &&
               back.libs[0].rootid.volume==l.rootid.volume &&
               back.libs[0].rootid.index==l.rootid.index &&
               back.libs[0].writable;
    expect(t, "config root id bit 63", istr(&a, same), "1");

    // Remembered programs: one per game, replaced, forgotten, and
    // round-tripped with quotes in their arguments
    RunChoice rc = {};
    rc.game = 1207661633;
    rc.name = "Master of Orion 2";
    rc.path = "C:/G/MOO2/DOSBOX/dosbox.exe";
    rc.args = "-conf \"..\\dosboxMOO2.conf\"";
    setrun(&a, &c, rc);
    rc.name = "Run Multiplayer Game";
    setrun(&a, &c, rc);
    RunChoice other = {};
    other.game = 5;
    other.name = "Five";
    setrun(&a, &c, other);
    back = parseconfig(&a, renderconfig(&a, c));
    RunChoice *got1 = findrun(&back, 1207661633);
    expect(t, "config run count", istr(&a, back.run.len), "2");
    expect(t, "config run name", got1 ? got1->name : Str{}, "Run Multiplayer Game");
    expect(t, "config run args", got1 ? got1->args : Str{}, rc.args);
    expect(t, "config run path", got1 ? got1->path : Str{}, rc.path);
    other.name = {};
    setrun(&a, &back, other);
    expect(t, "config run forgotten", istr(&a, findrun(&back, 5)!=0), "0");
    back = parseconfig(&a, "{\"run\": {\"x\": {\"name\": \"a\"}, \"7\": 3, \"8\": {}}}");
    expect(t, "config run junk", istr(&a, back.run.len), "0");

    // Joined without doubling a root's separator
    expect(t, "join", join(&a, "F:/gog", "x"), "F:/gog/x");
    expect(t, "join drive", join(&a, "F:/", "x"), "F:/x");
    expect(t, "join slash", join(&a, "/", "x"), "/x");
    expect(t, "join backslash", join(&a, "\\", "x"), "\\x");
}
