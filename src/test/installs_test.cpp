// Installed games: registrations, uninstallers, and .info programs

static void treg(Os *os, Arena a, Str id, Str name, Str value)
{
    vreg(os, concat(&a, "SOFTWARE\\GOG.com\\Games\\", id), name, value);
}

// Inno's uninstall entry for id, naming exe.
static void tinno(Os *os, Arena a, Str id, Str exe, i64 kb)
{
    Str key = concat(&a, concat(&a, "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\", id), "_is1");
    Str cmd = concat(&a, concat(&a, "\"", exe), "\"");
    vreg(os, key, "UninstallString", cmd);
    vreg(os, key, "QuietUninstallString", concat(&a, cmd, " /SILENT"));
    if (kb >= 0) {
        vregnum(os, key, "EstimatedSize", kb);
    }
}

// One line per registration: id, base, kind, present, uninstaller and
// number, size, then each program as name|path|dir|args|P(rimary)T(ool).
static Str tinstalls(Arena *a, Installs *s)
{
    Buf b(a);
    for (iz i = 0; i < s->list.len; i++) {
        Install *in = &s->list[i];
        print(&b, in->id);
        putbyte(&b, ' ');
        print(&b, in->base);
        print(&b, in->kind==INST_GALAXY ? Str(" galaxy") : Str(" offline"));
        print(&b, in->present ? Str(" present ") : Str(" gone "));
        print(&b, in->uninst.len ? in->uninst : Str("-"));
        putbyte(&b, ' ');
        print(&b, (i64)in->unnum);
        putbyte(&b, ' ');
        print(&b, in->size);
        for (iz k = 0; k < in->progs.len; k++) {
            Program *p = &in->progs[k];
            print(&b, " [");
            print(&b, p->name);
            putbyte(&b, '|');
            print(&b, p->path);
            putbyte(&b, '|');
            print(&b, p->dir);
            putbyte(&b, '|');
            print(&b, p->args);
            putbyte(&b, '|');
            print(&b, p->primary ? Str("P") : Str(""));
            print(&b, p->tool ? Str("T") : Str(""));
            putbyte(&b, ']');
        }
        putbyte(&b, '\n');
    }
    return finish(&b);
}

static void test_installs(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    Arena scr = carve(&a, (iz)1<<24);  // readinstalls' scratch, apart

    // Nothing registered: none, and no Galaxy
    {
        Installs s = readinstalls(os, &a, scr);
        expect(t, "installs.none", istr(&a, s.list.len), "0");
        expect(t, "installs.nogalaxy", s.galaxy, "");
    }

    vreg(os, "SOFTWARE\\GOG.com\\GalaxyClient\\paths", "client", "C:\\Program Files (x86)\\GOG Galaxy\\");

    // An offline install, with a .info behind a BOM: a game with a
    // DOSBox program and arguments, a tool, and tasks that are refused
    Str kyr = "C:\\GOG Games\\Kyrandia";
    treg(os, a, "1207658679", "gameName", "The Legend of Kyrandia");
    treg(os, a, "1207658679", "path", kyr);
    treg(os, a, "1207658679", "ver", "1.0 GOG v2");
    treg(os, a, "1207658679", "installer_language", "english");
    treg(os, a, "1207658679", "lang_code", "en-US");
    treg(os, a, "1207658679", "INSTALLDATE", "2026-11-29 19:47:02");
    treg(os, a, "1207658679", "dependsOn", "");
    treg(os, a, "1207658679", "uninstallCommand", "C:\\GOG Games\\Kyrandia\\unins000.exe");
    tinno(os, a, "1207658679", "C:\\GOG Games\\Kyrandia\\unins000.exe", 1000);
    vput(os, "C:/GOG Games/Kyrandia/unins000.exe", "MZ");
    vput(os, "C:/GOG Games/Kyrandia/DOSBOX/dosbox.exe", "MZ");
    vput(os, "C:/GOG Games/Kyrandia/setup.exe", "MZ");
    vput(os, "C:/GOG Games/Kyrandia/x.exe", "MZ");
    vput(os, "C:/GOG Games/Kyrandia/goggame-1207658679.info",
        "\xef\xbb\xbf{\"playTasks\": ["
        "{\"category\": \"game\", \"isPrimary\": true, \"name\": \"Kyrandia\","
        " \"path\": \"DOSBOX\\\\dosbox.exe\", \"workingDir\": \"DOSBOX\","
        " \"arguments\": \"-conf \\\"..\\\\dosboxk.conf\\\" -noconsole\","
        " \"type\": \"FileTask\"},"
        "{\"category\": \"tool\", \"name\": \"Setup\", \"path\": \"setup.exe\", \"type\": \"FileTask\"},"
        "{\"category\": \"document\", \"name\": \"Manual\", \"path\": \"manual.pdf\", \"type\": \"FileTask\"},"
        "{\"category\": \"game\", \"name\": \"Up\", \"path\": \"..\\\\x.exe\", \"type\": \"FileTask\"},"
        "{\"category\": \"game\", \"name\": \"Up2\", \"path\": \"a/../../x.exe\", \"type\": \"FileTask\"},"
        "{\"category\": \"game\", \"name\": \"Drive\", \"path\": \"C:/GOG Games/Kyrandia/x.exe\", \"type\": \"FileTask\"},"
        "{\"category\": \"game\", \"name\": \"Root\", \"path\": \"/x.exe\", \"type\": \"FileTask\"},"
        "{\"category\": \"game\", \"name\": \"Wd\", \"path\": \"x.exe\", \"workingDir\": \"..\", \"type\": \"FileTask\"},"
        "{\"category\": \"game\", \"name\": \"Missing\", \"path\": \"gone.exe\", \"type\": \"FileTask\"},"
        "{\"category\": \"document\", \"name\": \"Doc\", \"path\": \"x.exe\", \"type\": \"FileTask\"},"
        "{\"name\": \"Support\", \"link\": \"http://www.gog.com/\", \"type\": \"URLTask\"},"
        "{\"name\": \"NoCategory\", \"path\": \"x.exe\", \"type\": \"FileTask\"}"
        "]}");

    // Old capitalized names, a lowercased path, and no .info: the
    // registry's own program, from Galaxy's games folder
    Str ut = "1207658692";
    treg(os, a, ut, "GAMENAME", "Unreal Tournament GOTY");
    treg(os, a, ut, "PATH", "c:\\program files (x86)\\gog galaxy\\games\\unreal tournament goty");
    treg(os, a, ut, "EXE", "C:\\Program Files (x86)\\GOG Galaxy\\Games\\Unreal Tournament GOTY\\system\\UnrealTournament.exe");
    treg(os, a, ut, "WORKINGDIR", "C:\\Program Files (x86)\\GOG Galaxy\\Games\\Unreal Tournament GOTY\\system\\");
    treg(os, a, ut, "LAUNCHPARAM", " -log ");
    treg(os, a, ut, "VER", "2.1.0.7");
    treg(os, a, ut, "uninstallCommand", "C:\\Program Files (x86)\\GOG Galaxy\\Games\\Unreal Tournament GOTY\\unins000.exe");
    tinno(os, a, ut, "C:\\Program Files (x86)\\GOG Galaxy\\Games\\Unreal Tournament GOTY\\unins000.exe", -1);
    vput(os, "C:/Program Files (x86)/GOG Galaxy/Games/Unreal Tournament GOTY/unins000.exe", "MZ");
    vput(os, "C:/Program Files (x86)/GOG Galaxy/Games/Unreal Tournament GOTY/System/UnrealTournament.exe", "MZ");

    // Galaxy's by its file list, elsewhere; its uninstaller disagrees
    // with Inno's, so there is none
    treg(os, a, "1435068351", "gameName", "Tropico 4");
    treg(os, a, "1435068351", "path", "D:\\Games\\Tropico 4");
    treg(os, a, "1435068351", "uninstallCommand", "D:\\Games\\Tropico 4\\unins000.exe");
    tinno(os, a, "1435068351", "D:\\Games\\Tropico 4\\unins001.exe", 5);
    vput(os, "D:/Games/Tropico 4/goggame-galaxyFileList.ini",
        "[1435068351]\r\nfiles_counter=1\r\nF0=Tropico4.exe\r\ndirs_counter=0\r\n");
    vput(os, "D:/Games/Tropico 4/unins000.exe", "MZ");
    vput(os, "D:/Games/Tropico 4/unins001.exe", "MZ");

    // Its DLC, with an uninstaller of its own in the game's folder
    treg(os, a, "1435068458", "gameName", "Tropico 4: Complete DLC Pack");
    treg(os, a, "1435068458", "path", "D:\\Games\\Tropico 4");
    treg(os, a, "1435068458", "dependsOn", "1435068351");
    treg(os, a, "1435068458", "uninstallCommand", "D:\\Games\\Tropico 4\\unins001.exe");
    tinno(os, a, "1435068458", "D:\\Games\\Tropico 4\\unins001.exe", 5);

    // Galaxy's leftover: its folder is gone
    treg(os, a, "1207659483", "gameName", "Hammerwatch");
    treg(os, a, "1207659483", "path", "C:\\Program Files (x86)\\GOG Galaxy\\Games\\Hammerwatch");

    // Uninstallers that aren't: outside the folder, not unins###, no
    // Inno entry, or not there
    treg(os, a, "1000000001", "path", "C:\\GOG Games\\A");
    treg(os, a, "1000000001", "uninstallCommand", "C:\\Windows\\unins000.exe");
    tinno(os, a, "1000000001", "C:\\Windows\\unins000.exe", 1);
    vput(os, "C:/Windows/unins000.exe", "MZ");
    vput(os, "C:/GOG Games/A/x", "");
    treg(os, a, "1000000002", "path", "C:\\GOG Games\\B");
    treg(os, a, "1000000002", "uninstallCommand", "C:\\GOG Games\\B\\setup.exe");
    tinno(os, a, "1000000002", "C:\\GOG Games\\B\\setup.exe", 1);
    vput(os, "C:/GOG Games/B/setup.exe", "MZ");
    treg(os, a, "1000000003", "path", "C:\\GOG Games\\C");
    treg(os, a, "1000000003", "uninstallCommand", "C:\\GOG Games\\C\\unins000.exe");
    vput(os, "C:/GOG Games/C/unins000.exe", "MZ");
    treg(os, a, "1000000004", "path", "C:\\GOG Games\\D\\");
    treg(os, a, "1000000004", "uninstallCommand", "C:\\GOG Games\\D\\unins000.exe");
    tinno(os, a, "1000000004", "C:\\GOG Games\\D\\unins000.exe", 1);
    vput(os, "C:/GOG Games/D/readme.txt", "");

    // Not a game's id
    treg(os, a, "Dependencies", "x", "y");

    Installs s = readinstalls(os, &a, scr);
    expect(t, "installs.galaxy", s.galaxy, "C:/Program Files (x86)/GOG Galaxy/Games");
    expect(t, "installs.list", tinstalls(&a, &s),
        "1000000001 0 offline present - -1 1024\n"
        "1000000002 0 offline present - -1 1024\n"
        "1000000003 0 offline present - -1 -1\n"
        "1000000004 0 offline present - -1 1024\n"
        "1207658679 0 offline present C:/GOG Games/Kyrandia/unins000.exe 0 1024000"
        " [Kyrandia|C:/GOG Games/Kyrandia/DOSBOX/dosbox.exe|C:/GOG Games/Kyrandia/DOSBOX"
        "|-conf \"..\\dosboxk.conf\" -noconsole|P]"
        " [Setup|C:/GOG Games/Kyrandia/setup.exe|C:/GOG Games/Kyrandia||T]"
        " [NoCategory|C:/GOG Games/Kyrandia/x.exe|C:/GOG Games/Kyrandia||]\n"
        "1207658692 0 galaxy present"
        " C:/Program Files (x86)/GOG Galaxy/Games/Unreal Tournament GOTY/unins000.exe 0 -1"
        " [Unreal Tournament GOTY"
        "|C:/Program Files (x86)/GOG Galaxy/Games/Unreal Tournament GOTY/system/UnrealTournament.exe"
        "|C:/Program Files (x86)/GOG Galaxy/Games/Unreal Tournament GOTY/system|-log|P]\n"
        "1207659483 0 galaxy gone - -1 -1\n"
        "1435068351 0 galaxy present - -1 5120\n"
        "1435068458 1435068351 galaxy present D:/Games/Tropico 4/unins001.exe 1 5120\n");

    Install *k = &s.list[findinstall(&s, 1207658679)];
    expect(t, "installs.fields",
        concat(&a, concat(&a, concat(&a, concat(&a, k->name, "|"), k->ver), "|"),
               concat(&a, concat(&a, concat(&a, k->lang, "|"), k->code), concat(&a, "|", k->date))),
        "The Legend of Kyrandia|1.0 GOG v2|english|en-US|2026-11-29 19:47:02");
    expect(t, "installs.find", istr(&a, findinstall(&s, 1435068458)), "8");
    expect(t, "installs.findnone", istr(&a, findinstall(&s, 5)), "-1");
    expect(t, "installs.findbig", istr(&a, findinstall(&s, 9000000000)), "-1");

    // An offline installer's list of folders to keep isn't Galaxy's; the
    // list Galaxy writes when it updates the install is
    Str fl = "C:/GOG Games/Kyrandia/goggame-galaxyFileList.ini";
    vput(os, fl, "[1207658679]\r\ndirs_counter=1\r\nD0=Saves\r\n");
    s = readinstalls(os, &a, scr);
    k = &s.list[findinstall(&s, 1207658679)];
    expect(t, "installs.dirlist", istr(&a, k->kind), istr(&a, INST_OFFLINE));
    vput(os, fl, "[1207658679]\r\nfiles_counter=2\r\nF0=a\r\nF1=b\r\ndirs_counter=0\r\n");
    s = readinstalls(os, &a, scr);
    k = &s.list[findinstall(&s, 1207658679)];
    expect(t, "installs.filelist", istr(&a, k->kind), istr(&a, INST_GALAXY));
    vput(os, fl, "");
    s = readinstalls(os, &a, scr);
    k = &s.list[findinstall(&s, 1207658679)];
    expect(t, "installs.emptylist", istr(&a, k->kind), istr(&a, INST_OFFLINE));

    // A program's .info without a primary: its first game is
    vput(os, "C:/GOG Games/Kyrandia/goggame-1207658679.info",
        "{\"playTasks\": ["
        "{\"category\": \"tool\", \"name\": \"Setup\", \"path\": \"setup.exe\", \"type\": \"FileTask\"},"
        "{\"category\": \"game\", \"name\": \"Game\", \"path\": \"x.exe\", \"type\": \"FileTask\"}"
        "]}");
    s = readinstalls(os, &a, scr);
    k = &s.list[findinstall(&s, 1207658679)];
    expect(t, "installs.firstgame", istr(&a, k->progs.len==2 && !k->progs[0].primary && k->progs[1].primary), "1");

    // An unreadable .info falls back on the registry's program
    vput(os, "C:/GOG Games/Kyrandia/goggame-1207658679.info", "{\"playTasks\": [");
    treg(os, a, "1207658679", "exe", "C:\\GOG Games\\Kyrandia\\x.exe");
    s = readinstalls(os, &a, scr);
    k = &s.list[findinstall(&s, 1207658679)];
    expect(t, "installs.fallbackprog", istr(&a, k->progs.len), "1");
    expect(t, "installs.fallbackdir", k->progs.len ? k->progs[0].dir : Str{}, "C:/GOG Games/Kyrandia");

    // The registry's program must be inside the folder
    treg(os, a, "1207658679", "exe", "C:\\Windows\\x.exe");
    vput(os, "C:/Windows/x.exe", "MZ");
    s = readinstalls(os, &a, scr);
    k = &s.list[findinstall(&s, 1207658679)];
    expect(t, "installs.fallbackout", istr(&a, k->progs.len), "0");

    // Play's program: remembered by path and arguments, then by name,
    // else the primary, else the first
    {
        Program ps[3] = {};
        ps[0].name = "Setup";      ps[0].path = "C:/G/M/dosbox.exe"; ps[0].args = "-c setup";
        ps[1].name = "Play";       ps[1].path = "C:/G/M/dosbox.exe"; ps[1].args = "-c play";
        ps[1].primary = 1;
        ps[2].name = "Multiplayer"; ps[2].path = "C:/G/M/dosbox.exe"; ps[2].args = "-c net";
        ps[0].dir = ps[1].dir = ps[2].dir = "C:/G/M";
        Install in = {};
        in.id    = 9;
        in.progs = {ps, 3};
        RunChoice rc = runchoice(&in, &ps[2]);
        expect(t, "defprog.none", istr(&a, defaultprogram(&in, 0)), "1");
        expect(t, "defprog.path", istr(&a, defaultprogram(&in, &rc)), "2");
        rc.path = "c:/g/m/DOSBOX.EXE";
        expect(t, "defprog.pathcase", istr(&a, defaultprogram(&in, &rc)), "2");
        rc.args = "-c moved";
        rc.name = "Setup";
        expect(t, "defprog.name", istr(&a, defaultprogram(&in, &rc)), "0");
        rc.name = "Gone";
        expect(t, "defprog.fallback", istr(&a, defaultprogram(&in, &rc)), "1");
        ps[1].primary = 0;
        expect(t, "defprog.first", istr(&a, defaultprogram(&in, &rc)), "0");
        in.progs = {};
        expect(t, "defprog.empty", istr(&a, defaultprogram(&in, &rc)), "-1");

        i32 before = os->launches;
        b32 ok     = playprogram(os, a, &ps[1]);
        expect(t, "play.ok", istr(&a, ok && os->launches==before+1), "1");
        expect(t, "play.args", os->launched, "C:/G/M/dosbox.exe|-c play|C:/G/M");
        os->nolaunch = 1;
        expect(t, "play.fail", istr(&a, playprogram(os, a, &ps[1])), "0");
        os->nolaunch = 0;
    }

    // The fixture's stand-in: its keys alone, never the registry's
    Str fake = "{\"SOFTWARE\\\\GOG.com\\\\Games\\\\5\": {\"PATH\": \"C:\\\\GOG Games\\\\Kyrandia\","
               " \"ver\": \"1.2\", \"gameName\": \"Five\"},"
               " \"SOFTWARE\\\\GOG.com\\\\Games\\\\5\\\\sub\": {},"
               " \"SOFTWARE\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Uninstall\\\\5_is1\":"
               " {\"EstimatedSize\": 3}}";
    s = readinstalls(os, &a, scr, fake, 1);
    expect(t, "installs.fake.count", istr(&a, s.list.len), "1");
    expect(t, "installs.fake.galaxy", s.galaxy, "");
    k = s.list.len ? &s.list[0] : 0;
    expect(t, "installs.fake.id", istr(&a, k ? k->id : 0), "5");
    expect(t, "installs.fake.ver", k ? k->ver : Str{}, "1.2");
    expect(t, "installs.fake.present", istr(&a, k ? k->present : 0), "1");
    expect(t, "installs.fake.size", istr(&a, k ? k->size : 0), "3072");
    s = readinstalls(os, &a, scr, "not json", 1);
    expect(t, "installs.fake.bad", istr(&a, s.list.len), "0");
    s = readinstalls(os, &a, scr, {}, 1);
    expect(t, "installs.fake.missing", istr(&a, s.list.len), "0");
}

static void test_instpaths(Test *t)
{
    Arena a = t->perm;
    expect(t, "instpath.trail", instpath(&a, " C:\\GOG Games\\X\\\\ "), "C:/GOG Games/X");
    expect(t, "instpath.root", instpath(&a, "C:\\"), "C:/");
    expect(t, "instpath.rel", instpath(&a, "GOG Games\\X"), "");
    expect(t, "instpath.unc", instpath(&a, "\\\\host\\share"), "");
    expect(t, "pathunder.same", istr(&a, pathunder("c:/gog games/x", "C:/GOG Games/X")), "1");
    expect(t, "pathunder.below", istr(&a, pathunder("C:/GOG Games/X/y", "C:/GOG Games/X")), "1");
    expect(t, "pathunder.sibling", istr(&a, pathunder("C:/GOG Games/Xy", "C:/GOG Games/X")), "0");
    expect(t, "pathunder.root", istr(&a, pathunder("C:/X", "C:/")), "1");
    expect(t, "uninsnum.ok", istr(&a, uninsnum("C:/G/X/UNINS012.EXE", "C:/G/X")), "12");
    expect(t, "uninsnum.deep", istr(&a, uninsnum("C:/G/X/y/unins000.exe", "C:/G/X")), "-1");
    expect(t, "uninsnum.name", istr(&a, uninsnum("C:/G/X/uninsXYZ.exe", "C:/G/X")), "-1");
    expect(t, "relok.dots", istr(&a, relok("a\\..\\b.exe")), "0");
    expect(t, "relok.dotname", istr(&a, relok("a\\..b\\c.exe")), "1");
    expect(t, "relok.stream", istr(&a, relok("a.exe:x")), "0");
    expect(t, "cmdprogram.quoted", cmdprogram(" \"C:\\a b\\unins000.exe\" /SILENT"), "C:\\a b\\unins000.exe");
    expect(t, "cmdprogram.bare", cmdprogram("C:\\a\\unins000.exe /SILENT"), "C:\\a\\unins000.exe");
}
