// Installed games: GOG's registrations in Windows' registry, and the
// programs each game's goggame-<id>.info lists (MAGOG_INSTALLS)
//
// GOG's installers (Inno Setup) register a game under the key
// SOFTWARE\GOG.com\Games\<id> of HKEY_LOCAL_MACHINE, in the 32-bit view,
// beside Inno's own uninstall entry, Uninstall\<id>_is1. A DLC registers
// on its own, with dependsOn its game's id, the game's folder as its
// path, and an uninstaller of its own there (unins001.exe and on). Value
// names come in either case: older installers capitalize them. Galaxy's
// installs register the same way, so they are told apart by Galaxy's
// file list in the folder, or by a folder under Galaxy's games folder.
// Offline installers write a file of the same name listing only folders,
// and Galaxy rewrites it with its files when it updates such an install.
// Galaxy leaves registrations behind whose folders are gone.
//
// Nothing here changes anything: it reads the registry, looks at
// folders, and reads .info files.
//
// This is free and unencumbered software released into the public domain.

enum : i32 {
    INST_OFFLINE,  // an offline installer's
    INST_GALAXY,   // Galaxy's: its file list, or under its games folder
                   // (or an offline install Galaxy has since updated)
};

// A program a game lists, as it would be started.
struct Program {
    Str name;
    Str path;     // absolute, with forward slashes
    Str dir;      // its working directory, likewise
    Str args;     // as listed, quotes and all
    b32 primary;  // the one GOG starts by default
    b32 tool;     // a tool (settings, an editor), not the game itself
};

struct Install {
    i64            id;
    i64            base;     // the game a DLC depends on, else 0
    Str            name;     // gameName, as the installer had it
    Str            path;     // its folder: forward slashes, none trailing
    Str            ver;      // ver, as GOG names the installer's version
    Str            lang;     // installer_language, Inno's name: "english"
    Str            code;     // lang_code: "en-US", or null
    Str            date;     // INSTALLDATE: "2026-11-29 19:47:02", or null
    Str            saves;    // SAVEGAMEFOLDER, likewise, or null
    Str            uninst;   // its uninstaller, unins###.exe directly in
                             //   path, agreeing with Inno's entry, or null
    i32            unnum;    // that ###, -1 without one
    i64            size;     // bytes, as Inno estimated them, -1 if unknown
    i32            kind;     // INST_*
    b32            present;  // its folder exists
    Slice<Program> progs;    // .exe programs only, in the listing's order
};

struct Installs {
    Slice<Install> list;    // by id
    Str            galaxy;  // Galaxy's games folder, or null
    b32            ok;      // the registrations were read, or there are none
};

// Where registrations are read: the registry, or for the fixture
// (fixture.cpp), so the window's tests never meet real ones, a JSON
// object whose members are keys, full paths, each an object of values.
struct RegSource {
    Os   *os;
    Json *fake;  // null for the registry
};

static RegKey regread(RegSource *src, Arena *a, Str key)
{
    if (!src->fake) {
        return os_regread(src->os, a, key);
    }
    RegKey     r    = {};
    RegValue **tail = &r.values;
    for (Json *k = src->fake->child; k; k = k->next) {
        Str name = k->key;
        if (equalfold(name, key)) {
            r.ok = 1;
            for (Json *j = k->type==JSON_OBJECT ? k->child : 0; j; j = j->next) {
                RegValue *v = alloc<RegValue>(a);
                v->name = j->key;
                v->text = j->type==JSON_STRING ? j->str : Str{};
                v->num  = j->type==JSON_NUMBER ? jsonint(j, -1) : -1;
                *tail = v;
                tail  = &v->next;
            }
        } else if (name.len>key.len && name[key.len]=='\\' &&
                   equalfold(takehead(name, key.len), key)) {
            r.ok = 1;
            Str sub = cut(cuthead(name, key.len+1), '\\').head;
            b32 dup = 0;
            for (iz i = 0; i < r.subs.len; i++) {
                dup |= equalfold(r.subs[i], sub);
            }
            r.subs = dup ? r.subs : push(a, r.subs, sub);
        }
    }
    r.missing = !r.ok;
    return r;
}

// A string value, by name in any case, or null.
static Str regtext(RegKey *k, Str name)
{
    for (RegValue *v = k->values; v; v = v->next) {
        if (equalfold(v->name, name)) {
            return v->text;
        }
    }
    return {};
}

static i64 regnum(RegKey *k, Str name)
{
    for (RegValue *v = k->values; v; v = v->next) {
        if (equalfold(v->name, name)) {
            return v->num;
        }
    }
    return -1;
}

// A registered absolute path with forward slashes and no trailing one
// (but a drive's root keeps it: "C:/"), or null if it isn't a drive path.
static Str instpath(Arena *a, Str p)
{
    p = trim(p);
    if (p.len<3 || !letter(p[0]) || p[1]!=':' || (p[2]!='\\' && p[2]!='/')) {
        return {};
    }
    p = slashes(clone(a, p));
    for (; p.len>3 && p[p.len-1]=='/'; p.len--) {}
    return p;
}

// Whether path is dir or below it, in any letter case. Both from instpath.
static b32 pathunder(Str path, Str dir)
{
    if (!dir.len || path.len<dir.len || !equalfold(takehead(path, dir.len), dir)) {
        return 0;
    }
    return path.len==dir.len || dir[dir.len-1]=='/' || path[dir.len]=='/';
}

// Whether a path from a .info file stays inside the game's folder:
// relative, with no drive, stream, or ".." on the way.
static b32 relok(Str p)
{
    if (!p.len || p[0]=='/' || p[0]=='\\') {
        return 0;
    }
    for (iz i = 0; i < p.len; i++) {
        if (p[i]==':' || p[i]<0x20) {
            return 0;
        }
    }
    for (Cut c = {{}, p, 1}; c.ok;) {
        c = cut(c.tail, '/');
        Cut d = {{}, c.head, 1};
        while (d.ok) {
            d = cut(d.tail, '\\');
            if (trim(d.head) == "..") {
                return 0;
            }
        }
    }
    return 1;
}

// dir and a relative path from relok, joined with forward slashes.
static Str injoin(Arena *a, Str dir, Str rel)
{
    Str r = concat(a, dir, "/");
    r = concat(a, r, rel);
    return slashes(cuthead(r, 0));
}

// The uninstaller's number if path (from instpath) is unins###.exe
// directly in dir, else -1.
static i32 uninsnum(Str path, Str dir)
{
    Str name = "unins000.exe";
    if (path.len != dir.len+1+name.len || !pathunder(path, dir) ||
            path[dir.len]!='/') {
        return -1;
    }
    Str f = cuthead(path, dir.len+1);
    if (!equalfold(takehead(f, 5), "unins") || !equalfold(cuthead(f, 8), ".exe")) {
        return -1;
    }
    i32 n = 0;
    for (iz i = 5; i < 8; i++) {
        if (!digit(f[i])) return -1;
        n = n*10 + (f[i] - '0');
    }
    return n;
}

// The program of an uninstall command line: quoted, or up to a space.
static Str cmdprogram(Str cmd)
{
    cmd = trim(cmd);
    if (cmd.len && cmd[0]=='"') {
        return cut(cuthead(cmd, 1), '"').head;
    }
    return cut(cmd, ' ').head;
}

// The .exe programs of a goggame-<id>.info's playTasks, or none if it
// can't be read. Each must stay inside dir and exist.
static Slice<Program> infoprograms(Os *os, Arena *perm, Arena scratch, Str dir, i64 id)
{
    Slice<Program> r = {};
    Buf b(&scratch, 256);
    print(&b, dir);
    print(&b, "/goggame-");
    print(&b, id);
    print(&b, ".info");
    Str src = os_read(os, &scratch, finish(&b), 1<<20);
    if (startswith(src, "\xef\xbb\xbf")) {
        src = cuthead(src, 3);
    }
    JsonDoc doc   = jsonparse(&scratch, src);
    Json   *tasks = jsonget(doc.root, "playTasks");
    b32     anyprimary = 0;
    for (Json *t = tasks->type==JSON_ARRAY ? tasks->child : 0; t; t = t->next) {
        Arena u    = scratch;
        Str   type = jsonstr(jsonget(t, "type"));
        Str   rel  = jsonstr(jsonget(t, "path"));
        Json *cat  = jsonget(t, "category");
        Str   kind = jsonstr(cat);
        Json *wd   = jsonget(t, "workingDir");
        Str   name = trim(jsonstr(jsonget(t, "name")));
        if (type!="FileTask" || !relok(rel) || !endswithfold(rel, ".exe") ||
                (cat->type!=JSON_MISSING && kind!="game" && kind!="tool") ||
                (wd->type!=JSON_MISSING && jsonstr(wd).len && !relok(jsonstr(wd))) ||
                !name.len) {
            continue;
        }
        Str  full = injoin(&u, dir, rel);
        Stat st   = os_stat(os, u, full);
        if (!st.exists || st.isdir) {
            continue;
        }
        Program p = {};
        p.name    = clone(perm, name);
        p.path    = clone(perm, full);
        p.dir     = jsonstr(wd).len ? clone(perm, injoin(&u, dir, jsonstr(wd))) : dir;
        p.args    = clone(perm, jsonstr(jsonget(t, "arguments")));
        p.primary = jsonbool(jsonget(t, "isPrimary"), 0) && !anyprimary;
        p.tool    = kind == "tool";
        anyprimary |= p.primary;
        r = push(perm, r, p);
    }
    for (iz i = 0; !anyprimary && i < r.len; i++) {
        if (!r[i].tool) {
            r[i].primary = 1;  // none says: the first game
            anyprimary   = 1;
        }
    }
    return r;
}

// Without a .info, the one program the registry names, if it is inside
// the game's folder.
static Slice<Program> regprograms(Os *os, Arena *perm, Arena scratch, RegKey *k, Install *in)
{
    Slice<Program> r = {};
    Str exe = instpath(&scratch, regtext(k, "exe"));
    Str wd  = instpath(&scratch, regtext(k, "workingDir"));
    if (!exe.len || !pathunder(exe, in->path) || exe.len==in->path.len ||
            !endswithfold(exe, ".exe")) {
        return r;
    }
    Stat st = os_stat(os, scratch, exe);
    if (!st.exists || st.isdir) {
        return r;
    }
    Program p = {};
    p.name    = in->name.len ? in->name : Str("Game");
    p.path    = clone(perm, exe);
    p.dir     = wd.len && pathunder(wd, in->path) ? clone(perm, wd) : in->path;
    p.args    = clone(perm, trim(regtext(k, "launchParam")));
    p.primary = 1;
    return push(perm, r, p);
}

static b32 installless(Install *a, Install *b)
{
    return a->id < b->id;
}

// Whether the folder holds Galaxy's file list: a goggame-galaxyFileList.ini
// whose sections count the files Galaxy put there, files_counter first
// in each. Offline installers write one too, as soon as they start, but
// it only counts folders their uninstaller keeps (dirs_counter).
static b32 galaxylist(Os *os, Arena scratch, Str dir)
{
    Str path = concat(&scratch, dir, "/goggame-galaxyFileList.ini");
    Cut c    = {};
    c.tail   = os_readat(os, &scratch, path, 0, 1<<12);
    while (c.tail.len) {
        c = cut(c.tail, '\n');
        if (startswith(trimleft(c.head), "files_counter=")) {
            return 1;
        }
    }
    return 0;
}

// Every GOG registration, with its programs. With fake, from that JSON
// instead of the registry (RegSource), and none if it doesn't parse.
static Installs readinstalls(Os *os, Arena *perm, Arena scratch, Str fake = {}, b32 usefake = 0)
{
    Installs  r   = {};
    RegSource src = {};
    src.os = os;
    if (usefake) {
        JsonDoc doc = jsonparse(&scratch, fake);
        if (doc.root->type != JSON_OBJECT) {
            return r;
        }
        src.fake = doc.root;
    }
    {
        Arena  t      = scratch;
        RegKey gal    = regread(&src, &t, "SOFTWARE\\GOG.com\\GalaxyClient\\paths");
        Str    client = instpath(&t, regtext(&gal, "client"));
        if (client.len) {
            r.galaxy = clone(perm, client);
            r.galaxy = concat(perm, r.galaxy, client[client.len-1]=='/' ? Str("Games") : Str("/Games"));
        }
    }
    RegKey games = regread(&src, &scratch, "SOFTWARE\\GOG.com\\Games");
    r.ok = games.ok || games.missing;
    for (iz i = 0; i < games.subs.len; i++) {
        Arena t  = scratch;
        Str   sk = games.subs[i];
        Int   id = parseint(sk);
        if (!id.ok || id.val<=0) {
            continue;
        }
        RegKey k = regread(&src, &t, concat(&t, "SOFTWARE\\GOG.com\\Games\\", sk));
        if (!k.ok) {
            continue;
        }
        Install in = {};
        in.id    = id.val;
        in.base  = parseint(trim(regtext(&k, "dependsOn"))).val;
        in.base  = in.base>0 && in.base!=in.id ? in.base : 0;
        in.name  = clone(perm, trim(regtext(&k, "gameName")));
        in.path  = clone(perm, instpath(&t, regtext(&k, "path")));
        in.ver   = clone(perm, trim(regtext(&k, "ver")));
        in.lang  = clone(perm, trim(regtext(&k, "installer_language")));
        if (!in.lang.len) {
            in.lang = clone(perm, trim(regtext(&k, "language")));
        }
        in.code  = clone(perm, trim(regtext(&k, "lang_code")));
        in.date  = clone(perm, trim(regtext(&k, "INSTALLDATE")));
        in.saves = clone(perm, instpath(&t, regtext(&k, "SAVEGAMEFOLDER")));
        in.unnum = -1;
        in.size  = -1;
        in.present = in.path.len && os_stat(os, t, in.path).isdir;

        // The uninstaller: the registration's and Inno's must agree
        RegKey un = regread(&src, &t, concat(&t, concat(&t,
            "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\", sk), "_is1"));
        Str mine = instpath(&t, regtext(&k, "uninstallCommand"));
        Str inno = instpath(&t, cmdprogram(regtext(&un, "UninstallString")));
        Str exe  = mine.len ? mine : inno;
        i32 n    = in.path.len ? uninsnum(exe, in.path) : -1;
        if (n>=0 && (!inno.len || equalfold(inno, exe)) && un.ok) {
            Stat st = os_stat(os, t, exe);
            if (st.exists && !st.isdir) {
                in.uninst = clone(perm, exe);
                in.unnum  = n;
            }
        }
        i64 kb = regnum(&un, "EstimatedSize");
        in.size = kb>=0 ? kb*1024 : -1;
        if (!in.ver.len) {
            in.ver = clone(perm, trim(regtext(&un, "DisplayVersion")));
        }

        b32 marker = in.present && galaxylist(os, t, in.path);
        in.kind = marker || (r.galaxy.len && pathunder(in.path, r.galaxy))
                ? INST_GALAXY : INST_OFFLINE;

        if (in.present) {
            in.progs = infoprograms(os, perm, t, in.path, in.id);
            if (!in.progs.len && !in.base) {
                in.progs = regprograms(os, perm, t, &k, &in);
            }
        }
        r.list = push(perm, r.list, in);
    }
    sort(r.list.data, r.list.len, installless, scratch);
    return r;
}

// The program Play runs, in progs: the remembered one, by its path and
// arguments (DOSBox games run one program with several), else by its
// name; else GOG's primary; else the first. -1 if there are none.
static i32 defaultprogram(Install *in, RunChoice *rc)
{
    Slice<Program> ps = in->progs;
    for (iz i = 0; rc && i < ps.len; i++) {
        if (rc->path.len && equalfold(ps[i].path, rc->path) && ps[i].args==rc->args) {
            return (i32)i;
        }
    }
    for (iz i = 0; rc && i < ps.len; i++) {
        if (rc->name.len && ps[i].name==rc->name) {
            return (i32)i;
        }
    }
    for (iz i = 0; i < ps.len; i++) {
        if (ps[i].primary) {
            return (i32)i;
        }
    }
    return ps.len ? 0 : -1;
}

// What remembers a program as a game's default.
static RunChoice runchoice(Install *in, Program *p)
{
    RunChoice r = {};
    r.game = in->id;
    r.name = p->name;
    r.path = p->path;
    r.args = p->args;
    return r;
}

// Start an installed game's program, without waiting for it.
static b32 playprogram(Os *os, Arena scratch, Program *p)
{
    return os_launch(os, scratch, p->path, p->args, p->dir);
}

// The registration of an id, or -1.
static i32 findinstall(Installs *s, i64 id)
{
    iz lo = 0;
    iz hi = s->list.len;
    while (lo < hi) {
        iz mid = lo + (hi - lo)/2;
        if (s->list[mid].id < id) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo<s->list.len && s->list[lo].id==id ? (i32)lo : -1;
}

// A path as the platform shows it: C:\GOG Games\X on Windows.
static Str shownpath(Arena *a, Str p)
{
    Str r = clone(a, p);
    for (iz i = 0; i < r.len; i++) {
        r[i] = r[i]=='/' ? (u8)MAGOG_SEP : r[i];
    }
    return r;
}

// The library's game a registration belongs to: its own id's, or for a
// DLC its base game's. -1 if it isn't in the library.
static i32 instgame(Library *lib, Install *in)
{
    i64 id = in->base ? in->base : in->id;
    for (iz i = 0; i < lib->games.len; i++) {
        if (lib->games[i].id == id) {
            return (i32)i;
        }
    }
    return -1;
}

// A DLC registration's product among its game's, by title in any case,
// or -1. The library lists no ids for DLCs.
static i32 instproduct(Library *lib, i32 game, Install *in)
{
    if (game < 0) {
        return -1;
    }
    Game *g = &lib->games[game];
    for (i32 p = g->product+1; p < g->product+g->nproduct; p++) {
        if (equalfold(trim(lib->products[p].title), in->name)) {
            return p;
        }
    }
    return -1;
}
