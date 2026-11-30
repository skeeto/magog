// The fault plan, config.json, and paths below a folder

static Str renderfaults(Arena *a, Faults f)
{
    Buf b(a);
    if (f.err.data) {
        print(&b, "err: ");
        print(&b, f.err);
        return finish(&b);
    }
    for (Fault *x = f.list; x; x = x->next) {
        if (x->isset) {
            print(&b, x->point);
            putbyte(&b, '=');
            print(&b, x->action);
        } else {
            print(&b, x->action);
            putbyte(&b, '@');
            print(&b, x->point);
            putbyte(&b, ':');
            print(&b, x->at);
        }
        putbyte(&b, ' ');
    }
    return finish(&b);
}

static void test_faults(Test *t)
{
    Arena a = t->perm;
    struct { Str spec; Str want; } cases[] = {
        {"exit@chunk:2", "exit@chunk:2 "},
        {" exit@chunk:2 , 403@cdn,diskfree=0,", "exit@chunk:2 403@cdn:0 diskfree=0 "},
        {"", ""},
        {"exit@chunk:0", "err: a count that isn't a positive number"},
        {"exit@chunk:x", "err: a count that isn't a positive number"},
        {"@chunk", "err: an item without an action or a point"},
        {"exit", "err: an item that is neither ACTION@POINT nor NAME=VALUE"},
        {"a=b@c", "err: an item that is neither ACTION@POINT nor NAME=VALUE"},
        {"=0", "err: a setting without a name"},
    };
    for (iz i = 0; i < countof(cases); i++) {
        Str got = renderfaults(&a, parsefaults(&a, cases[i].spec));
        expect(t, concat(&a, "faults ", cases[i].spec), got, cases[i].want);
    }

    Faults f = parsefaults(&a, "exit@chunk:2,403@cdn,slow@chunk:3,diskfree=0");
    Str    s = {};
    for (i32 i = 0; i < 4; i++) {
        Str act = faultat(&f, "chunk");
        s = concat(&a, s, act.data ? act : Str{"-"});
        s = concat(&a, s, " ");
    }
    expect(t, "faultat chunk", s, "- exit slow - ");
    expect(t, "faultat every", faultat(&f, "cdn"), "403");
    expect(t, "faultat every again", faultat(&f, "cdn"), "403");
    expect(t, "faultat none", istr(&a, !faultat(&f, "token").data), "1");
    expect(t, "faultvalue", faultvalue(&f, "diskfree"), "0");
    expect(t, "faultvalue none", istr(&a, !faultvalue(&f, "chunk").data), "1");
    expect(t, "faultat null", istr(&a, !faultat(0, "chunk").data), "1");

    // Honored only with the library and data folders in /tmp
    {
        Arena tmp = a;
        App  *app = newapp(&tmp);
        expect(t, "faults unset", istr(&tmp, !loadfaults(app, &tmp, "/tmp/lib")), "1");
        vsetenv(app->os, "MAGOG_FAULTS", "exit@chunk:2");
        expect(t, "faults real data", istr(&tmp, !loadfaults(app, &tmp, "/tmp/lib")), "1");
        app->datadir = "/tmp/data";
        expect(t, "faults real lib", istr(&tmp, !loadfaults(app, &tmp, "/f/gog")), "1");
        expect(t, "faults escape", istr(&tmp, !loadfaults(app, &tmp, "/tmp/../f/gog")), "1");
        Faults *ok = loadfaults(app, &tmp, "/TMP/lib");
        expect(t, "faults honored", istr(&tmp, ok && ok->list), "1");
        flush(app->err);
        expect(t, "faults reported", istr(&tmp, find(contents(&app->os->err), "ignoring MAGOG_FAULTS")>=0), "1");
    }

    struct { Str path; Str dir; b32 want; } below[] = {
        {"C:/Users/x/AppData/Local/Temp/a", "C:\\Users\\X\\AppData\\Local\\Temp", 1},
        {"C:/Users/x/AppData/Local/Temp", "C:/Users/x/AppData/Local/Temp", 0},
        {"C:/Users/x/AppData/Local/Temp2/a", "C:/Users/x/AppData/Local/Temp", 0},
        {"C:/Users/x/AppData/Local/Temp/../a", "C:/Users/x/AppData/Local/Temp", 0},
        {"C:/Users/x/AppData/Local/Temp/./a", "C:/Users/x/AppData/Local/Temp", 0},
        {"F:/gog/x", "F:/", 1},
        {"/data", "/", 1},
        {"/", "/", 0},
        {"lib/x", "/lib", 0},
        {"x", "", 0},
    };
    for (iz i = 0; i < countof(below); i++) {
        Str name = concat(&a, "belowdir ", below[i].path);
        expect(t, name, istr(&a, belowdir(below[i].path, below[i].dir)), istr(&a, below[i].want));
    }
}

static void test_configjson(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);

    Config none = loadconfig(app, &a);
    expect(t, "config none", istr(&a, none.libs.len), "0");
    expect(t, "config none ok", istr(&a, !none.err.data), "1");

    Config c = {};
    LibConfig l = {};
    l.root   = "F:/gog";
    l.rootid.volume = 7;
    l.rootid.index  = 9;
    l.rootid.ok     = 1;
    l.writable  = 1;
    l.allow = push(&a, l.allow, Str{"tropico_4"});
    c.libs = push(&a, c.libs, l);
    LibConfig m = {};
    m.root     = "E:/other";
    m.writable = 1;  // without an identity: never saved as writable
    c.libs = push(&a, c.libs, m);
    expect(t, "config save", istr(&a, saveconfig(app, a, c)), "1");
    Str saved = os_read(app->os, &a, "/data/config.json", 1<<16);
    expect(t, "config render", saved,
           "{\"libraries\":[{\"root\":\"F:/gog\",\"writable\":true,\"volume\":7,"
           "\"index\":9,\"allow\":[\"tropico_4\"]},"
           "{\"root\":\"E:/other\",\"writable\":false}]}\n");
    Config back = loadconfig(app, &a);
    expect(t, "config back", renderconfig(&a, back), saved);

    Config bad = parseconfig(&a, "{\"libraries\":[{\"writable\":true}]}");
    expect(t, "config no root", bad.err, "config.json lists a library without a root");
    expect(t, "config no root libs", istr(&a, bad.libs.len), "0");
    bad = parseconfig(&a, "{\"libraries\":[");
    expect(t, "config broken", bad.err, "config.json is not valid JSON");
    Config noid = parseconfig(&a, "{\"libraries\":[{\"root\":\"F:/gog\",\"writable\":true}]}");
    expect(t, "config writable needs id", istr(&a, noid.libs[0].writable), "0");

    // An allow that's there but not a list of names fails closed
    Str allows[] = {
        "\"allow\":\"tropico_4\"", "\"allow\":{}", "\"allow\":null",
        "\"allow\":[\"\"]", "\"allow\":[5]", "\"allow\":[\"a\",[]]",
    };
    for (iz i = 0; i < countof(allows); i++) {
        Arena tmp = a;
        Str   src = concat(&tmp, concat(&tmp,
            "{\"libraries\":[{\"root\":\"F:/gog\",\"writable\":true,"
            "\"volume\":1,\"index\":2,", allows[i]), "}]}");
        Config r = parseconfig(&tmp, src);
        expect(t, "config bad allow", istr(&tmp, r.err.data && !r.libs.len), "1");
    }
    Config empty = parseconfig(&a,
        "{\"libraries\":[{\"root\":\"F:/gog\",\"writable\":true,"
        "\"volume\":1,\"index\":2,\"allow\":[]}]}");
    expect(t, "config empty allow", istr(&a, empty.libs[0].limited), "1");
    expect(t, "config empty allow kept", renderconfig(&a, empty),
           "{\"libraries\":[{\"root\":\"F:/gog\",\"writable\":true,\"volume\":1,"
           "\"index\":2,\"allow\":[]}]}\n");
}
