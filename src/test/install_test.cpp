// Installing: JOB_INSTALL against the fake platform's programs, the
// planner, and the task from the plan to each step's judgment.

struct IjTask {
    Task t;
    i32  n;
    i32  status;
    i64  code;
    b32  stopped;
    Str  err;
    Arena *perm;
};

static void ijdone(Task *t, JobDone *d)
{
    IjTask *y = (IjTask *)t;
    y->n++;
    y->status  = d->out.status;
    y->code    = d->out.n[0];
    y->stopped = d->out.stopped;
    y->err     = keep(y->perm, d->out.err);
}

// Stops a job, as quitting does, at the given sleep.
struct IjHook {
    Engine *e;
    u64     job;
    i32     sleeps;
    i32     stopat;
    i32     spawned;
};

static void ijhook(Os *os, i32 event, iz)
{
    IjHook *h = (IjHook *)os->hookctx;
    if (event == HOOK_SPAWN) {
        h->spawned++;
    } else if (event==HOOK_SLEEP && ++h->sleeps==h->stopat) {
        stopjob(h->e, h->job, STOP_QUIT);
    }
}

static JobSpec ijspec()
{
    JobSpec s = {};
    s.kind = JOB_INSTALL;
    s.s[0] = "F:/gog/x/setup_x.exe";
    s.s[1] = "/SILENT /DIR=\"C:\\GOG Games\\X\"";
    s.s[2] = "/tmp";
    s.s[3] = "C:/GOG Games/X";
    return s;
}

static void test_installjob(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    i32   counts[POOL_COUNT] = {};
    counts[POOL_PROC] = 1;
    Engine *e = newengine(app, counts, 0);

    // Waits until the program and all it started are done, then the
    // first one's exit code, a crash's included
    os->spawncode[0]  = -1073740771;  // 0xC000041D
    os->spawnpolls[0] = 3;
    i64    then = os->now;
    JobOut o    = runone(e, &a, POOL_PROC, ijspec());
    expect(t, "installjob.exited", istr(&a, o.status==OUT_EXITED && o.ok), "1");
    expect(t, "installjob.code", istr(&a, o.n[0]), "-1073740771");
    expect(t, "installjob.waited", istr(&a, os->now-then), istr(&a, 3*INSTALL_POLL));
    expect(t, "installjob.spawned", vspawns(os),
        "F:/gog/x/setup_x.exe|/SILENT /DIR=\"C:\\GOG Games\\X\"|/tmp|C:/GOG Games/X\n");
    expect(t, "installjob.freed", istr(&a, os->procs), "0");

    // One that won't start
    os->nospawn = 1;
    o = runone(e, &a, POOL_PROC, ijspec());
    expect(t, "installjob.failed", istr(&a, o.status==OUT_FAILED && o.err.len>0), "1");
    os->nospawn = 0;
    vspawns(os);

    // An extra that must be Inno Setup's, and isn't
    vput(os, "F:/gog/x/setup_x.exe", "MZ, but no Inno here");
    JobSpec ex = ijspec();
    ex.n[1] = 1;
    o = runone(e, &a, POOL_PROC, ex);
    expect(t, "installjob.notinno", istr(&a, o.status==OUT_FAILED && !vspawns(os).len), "1");
    vput(os, "F:/gog/x/setup_x.exe", "MZ...rDlPtS...Inno Setup Setup Data (5.5.7)...");
    os->spawncode[2] = 0;
    o = runone(e, &a, POOL_PROC, ex);
    expect(t, "installjob.inno", istr(&a, o.status==OUT_EXITED && vspawns(os).len>0), "1");

    // Quitting stops the watching, never the program
    os->spawnpolls[3] = 100;
    IjTask y = {};
    y.perm = &a;
    addtask(e, &y.t, ijdone);
    IjHook h = {};
    h.e      = e;
    h.stopat = 2;
    h.job    = enqueue(e, &y.t, POOL_PROC, ijspec());
    os->hook    = ijhook;
    os->hookctx = &h;
    while (enginepump(e, 0)) {}
    os->hook = 0;
    expect(t, "installjob.detached", istr(&a, y.n==1 && y.status==OUT_DETACHED), "1");
    expect(t, "installjob.detached ran", istr(&a, h.spawned), "1");
    expect(t, "installjob.detached freed", istr(&a, os->procs), "0");
    endtask(&y.t);

    enginequit(e);
    expect(t, "installjob.regions", istr(&a, app->regions), "0");
}

static void test_installnames(Test *t)
{
    Arena a = t->perm;
    struct { Str title, want; } names[] = {
        {"Omega: The Return\xe2\x84\xa2",          "Omega - The Return"},
        {"Pok\xc3\xa9mon Caf\xc3\xa9 \xc3\x86on",  "Pokemon Cafe AEon"},
        {"Baldur\xe2\x80\x99s Gate \xe2\x80\x93 EE", "Baldur's Gate - EE"},
        {"A/B \\C <D> \"E\" |F| ?G* H.",          "AB C D E F G H"},
        {"  Lots   of   space...  ",              "Lots of space"},
        {"Stra\xc3\x9f" "e \xc2\xae\xc2\xa9",      "Strase"},
        {"CON",                                    "the_slug"},
        {"\xe6\x97\xa5\xe6\x9c\xac",               "the_slug"},
        {"...",                                    "the_slug"},
        {"0123456789012345678901234567890123456789012345678901234567890123456789",
         "0123456789012345678901234567890123456789012345678901234567890123"},
        {"012345678901234567890123456789012345678901234567890123456789abc xyz",
         "012345678901234567890123456789012345678901234567890123456789abc"},
    };
    for (iz i = 0; i < countof(names); i++) {
        expect(t, concat(&a, "installname ", names[i].want),
               installname(&a, names[i].title, "the_slug"), names[i].want);
    }

    expect(t, "setupargs",
        setupargs(&a, "C:/GOG Games/Omega", "english", "C:/Users/me/AppData/Local/magog/logs/x.log"),
        "/SP- /SILENT /SUPPRESSMSGBOXES /NORESTART /NOCLOSEAPPLICATIONS "
        "/DIR=\"C:\\GOG Games\\Omega\" /LANG=english "
        "/LOG=\"C:\\Users\\me\\AppData\\Local\\magog\\logs\\x.log\"");
    expect(t, "setupargs.nolang", setupargs(&a, "D:/G", {}, "D:/l.log"),
        "/SP- /SILENT /SUPPRESSMSGBOXES /NORESTART /NOCLOSEAPPLICATIONS "
        "/DIR=\"D:\\G\" /LOG=\"D:\\l.log\"");
    Str bad[] = {"C:/x\"y", "C:/x/", "C:\\x\\", "C:/x\ny", ""};
    for (iz i = 0; i < countof(bad); i++) {
        expect(t, concat(&a, "innopathok.bad ", istr(&a, i)), istr(&a, innopathok(bad[i])), "0");
    }
    expect(t, "innopathok.good", istr(&a, innopathok("C:/GOG Games/Caf\xc3\xa9 (1)")), "1");
    expect(t, "exitcode.crash", exitcode(&a, -1073740771), "0xc000041d");
    expect(t, "exitcode.small", exitcode(&a, 2), "2");

    expect(t, "installroot.default", installroot(&a, {}), "C:/GOG Games");
    expect(t, "installroot.set", installroot(&a, "D:\\Games\\"), "D:/Games");
    expect(t, "installroot.relative", istr(&a, installroot(&a, "Games").len), "0");
    struct { Str root, want; } roots[] = {
        {"D:/Games",        ""},
        {"",                "the install folder isn't a full path with a drive"},
        {"F:/gog/games",    "the install folder can't hold the library, or be in it"},
        {"F:/",             "the install folder can't hold the library, or be in it"},
        {"C:/Data/magog/x", "the install folder can't hold magog's data folder, or be in it"},
        {"C:/Galaxy",       "the install folder can't hold Galaxy's games folder, or be in it"},
        {"F:/gogs",         ""},
    };
    for (iz i = 0; i < countof(roots); i++) {
        Str why = rootwhy(roots[i].root, "F:/gog", "C:/Data/magog", "C:/Galaxy/Games");
        expect(t, concat(&a, "rootwhy ", roots[i].root), why, roots[i].want);
    }
}

// The library the planner and the task tests share: Omega, with a DLC
// downloaded and one not, an installer extra, a manual and a patch;
// and Psi, whose installer isn't downloaded.
static void tomega(App *app, Arena *a)
{
    Os   *os  = app->os;
    Arena tmp = carve(a, 1<<20);
    fixlisting(app,
        R"({"id":1,"slug":"omega","title":"Omega: The Return\u2122"},)"
        R"({"id":2,"slug":"psi","title":"Psi"})"
    );
    fixdetails(app, 1,
        R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/omega/en1installer0","name":"Omega","version":"2","size":"1 MB"},)"
        R"({"manualUrl":"/downloads/omega/en1installer1","name":"Omega","version":"2","size":"1 MB"},)"
        R"({"manualUrl":"/downloads/omega/en1patch1","name":"Omega patch","version":"2","size":"1 MB"}]}],)"
        R"(["Deutsch",{"windows":[)"
        R"({"manualUrl":"/downloads/omega/de1installer0","name":"Omega","version":"2","size":"1 MB"}]}]],)"
        R"("extras":[{"manualUrl":"/downloads/omega/11","name":"Omega Classic","type":"game add-ons","size":"1 MB"},)"
        R"({"manualUrl":"/downloads/omega/10","name":"Manual","type":"manuals","size":"1 MB"}],)"
        R"("dlcs":[)"
        R"({"title":"Omega Bonus","downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/omega_bonus/en1installer0","name":"Omega Bonus","version":"2","size":"1 MB"}]}]],"extras":[],"dlcs":[]},)"
        R"({"title":"Omega Extra","downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/omega_extra/en1installer0","name":"Omega Extra","version":"2","size":"1 MB"}]}]],"extras":[],"dlcs":[]}]})"
    );
    fixdetails(app, 2,
        R"({"downloads":[["English",{"windows":[)"
        R"({"manualUrl":"/downloads/psi/en1installer0","name":"Psi","version":"2","size":"1 MB"}]}]],)"
        R"("extras":[],"dlcs":[]})"
    );
    struct { Str url, name; i64 n; b32 md5; } files[] = {
        {"/downloads/omega/en1installer0",       "setup_omega.exe",       100, 1},
        {"/downloads/omega/en1installer1",       "setup_omega-1.bin",     200, 1},
        {"/downloads/omega/en1patch1",           "patch_omega.exe",         9, 0},
        {"/downloads/omega/de1installer0",       "setup_omega_de.exe",    100, 0},
        {"/downloads/omega/11",                  "omega_classic.exe",      30, 1},
        {"/downloads/omega/10",                  "omega_manual.pdf",        5, 0},
        {"/downloads/omega_bonus/en1installer0", "setup_omega_bonus.exe",  20, 1},
        {"/downloads/omega_extra/en1installer0", "setup_omega_extra.exe",  25, 0},
        {"/downloads/psi/en1installer0",         "setup_psi.exe",          40, 0},
    };
    for (iz i = 0; i < countof(files); i++) {
        Str  ver = startswith(files[i].url, "/downloads/omega/1") ? Str{} : Str{"2"};
        Str  sum = md5hex(&tmp, md5(nbytes(&tmp, files[i].n)));
        if (files[i].md5) {
            fixxml(app, tmp, files[i].url, ver, "1 MB", files[i].name, files[i].n,
                   sum, "2024-01-02 03:04:05");
        } else {
            fixfile(app, tmp, files[i].url, ver, "1 MB", files[i].name, files[i].n);
        }
        // All but the German installer, the other DLC and Psi's
        if (files[i].name!="setup_omega_de.exe" && files[i].name!="setup_omega_extra.exe" &&
                files[i].name!="setup_psi.exe") {
            vput(os, concat(&tmp, "/lib/omega/", files[i].name), nbytes(&tmp, files[i].n));
        }
    }
}

// A plan as one line: its refusal, or its steps (kind, title, folder,
// /LANG, status) and notes.
static Str tplanstr(Arena *a, InstallPlan *p)
{
    if (p->refuse.len) {
        return concat(a, "refused: ", p->refuse);
    }
    Buf b(a);
    for (iz i = 0; i < p->steps.len; i++) {
        InstallStep *s = p->steps.data + i;
        Str kinds[] = {"game", "dlc", "extra"};
        print(&b, i ? Str{"; "} : Str{});
        print(&b, kinds[s->kind]);
        print(&b, " ");
        print(&b, s->title);
        print(&b, " > ");
        print(&b, s->dir);
        print(&b, s->inno.len ? concat(a, " /LANG=", s->inno) : Str{});
        print(&b, " ");
        print(&b, (i64)s->nparts);
        print(&b, "p ");
        print(&b, s->bytes);
        print(&b, "b");
    }
    for (iz i = 0; i < p->notes.len; i++) {
        print(&b, " | ");
        print(&b, p->notes[i]);
    }
    return finish(&b);
}

// The set of a library file, by its name.
static i32 tsetof(Library *lib, Str filename)
{
    for (iz i = 0; i < lib->files.len; i++) {
        if (lib->files[i].filename == filename) {
            return lib->files[i].set;
        }
    }
    return -1;
}

static void test_planinstall(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    tomega(app, &a);
    Library    lib  = fixbuild(app, &a);
    Filter     none = {};
    Arena      tmp  = carve(&a, 1<<20);
    Scan       s    = scanfolder(os, &a, tmp, &lib, &none, "/lib");
    ViewFilter flt  = defaultfilter(&a);
    Installs   ins  = {};
    Marks      mk   = {};
    mk.inst = &ins;
    View v = computeview(&a, &lib, &s, &flt, &mk);

    InstallAsk ask = {};
    ask.game    = 0;
    ask.set     = -1;
    ask.root    = "C:/Temp/GOG Games";
    ask.datadir = "C:/Data/magog";
    ask.tempdir = "C:/Temp";
    InstallPlan p = planinstall(&a, &v, &ask);
    expect(t, "plan.game", tplanstr(&a, &p),
        "game Omega: The Return\xe2\x84\xa2 > C:/Temp/GOG Games/Omega - The Return /LANG=english 2p 300b; "
        "dlc Omega Bonus > C:/Temp/GOG Games/Omega - The Return /LANG=english 1p 20b"
        " | 1 DLC isn't downloaded, and won't be installed.");
    expect(t, "plan.game.target", p.target, "C:/Temp/GOG Games/Omega - The Return");
    expect(t, "plan.game.exe", p.steps[0].exe, "/lib/omega/setup_omega.exe");

    // German preferred, but not downloaded: English
    Str de[] = {"Deutsch"};
    ask.langs = {de, 1, 1};
    p = planinstall(&a, &v, &ask);
    expect(t, "plan.game.lang", p.steps[0].lang, "English");
    ask.langs = {};

    // Psi: nothing downloaded
    ask.game = 1;
    p = planinstall(&a, &v, &ask);
    expect(t, "plan.notdownloaded", tplanstr(&a, &p),
           "refused: no Windows installer of it is wholly downloaded");
    ask.game = 0;

    // One set by itself
    struct { Str file, want; } sets[] = {
        {"omega_classic.exe",
         "extra Omega Classic > C:/Temp/GOG Games/Omega Classic 1p 30b"
         " | An extra runs only if it's an Inno Setup installer, and what it registers is found afterwards."},
        {"omega_manual.pdf",      "refused: it isn't an installer"},
        {"patch_omega.exe",       "refused: magog doesn't install patches: install the game's current installer"},
        {"setup_omega_de.exe",    "refused: it isn't wholly downloaded"},
        {"setup_omega.exe",
         "game Omega: The Return\xe2\x84\xa2 > C:/Temp/GOG Games/Omega - The Return /LANG=english 2p 300b"},
        {"setup_omega_bonus.exe", "refused: Omega: The Return\xe2\x84\xa2 isn't installed"},
    };
    for (iz i = 0; i < countof(sets); i++) {
        ask.set = tsetof(&lib, sets[i].file);
        p = planinstall(&a, &v, &ask);
        expect(t, concat(&a, "plan.set ", sets[i].file), tplanstr(&a, &p), sets[i].want);
    }
    ask.set = -1;

    // Where it goes
    ask.root = "Games";
    p = planinstall(&a, &v, &ask);
    expect(t, "plan.root.relative", tplanstr(&a, &p),
           "refused: the install folder isn't a full path with a drive");
    #if MAGOG_DEVGUARD
    ask.root = "D:/Games";
    p = planinstall(&a, &v, &ask);
    expect(t, "plan.root.guard", tplanstr(&a, &p),
           "refused: a development build installs only under C:\\Temp");
    #endif
    ask.root = "C:/Temp/GOG Games";

    // Registered already: offline, Galaxy's, Galaxy's leftover, gone
    struct { i32 kind; b32 present; Str want; } regs[] = {
        {INST_OFFLINE, 1, "refused: it's already installed in C:\\Temp\\GOG Games\\Om"},
        {INST_GALAXY,  1, "refused: Galaxy installed it: magog only plays it"},
        {INST_GALAXY,  0, "refused: Galaxy still registers it, though its folder is gone; "
                          "uninstall it in Galaxy first"},
        {INST_OFFLINE, 0, "game Omega"},
    };
    for (iz i = 0; i < countof(regs); i++) {
        Install in = {};
        in.id      = 1;
        in.kind    = regs[i].kind;
        in.present = regs[i].present;
        in.path    = "C:/Temp/GOG Games/Om";
        in.ver     = "1";
        ins.list   = {&in, 1, 1};
        p = planinstall(&a, &v, &ask);
        Str got = tplanstr(&a, &p);
        got = takehead(got, got.len<regs[i].want.len ? got.len : regs[i].want.len);
        expect(t, concat(&a, "plan.registered ", istr(&a, i)), got, regs[i].want);
    }
    expect(t, "plan.registered.gone", p.notes[0],
           "Its registration, whose folder is gone, is replaced.");

    // A DLC into its installed game's folder
    Install in = {};
    in.id      = 1;
    in.kind    = INST_OFFLINE;
    in.present = 1;
    in.path    = "C:/Temp/Elsewhere/Omega";
    ins.list   = {&in, 1, 1};
    ask.set = tsetof(&lib, "setup_omega_bonus.exe");
    p = planinstall(&a, &v, &ask);
    expect(t, "plan.dlc", tplanstr(&a, &p),
           "dlc Omega Bonus > C:/Temp/Elsewhere/Omega /LANG=english 1p 20b");
    // Its own copy: the installs snapshot is released after the run
    expect(t, "plan.dlc.copied", istr(&a, p.target.data!=in.path.data &&
                                          p.steps[0].dir.data!=in.path.data), "1");
    in.kind = INST_GALAXY;
    p = planinstall(&a, &v, &ask);
    expect(t, "plan.dlc.galaxy", tplanstr(&a, &p),
           "refused: Omega: The Return\xe2\x84\xa2 was installed by Galaxy: install its DLC there");
}

static void test_planuninstall(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    tomega(app, &a);
    Library    lib  = fixbuild(app, &a);
    Filter     none = {};
    Arena      tmp  = carve(&a, 1<<20);
    Scan       s    = scanfolder(os, &a, tmp, &lib, &none, "/lib");
    ViewFilter flt  = defaultfilter(&a);
    Installs   ins  = {};
    Marks      mk   = {};
    mk.inst = &ins;
    View v = computeview(&a, &lib, &s, &flt, &mk);

    InstallAsk ask = {};
    ask.mode    = PLAN_UNINSTALL;
    ask.game    = 0;
    ask.set     = -1;
    ask.datadir = "C:/Data/magog";
    ask.tempdir = "C:/Temp";
    InstallPlan p = planuninstall(&a, &v, &ask);
    expect(t, "unplan.none", tplanstr(&a, &p),
           "refused: Omega: The Return\xe2\x84\xa2 isn't installed");

    // The game and two DLC, by id, their uninstallers out of that order
    Install list[3] = {};
    Str     dir     = "C:/Temp/GOG Games/Om";
    for (i32 i = 0; i < 3; i++) {
        list[i].id      = i ? 2000+i : 1;
        list[i].base    = i ? 1 : 0;
        list[i].kind    = INST_OFFLINE;
        list[i].present = 1;
        list[i].path    = dir;
        list[i].ver     = "2";
        list[i].size    = 1024;
        list[i].unnum   = i==1 ? 2 : i==2 ? 1 : 0;
        list[i].uninst  = concat(&a, dir, i==1 ? Str("/unins002.exe")
                                        : i==2 ? Str("/unins001.exe") : Str("/unins000.exe"));
    }
    list[0].name = "Omega: The Return";
    list[1].name = "Omega Bonus";
    list[2].name = "Omega Extra";
    ins.list = {list, 3, 3};
    p = planuninstall(&a, &v, &ask);
    expect(t, "unplan.all", tplanstr(&a, &p),
        "dlc Omega Bonus > C:/Temp/GOG Games/Om 0p 1024b; "
        "dlc Omega Extra > C:/Temp/GOG Games/Om 0p 1024b; "
        "game Omega: The Return\xe2\x84\xa2 > C:/Temp/GOG Games/Om 0p 1024b"
        " | GOG's uninstaller asks whether to keep saved games. Yes keeps the folder, "
        "with the saves and every file it didn't install; No deletes the whole folder."
        " | A DLC's uninstaller may ask too: answer Yes there, or it deletes the folder "
        "before the game's own uninstaller runs, which leaves the game registered.");
    expect(t, "unplan.exe", p.steps[0].exe, "C:/Temp/GOG Games/Om/unins002.exe");
    expect(t, "unplan.regid", istr(&a, p.steps[0].regid), "2001");
    expect(t, "unplan.copied", istr(&a, p.target.data!=dir.data &&
                                        p.steps[2].exe.data!=list[0].uninst.data), "1");
    expect(t, "unplan.nowarn", p.warn, {});

    // Saves inside the folder
    list[0].saves = "C:/Temp/GOG Games/Om/saves";
    p = planuninstall(&a, &v, &ask);
    expect(t, "unplan.saves", p.warn,
           "Its saved games are in C:\\Temp\\GOG Games\\Om\\saves, inside that folder: "
           "answer Yes to keep them.");
    list[0].saves = {};

    // Refused
    struct { i32 which; Str path; i32 kind; b32 present; b32 uninst; Str want; } bad[] = {
        {0, dir, INST_GALAXY, 1, 1,
         "refused: Omega: The Return\xe2\x84\xa2 was installed by Galaxy: uninstall it there"},
        {0, dir, INST_OFFLINE, 0, 1,
         "refused: Omega: The Return\xe2\x84\xa2's folder is gone, and its uninstaller with it"},
        {0, dir, INST_OFFLINE, 1, 0,
         "refused: Omega: The Return\xe2\x84\xa2 has no uninstaller its registration and "
         "Inno Setup's agree on"},
        {2, dir, INST_OFFLINE, 1, 0,
         "refused: its DLC Omega Extra has no uninstaller its registration and "
         "Inno Setup's agree on"},
        {0, "C:/", INST_OFFLINE, 1, 1, "refused: its folder is a drive's root"},
        {0, "C:/Data/magog/Om", INST_OFFLINE, 1, 1,
         "refused: its folder holds, or is in, the library or the data folder"},
        {0, "C:/Data", INST_OFFLINE, 1, 1,
         "refused: its folder holds, or is in, the library or the data folder"},
        #if MAGOG_DEVGUARD
        {0, "D:/Games/Om", INST_OFFLINE, 1, 1,
         "refused: a development build uninstalls only under C:\\Temp"},
        #endif
    };
    for (iz i = 0; i < countof(bad); i++) {
        Install keep[3];
        for (i32 k = 0; k < 3; k++) {
            keep[k] = list[k];
            list[k].path = bad[i].path;  // DLC live in the game's folder
        }
        Install *in  = list + bad[i].which;
        in->kind    = bad[i].kind;
        in->present = bad[i].present;
        in->uninst  = bad[i].uninst ? in->uninst : Str{};
        p = planuninstall(&a, &v, &ask);
        expect(t, concat(&a, "unplan.refused ", istr(&a, i)), tplanstr(&a, &p), bad[i].want);
        for (i32 k = 0; k < 3; k++) {
            list[k] = keep[k];
        }
    }

    // A DLC registered elsewhere, or sharing an uninstaller
    list[1].path = "C:/Temp/GOG Games/Old Om";
    p = planuninstall(&a, &v, &ask);
    expect(t, "unplan.dlcelsewhere", tplanstr(&a, &p),
           "refused: its DLC Omega Bonus is registered in another folder");
    list[1].path = dir;
    Str own = list[2].uninst;
    list[2].uninst = "C:/Temp/GOG Games/OM/UNINS000.EXE";
    p = planuninstall(&a, &v, &ask);
    expect(t, "unplan.dlcshared", tplanstr(&a, &p),
           "refused: its DLC Omega Extra shares an uninstaller with another registration");
    list[2].uninst = own;

    // The install folder, or Galaxy's, inside it
    ask.root = "C:/Temp/GOG Games/Om/Games";
    p = planuninstall(&a, &v, &ask);
    expect(t, "unplan.root", tplanstr(&a, &p),
           "refused: its folder holds the install folder, where every game goes");
    ask.root = "C:/Temp/GOG Games/Om";
    p = planuninstall(&a, &v, &ask);
    expect(t, "unplan.rootitself", tplanstr(&a, &p),
           "refused: its folder holds the install folder, where every game goes");
    ask.root = "C:/Temp/GOG Games";
    p = planuninstall(&a, &v, &ask);
    expect(t, "unplan.rootabove", istr(&a, p.refuse.len), "0");
    ins.galaxy = "C:/Temp/GOG Games/Om/Galaxy/Games";
    p = planuninstall(&a, &v, &ask);
    expect(t, "unplan.galaxy", tplanstr(&a, &p),
           "refused: its folder holds Galaxy's games folder");
    ins.galaxy = {};

    // Another game installed inside it, present or not
    Install more[4] = {list[0], list[1], list[2], {}};
    more[3].id      = 3000;
    more[3].name    = "Nested";
    more[3].kind    = INST_OFFLINE;
    more[3].path    = "C:/Temp/GOG Games/Om/Nested";
    ins.list = {more, 4, 4};
    p = planuninstall(&a, &v, &ask);
    expect(t, "unplan.nestedgone", istr(&a, p.refuse.len), "0");
    more[3].present = 1;
    p = planuninstall(&a, &v, &ask);
    expect(t, "unplan.nested", tplanstr(&a, &p),
           "refused: its folder holds another game, Nested, installed there");
    more[3].path = "C:/Temp/GOG Games/Omega";  // a prefix, not inside
    p = planuninstall(&a, &v, &ask);
    expect(t, "unplan.sibling", istr(&a, p.refuse.len), "0");
    ins.list = {list, 3, 3};
}

// Plays the installers: each registers as GOG's would.
struct TiHook {
    App *app;
    i32  registers;  // spawns that register, from the first
};

static void tihook(Os *os, i32 event, iz n)
{
    TiHook *h = (TiHook *)os->hookctx;
    if (event!=HOOK_SPAWN || n>=h->registers) {
        return;
    }
    Arena a   = carve(&os->mem, 1<<12);  // apart: the registry keeps its own
    Str   dir = "C:\\Temp\\GOG Games\\Omega - The Return";
    vmkdir(os, "C:/Temp/GOG Games/Omega - The Return");
    if (n == 0) {
        treg(os, a, "1", "path", dir);
        treg(os, a, "1", "gameName", "Omega: The Return");
        treg(os, a, "1", "ver", "2");
        treg(os, a, "1", "INSTALLDATE", "2026-12-03 10:00:00");
    } else {
        treg(os, a, "2001", "path", dir);
        treg(os, a, "2001", "gameName", "Omega Bonus");
        treg(os, a, "2001", "ver", "2");
        treg(os, a, "2001", "dependsOn", "1");
    }
}

// Plays an older GOG setup: run unattended (/SILENT) it stops at its
// license page and logs so where its /LOG says; with its window it
// registers, as tihook's do.
static void tstophook(Os *os, i32 event, iz)
{
    if (event != HOOK_SPAWN) {
        return;
    }
    Arena a    = carve(&os->mem, 1<<12);
    Str   line = {os->spawnlog.data, os->spawnlog.len};
    iz    i    = line.len - 1;  // the last line's start
    for (; i>0 && line[i-1]!='\n'; i--) {}
    Cut   at   = cut(cuthead(line, i), '|');
    Str   args = cut(at.tail, '|').head;
    if (find(args, "/SILENT") < 0) {
        Str dir = "C:\\Temp\\GOG Games\\Omega - The Return";
        Str id  = find(at.head, "bonus")>=0 ? Str("2001") : Str("1");
        treg(os, a, id, "path", dir);
        treg(os, a, id, "gameName", id=="1" ? Str("Omega: The Return") : Str("Omega Bonus"));
        treg(os, a, id, "ver", "2");
        treg(os, a, id, "INSTALLDATE", "2026-12-03 11:00:00");
        if (id == "2001") {
            treg(os, a, id, "dependsOn", "1");
        }
        return;
    }
    iz j = find(args, "/LOG=\"");
    if (j < 0) {
        return;
    }
    Str log = clone(&a, cut(cuthead(args, j+6), '"').head);
    for (iz k = 0; k < log.len; k++) {
        log[k] = log[k]=='\\' ? '/' : log[k];
    }
    vput(os, log, "Current Page: Welcome\r\n"
                  "Failed to proceed to next wizard page; aborting.\r\n");
}

static Str tsteps(Arena *a, InstallTask *t)
{
    Buf b(a);
    for (iz i = 0; i < t->plan.steps.len; i++) {
        InstallStep *s = t->plan.steps.data + i;
        print(&b, i ? Str{"; "} : Str{});
        print(&b, stepword(s->status));
        if (s->note.len) {
            print(&b, " (");
            print(&b, s->note);
            print(&b, ")");
        }
    }
    return finish(&b);
}

static InstallTask *tistart(Arena *a, Engine *e, Fs *fs, Snapshot *lib, b32 busy,
                            b32 window = 0)
{
    ViewFilter flt = defaultfilter(a);
    Marks      mk  = {};
    mk.verified = loadverified(e->app, a);  // as the window and the CLI have them
    InstallAsk ask = {};
    ask.set     = -1;
    ask.root    = "C:/Temp/GOG Games";
    ask.datadir = e->app->datadir;
    ask.tempdir = "C:/Temp";
    ask.window  = window;
    InstallTask *t = startinstall(e, a, fs, {}, &flt, &mk, lib, ask, busy, 1);
    t->canlog = 1;
    while (t->stage<IN_READY && enginepump(e, 0)) {
        installstep(t);
    }
    return t;
}

static void tirun(Engine *e, InstallTask *t)
{
    installgo(t);
    while (t->stage != IN_DONE) {
        installstep(t);
        if (t->stage != IN_DONE) {
            enginepump(e, 0);
        }
    }
}

static void test_installtask(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    tomega(app, &a);
    Fs  *fs = fixfs(app, &a);
    i32  counts[POOL_COUNT] = {};
    counts[POOL_DISK] = 1;
    counts[POOL_AUX]  = 1;
    counts[POOL_BULK] = 1;
    counts[POOL_PROC] = 1;
    Engine *e = newengine(app, counts, 0);
    JobSpec lj = {};
    lj.kind = JOB_LIBRARY;
    lj.n[0] = I64MAX;
    Snapshot *lib = runone(e, &a, POOL_AUX, lj).snap;

    // The parts are verified first, and recorded
    InstallTask *it = tistart(&a, e, fs, lib, 0);
    expect(t, "installtask.ready", istr(&a, it->stage), istr(&a, IN_READY));
    expect(t, "installtask.plan", tplanstr(&a, &it->plan),
        "game Omega: The Return\xe2\x84\xa2 > C:/Temp/GOG Games/Omega - The Return /LANG=english 2p 300b; "
        "dlc Omega Bonus > C:/Temp/GOG Games/Omega - The Return /LANG=english 1p 20b"
        " | 1 DLC isn't downloaded, and won't be installed.");
    expect(t, "installtask.verified", istr(&a, it->nunverified), "3");
    Str vlog = os_read(os, &a, "/data/verify.log", 1<<20);
    expect(t, "installtask.records", istr(&a, vlog.len>0 && find(vlog, "setup_omega_bonus.exe")>0), "1");

    // Both run, and both register
    TiHook h = {};
    h.app       = app;
    h.registers = 2;
    os->hook    = tihook;
    os->hookctx = &h;
    os->spawncode[0] = -1073740771;  // the crash after a good install
    tirun(e, it);
    expect(t, "installtask.done", tsteps(&a, it), "installed; installed");
    expect(t, "installtask.regid", istr(&a, it->plan.steps[1].regid), "2001");
    Str spawns = vspawns(os);
    expect(t, "installtask.spawn0", cut(spawns, '|').head, "/lib/omega/setup_omega.exe");
    Str want = "|/SP- /SILENT /SUPPRESSMSGBOXES /NORESTART /NOCLOSEAPPLICATIONS "
               "/DIR=\"C:\\Temp\\GOG Games\\Omega - The Return\" /LANG=english /LOG=\"\\data\\logs\\omega-";
    expect(t, "installtask.args0", istr(&a, find(spawns, want)), "26");
    expect(t, "installtask.target", istr(&a, find(spawns, ".log\"|C:/Temp|C:/Temp/GOG Games/Omega - The Return\n")>0), "1");
    expect(t, "installtask.logs", istr(&a, os_stat(os, a, "/data/logs").isdir), "1");

    // Now installed: refused
    InstallTask *again = tistart(&a, e, fs, lib, 0);
    expect(t, "installtask.again", again->plan.refuse,
           "it's already installed in C:\\Temp\\GOG Games\\Omega - The Return");
    installcancel(again);

    // Gone again, but the folder isn't empty; and the queue busy
    vregdel(os, "SOFTWARE\\GOG.com\\Games\\1");
    vregdel(os, "SOFTWARE\\GOG.com\\Games\\2001");
    vput(os, "C:/Temp/GOG Games/Omega - The Return/save.dat", "x");
    again = tistart(&a, e, fs, lib, 0);
    expect(t, "installtask.notempty", again->plan.refuse,
           "C:\\Temp\\GOG Games\\Omega - The Return is already there, and not empty");
    installcancel(again);
    again = tistart(&a, e, fs, lib, 1);
    expect(t, "installtask.busy", again->plan.refuse,
           "the queue has unfinished downloads of this game");
    installcancel(again);

    // Declined: the DLC is skipped; and verified already, nothing again
    Str save = "C:/Temp/GOG Games/Omega - The Return/save.dat";
    os_remove(os, a, save, os_fileid(os, a, save));
    h.registers = 0;
    os->spawncode[2] = 2;
    InstallTask *no = tistart(&a, e, fs, lib, 0);
    expect(t, "installtask.noverify", istr(&a, no->nunverified), "0");
    tirun(e, no);
    expect(t, "installtask.declined", tsteps(&a, no),
           "cancelled (cancelled, or consent declined); skipped");

    // An older setup stops at its license page, unattended: each goes
    // again at once with its window (no /SILENT), into a log of its own
    vspawns(os);
    os->hook    = tstophook;
    os->hookctx = 0;
    os->spawncode[3] = 1;  // the game's, stopped
    os->spawncode[5] = 1;  // the DLC's
    InstallTask *st = tistart(&a, e, fs, lib, 0);
    tirun(e, st);
    expect(t, "installtask.window", tsteps(&a, st), "installed; installed");
    expect(t, "installtask.window.spawns", istr(&a, os->spawns), "7");
    Str sp = vspawns(os);
    expect(t, "installtask.window.args", istr(&a, find(sp,
           "|/SP- /NORESTART /NOCLOSEAPPLICATIONS /DIR=\"C:\\Temp\\GOG Games\\Omega")>0), "1");
    expect(t, "installtask.window.log", istr(&a, endswith(st->plan.steps[0].log, "-1-window.log") &&
           st->plan.steps[1].window), "1");

    // Asked with its window: no /SILENT from the start, so nothing stops
    vregdel(os, "SOFTWARE\\GOG.com\\Games\\1");
    vregdel(os, "SOFTWARE\\GOG.com\\Games\\2001");
    InstallTask *wt = tistart(&a, e, fs, lib, 0, 1);
    expect(t, "installtask.window.note", istr(&a, find(tplanstr(&a, &wt->plan),
           "Each installer shows its window")>0), "1");
    tirun(e, wt);
    expect(t, "installtask.windowed", tsteps(&a, wt), "installed; installed");
    sp = vspawns(os);
    expect(t, "installtask.windowed.spawns", istr(&a, os->spawns), "9");
    expect(t, "installtask.windowed.silent", istr(&a, find(sp, "/SILENT")), "-1");
    vregdel(os, "SOFTWARE\\GOG.com\\Games\\1");
    vregdel(os, "SOFTWARE\\GOG.com\\Games\\2001");
    os->hook    = tihook;
    os->hookctx = &h;

    // Cancelled while verifying: it ends at once, without a failure
    Str vpath = "/data/verify.log";
    os_remove(os, a, vpath, os_fileid(os, a, vpath));
    ViewFilter flt = defaultfilter(&a);
    Marks      mk  = {};
    mk.verified = loadverified(app, &a);
    InstallAsk ask = {};
    ask.set     = -1;
    ask.root    = "C:/Temp/GOG Games";
    ask.datadir = app->datadir;
    ask.tempdir = "C:/Temp";
    InstallTask *vc = startinstall(e, &a, fs, {}, &flt, &mk, lib, ask, 0, 1);
    while (vc->stage<IN_VERIFY && enginepump(e, 0)) {
        installstep(vc);
    }
    expect(t, "installtask.verifying", istr(&a, vc->stage), istr(&a, IN_VERIFY));
    installcancel(vc);
    while (vc->stage!=IN_DONE && enginepump(e, 0)) {
        installstep(vc);
    }
    expect(t, "installtask.vcancel", istr(&a, vc->stage), istr(&a, IN_DONE));
    expect(t, "installtask.vcancel.fail", vc->fail, {});
    expect(t, "installtask.vcancel.left", istr(&a, vc->nextv), "0");

    // Skipped while verifying: on to the plan, which says so
    InstallTask *vs = startinstall(e, &a, fs, {}, &flt, &mk, lib, ask, 0, 1);
    while (vs->stage<IN_VERIFY && enginepump(e, 0)) {
        installstep(vs);
    }
    expect(t, "installtask.vskip.verifying", istr(&a, vs->stage), istr(&a, IN_VERIFY));
    installskipverify(vs);
    while (vs->stage<IN_READY && enginepump(e, 0)) {
        installstep(vs);
    }
    expect(t, "installtask.vskip", istr(&a, vs->stage), istr(&a, IN_READY));
    expect(t, "installtask.vskip.refuse", vs->plan.refuse, {});
    expect(t, "installtask.vskip.note", istr(&a, find(tplanstr(&a, &vs->plan),
           " verified against GOG's checksums: skipped.")>0), "1");
    installcancel(vs);

    os->hook = 0;
    release(lib);
    enginequit(e);
    expect(t, "installtask.regions", istr(&a, app->regions), "0");
}

// Omega installed with its Bonus DLC, as GOG's installers leave them.
static void tomegainstalled(Os *os, Arena a)
{
    Str dir = "C:\\Temp\\GOG Games\\Omega - The Return";
    vmkdir(os, "C:/Temp/GOG Games/Omega - The Return");
    struct { Str id, base, name, unins; } regs[] = {
        {"1",    {},  "Omega: The Return", "unins000.exe"},
        {"2001", "1", "Omega Bonus",       "unins001.exe"},
    };
    for (iz i = 0; i < countof(regs); i++) {
        Str exe = concat(&a, concat(&a, dir, "\\"), regs[i].unins);
        treg(os, a, regs[i].id, "path", dir);
        treg(os, a, regs[i].id, "gameName", regs[i].name);
        treg(os, a, regs[i].id, "ver", "2");
        treg(os, a, regs[i].id, "uninstallCommand", exe);
        if (regs[i].base.len) {
            treg(os, a, regs[i].id, "dependsOn", regs[i].base);
        }
        tinno(os, a, regs[i].id, exe, 1);
        vput(os, concat(&a, "C:/Temp/GOG Games/Omega - The Return/", regs[i].unins), "x");
    }
}

// Plays the uninstallers: spawn N removes the registration gone[N].
struct TuHook {
    Str gone[12];
    Str drop[12];  // a file it deletes, as No to "keep saved games?"
};

static void tuhook(Os *os, i32 event, iz n)
{
    TuHook *h = (TuHook *)os->hookctx;
    if (event!=HOOK_SPAWN || n>=countof(h->gone)) {
        return;
    }
    VFile *f = h->drop[n].len ? vfind(os, h->drop[n], 0) : 0;
    if (f) {
        vunlink(os, f);
    }
    if (!h->gone[n].len) {
        return;
    }
    Arena a = carve(&os->mem, 1<<12);  // apart: the registry keeps its own
    vregdel(os, concat(&a, "SOFTWARE\\GOG.com\\Games\\", h->gone[n]));
    vregdel(os, concat(&a, concat(&a,
        "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\", h->gone[n]), "_is1"));
}

static InstallTask *tustart(Arena *a, Engine *e, Fs *fs, Snapshot *lib, Slice<Str> keep = {},
                            u8 mode = PLAN_UNINSTALL)
{
    ViewFilter flt = defaultfilter(a);
    Marks      mk  = {};
    InstallAsk ask = {};
    ask.mode    = mode;
    ask.set     = -1;
    ask.root    = "C:/Temp/GOG Games";
    ask.datadir = e->app->datadir;
    ask.tempdir = "C:/Temp";
    ask.keep    = keep;
    InstallTask *t = startinstall(e, a, fs, {}, &flt, &mk, lib, ask, 0, 1);
    t->canlog = 1;
    while (t->stage<IN_READY && enginepump(e, 0)) {
        installstep(t);
    }
    return t;
}

static Str tunsteps(Arena *a, InstallTask *t)
{
    Buf b(a);
    for (iz i = 0; i < t->plan.steps.len; i++) {
        InstallStep *s = t->plan.steps.data + i;
        print(&b, i ? Str{"; "} : Str{});
        print(&b, stepword(s->status, t->plan.mode));
        if (s->note.len) {
            print(&b, " (");
            print(&b, s->note);
            print(&b, ")");
        }
    }
    return finish(&b);
}

static void test_uninstalltask(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    tomega(app, &a);
    Fs  *fs = fixfs(app, &a);
    i32  counts[POOL_COUNT] = {};
    counts[POOL_DISK] = 1;
    counts[POOL_AUX]  = 1;
    counts[POOL_BULK] = 1;
    counts[POOL_PROC] = 1;
    Engine *e = newengine(app, counts, 0);
    JobSpec lj = {};
    lj.kind = JOB_LIBRARY;
    lj.n[0] = I64MAX;
    Snapshot *lib = runone(e, &a, POOL_AUX, lj).snap;
    TuHook h = {};
    os->hook    = tuhook;
    os->hookctx = &h;

    // Not installed
    InstallTask *it = tustart(&a, e, fs, lib);
    expect(t, "untask.none", it->plan.refuse, "Omega: The Return\xe2\x84\xa2 isn't installed");
    installcancel(it);

    // Both go, the DLC first; the folder stays behind
    tomegainstalled(os, a);
    h.gone[0] = "2001";
    h.gone[1] = "1";
    it = tustart(&a, e, fs, lib);
    expect(t, "untask.ready", istr(&a, it->stage), istr(&a, IN_READY));
    expect(t, "untask.refuse", it->plan.refuse, {});
    expect(t, "untask.verify", istr(&a, it->nunverified), "0");
    tirun(e, it);
    expect(t, "untask.done", tunsteps(&a, it),
           "uninstalled; uninstalled (its folder stays, with what the uninstaller kept)");
    expect(t, "untask.left", it->plan.left, "C:/Temp/GOG Games/Omega - The Return");
    Str spawns = vspawns(os);
    expect(t, "untask.spawn0", cut(spawns, '|').head,
           "C:/Temp/GOG Games/Omega - The Return/unins001.exe");
    Str want = "|/SILENT /SUPPRESSMSGBOXES /NORESTART /LOG=\"\\data\\logs\\omega-uninstall-";
    expect(t, "untask.args0", istr(&a, find(spawns, want)>0), "1");
    expect(t, "untask.target", istr(&a, find(spawns, ".log\"|C:/Temp|C:/Temp/GOG Games/Omega - The Return\n")>0), "1");

    // Declined: the game's skipped
    tomegainstalled(os, a);
    h.gone[2] = {};
    os->spawncode[2] = 2;
    it = tustart(&a, e, fs, lib);
    tirun(e, it);
    expect(t, "untask.declined", tunsteps(&a, it),
           "cancelled (cancelled, or consent declined); skipped");
    expect(t, "untask.declined.left", it->plan.left, {});

    // Ran, yet still registered
    InstallTask *again = tustart(&a, e, fs, lib);
    tirun(e, again);
    expect(t, "untask.failed", tunsteps(&a, again),
           "FAILED (still registered; the uninstaller exited with 0); skipped");

    // Gone, but only if the registrations could be read afterwards
    h.gone[4]   = "2001";
    h.gone[5]   = "1";
    os->regfail = 1;
    it = tustart(&a, e, fs, lib);
    tirun(e, it);
    expect(t, "untask.unread", tunsteps(&a, it),
           "uninstalled; FAILED (it ran, but the registrations couldn't be read "
           "afterwards; the uninstaller exited with 0)");
    os->regfail = 0;

    // The DLC's uninstaller took the folder: the game's can't run
    tomegainstalled(os, a);
    h.gone[6] = "2001";
    h.drop[6] = "C:/Temp/GOG Games/Omega - The Return/unins000.exe";
    it = tustart(&a, e, fs, lib);
    tirun(e, it);
    expect(t, "untask.dlctook", tunsteps(&a, it),
           "uninstalled; FAILED (its folder or its uninstaller is gone, maybe deleted "
           "by the uninstaller before it; its registration stays)");
    expect(t, "untask.dlctook.spawns", istr(&a, os->spawns), "7");

    // Something changed while the plan waited: nothing runs
    tomegainstalled(os, a);
    it = tustart(&a, e, fs, lib);
    expect(t, "untask.stale.ready", it->plan.refuse, {});
    vmkdir(os, "C:/Temp/GOG Games/Omega - The Return/Nested");
    treg(os, a, "3000", "path", "C:/Temp/GOG Games/Omega - The Return/Nested");
    treg(os, a, "3000", "gameName", "Nested");
    tirun(e, it);
    expect(t, "untask.stale", tunsteps(&a, it),
           "FAILED (its folder holds another game, Nested, installed there); skipped");
    expect(t, "untask.stale.spawns", istr(&a, os->spawns), "7");
    vregdel(os, "SOFTWARE\\GOG.com\\Games\\3000");

    // Windows' own folders, and other libraries
    vsetenv(os, "USERPROFILE", "C:/Temp/GOG Games");
    it = tustart(&a, e, fs, lib);
    expect(t, "untask.profile", it->plan.refuse,
           "its folder is one of C:\\Temp\\GOG Games's own");
    installcancel(it);
    vsetenv(os, "USERPROFILE", "");
    vsetenv(os, "ProgramFiles", "C:/Temp/GOG Games/Omega - The Return");
    it = tustart(&a, e, fs, lib);
    expect(t, "untask.progfiles", it->plan.refuse,
           "its folder holds C:\\Temp\\GOG Games\\Omega - The Return");
    installcancel(it);
    vsetenv(os, "ProgramFiles", "");
    Str libs[] = {"D:/Other", "c:/temp/gog games/omega - the return/old/gog"};
    it = tustart(&a, e, fs, lib, {libs, 2, 2});
    expect(t, "untask.otherlib", it->plan.refuse,
           "its folder holds, or is in, c:\\temp\\gog games\\omega - the return\\old\\gog");
    installcancel(it);
    Str unc[] = {"\\\\nas\\share\\gog"};
    it = tustart(&a, e, fs, lib, {unc, 1, 1});
    expect(t, "untask.unc", it->plan.refuse,
           "it can't tell whether its folder holds \\\\nas\\share\\gog, not a drive's path");
    installcancel(it);

    os->hook = 0;
    release(lib);
    enginequit(e);
    expect(t, "untask.regions", istr(&a, app->regions), "0");
}

static void test_planupgrade(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    tomega(app, &a);
    Library    lib  = fixbuild(app, &a);
    Filter     none = {};
    Arena      tmp  = carve(&a, 1<<20);
    Scan       s    = scanfolder(os, &a, tmp, &lib, &none, "/lib");
    ViewFilter flt  = defaultfilter(&a);
    Installs   ins  = {};
    ins.ok = 1;
    Marks      mk   = {};
    mk.inst = &ins;

    InstallAsk ask = {};
    ask.mode    = PLAN_UPGRADE;
    ask.game    = 0;
    ask.set     = -1;
    ask.root    = "C:/Temp/GOG Games";
    ask.datadir = "C:/Data/magog";
    ask.tempdir = "C:/Temp";
    View v = computeview(&a, &lib, &s, &flt, &mk);
    InstallPlan p = planupgrade(&a, &v, &ask);
    expect(t, "upplan.none", tplanstr(&a, &p),
           "refused: Omega: The Return\xe2\x84\xa2 isn't installed");

    // The game at 1, its two DLC at 1: GOG lists 2 for all, the Extra's
    // not downloaded
    Install list[3] = {};
    Str     dir     = "C:/Temp/GOG Games/Om";
    for (i32 i = 0; i < 3; i++) {
        list[i].id      = i ? 2000+i : 1;
        list[i].base    = i ? 1 : 0;
        list[i].kind    = INST_OFFLINE;
        list[i].present = 1;
        list[i].path    = dir;
        list[i].ver     = "1";
        list[i].lang    = "english";
        list[i].code    = "en-US";
        list[i].unnum   = i;
        list[i].uninst  = concat(&a, dir, i==1 ? Str("/unins001.exe")
                                        : i==2 ? Str("/unins002.exe") : Str("/unins000.exe"));
    }
    list[0].name = "Omega: The Return";
    list[1].name = "Omega Bonus";
    list[2].name = "Omega Extra";
    ins.list = {list, 3, 3};
    Str upnote = "It installs over the install, into its folder: saved games, settings "
                 "and files the installer doesn't ship stay, and the files it ships are "
                 "replaced. Files the old version had and the new one doesn't stay too.";
    v = computeview(&a, &lib, &s, &flt, &mk);
    p = planupgrade(&a, &v, &ask);
    expect(t, "upplan.all", tplanstr(&a, &p), concat(&a,
        "game Omega: The Return\xe2\x84\xa2 > C:/Temp/GOG Games/Om /LANG=english 2p 300b; "
        "dlc Omega Bonus > C:/Temp/GOG Games/Om /LANG=english 1p 20b"
        " | 1 installed DLC has no downloaded installer, and stays as it is. | ", upnote));
    expect(t, "upplan.mode", istr(&a, p.mode), istr(&a, PLAN_UPGRADE));
    expect(t, "upplan.regid", concat(&a, istr(&a, p.steps[0].regid), concat(&a, " ",
                                     istr(&a, p.steps[1].regid))), "1 2001");
    expect(t, "upplan.copied", istr(&a, p.target.data!=dir.data), "1");

    // A DLC already at GOG's version isn't run again
    list[1].ver = "2";
    v = computeview(&a, &lib, &s, &flt, &mk);
    p = planupgrade(&a, &v, &ask);
    expect(t, "upplan.dlcsame", tplanstr(&a, &p), concat(&a,
        "game Omega: The Return\xe2\x84\xa2 > C:/Temp/GOG Games/Om /LANG=english 2p 300b"
        " | 1 installed DLC has no downloaded installer, and stays as it is."
        " | 1 installed DLC is already GOG's version, and stays as it is. | ", upnote));

    // The same version: Reinstall, DLC and all
    list[0].ver = "2";
    v = computeview(&a, &lib, &s, &flt, &mk);
    p = planupgrade(&a, &v, &ask);
    expect(t, "upplan.reinstall", istr(&a, p.mode), istr(&a, PLAN_REINSTALL));
    expect(t, "upplan.reinstall.steps", istr(&a, p.steps.len), "2");
    list[0].ver = "1";
    list[1].ver = "1";

    // The registration's Inno name, when it's one
    list[0].lang = "german";
    list[0].code = "en-US";  // the code decides the set
    v = computeview(&a, &lib, &s, &flt, &mk);
    p = planupgrade(&a, &v, &ask);
    expect(t, "upplan.inno", p.steps[0].inno, "german");
    list[0].lang = "eng lish";
    v = computeview(&a, &lib, &s, &flt, &mk);
    p = planupgrade(&a, &v, &ask);
    expect(t, "upplan.innobad", p.steps[0].inno, "english");
    list[0].lang = "english";

    // Refused
    struct { i32 which; Str path; i32 kind; b32 uninst; Str code; Str want; } bad[] = {
        {0, dir, INST_GALAXY, 1, "en-US",
         "refused: Omega: The Return\xe2\x84\xa2 was installed by Galaxy: update it there"},
        {0, dir, INST_OFFLINE, 0, "en-US",
         "refused: Omega: The Return\xe2\x84\xa2 has no uninstaller its registration and "
         "Inno Setup's agree on, so it may not be an install of GOG's installer"},
        {0, dir, INST_OFFLINE, 1, "de-DE",
         "refused: GOG's installer of it isn't wholly downloaded"},
        {0, dir, INST_OFFLINE, 1, "fr-FR",
         "refused: GOG lists no one Windows installer of it in its installed "
         "language to install over it, or the game is ignored"},
        {1, "C:/Temp/GOG Games/Old Om", INST_OFFLINE, 1, "en-US",
         "refused: its DLC Omega Bonus is registered in another folder"},
        {0, "C:/Data/magog/Om", INST_OFFLINE, 1, "en-US",
         "refused: it would go into the library, the data folder or Galaxy's"},
        #if MAGOG_DEVGUARD
        {0, "D:/Games/Om", INST_OFFLINE, 1, "en-US",
         "refused: a development build installs only under C:\\Temp"},
        #endif
    };
    for (iz i = 0; i < countof(bad); i++) {
        Install keep[3];
        for (i32 k = 0; k < 3; k++) {
            keep[k] = list[k];
            list[k].path = bad[i].which ? list[k].path : bad[i].path;
        }
        Install *in = list + bad[i].which;
        in->path   = bad[i].path;
        in->kind   = bad[i].kind;
        in->uninst = bad[i].uninst ? in->uninst : Str{};
        list[0].code = bad[i].code;
        list[0].lang = bad[i].code=="en-US" ? Str("english") : Str("x");
        v = computeview(&a, &lib, &s, &flt, &mk);
        p = planupgrade(&a, &v, &ask);
        expect(t, concat(&a, "upplan.refused ", istr(&a, i)), tplanstr(&a, &p), bad[i].want);
        for (i32 k = 0; k < 3; k++) {
            list[k] = keep[k];
        }
    }

    // In German, which GOG lists none of the DLC in: each is told of
    vput(os, "/lib/omega/setup_omega_de.exe", nbytes(&a, 100));
    s = scanfolder(os, &a, tmp, &lib, &none, "/lib");
    for (i32 k = 0; k < 3; k++) {
        list[k].lang = "german";
        list[k].code = "de-DE";
    }
    v = computeview(&a, &lib, &s, &flt, &mk);
    p = planupgrade(&a, &v, &ask);
    expect(t, "upplan.dlcnone", tplanstr(&a, &p), concat(&a,
        "game Omega: The Return\xe2\x84\xa2 > C:/Temp/GOG Games/Om /LANG=german 1p 100b"
        " | 2 installed DLCs have no Windows installer from GOG in its language, "
        "and stay as they are. | ", upnote));

    // A DLC installed in English keeps its own language's installer
    list[1].lang = "english";
    list[1].code = "en-US";
    v = computeview(&a, &lib, &s, &flt, &mk);
    p = planupgrade(&a, &v, &ask);
    expect(t, "upplan.dlcownlang", tplanstr(&a, &p), concat(&a,
        "game Omega: The Return\xe2\x84\xa2 > C:/Temp/GOG Games/Om /LANG=german 1p 100b; "
        "dlc Omega Bonus > C:/Temp/GOG Games/Om /LANG=english 1p 20b"
        " | 1 installed DLC has no Windows installer from GOG in its language, "
        "and stays as it is. | ", upnote));
}

// Plays installers over an install: spawn N writes ver[N] into the
// registration id[N], with a date of its own, as GOG's setup would.
struct TupHook {
    Str id[8];
    Str ver[8];
};

static void tuphook(Os *os, i32 event, iz n)
{
    TupHook *h = (TupHook *)os->hookctx;
    if (event!=HOOK_SPAWN || n>=countof(h->id) || !h->id[n].len) {
        return;
    }
    Arena a = carve(&os->mem, 1<<16);  // apart: the registry keeps its own
    Buf   d(&a, 32);
    print(&d, "2026-12-04 10:00:");
    printpad(&d, n, 2);
    treg(os, a, h->id[n], "ver", h->ver[n]);
    treg(os, a, h->id[n], "INSTALLDATE", finish(&d));
}

static void test_upgradetask(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    tomega(app, &a);
    Fs  *fs = fixfs(app, &a);
    i32  counts[POOL_COUNT] = {};
    counts[POOL_DISK] = 1;
    counts[POOL_AUX]  = 1;
    counts[POOL_BULK] = 1;
    counts[POOL_PROC] = 1;
    Engine *e = newengine(app, counts, 0);
    JobSpec lj = {};
    lj.kind = JOB_LIBRARY;
    lj.n[0] = I64MAX;
    Snapshot *lib = runone(e, &a, POOL_AUX, lj).snap;
    TupHook h = {};
    os->hook    = tuphook;
    os->hookctx = &h;

    // Omega and its Bonus at 1, a day old; GOG lists 2
    tomegainstalled(os, a);
    for (i32 i = 0; i < 2; i++) {
        Str id = i ? Str("2001") : Str("1");
        treg(os, a, id, "ver", "1");
        treg(os, a, id, "INSTALLDATE", "2026-12-03 09:00:00");
        treg(os, a, id, "installer_language", "english");
        treg(os, a, id, "lang_code", "en-US");
    }
    h.id[0] = "1";    h.ver[0] = "2";
    h.id[1] = "2001"; h.ver[1] = "2";
    InstallTask *it = tustart(&a, e, fs, lib, {}, PLAN_UPGRADE);
    expect(t, "uptask.refuse", it->plan.refuse, {});
    expect(t, "uptask.mode", istr(&a, it->plan.mode), istr(&a, PLAN_UPGRADE));
    tirun(e, it);
    expect(t, "uptask.done", tunsteps(&a, it), "upgraded; upgraded");
    Str spawns = vspawns(os);
    expect(t, "uptask.dir", istr(&a, find(spawns,
        "/DIR=\"C:\\Temp\\GOG Games\\Omega - The Return\" /LANG=english /LOG=")>0), "1");
    expect(t, "uptask.log", istr(&a, find(spawns, "omega-upgrade-")>0), "1");

    // Declined: the registration stays as it was, so nothing's done
    treg(os, a, "1", "ver", "1");
    treg(os, a, "2001", "ver", "1");
    os->spawncode[2] = 2;
    it = tustart(&a, e, fs, lib, {}, PLAN_UPGRADE);
    tirun(e, it);
    expect(t, "uptask.declined", tunsteps(&a, it),
           "cancelled (cancelled, or consent declined); skipped");

    // Ran, crashed and changed nothing
    os->spawncode[3] = -1073740771;
    it = tustart(&a, e, fs, lib, {}, PLAN_UPGRADE);
    tirun(e, it);
    expect(t, "uptask.unchanged", tunsteps(&a, it),
           "FAILED (its registration didn't change; the installer exited with "
           "0xc000041d); skipped");

    // The same version: a new date is what tells
    treg(os, a, "1", "ver", "2");
    treg(os, a, "2001", "ver", "2");
    h.id[4] = "1";    h.ver[4] = "2";
    h.id[5] = "2001"; h.ver[5] = "2";
    it = tustart(&a, e, fs, lib, {}, PLAN_UPGRADE);
    expect(t, "uptask.remode", istr(&a, it->plan.mode), istr(&a, PLAN_REINSTALL));
    tirun(e, it);
    expect(t, "uptask.reinstalled", tunsteps(&a, it), "reinstalled; reinstalled");

    // Moved while the plan waited: nothing runs
    it = tustart(&a, e, fs, lib, {}, PLAN_UPGRADE);
    treg(os, a, "1", "path", "C:\\Temp\\GOG Games\\Elsewhere");
    tirun(e, it);
    expect(t, "uptask.moved", tunsteps(&a, it),
           "FAILED (its registration changed since the plan; look again); skipped");
    expect(t, "uptask.moved.spawns", istr(&a, os->spawns), "6");

    os->hook = 0;
    release(lib);
    enginequit(e);
    expect(t, "uptask.regions", istr(&a, app->regions), "0");
}
