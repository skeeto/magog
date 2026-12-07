// Installing downloaded games with their own installers, and
// uninstalling them with theirs (MAGOG_INSTALLS)
//
// GOG's offline installers are Inno Setup's, and run unattended with
// /SILENT: only their progress window shows, and Windows asks for
// consent (UAC) once each. The planners pick what to run and where; the
// task (staged like trash.cpp's) reads the folder and the registrations
// again, verifies the parts no record vouches for, waits for the go,
// then runs one program at a time in JOB_INSTALL. An installer's exit
// code says little (GOG's setups crash after a good install), so each
// step is judged by the registrations it leaves (installs.cpp): made,
// or for an uninstaller, gone. GOG's uninstallers ask whether to keep
// saved games despite /SUPPRESSMSGBOXES, and "No" deletes the whole
// folder, so the plan says so first.
//
// magog itself changes nothing here but its own logs folder: the
// installers write where they're told, once the user consents.
//
// This is free and unencumbered software released into the public domain.

enum : u8 {
    PLAN_INSTALL,
    PLAN_UNINSTALL,
    PLAN_UPGRADE,    // another version over the install, in its folder
    PLAN_REINSTALL,  //   or the same one again
};

enum : u8 {
    STEP_GAME,   // the game's own installer, or uninstaller
    STEP_DLC,    // a DLC's, into the game's folder, or out of it
    STEP_EXTRA,  // an extra's (classic versions and such), in a folder of its own
};

enum : u8 {
    IS_READY,      // to run
    IS_OFF,        // left out: unchecked
    IS_DONE,
    IS_CANCELLED,  // the installer was cancelled, or consent declined
    IS_FAILED,
    IS_SKIPPED,    // not run: one before it failed, or a stop
    IS_DETACHED,   // magog quit while it ran, which it still does
};

struct InstallStep {
    i32 set;      // in the library, or -1 (an uninstaller)
    i32 product;  //   likewise
    u8  kind;     // STEP_*
    u8  status;   // IS_*
    Str title;    // what it installs: the product's title, or the extra's name
    Str exe;      // its setup program, or uninstaller: absolute, forward slashes
    Str dir;      // the folder it installs into, or out of, likewise
    Str lang;     // GOG's name of its language, or null (an extra)
    Str inno;     // Inno's, for /LANG, or null if unknown
    Str ver;
    i64 bytes;    // its parts' total; an uninstall's estimate, or -1
    i32 nparts;
    Str log;      // the log it writes, once it runs
    Str args;     //   and its arguments
    i64 code;     // its exit code, when it ran
    i64 regid;    // the registration it made, or 0; that it removes
    Str note;     // why it failed, or what it registered as
    b32 window;   // a setup run with its window, for GOG's license
    b32 stopped;  // a setup that stopped, unattended, at its license
                  //   page: it goes again with its window
};

struct InstallPlan {
    Slice<InstallStep> steps;
    u8         mode;    // PLAN_*
    i32        game;    // in the library
    Str        title;
    Str        target;  // the folder the first step installs into, or the
                        //   install's that the steps remove
    Str        refuse;  // why nothing may run, or null
    Slice<Str> notes;   // what the dialog and the CLI say besides
    Str        warn;    //   and a warning, or null
    Str        left;    // a folder an uninstall left behind, once run
};

// What to install, and where; or what to uninstall.
struct InstallAsk {
    u8         mode;     // PLAN_*
    i32        game;     // in the library
    i32        set;      // a set to install by itself, or -1: the game
                         //   and its downloaded DLC (installed DLC,
                         //   uninstalling)
    Slice<Str> langs;    // the languages preferred, GOG's names, in order
    Str        root;     // where games go (installroot)
    Str        datadir;  // never installed into
    Str        tempdir;  // development builds install only below it
    Slice<Str> keep;     // folders an uninstall's never holds, nor is
                         //   in: every library, the token folder
    b32        window;   // setups show their windows from the start
                         //   (else only one that stops unattended)
};

static Str const INSTALL_ROOT = "C:/GOG Games";  // GOG's own default

// The folders an uninstall keeps clear of, beyond the library at hand
// and the data folder: every configured library, and the sign-in's.
static Slice<Str> keepclear(Arena *a, App *app, Config *cfg)
{
    Slice<Str> r = {};
    for (iz i = 0; i < cfg->libs.len; i++) {
        r = push(a, r, cfg->libs[i].root);
    }
    if (app->tokendir.len) {
        r = push(a, r, app->tokendir);
    }
    return r;
}


// Names and command lines

// The configured install folder, else GOG's default.
static Str installroot(Arena *a, Str configured)
{
    return configured.len ? instpath(a, configured) : INSTALL_ROOT;
}

// Why games can't go into root (from installroot), or null if they can.
static Str rootwhy(Str root, Str library, Str datadir, Str galaxy)
{
    if (!root.len) {
        return "the install folder isn't a full path with a drive";
    } else if (root.len > 100) {
        return "the install folder's path is too long (100 characters at most)";
    }
    for (iz i = 0; i < root.len; i++) {
        if (root[i]<0x20 || root[i]=='"') {
            return "the install folder's path has a character installers can't take";
        }
    }
    Str within[] = {library, datadir, galaxy};
    Str why[]    = {
        "the install folder can't hold the library, or be in it",
        "the install folder can't hold magog's data folder, or be in it",
        "the install folder can't hold Galaxy's games folder, or be in it",
    };
    for (iz i = 0; i < countof(within); i++) {
        if (within[i].len && (pathunder(root, within[i]) || pathunder(within[i], root))) {
            return why[i];
        }
    }
    return {};
}

// A Latin-1 letter's base letter (U+00C0 to U+00FF), or 0 to drop it.
static u8 latinbase(i32 r)
{
    static char const map[] =
        "AAAAAAACEEEEIIII"   // U+00C0
        "DNOOOOO\0OUUUUYTs"  // U+00D0: × dropped, Þ as T, ß as s
        "aaaaaaaceeeeiiii"   // U+00E0
        "dnooooo\0ouuuuyty"; // U+00F0: ÷ dropped
    return r>=0xc0 && r<=0xff ? (u8)map[r-0xc0] : 0;
}

// A game's folder name from its title: printable ASCII only, letters
// such as é made plain, marks such as ™ dropped, what Windows forbids
// in a name dropped (a colon becomes " -"), spaces collapsed and at
// most 64 bytes; the slug if that leaves nothing usable.
static Str installname(Arena *a, Str title, Str slug)
{
    Buf b(a, title.len*2 + 1);
    for (iz i = 0; i < title.len;) {
        i32 r = utf8decode(title, &i);
        u8  c = 0;
        if (r == ':') {
            print(&b, " -");
            continue;
        } else if (r>=0x20 && r<0x7f) {
            c = (u8)r;
            switch (c) {
            case '<': case '>': case '"': case '/':
            case '\\': case '|': case '?': case '*':
                c = 0;
            }
        } else if (r==0x2018 || r==0x2019) {
            c = '\'';
        } else if (r==0x2013 || r==0x2014) {
            c = '-';
        } else if (r==0xa0) {
            c = ' ';
        } else if (r==0xc6 || r==0xe6) {
            print(&b, r==0xc6 ? "AE" : "ae");
            continue;
        } else {
            c = latinbase(r);
        }
        if (c) {
            putbyte(&b, c);
        }
    }
    Str raw = finish(&b);

    // Collapse spaces, trim both ends and trailing dots
    Buf o(a, raw.len+1);
    for (iz i = 0; i < raw.len; i++) {
        if (raw[i]==' ' && (!o.len || o.data[o.len-1]==' ')) {
            continue;
        }
        putbyte(&o, raw[i]);
    }
    Str name = finish(&o);
    name = takehead(name, name.len<64 ? name.len : 64);
    for (; name.len && (name[name.len-1]==' ' || name[name.len-1]=='.'); name.len--) {}
    return safename(name) ? name : slug;
}

// A path in the form Windows' programs take: backslashes.
static Str backslashed(Arena *a, Str p)
{
    Str r = clone(a, p);
    for (iz i = 0; i < r.len; i++) {
        r[i] = r[i]=='/' ? (u8)'\\' : r[i];
    }
    return r;
}

// Whether Inno can take a path quoted: no quote or control character,
// and no backslash before the closing quote.
static b32 innopathok(Str p)
{
    if (!p.len || p[p.len-1]=='/' || p[p.len-1]=='\\') {
        return 0;
    }
    for (iz i = 0; i < p.len; i++) {
        if (p[i]<0x20 || p[i]=='"') {
            return 0;
        }
    }
    return 1;
}

// A setup's arguments: unattended, or with its window (GOG's older
// setups stop at their license page when silent), into dir, in Inno's
// language inno (or setup's own choice), logging to log. Both paths
// pass innopathok.
static Str setupargs(Arena *a, Str dir, Str inno, Str log, b32 window = 0)
{
    Buf b(a);
    print(&b, window ? Str("/SP- /NORESTART /NOCLOSEAPPLICATIONS /DIR=\"")
                     : Str("/SP- /SILENT /SUPPRESSMSGBOXES /NORESTART /NOCLOSEAPPLICATIONS /DIR=\""));
    print(&b, backslashed(a, dir));
    putbyte(&b, '"');
    if (inno.len) {
        print(&b, " /LANG=");
        print(&b, inno);
    }
    print(&b, " /LOG=\"");
    print(&b, backslashed(a, log));
    putbyte(&b, '"');
    return finish(&b);
}

// An uninstaller's arguments: unattended, logging to log, which passes
// innopathok. GOG's still asks about saved games.
static Str uninstargs(Arena *a, Str log)
{
    Buf b(a);
    print(&b, "/SILENT /SUPPRESSMSGBOXES /NORESTART /LOG=\"");
    print(&b, backslashed(a, log));
    putbyte(&b, '"');
    return finish(&b);
}

// An exit code as Windows shows it: hex for an NTSTATUS crash.
static Str exitcode(Arena *a, i64 code)
{
    Buf b(a);
    u32 u = (u32)code;
    if (u >= 0xc0000000u) {
        print(&b, "0x");
        printhex(&b, u, 8);
    } else {
        print(&b, (i64)u);
    }
    return finish(&b);
}


// The planner

// Whether a set can be installed: every part named, none in doubt,
// wholly downloaded, and in one folder (Inno looks for its .bin files
// beside its .exe), which is an .exe.
static b32 setready(View *v, i32 set)
{
    Library *lib = v->lib;
    FileSet *s   = &lib->sets[set];
    if (s->note || !s->nmember || !setinfolder(lib, v->scan, set)) {
        return 0;
    }
    LibFile   *first = &lib->files[lib->members[s->member]];
    FileState *fs0   = v->scan->files + lib->members[s->member];
    if (!endswithfold(first->filename, ".exe")) {
        return 0;
    }
    for (i32 m = 0; m < s->nmember; m++) {
        i32 fi = lib->members[s->member+m];
        LibFile *f = &lib->files[fi];
        if (!f->resolved || f->nameonly || v->scan->files[fi].dir!=fs0->dir) {
            return 0;
        }
    }
    return 1;
}

static Str setlang(Library *lib, i32 set)
{
    return lib->files[lib->members[lib->sets[set].member]].lang;
}

// A step for a ready set, but for its kind and folder.
static InstallStep setstep(Arena *a, View *v, i32 set, Str dir)
{
    Library *lib = v->lib;
    FileSet *s   = &lib->sets[set];
    LibFile *f   = &lib->files[lib->members[s->member]];
    InstallStep r = {};
    r.set     = set;
    r.product = s->product;
    r.title   = lib->products[s->product].title;
    r.exe     = join(a, v->scan->root, filerel(a, lib, v->scan, lib->members[s->member]));
    r.dir     = dir;
    r.lang    = f->lang;
    r.inno    = f->lang.len ? langinno(f->lang) : Str{};
    r.ver     = f->version;
    r.nparts  = s->nmember;
    for (i32 m = 0; m < s->nmember; m++) {
        r.bytes += lib->files[lib->members[s->member+m]].bytes;
    }
    return r;
}

// The game's own Windows installer set to install: ready, in the first
// language preferred that has one, else English, else the first. -1
// if none is ready.
static i32 gameset(View *v, i32 game, Slice<Str> langs)
{
    Library *lib = v->lib;
    i32 beg = v->setbeg[game];
    i32 end = v->setbeg[game+1];
    for (iz k = 0; k <= langs.len; k++) {
        Str want = k<langs.len ? langs[k] : Str{"English"};
        for (i32 si = beg; si < end; si++) {
            if (gameinstaller(lib, &lib->sets[si]) && setready(v, si) &&
                    setlang(lib, si)==want) {
                return si;
            }
        }
    }
    for (i32 si = beg; si < end; si++) {
        if (gameinstaller(lib, &lib->sets[si]) && setready(v, si)) {
            return si;
        }
    }
    return -1;
}

static void note(Arena *a, InstallPlan *p, Str s)
{
    p->notes = push(a, p->notes, s);
}

// Why a game's registration rules out a fresh install of it, or null.
static Str registeredwhy(Arena *a, Install *in, InstallPlan *p)
{
    if (in->kind==INST_GALAXY && in->present) {
        return "Galaxy installed it: magog only plays it";
    } else if (in->kind == INST_GALAXY) {
        return "Galaxy still registers it, though its folder is gone; "
               "uninstall it in Galaxy first";
    } else if (in->present) {
        return concat(a, "it's already installed in ", shownpath(a, in->path));
    }
    note(a, p, "Its registration, whose folder is gone, is replaced.");
    return {};
}

// Plan installing a game (with its downloaded DLC in its language), or
// one set by itself: a DLC into its installed game's folder, an extra
// into a folder of its own. v must carry the registrations.
// The checks every install plan ends with: where it all goes, and what
// installers can take. Sets r->refuse, or adds notes.
static void plantail(Arena *perm, View *v, InstallAsk *ask, InstallPlan *r)
{
    Installs *ins = v->inst;
    Str library = instpath(perm, v->scan->root);
    Str data    = instpath(perm, ask->datadir);
    if ((library.len && (pathunder(r->target, library) || pathunder(library, r->target))) ||
            (data.len && pathunder(r->target, data)) ||
            (ins->galaxy.len && pathunder(r->target, ins->galaxy))) {
        r->refuse = "it would go into the library, the data folder or Galaxy's";
        return;
    }
    if (!innopathok(r->target)) {
        r->refuse = "its folder's path has a character installers can't take";
        return;
    }
    #if MAGOG_DEVGUARD
    Str tmp = instpath(perm, ask->tempdir);
    if (!tmp.len || !pathunder(r->target, tmp) || r->target.len==tmp.len) {
        r->refuse = concat(perm, "a development build installs only under ",
                           shownpath(perm, ask->tempdir));
        return;
    }
    #endif
    for (iz i = 0; i < r->steps.len; i++) {
        InstallStep *st = r->steps.data + i;
        if (!innopathok(st->exe)) {
            r->refuse = "an installer's path has a character it can't take";
            return;
        }
        if (st->lang.len && !st->inno.len) {
            note(perm, r, concat(perm, langenglish(st->lang),
                 " has no name in Inno Setup: the installer picks its language."));
            break;
        }
    }
    if (ask->window) {
        note(perm, r, "Each installer shows its window: accept GOG's license there, "
                      "keep the folder it shows, and click Install.");
    }
}

static InstallPlan planinstall(Arena *perm, View *v, InstallAsk *ask)
{
    InstallPlan r   = {};
    Library    *lib = v->lib;
    Installs   *ins = v->inst;
    Game       *g   = &lib->games[ask->game];
    r.game  = ask->game;
    r.title = g->title;
    if (!ins) {
        r.refuse = "the installed games couldn't be read";
        return r;
    }
    Str root = instpath(perm, ask->root);
    r.refuse = rootwhy(root, instpath(perm, v->scan->root),
                       instpath(perm, ask->datadir), ins->galaxy);
    if (r.refuse.len) {
        return r;
    }
    i32      at = findinstall(ins, g->id);
    Install *in = at>=0 ? &ins->list[at] : 0;

    if (ask->set < 0) {
        i32 si = gameset(v, ask->game, ask->langs);
        if (si < 0) {
            b32 any = 0;
            for (i32 k = v->setbeg[ask->game]; k < v->setbeg[ask->game+1]; k++) {
                any |= gameinstaller(lib, &lib->sets[k]);
            }
            r.refuse = any ? Str{"no Windows installer of it is wholly downloaded"}
                           : Str{"GOG lists no Windows installer for it"};
            return r;
        }
        if (in && (r.refuse = registeredwhy(perm, in, &r)).len) {
            return r;
        }
        r.target = join(perm, root, installname(perm, g->title, g->slug));
        InstallStep st = setstep(perm, v, si, r.target);
        st.kind = STEP_GAME;
        r.steps = push(perm, r.steps, st);

        // Its DLC, in the game's language
        Str lang = setlang(lib, si);
        i32 nmissing = 0;
        for (i32 p = g->product+1; p < g->product+g->nproduct; p++) {
            i32 ready = -1;
            b32 any   = 0;
            for (i32 k = v->setbeg[ask->game]; k < v->setbeg[ask->game+1]; k++) {
                FileSet *s = &lib->sets[k];
                if (s->product!=p || s->kind!=KIND_INSTALLER || s->os!=OS_WINDOWS ||
                        setlang(lib, k)!=lang) {
                    continue;
                }
                any = 1;
                if (ready<0 && setready(v, k)) {
                    ready = k;
                }
            }
            if (ready >= 0) {
                InstallStep d = setstep(perm, v, ready, r.target);
                d.kind = STEP_DLC;
                r.steps = push(perm, r.steps, d);
            } else {
                nmissing += any;
            }
        }
        if (nmissing) {
            Buf b(perm);
            print(&b, (i64)nmissing);
            print(&b, nmissing==1 ? Str{" DLC isn't"} : Str{" DLCs aren't"});
            print(&b, " downloaded, and won't be installed.");
            note(perm, &r, finish(&b));
        }

    } else {
        FileSet *s = &lib->sets[ask->set];
        LibFile *f = &lib->files[lib->members[s->member]];
        if (s->kind == KIND_PATCH) {
            r.refuse = "magog doesn't install patches: install the game's current installer";
            return r;
        } else if (s->kind==KIND_INSTALLER && s->os!=OS_WINDOWS) {
            r.refuse = concat(perm, "it's an installer for ", oslong(s->os));
            return r;
        } else if (s->kind==KIND_EXTRA && !endswithfold(f->filename, ".exe")) {
            r.refuse = "it isn't an installer";
            return r;
        } else if (!setready(v, ask->set)) {
            r.refuse = "it isn't wholly downloaded";
            return r;
        }

        InstallStep st = {};
        if (s->kind == KIND_EXTRA) {
            Str name = installname(perm, f->name, f->filename);
            r.target = join(perm, root, name);
            st = setstep(perm, v, ask->set, r.target);
            st.kind  = STEP_EXTRA;
            st.title = f->name;
            note(perm, &r, "An extra runs only if it's an Inno Setup installer, "
                           "and what it registers is found afterwards.");
        } else if (s->product == g->product) {
            if (in && (r.refuse = registeredwhy(perm, in, &r)).len) {
                return r;
            }
            r.target = join(perm, root, installname(perm, g->title, g->slug));
            st = setstep(perm, v, ask->set, r.target);
            st.kind = STEP_GAME;
        } else {
            if (!in || !in->present) {
                r.refuse = concat(perm, g->title, " isn't installed");
                return r;
            } else if (in->kind == INST_GALAXY) {
                r.refuse = concat(perm, g->title, " was installed by Galaxy: "
                                  "install its DLC there");
                return r;
            }
            r.target = clone(perm, in->path);  // the snapshot goes after the run
            st = setstep(perm, v, ask->set, r.target);
            st.kind = STEP_DLC;
        }
        r.steps = push(perm, r.steps, st);
    }

    plantail(perm, v, ask, &r);
    return r;
}

// Inno's name of a language as a registration has it, or null if it
// isn't one /LANG can take unquoted.
static Str innoname(Str s)
{
    for (iz i = 0; i < s.len; i++) {
        if (s[i]<'a' || s[i]>'z') {
            return {};
        }
    }
    return s;
}

// A note on n installed DLC that stay as they are, because they have
// what, or (null) are already GOG's version.
static void dlcnote(Arena *perm, InstallPlan *r, i32 n, Str what)
{
    if (!n) {
        return;
    }
    Buf b(perm);
    print(&b, (i64)n);
    if (!what.data) {
        print(&b, n==1 ? Str{" installed DLC is"} : Str{" installed DLCs are"});
        print(&b, " already GOG's version");
    } else {
        print(&b, n==1 ? Str{" installed DLC has"} : Str{" installed DLCs have"});
        print(&b, what);
    }
    print(&b, n==1 ? Str(", and stays as it is.") : Str(", and stay as they are."));
    note(perm, r, finish(&b));
}

// The installed games that Upgrade or Reinstall covers: the game, if
// GOG's installer in its installed language is another version (or
// for Reinstall, the same), and each of its installed DLC likewise,
// all into its folder. Nothing new is installed, and nothing removed.
static InstallPlan planupgrade(Arena *perm, View *v, InstallAsk *ask)
{
    InstallPlan r   = {};
    Library    *lib = v->lib;
    Installs   *ins = v->inst;
    Game       *g   = &lib->games[ask->game];
    GameView   *gv  = v->games + ask->game;
    r.mode  = PLAN_UPGRADE;
    r.game  = ask->game;
    r.title = g->title;
    if (!ins) {
        r.refuse = "the installed games couldn't be read";
        return r;
    } else if (gv->inst < 0) {
        r.refuse = concat(perm, g->title, " isn't installed");
        return r;
    }
    Install *in = &ins->list[gv->inst];
    if (in->kind == INST_GALAXY) {
        r.refuse = concat(perm, g->title, " was installed by Galaxy: update it there");
        return r;
    } else if (!in->uninst.len) {
        r.refuse = concat(perm, g->title, " has no uninstaller its registration and "
                                          "Inno Setup's agree on, so it may not be "
                                          "an install of GOG's installer");
        return r;
    } else if (gv->upset < 0) {
        r.refuse = "GOG lists no one Windows installer of it in its installed "
                   "language to install over it, or the game is ignored";
        return r;
    } else if (!setready(v, gv->upset)) {
        r.refuse = "GOG's installer of it isn't wholly downloaded";
        return r;
    }
    r.mode   = gv->upgrade ? PLAN_UPGRADE : PLAN_REINSTALL;
    r.target = clone(perm, in->path);  // the snapshot goes after the run
    InstallStep st = setstep(perm, v, gv->upset, r.target);
    st.kind  = STEP_GAME;
    st.regid = in->id;
    Str inno = innoname(in->lang);
    st.inno  = inno.len ? clone(perm, inno) : st.inno;
    r.steps  = push(perm, r.steps, st);

    // Its installed DLC, in the game's set's language
    Str lang     = setlang(lib, gv->upset);
    i32 nmissing = 0;
    i32 nsame    = 0;
    i32 nnone    = 0;
    i32 nmany    = 0;
    for (iz i = 0; i < ins->list.len; i++) {
        Install *d = &ins->list[i];
        if (d->base!=g->id || !d->present) {
            continue;
        }
        Str name = d->name.len ? d->name : idkey(perm, d->id);
        if (!equalfold(d->path, in->path)) {
            r.refuse = concat(perm, concat(perm, "its DLC ", name),
                              " is registered in another folder");
            return r;
        }
        i32 p = instproduct(lib, ask->game, d);
        if (p < 0) {
            note(perm, &r, concat(perm, concat(perm, "Its DLC ", name),
                                  " isn't in the library, and stays as it is."));
            continue;
        }
        // Like the game's set: its installed version's, else the only one
        i32 same = -1, only = -1, n = 0;
        for (i32 k = v->setbeg[ask->game]; k < v->setbeg[ask->game+1]; k++) {
            FileSet *s  = &lib->sets[k];
            LibFile *f  = &lib->files[lib->members[s->member]];
            if (s->product!=p || s->kind!=KIND_INSTALLER || s->os!=OS_WINDOWS ||
                    (f->lang.len && f->lang!=lang &&
                     !langmatch(f->lang, d->lang, d->code))) {
                continue;
            }
            same = same<0 && setversion(lib, k, d->ver) ? k : same;
            only = k;
            n++;
        }
        i32 ready = same>=0 ? same : n==1 ? only : -1;
        if (!n) {
            nnone++;
            continue;
        } else if (ready < 0) {
            nmany++;
            continue;
        } else if (!setready(v, ready)) {
            nmissing++;
            continue;
        }
        InstallStep ds = setstep(perm, v, ready, r.target);
        if (r.mode==PLAN_UPGRADE && setversion(lib, ready, d->ver)) {
            nsame++;  // already GOG's: no need to ask for consent again
            continue;
        }
        ds.kind  = STEP_DLC;
        ds.regid = d->id;
        Str dinno = innoname(d->lang);
        ds.inno  = dinno.len ? clone(perm, dinno) : st.inno;
        r.steps  = push(perm, r.steps, ds);
    }
    dlcnote(perm, &r, nnone, " no Windows installer from GOG in its language");
    dlcnote(perm, &r, nmany, " more than one Windows installer from GOG in its "
                             "language, none of its version");
    dlcnote(perm, &r, nmissing, " no downloaded installer");
    dlcnote(perm, &r, nsame, Str{});
    note(perm, &r, r.mode==PLAN_UPGRADE
        ? Str("It installs over the install, into its folder: saved games, settings "
              "and files the installer doesn't ship stay, and the files it ships are "
              "replaced. Files the old version had and the new one doesn't stay too.")
        : Str("It installs the same version over the install, into its folder: "
              "saved games, settings and files the installer doesn't ship stay, and "
              "the files it ships are replaced."));
    plantail(perm, v, ask, &r);
    return r;
}

// Why an install can't be uninstalled by its uninstaller, or null.
static Str uninstwhy(Arena *a, Install *in, Str title)
{
    if (in->kind == INST_GALAXY) {
        return concat(a, title, " was installed by Galaxy: uninstall it there");
    } else if (!in->present) {
        return concat(a, title, "'s folder is gone, and its uninstaller with it");
    } else if (!in->uninst.len) {
        return concat(a, title, " has no uninstaller its registration and "
                                "Inno Setup's agree on");
    }
    return {};
}

// A step running an install's uninstaller.
static InstallStep unstep(Library *lib, i32 game, Install *in)
{
    i32 p = in->base ? instproduct(lib, game, in) : lib->games[game].product;
    InstallStep r = {};
    r.set     = -1;
    r.product = p;
    r.kind    = in->base ? STEP_DLC : STEP_GAME;
    r.title   = p>=0 ? lib->products[p].title : in->name;
    r.exe     = in->uninst;
    r.dir     = in->path;
    r.ver     = in->ver;
    r.bytes   = in->size;
    r.regid   = in->id;
    return r;
}

// Plan uninstalling a game: its installed DLC first, the last installed
// (the highest uninstaller number) first, then the game, each with its
// own uninstaller. v must carry the registrations.
static InstallPlan planuninstall(Arena *perm, View *v, InstallAsk *ask)
{
    InstallPlan r   = {};
    Library    *lib = v->lib;
    Installs   *ins = v->inst;
    Game       *g   = &lib->games[ask->game];
    r.mode  = PLAN_UNINSTALL;
    r.game  = ask->game;
    r.title = g->title;
    if (!ins) {
        r.refuse = "the installed games couldn't be read";
        return r;
    }
    i32 at = findinstall(ins, g->id);
    if (at < 0) {
        r.refuse = concat(perm, g->title, " isn't installed");
        return r;
    }
    Install *in = &ins->list[at];
    if ((r.refuse = uninstwhy(perm, in, g->title)).len) {
        return r;
    }
    r.target = clone(perm, in->path);  // the snapshot goes after the run

    // Its DLC, the highest number first; any registered must go first
    Slice<Install *> dlc = {};
    for (iz i = 0; i < ins->list.len; i++) {
        Install *d = &ins->list[i];
        if (d->base != g->id) {
            continue;
        }
        Str name = d->name.len ? d->name : idkey(perm, d->id);
        if ((r.refuse = uninstwhy(perm, d, name)).len) {
            r.refuse = concat(perm, "its DLC ", r.refuse);
            return r;
        }
        // Each DLC uninstaller in the game's folder, and its own: one
        // elsewhere could delete a folder this plan never checked
        if (!equalfold(d->path, in->path)) {
            r.refuse = concat(perm, concat(perm, "its DLC ", name),
                              " is registered in another folder");
            return r;
        }
        b32 shared = equalfold(d->uninst, in->uninst);
        for (iz k = 0; k < dlc.len; k++) {
            shared |= equalfold(d->uninst, dlc[k]->uninst);
        }
        if (shared) {
            r.refuse = concat(perm, concat(perm, "its DLC ", name),
                              " shares an uninstaller with another registration");
            return r;
        }
        dlc = push(perm, dlc, d);
        for (iz k = dlc.len-1; k>0 && dlc[k-1]->unnum<dlc[k]->unnum; k--) {
            Install *s = dlc[k];
            dlc[k]   = dlc[k-1];
            dlc[k-1] = s;
        }
    }
    for (iz i = 0; i < dlc.len; i++) {
        InstallStep st = unstep(lib, ask->game, dlc[i]);
        st.exe   = clone(perm, st.exe);
        st.dir   = clone(perm, st.dir);
        st.ver   = clone(perm, st.ver);
        st.title = clone(perm, st.title);
        r.steps  = push(perm, r.steps, st);
    }
    InstallStep st = unstep(lib, ask->game, in);
    st.exe   = clone(perm, st.exe);
    st.dir   = r.target;
    st.ver   = clone(perm, st.ver);
    st.title = clone(perm, st.title);
    r.steps  = push(perm, r.steps, st);

    // An uninstaller may delete its whole folder: never a drive, the
    // library or the data folder
    if (r.target.len <= 3) {
        r.refuse = "its folder is a drive's root";
        return r;
    }
    Str library = instpath(perm, v->scan->root);
    Str data    = instpath(perm, ask->datadir);
    if ((library.len && (pathunder(r.target, library) || pathunder(library, r.target))) ||
            (data.len && (pathunder(r.target, data) || pathunder(data, r.target)))) {
        r.refuse = "its folder holds, or is in, the library or the data folder";
        return r;
    }
    Str root = instpath(perm, ask->root);
    if (root.len && pathunder(root, r.target)) {
        r.refuse = "its folder holds the install folder, where every game goes";
        return r;
    }
    if (ins->galaxy.len && pathunder(ins->galaxy, r.target)) {
        r.refuse = "its folder holds Galaxy's games folder";
        return r;
    }
    // Nor another game's folder: No would delete it too
    for (iz i = 0; i < ins->list.len; i++) {
        Install *o = &ins->list[i];
        if (o!=in && o->base!=g->id && o->present && pathunder(o->path, r.target)) {
            Str name = o->name.len ? o->name : idkey(perm, o->id);
            r.refuse = concat(perm, concat(perm, "its folder holds another game, ", name),
                              ", installed there");
            return r;
        }
    }
    #if MAGOG_DEVGUARD
    Str tmp = instpath(perm, ask->tempdir);
    if (!tmp.len || !pathunder(r.target, tmp) || r.target.len==tmp.len) {
        r.refuse = concat(perm, "a development build uninstalls only under ",
                          shownpath(perm, ask->tempdir));
        return r;
    }
    #endif
    for (iz i = 0; i < r.steps.len; i++) {
        if (!innopathok(r.steps[i].exe)) {
            r.refuse = "an uninstaller's path has a character it can't take";
            return r;
        }
    }

    note(perm, &r, "GOG's uninstaller asks whether to keep saved games. "
                   "Yes keeps the folder, with the saves and every file it "
                   "didn't install; No deletes the whole folder.");
    if (dlc.len) {
        note(perm, &r, "A DLC's uninstaller may ask too: answer Yes there, or "
                       "it deletes the folder before the game's own uninstaller "
                       "runs, which leaves the game registered.");
    }
    if (in->saves.len && pathunder(in->saves, in->path)) {
        r.warn = concat(perm, concat(perm, "Its saved games are in ",
                        shownpath(perm, in->saves)),
                        ", inside that folder: answer Yes to keep them.");
    }
    return r;
}


// The task

enum : i32 {
    IN_SCAN,     // the folder again
    IN_READ,     //   and the registrations
    IN_VERIFY,   // parts no record vouches for, one at a time
    IN_READY,    // the plan, waiting for installgo or installcancel
    IN_RUN,      // one step at a time, each judged by the registrations after
    IN_DONE,
};

struct InstallTask {
    Task        t;
    App        *app;
    Arena      *perm;
    Fs         *fs;        // the library's, to verify in
    Str         aliases;   // the library's, for its scan
    ViewFilter  vf;
    Marks       marks;     // verified, used; inst, replaced
    InstallAsk  ask;
    b32         busy;      // the queue has unfinished downloads of the game
    b32         verifyfirst;  // verify before the plan is ready (not a dry run)
    b32         canlog;    // engine.lock is held: verify records are kept
    Str         fakeinst;  // the fixture's registry.json, or null: installers
                           //   are then only played (JOB_INSTALL's n[2]),
                           //   and checksums not compared
    i32         stage;
    Snapshot   *lib;
    Snapshot   *scan;
    Snapshot   *inst;
    View        view;
    InstallPlan plan;
    Slice<i32>  verify;    // library files to verify
    iz          nextv;
    u64         vjob;      // the verify running
    i64         vdone;     //   its progress
    i64         vtotal;
    i32         nunverified;  // parts no record vouches for
    b32         vskip;     // the rest of verifying, skipped: on to the plan
    Str         fail;      // why it ended before the plan, or null
    iz          next;      // the step to run next, or running
    b32         cancel;
    i32         ndone;
    i32         nfailed;
    JobSpec     retry;     // a job its pool had no room for, sent again
    i32         retrypool; //   by installstep
    b32         retrying;
    b32         reread;    // the registrations, read again before the
                           //   first uninstaller
    Arena       scratch;   // apart from perm, for checks before each step
};

// Scratch for the checks before a step, apart from perm, where their
// notes go. Carved once: each step takes a copy.
static Arena stepscratch(InstallTask *t)
{
    if (!t->scratch.beg) {
        t->scratch = carve(t->perm, (iz)1<<20);
    }
    return t->scratch;
}

static void installfinish(InstallTask *t, Str fail)
{
    t->fail  = fail.data ? keep(t->perm, fail) : fail;
    t->stage = IN_DONE;
    if (t->retrying) {
        release(t->retry.ref);
        t->retrying = 0;
    }
    release(t->inst);
    release(t->scan);
    release(t->lib);
    t->inst = t->scan = t->lib = 0;
    endtask(&t->t);
}

static void installsend(InstallTask *t, i32 pool, JobSpec spec)
{
    if (!enqueue(t->t.e, &t->t, pool, spec)) {
        t->retry     = spec;
        t->retrypool = pool;
        t->retrying  = 1;
        retain(spec.ref);
    }
}

static void readinstallsagain(InstallTask *t)
{
    JobSpec spec = {};
    spec.kind = JOB_INSTALLS;
    spec.s[0] = t->fakeinst;
    installsend(t, POOL_AUX, spec);
}

// The folder above a path from instpath, or null at a drive's root.
static Str updir(Str p)
{
    if (p.len <= 3) {
        return {};
    }
    iz i = p.len;
    for (; i>3 && p[i-1]!='/'; i--) {}
    return takehead(p, i>3 ? i-1 : 3);
}

// Whether path is dir or below it, by the file system's ids, which see
// through short names, letter case, "..", and the like. A path that
// doesn't exist is under nothing. Both from instpath.
static b32 idunder(Os *os, Arena a, Str path, Str dir)
{
    FileId d = os_fileid(os, a, dir);
    if (!d.ok) {
        return 0;
    }
    for (Str p = path; p.len; p = updir(p)) {
        if (sameid(os_fileid(os, a, p), d)) {
            return 1;
        }
    }
    return 0;
}

// Why an uninstaller mustn't run in target now, or null. GOG's may
// delete its whole folder, so the folder mustn't hold, nor be in, the
// library, the data folder or another library; nor hold the install
// folder, Galaxy's, Windows' own, or another game; nor be one of the
// profile's own folders; and nothing may run from it. Checked by name
// and by the file system's ids, when the plan is made and again before
// each uninstaller runs.
static Str unsafe(InstallTask *t, Arena a, Str target)
{
    Arena *perm = t->perm;  // a lies apart from it
    Os    *os   = t->app->os;
    struct { Str path; b32 both; b32 must; } guard[40] = {};
    iz n = 0;
    guard[n].path = t->view.scan->root; guard[n].both = 1; guard[n++].must = 1;
    guard[n].path = t->ask.datadir;     guard[n].both = 1; guard[n++].must = 1;
    guard[n].path = t->ask.root;        guard[n++].must = 1;
    guard[n++].path = t->ask.tempdir;
    guard[n++].path = t->inst->inst.galaxy;
    Str env[] = {
        "SystemRoot", "ProgramFiles", "ProgramFiles(x86)", "ProgramW6432",
        "ProgramData", "PUBLIC", "USERPROFILE", "APPDATA", "LOCALAPPDATA",
    };
    for (iz i = 0; i < countof(env); i++) {
        guard[n++].path = os_getenv(os, &a, env[i]);
    }
    for (iz i = 0; i<t->ask.keep.len && n<countof(guard); i++) {
        guard[n].path = t->ask.keep[i]; guard[n].both = 1; guard[n++].must = 1;
    }

    target = instpath(&a, target);
    if (!target.len) {
        return "its folder isn't a drive's path";
    }
    for (iz i = 0; i < n; i++) {
        if (!guard[i].path.len) {
            continue;
        }
        Str g   = instpath(&a, guard[i].path);
        Str raw = trim(guard[i].path);
        b32 net = raw.len>1 && (raw[0]=='/' || raw[0]=='\\') && (raw[1]=='/' || raw[1]=='\\');
        if (!g.len && guard[i].must && net) {
            return concat(perm, concat(perm, "it can't tell whether its folder holds ",
                                       shownpath(&a, guard[i].path)),
                          ", not a drive's path");
        } else if (!g.len) {
            continue;
        }
        b32 holds = pathunder(g, target) || idunder(os, a, g, target);
        b32 in    = guard[i].both && (pathunder(target, g) || idunder(os, a, target, g));
        if (holds || in) {
            Str why = guard[i].both ? Str("its folder holds, or is in, ") : Str("its folder holds ");
            return concat(perm, why, shownpath(&a, g));
        }
    }
    Str profile = instpath(&a, os_getenv(os, &a, "USERPROFILE"));
    Str above   = updir(target);
    if (profile.len && above.len && (equalfold(above, profile) ||
            sameid(os_fileid(os, a, above), os_fileid(os, a, profile)))) {
        return concat(perm, concat(perm, "its folder is one of ",
                                   shownpath(&a, profile)), "'s own");
    }

    // Another game installed inside it
    Installs *ins = &t->inst->inst;
    for (iz i = 0; i < ins->list.len; i++) {
        Install *o    = &ins->list[i];
        b32      mine = 0;
        for (iz s = 0; s < t->plan.steps.len; s++) {
            mine |= t->plan.steps[s].regid == o->id;
        }
        if (!mine && o->present && o->path.len &&
                (pathunder(o->path, target) || idunder(os, a, o->path, target))) {
            Str name = o->name.len ? o->name : idkey(&a, o->id);
            return concat(perm, concat(perm, "its folder holds another game, ", name),
                          ", installed there");
        }
    }

    ProcList pl = os_procsunder(os, &a, target);
    if (!pl.ok) {
        return "the programs running couldn't be listed";
    } else if (pl.paths.len) {
        return concat(perm, shownpath(&a, pl.paths[0]), " is running: close it first");
    }
    return {};
}

// Why an uninstall step mustn't run now, or null: its registration as
// the plan saw it, its uninstaller still there, its folder still safe.
static Str unstepwhy(InstallTask *t, Arena scratch, InstallStep *st, Install *now)
{
    if (!t->inst->inst.ok || !now) {
        return "the registrations couldn't be read";
    } else if (!now->present || !now->uninst.len) {
        return "its folder or its uninstaller is gone, maybe deleted by the "
               "uninstaller before it; its registration stays";
    } else if (!equalfold(now->path, st->dir) || !equalfold(now->uninst, st->exe)) {
        return "its registration changed since the plan; look again";
    }
    return unsafe(t, scratch, st->dir);
}

// The checks a plan can't make itself: the queue, the folder, and what
// runs from it. Then the parts to verify.
static void installcheck(InstallTask *t)
{
    InstallPlan *p  = &t->plan;
    Os          *os = t->app->os;
    if (p->refuse.len) {
        return;
    }
    b32 un = p->mode == PLAN_UNINSTALL;
    if (t->busy && !un) {
        p->refuse = "the queue has unfinished downloads of this game";
        return;
    }
    Arena a     = carve(t->perm, (iz)1<<20);  // apart: results go in perm
    b32   fresh = p->mode==PLAN_INSTALL && p->steps.len && p->steps[0].kind!=STEP_DLC;
    Stat st   = os_stat(os, a, p->target);
    if (fresh && st.exists && !os_isempty(os, a, p->target)) {
        p->refuse = concat(t->perm, shownpath(&a, p->target), " is already there, and not empty");
        return;
    }
    if (un) {
        p->refuse = unsafe(t, a, p->target);
        if (p->refuse.len) {
            return;
        }
    } else if (st.exists) {
        ProcList pl = os_procsunder(os, &a, p->target);
        if (!pl.ok) {
            p->refuse = "the programs running couldn't be listed";
            return;
        } else if (pl.paths.len) {
            p->refuse = concat(t->perm, shownpath(&a, pl.paths[0]), " is running: close it first");
            return;
        }
    }

    // Parts no record vouches for
    Library *lib = t->view.lib;
    Scan    *sc  = t->view.scan;
    for (iz i = 0; i < p->steps.len; i++) {
        if (p->steps[i].set < 0) {
            continue;  // an uninstaller
        }
        FileSet *s = &lib->sets[p->steps[i].set];
        for (i32 m = 0; m < s->nmember; m++) {
            i32        fi  = lib->members[s->member+m];
            FileState *fs  = sc->files + fi;
            Arena      tmp = a;
            Str        key = verifykey(&tmp, sc->root, filerel(&tmp, lib, sc, fi),
                                       fs->size, fs->mtime);
            Verified *vr = upsert(&t->marks.verified, key, 0);
            if (!vr || !equalfold(vr->md5, lib->files[fi].md5)) {
                t->verify = push(t->perm, t->verify, fi);
            }
        }
    }
    t->nunverified = (i32)t->verify.len;
}

static void verifyfeed(InstallTask *t)
{
    if (t->stage!=IN_VERIFY || t->t.pending || t->retrying) {
        return;
    }
    if (t->cancel) {
        installfinish(t, {});
        return;
    } else if (t->vskip && t->nextv<t->verify.len) {
        iz n = t->verify.len - t->nextv;
        Buf b(t->perm);
        print(&b, (i64)n);
        print(&b, n==1 ? Str(" part wasn't") : Str(" parts weren't"));
        print(&b, " verified against GOG's checksums: skipped.");
        note(t->perm, &t->plan, finish(&b));
        t->stage = IN_READY;
        return;
    } else if (t->nextv >= t->verify.len) {
        t->stage = IN_READY;
        return;
    }
    i32 fi = t->verify[t->nextv];
    JobSpec spec = {};
    spec.kind = JOB_VERIFY;
    spec.fs   = t->fs;
    spec.s[0] = filerel(t->perm, t->view.lib, t->view.scan, fi);
    spec.s[1] = t->view.lib->files[fi].md5;
    t->vjob   = enqueue(t->t.e, &t->t, POOL_BULK, spec);  // else again next step
    t->vdone  = 0;
    t->vtotal = t->view.lib->files[fi].bytes;
}

// A setup that stopped, unattended, at its license page, ready to go
// again with its window, into a log of its own.
static void windowstep(InstallTask *t, InstallStep *st)
{
    Str log = st->log;
    log.len -= endswith(log, ".log") ? 4 : 0;
    st->log     = concat(t->perm, log, "-window.log");
    st->args    = setupargs(t->perm, st->dir, st->inno, st->log, 1);
    st->window  = 1;
    st->stopped = 0;
    st->status  = IS_READY;
    st->note    = {};
    st->code    = 0;
}

// Whether a setup that ran unattended stopped at a page it wouldn't
// leave, by its log: GOG's older setups (Inno 5.5.9) want their license
// accepted in their window.
static b32 stoppedsilent(InstallTask *t, InstallStep *st)
{
    Arena scratch = stepscratch(t);
    Str   log     = os_read(t->app->os, &scratch, st->log, (iz)1<<19);
    return find(log, "Failed to proceed to next wizard page") >= 0;
}

// Judge a step that ran by the registrations before and after: the
// game's id at its folder, a DLC of the game there, or for an extra,
// whatever registered anew.
static void judge(InstallTask *t, InstallStep *st, Installs *was, Installs *now)
{
    Arena   *a   = t->perm;
    Library *lib = t->view.lib;
    i64      id  = lib->games[t->plan.game].id;
    i32      hit = -1;
    if (t->plan.mode == PLAN_UNINSTALL) {
        // Done once its registration is gone, whatever the code, but
        // only if the registrations could be read at all
        if (!now->ok) {
            st->status = IS_FAILED;
            st->note   = concat(a, "it ran, but the registrations couldn't be read "
                                   "afterwards; the uninstaller exited with ",
                                exitcode(a, st->code));
        } else if (findinstall(now, st->regid) < 0) {
            st->status = IS_DONE;
            Stat fs = os_stat(t->app->os, *a, st->dir);
            if (st->kind==STEP_GAME && fs.exists) {
                t->plan.left = st->dir;
                st->note = "its folder stays, with what the uninstaller kept";
            }
        } else if (st->code==2 || st->code==5) {
            st->status = IS_CANCELLED;
            st->note   = st->code==2 ? Str{"cancelled, or consent declined"} : Str{"cancelled"};
        } else {
            st->status = IS_FAILED;
            st->note   = concat(a, "still registered; the uninstaller exited with ",
                                exitcode(a, st->code));
        }
        return;
    }
    if (!now->ok) {
        st->status = IS_FAILED;
        st->note   = concat(a, "it ran, but the registrations couldn't be read "
                               "afterwards; the installer exited with ",
                            exitcode(a, st->code));
        return;
    }
    for (iz i = 0; i < now->list.len; i++) {
        Install *in = &now->list[i];
        if (!in->present) {
            continue;
        }
        i32      w   = findinstall(was, in->id);
        Install *old = w>=0 ? &was->list[w] : 0;
        // Changed by this step: a registration that was there before,
        // even one whose folder was gone, must have been written anew
        b32 fresh = !old || old->date!=in->date || old->ver!=in->ver ||
                    !equalfold(old->path, in->path);
        b32 here  = equalfold(in->path, st->dir);
        switch (st->kind) {
        case STEP_GAME:
            hit = fresh && in->id==id && here ? (i32)i : hit;
            break;
        case STEP_DLC:
            if (fresh && here && in->base==id &&
                    (hit<0 || instproduct(lib, t->plan.game, in)==st->product)) {
                hit = (i32)i;
            }
            break;
        case STEP_EXTRA:
            hit = fresh && hit<0 ? (i32)i : hit;
            break;
        }
    }

    if (hit >= 0) {
        Install *in = &now->list[hit];
        st->status = IS_DONE;
        st->regid  = in->id;
        if (st->kind == STEP_EXTRA) {
            i32 w = findinstall(was, in->id);
            st->note = concat(a, "registered as ", in->name.len ? in->name : idkey(a, in->id));
            if (w>=0 && was->list[w].present) {
                st->note = concat(a, st->note, ", over the install in ");
                st->note = concat(a, st->note, shownpath(a, was->list[w].path));
            }
        } else if (st->ver.len && st->set>=0 && !setversion(lib, st->set, in->ver)) {
            st->note = concat(a, "registered as version ", in->ver);
        }
    } else if (st->kind==STEP_EXTRA && st->code==0) {
        st->status = IS_DONE;
        st->note   = "it registered nothing";
    } else if (st->code==2 || st->code==5) {
        st->status = IS_CANCELLED;
        st->note   = st->code==2 ? Str{"cancelled, or consent declined"} : Str{"cancelled"};
    } else if (!st->window && stoppedsilent(t, st)) {
        st->status  = IS_FAILED;  // unless it goes again (windowstep)
        st->stopped = 1;
        st->note    = "it won't install unattended: GOG's older installers stop at "
                      "their license page";
    } else if (t->plan.mode != PLAN_INSTALL) {
        st->status = IS_FAILED;
        st->note   = concat(a, "its registration didn't change; the installer exited with ",
                            exitcode(a, st->code));
    } else {
        st->status = IS_FAILED;
        st->note   = concat(a, "not registered; the installer exited with ", exitcode(a, st->code));
    }
}

// Why an upgrade's step mustn't run now, or null: its registration
// still where the plan saw it, and nothing running from its folder.
static Str upstepwhy(InstallTask *t, Arena a, InstallStep *st)
{
    Installs *ins = &t->inst->inst;
    i32       at  = findinstall(ins, st->regid);
    if (!ins->ok) {
        return "the registrations couldn't be read";
    } else if (at<0 || !ins->list[at].present || !equalfold(ins->list[at].path, st->dir)) {
        return "its registration changed since the plan; look again";
    }
    ProcList pl = os_procsunder(t->app->os, &a, st->dir);
    if (!pl.ok) {
        return "the programs running couldn't be listed";
    } else if (pl.paths.len) {
        return concat(t->perm, shownpath(&a, pl.paths[0]), " is running: close it first");
    }
    return {};
}

static void skiprest(InstallTask *t)
{
    Slice<InstallStep> ss = t->plan.steps;
    for (iz i = t->next+1; i < ss.len; i++) {
        ss[i].status = ss[i].status==IS_READY ? (u8)IS_SKIPPED : ss[i].status;
    }
}

static void installfeed(InstallTask *t)
{
    if (t->stage!=IN_RUN || t->t.pending || t->retrying) {
        return;
    }
    Slice<InstallStep> ss = t->plan.steps;
    for (; t->next<ss.len && ss[t->next].status!=IS_READY; t->next++) {}
    if (t->next >= ss.len) {
        installfinish(t, {});
        return;
    } else if (t->cancel) {
        for (iz i = t->next; i < ss.len; i++) {
            ss[i].status = ss[i].status==IS_READY ? (u8)IS_SKIPPED : ss[i].status;
        }
        installfinish(t, {});
        return;
    }
    InstallStep *st = ss.data + t->next;
    if (t->ask.mode == PLAN_UNINSTALL) {
        Installs *ins = &t->inst->inst;
        i32       at  = findinstall(ins, st->regid);
        if (ins->ok && at<0) {
            st->status = IS_SKIPPED;
            st->note   = "its registration had gone already";
            t->next++;
            installfeed(t);
            return;
        }
        Arena scratch = stepscratch(t);
        Str   why     = unstepwhy(t, scratch, st, at<0 ? 0 : &ins->list[at]);
        if (why.len) {
            st->status = IS_FAILED;
            st->note   = why;
            t->nfailed++;
            skiprest(t);
            t->next++;
            installfinish(t, {});
            return;
        }
    }
    if (t->plan.mode==PLAN_UPGRADE || t->plan.mode==PLAN_REINSTALL) {
        Arena scratch = stepscratch(t);
        Str   why     = upstepwhy(t, scratch, st);
        if (why.len) {
            st->status = IS_FAILED;
            st->note   = why;
            t->nfailed++;
            skiprest(t);
            t->next++;
            installfinish(t, {});
            return;
        }
    }
    JobSpec spec = {};
    spec.kind = JOB_INSTALL;
    spec.s[0] = st->exe;
    spec.s[1] = st->args;
    spec.s[2] = t->ask.tempdir;
    spec.s[3] = st->dir;
    spec.n[1] = st->kind == STEP_EXTRA;
    if (t->fakeinst.len && t->plan.mode==PLAN_UNINSTALL) {
        spec.n[0] = st->regid;  // its registration goes; the folder stays
        spec.n[2] = 2;
    } else if (t->fakeinst.len) {
        // Registered as the fixture's are: a DLC under its game's id
        i64 id   = t->view.lib->games[t->plan.game].id;
        i64 base = st->kind==STEP_DLC ? id : 0;
        Buf b(t->perm);
        print(&b, base);
        putbyte(&b, '|');
        print(&b, st->kind==STEP_GAME ? t->plan.title : st->title);
        putbyte(&b, '|');
        print(&b, st->ver.len ? st->ver : Str{"1.0"});
        spec.s[1] = finish(&b);
        spec.s[2] = st->log;  // an older setup's stop, played, goes there
        spec.n[3] = st->window;
        spec.n[0] = st->regid>0 ? st->regid  // over its registration
                  : st->kind==STEP_GAME ? id : id + 10000*(st->kind==STEP_DLC ? 1 : 2) +
                    (st->product - t->view.lib->games[t->plan.game].product);
        spec.n[2] = 1;
    }
    installsend(t, POOL_PROC, spec);
}

// The rest are skipped after one that didn't succeed.
static void installdone(Task *task, JobDone *d)
{
    InstallTask *t = (InstallTask *)task;
    JobOut      *o = &d->out;
    if (t->cancel && t->stage<IN_READY) {
        if (d->kind==JOB_SCAN || d->kind==JOB_INSTALLS) {
            release(o->snap);
        }
        installfinish(t, {});
        return;
    }
    switch (d->kind) {
    case JOB_SCAN:
        release(t->scan);
        t->scan = o->snap;
        if (!t->scan) {
            installfinish(t, o->err.len ? o->err : Str{"the folder could not be scanned"});
            return;
        }
        readinstallsagain(t);
        t->stage = IN_READ;
        break;

    case JOB_INSTALLS:
        if (!o->snap) {
            if (t->stage==IN_RUN && t->reread) {
                t->reread = 0;
                installfinish(t, o->err.len ? o->err : Str{"the installed games could not be read"});
                return;
            } else if (t->stage == IN_RUN) {
                InstallStep *st = t->plan.steps.data + t->next;
                st->status = IS_FAILED;  // it ran, and what it did is unknown
                st->note   = "it ran, but the installed games couldn't be read afterwards";
                t->nfailed++;
                skiprest(t);
                t->next++;
                installfinish(t, {});  // the step says what happened
                return;
            }
            installfinish(t, o->err.len ? o->err : Str{"the installed games could not be read"});
            return;
        } else if (t->stage == IN_READ) {
            release(t->inst);
            t->inst       = o->snap;
            t->marks.inst = &t->inst->inst;
            t->view = computeview(t->perm, &t->lib->lib, &t->scan->scan, &t->vf, &t->marks);
            switch (t->ask.mode) {
            case PLAN_UNINSTALL: t->plan = planuninstall(t->perm, &t->view, &t->ask); break;
            case PLAN_UPGRADE:   t->plan = planupgrade(t->perm, &t->view, &t->ask);   break;
            default:             t->plan = planinstall(t->perm, &t->view, &t->ask);
            }
            installcheck(t);
            if (t->plan.refuse.len || !t->verifyfirst || !t->verify.len) {
                t->stage = IN_READY;
            } else {
                t->stage = IN_VERIFY;
                verifyfeed(t);
            }
        } else if (t->stage==IN_RUN && t->reread) {
            release(t->inst);
            t->inst   = o->snap;
            t->reread = 0;
            installfeed(t);
        } else if (t->stage == IN_RUN) {
            InstallStep *st = t->plan.steps.data + t->next;
            judge(t, st, &t->inst->inst, &o->snap->inst);
            release(t->inst);
            t->inst = o->snap;
            if (st->stopped && !st->window && !t->cancel) {
                windowstep(t, st);  // the same step, again
                installfeed(t);
                break;
            } else if (st->status == IS_DONE) {
                t->ndone++;
            } else {
                t->nfailed += st->status == IS_FAILED;
                skiprest(t);
            }
            t->next++;
            installfeed(t);
        } else {
            release(o->snap);
        }
        break;

    case JOB_VERIFY: {
        t->vjob = 0;
        if (o->stopped && t->vskip && !t->cancel) {
            verifyfeed(t);  // skipped: on to the plan
            return;
        } else if (o->status != OUT_VERIFIED) {
            installfinish(t, o->stopped ? Str{} : concat(t->perm, "a part couldn't be verified: ", o->err));
            return;
        }
        i32      fi  = t->verify[t->nextv];
        LibFile *f   = &t->view.lib->files[fi];
        Arena    tmp = *t->perm;
        JsonDoc  doc = jsonparse(&tmp, o->data);
        Str      md5 = jsonstr(jsonget(doc.root, "md5"));
        if (t->canlog && !t->fakeinst.len) {  // a blank's checksum means nothing
            verifylog(t->app, tmp, o->data);
        }
        // The fixture's parts are blanks under made-up checksums
        if (f->md5.len && !equalfold(md5, f->md5) && !t->fakeinst.len) {
            t->plan.refuse = concat(t->perm, f->filename, " doesn't match GOG's MD5: download it again");
            t->stage = IN_READY;
            return;
        }
        t->nextv++;
        verifyfeed(t);
    } break;

    case JOB_INSTALL: {
        InstallStep *st = t->plan.steps.data + t->next;
        if (o->stopped || o->status==OUT_DETACHED) {
            st->status = o->stopped ? IS_SKIPPED : IS_DETACHED;
            skiprest(t);
            installfinish(t, {});
            return;
        } else if (o->status != OUT_EXITED) {
            st->status = IS_FAILED;
            st->note   = keep(t->perm, o->err);
            t->nfailed++;
            skiprest(t);
            installfinish(t, {});
            return;
        }
        st->code = o->n[0];
        readinstallsagain(t);  // then judged
    } break;
    }
}

// Advance the task: called by its owner each pump.
static void installstep(InstallTask *t)
{
    if (t->stage == IN_DONE) {
        return;
    } else if (t->retrying && t->cancel && t->stage!=IN_RUN) {
        installfinish(t, {});
        return;
    } else if (t->retrying && enqueue(t->t.e, &t->t, t->retrypool, t->retry)) {
        release(t->retry.ref);
        t->retrying = 0;
    }
    if (t->stage==IN_VERIFY && t->vjob) {
        Progress pr = slotof(t->t.e, POOL_BULK, t->vjob);
        if (pr.ok) {
            t->vdone  = pr.done;
            t->vtotal = pr.total;
        }
    }
    verifyfeed(t);
    installfeed(t);
}

// Install a game (with its downloaded DLC), or one set, as asked. The
// folder is scanned and the registrations read again first, from lib;
// the plan is ready at IN_READY. With verifyfirst, parts no record
// vouches for are verified before that.
static InstallTask *startinstall(Engine *e, Arena *perm, Fs *fs, Str aliases,
                                 ViewFilter *vf, Marks *mk, Snapshot *lib,
                                 InstallAsk ask, b32 busy, b32 verifyfirst)
{
    InstallTask *t = alloc<InstallTask>(perm);
    t->app         = e->app;
    t->perm        = perm;
    t->fs          = fs;
    t->aliases     = clone(perm, aliases);
    t->vf          = *vf;
    t->marks       = *mk;
    t->ask         = ask;
    t->ask.root    = clone(perm, ask.root);
    t->ask.datadir = clone(perm, ask.datadir);
    t->ask.tempdir = clone(perm, ask.tempdir);
    t->busy        = busy;
    t->verifyfirst = verifyfirst;
    t->lib         = lib;
    retain(lib);
    if (!addtask(e, &t->t, installdone)) {
        release(lib);
        t->lib   = 0;
        t->fail  = "too many tasks";
        t->stage = IN_DONE;
        t->t.finished = 1;
        return t;
    }
    JobSpec spec = {};
    spec.kind = JOB_SCAN;
    spec.ref  = t->lib;
    spec.s[0] = fs->root;
    spec.s[3] = t->aliases;
    installsend(t, POOL_DISK, spec);
    t->stage = IN_SCAN;
    return t;
}

// Include a DLC's step or leave it out, while the plan waits.
static void installpick(InstallTask *t, iz step, b32 on)
{
    InstallStep *st = t->plan.steps.data + step;
    if (t->stage==IN_READY && st->kind==STEP_DLC && t->plan.mode!=PLAN_UNINSTALL &&
            (st->status==IS_READY || st->status==IS_OFF)) {
        st->status = on ? IS_READY : IS_OFF;
    }
}

// Each step's log in logs, named for the game and the time, and its
// arguments with it. 0 if a path can't be passed.
static b32 installlogs(InstallTask *t, Str logs)
{
    Library *lib = t->view.lib;
    Game    *g   = &lib->games[t->plan.game];
    i64      now = os_time(t->app->os);
    Civil    c   = civil(now + os_utcoffset(t->app->os, now));  // local time
    for (iz i = 0; i < t->plan.steps.len; i++) {
        InstallStep *st = t->plan.steps.data + i;
        Buf b(t->perm);
        print(&b, logs);
        putbyte(&b, '/');
        print(&b, g->slug.len ? g->slug : idkey(t->perm, g->id));
        switch (t->plan.mode) {
        case PLAN_UNINSTALL: print(&b, "-uninstall-"); break;
        case PLAN_UPGRADE:   print(&b, "-upgrade-");   break;
        case PLAN_REINSTALL: print(&b, "-reinstall-"); break;
        default:             print(&b, "-");
        }
        printpad(&b, c.year, 4);
        printpad(&b, c.month, 2);
        printpad(&b, c.day, 2);
        putbyte(&b, '-');
        printpad(&b, c.hour, 2);
        printpad(&b, c.min, 2);
        printpad(&b, c.sec, 2);
        putbyte(&b, '-');
        print(&b, (i64)i+1);
        print(&b, ".log");
        st->log    = finish(&b);
        st->window = t->plan.mode!=PLAN_UNINSTALL && t->ask.window;
        st->args   = t->plan.mode==PLAN_UNINSTALL
                   ? uninstargs(t->perm, st->log)
                   : setupargs(t->perm, st->dir, st->inno, st->log, st->window);
        if (!innopathok(st->log)) {
            return 0;
        }
    }
    return 1;
}

// Go ahead: each step's log in the data folder's logs, then the steps.
static b32 installgo(InstallTask *t)
{
    if (t->stage!=IN_READY || t->plan.refuse.len) {
        return 0;
    }
    Str logs = makelogsdir(t->app, t->perm);
    if (!logs.len) {
        installfinish(t, "the logs folder couldn't be made in the data folder");
        return 0;
    } else if (!installlogs(t, logs)) {
        installfinish(t, "the data folder's path has a character installers can't take");
        return 0;
    }
    t->stage = IN_RUN;
    if (t->plan.mode != PLAN_INSTALL) {
        t->reread = 1;  // the plan may be old: see how things stand now
        readinstallsagain(t);
    } else {
        installfeed(t);
    }
    return 1;
}

// Skip the rest of verifying, the part in hand included: on to the
// plan, which says how many parts weren't verified.
static void installskipverify(InstallTask *t)
{
    if (t->stage!=IN_VERIFY || t->cancel || t->vskip) {
        return;
    }
    t->vskip = 1;
    if (t->vjob) {
        stopjob(t->t.e, t->vjob, STOP_USER);  // its stopped outcome goes on
    } else {
        verifyfeed(t);
    }
}

// Stop: before the plan runs nothing changes; while it runs, the
// installer in hand finishes (magog never stops one), the rest don't.
static void installcancel(InstallTask *t)
{
    t->cancel = 1;
    if (t->stage==IN_VERIFY && t->vjob) {
        stopjob(t->t.e, t->vjob, STOP_USER);  // its stopped outcome finishes
    }
    if (t->stage==IN_READY || (t->stage<IN_READY && !t->t.pending)) {
        installfinish(t, {});
    }
}

// What a step's status says, in a word.
static Str stepword(u8 status, u8 mode = PLAN_INSTALL)
{
    Str verbs[][2] = {
        {"install",   "installed"},
        {"uninstall", "uninstalled"},
        {"upgrade",   "upgraded"},
        {"reinstall", "reinstalled"},
    };
    mode = mode<countof(verbs) ? mode : (u8)PLAN_INSTALL;
    switch (status) {
    case IS_READY:     return verbs[mode][0];
    case IS_OFF:       return "left out";
    case IS_DONE:      return verbs[mode][1];
    case IS_CANCELLED: return "cancelled";
    case IS_FAILED:    return "FAILED";
    case IS_SKIPPED:   return "skipped";
    case IS_DETACHED:  return "running";
    }
    return "?";
}
