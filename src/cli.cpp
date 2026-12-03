// Command line: options, commands, and the entry point
// This is free and unencumbered software released into the public domain.

static void usage(Out *o)
{
    print(o,
        "usage: magog <command> [options] [args]\n"
        "  login [URL]       sign in to GOG (URL: the address after signing in)\n"
        "  get URL           print an authorized GOG API response\n"
        "  sync              fetch the library, details, and file names\n"
        "  scan DIR          compare DIR with the library (read-only)\n"
        "  status DIR        the counts the window's views show for DIR\n"
        "                    (default: -o " MAGOG_HOSTNAME " -l English)\n"
        "  version           print the version and build\n"
        "  selftest DIR      check the platform in DIR, in the temporary folder\n"
        "                    (--net: HTTPS too, with a public GOG page)\n"
        "  probe MANUALURL   how GOG's CDN answers ranged requests for a file\n"
        "  allow [GAME...]   let magog change the library folder (--yes),\n"
        "                    only those game folders if given, else all of\n"
        "                    them; --off undoes\n"
        "  plan [SEL...]     what fetching would do (default: updates missing)\n"
        "  fetch SEL...      queue and download: updates, missing, a game's\n"
        "                    slug, a file name, or a manualUrl\n"
        "  queue [CMD]       list, resume, pause, remove ID, retry ID, clear-done\n"
        "  adopt SEL...      check Galaxy's partials of SEL against GOG's\n"
        "                    checksums; --yes continues them in magog\n"
        "  verify SEL...     check files against GOG's checksums (all: every one)\n"
        "  recycle PATH...   move old installers (as scan lists them) to the\n"
        "                    " MAGOG_BIN ", after checking with GOG; --yes does it\n"
        "  delete PATH...    delete old installers for good; --yes does it\n"
        "  ignore KEY        leave a game or file out of updates (--undo)\n"
        #if MAGOG_INSTALLS
        "  installed         the games installed from the library (--all:\n"
        "                    every registration, DLCs and Galaxy's too)\n"
        "  run GAME [N]      play an installed game (slug or id): its default\n"
        "                    program, or program N; --list lists them,\n"
        "                    --remember makes N its default\n"
        "  install SEL       install a game (slug or id) with its downloaded\n"
        "                    DLC, or one installer (a file name); --dir DIR\n"
        "                    puts it in DIR, not C:\\GOG Games; --window shows\n"
        "                    each installer's window from the start (GOG's\n"
        "                    older ones show theirs anyway); --yes does it\n"
        "  uninstall GAME    uninstall a game (slug or id) and its DLC with\n"
        "                    their uninstallers; --yes does it\n"
        "  upgrade GAME...   install GOG's installer over each install, in\n"
        "                    its folder, with its DLC (all: each game with\n"
        "                    an upgrade ready); --window as for install;\n"
        "                    --yes does it, in turn\n"
        #endif
        "  alias [FOLDER GAME]  list folders matching no game, or confirm\n"
        "                    FOLDER as GAME's (slug or id); --undo forgets it\n"
        #if MAGOG_DEBUG
        "  fixture DIR       a test library and data folder in DIR, a new\n"
        "                    folder in the temporary folder (Debug builds)\n"
        #endif
        "options:\n"
        "  -f                ignore the cache (sync)\n"
        "  --names           also name every file the filter leaves out,\n"
        "                    which Old verdicts need (sync)\n"
        "  -o OS,...         only windows, mac, linux (default: all)\n"
        "  -l LANG,...       only these languages (default: English)\n"
        "  -x                skip extras\n"
        "  -j N              parallel requests (default: 8)\n"
        "  -v                list every file, not only differences (scan)\n"
        "  --root DIR        the library folder (default: the first allowed)\n"
        "  --yes, --force    confirm allow, adopt, recycle or delete; allow a\n"
        "                    doubtful folder\n"
        "  --only-copy       recycle or delete an old installer that is the only\n"
        "                    one present for its OS and language\n"
        "  --datadir DIR     keep data in DIR, not in " MAGOG_DATAHOME "\n"
        "  --tokendir DIR    keep the sign-in in DIR, not in the data folder\n"
    );
}

struct Opts {
    Slice<Str> args;   // positional, after the command
    Filter     filter;
    Str        root;   // --root
    Str        dir;    // --dir (install)
    i32        jobs;
    b32        jobsset;
    b32        force;  // -f
    b32        sure;   // --force
    b32        yes;
    b32        window; // --window (install, upgrade)
    b32        off;
    b32        undo;
    b32        verbose;
    b32        names;  // --names
    b32        onlycopy; // --only-copy
    b32        net;    // --net (selftest)
    b32        all;    // --all (installed)
    b32        list;   // --list (run)
    b32        remember; // --remember (run)
    b32        ok;
};

static Opts parseopts(Arena *a, Out *err, Slice<Str> args)
{
    Opts o = {};
    o.jobs = 8;
    o.filter.langs = push(a, o.filter.langs, Str{"English"});
    for (iz i = 2; i < args.len; i++) {
        Str  arg  = args[i];
        b32  more = i+1 < args.len;
        if (arg == "-f") {
            o.force = 1;
        } else if (arg=="--root" && more) {
            o.root = args[++i];
        } else if (arg=="--dir" && more) {
            o.dir = args[++i];
        } else if (arg == "--yes") {
            o.yes = 1;
        } else if (arg == "--window") {
            o.window = 1;
        } else if (arg == "--names") {
            o.names = 1;
        } else if (arg == "--only-copy") {
            o.onlycopy = 1;
        } else if (arg == "--net") {
            o.net = 1;
        } else if (arg == "--all") {
            o.all = 1;
        } else if (arg == "--list") {
            o.list = 1;
        } else if (arg == "--remember") {
            o.remember = 1;
        } else if (arg == "--force") {
            o.sure = 1;
        } else if (arg == "--off") {
            o.off = 1;
        } else if (arg == "--undo") {
            o.undo = 1;
        } else if (arg == "-v") {
            o.verbose = 1;
        } else if (arg == "-x") {
            o.filter.noextras = 1;
        } else if (arg=="-o" && more) {
            o.filter.oses = splitlist(a, args[++i]);
        } else if (arg=="-l" && more) {
            o.filter.langs = splitlist(a, args[++i]);
            if (member(o.filter.langs, "all")) o.filter.langs = {};
        } else if (arg=="-j" && more) {
            Int n = parseint(args[++i]);
            i64 max = sizeof(void *)==8 ? 32 : 8;  // i686: address space
            if (!n.ok || n.val<1 || n.val>max) {
                print(err, "magog: -j must be 1 to ");
                print(err, max);
                putbyte(err, '\n');
                return o;
            }
            o.jobs    = (i32)n.val;
            o.jobsset = 1;
        } else if (arg.len>1 && arg[0]=='-') {
            print(err, "magog: unknown option: ");
            print(err, arg);
            putbyte(err, '\n');
            return o;
        } else {
            o.args = push(a, o.args, arg);
        }
    }
    o.ok = 1;
    return o;
}

static i32 cmdlogin(App *app, Arena scratch, Slice<Str> args)
{
    Str code = args.len>2 ? logincode(&scratch, args[2]) : Str{};
    if (args.len>2 && !code.len) {
        print(app->err, "magog: not a GOG sign-in address\n");
        return 1;
    }

    if (!code.len) {
        // Without a clipboard to watch (a command line on Wayland), the
        // address comes back as the argument
        u32 seq = os_clipseq(app->os);
        print(app->out,
            "Opening GOG's sign-in page in your browser. Once signed in, GOG\n"
            "shows a blank page: copy its address from the address bar and\n");
        print(app->out, seq ? Str("magog will notice it on the clipboard.\n")
                            : Str("run: magog login 'ADDRESS'\n"));
        flush(app->out);
        b32 opened = os_openurl(app->os, scratch, AUTH_URL);
        if (!opened || !seq) {
            // Without a clipboard there may be no desktop, nor a browser
            print(app->out, opened ? Str("The sign-in page:\n  ")
                                   : Str("Could not open a browser. Visit:\n  "));
            print(app->out, AUTH_URL);
            putbyte(app->out, '\n');
            flush(app->out);
        }
        if (!seq) {
            return 1;
        }
        for (i32 waited = 0; !code.len; waited += 250) {
            if (waited > 10*60*1000) {
                print(app->err, "magog: gave up waiting for the sign-in address\n");
                return 1;
            }
            if (os_interrupted(app->os)) {
                print(app->err, "magog: interrupted\n");
                return 1;
            }
            os_sleep(app->os, 250);
            u32 now = os_clipseq(app->os);
            if (now != seq) {
                seq  = now;
                code = logincode(&scratch, os_clipboard(app->os, &scratch));
            }
        }
    }

    Str err = tokenlogin(app, scratch, code);
    if (err.data) {
        print(app->err, "magog: ");
        print(app->err, err);
        putbyte(app->err, 10);
        return 1;
    }
    print(app->out, "Signed in.\n");
    return 0;
}

static i32 cmdget(App *app, Arena scratch, Slice<Str> args)
{
    if (args.len != 3) {
        usage(app->err);
        return 1;
    }
    Str url = args[2];
    if (!goghost(url)) {
        print(app->err, "magog: only https://embed.gog.com/ and https://api.gog.com/ get the token\n");
        return 1;
    }
    if (!loadtoken(app, &scratch, 1)) {
        return 1;
    }
    HttpResp r = gogget(app, &scratch, url, 1<<26, 0);
    if (r.err.data) {
        print(app->err, "magog: ");
        print(app->err, r.err);
        putbyte(app->err, '\n');
        return 1;
    }
    print(app->err, "HTTP ");
    print(app->err, (i64)r.status);
    putbyte(app->err, '\n');
    // Every header but a Location, which may be a signed URL
    for (Str rest = r.headers; rest.len;) {
        Cut line = cut(rest, '\n');
        Cut kv   = cut(line.head, ':');
        if (kv.ok && equalfold(trim(kv.head), "location")) {
            print(app->err, "Location: (not shown)\n");
        } else {
            print(app->err, line.head);
            putbyte(app->err, '\n');
        }
        rest = line.tail;
    }
    flush(app->err);
    print(app->out, r.body);
    putbyte(app->out, '\n');
    return r.status>=200 && r.status<300 ? 0 : 1;
}

static i32 cmdsync(App *app, Arena scratch, Opts *o)
{
    if (!loadtoken(app, &scratch, 1)) {
        return 1;
    }
    iz lock = enginelock(app, scratch);
    if (lock == LOCK_NODATA) {
        print(app->err, "magog: cannot create the data folder ");
        print(app->err, app->datadir);
        putbyte(app->err, '\n');
        return 1;
    } else if (lock == LOCK_HELD) {
        print(app->err, "magog: cannot take engine.lock, is another magog sync running?\n");
        return 1;
    }
    i32 counts[POOL_COUNT] = {};
    counts[POOL_NET]  = o->jobs;
    counts[POOL_DISK] = 1;
    counts[POOL_AUX]  = 1;
    Engine *e = newengine(app, counts, 1);
    if (!e) {
        print(app->err, "magog: could not start the engine\n");
        os_fclose(app->os, lock);
        return 1;
    }
    Config    cfg   = loadconfig(app, &scratch);
    b32       names = o->names || cfg.names;
    SyncTask *s     = startsync(e, &scratch, app->err, &o->filter, o->force, names);
    while (!s->t.finished) {
        if (os_interrupted(app->os)) {
            s->stop = 1;
            break;
        }
        enginepump(e, 100);
    }
    enginequit(e);  // what is still out ends the sync
    if (s->stop) {
        if (!s->t.finished) {
            syncfinish(s, 1);  // nothing was out
        }
        print(app->err, "magog: sync interrupted\n");
        flush(app->err);
    }
    os_fclose(app->os, lock);
    return s->status;
}

// Print what a scan found, as every version of magog has.
// The window's filter from the options: this system's and English unless
// they say otherwise, or every OS with alloses.
static ViewFilter clifilter(Arena *a, Opts *o, b32 alloses)
{
    ViewFilter flt = defaultfilter(a);
    if (o->filter.oses.len || alloses) {
        for (i32 k = 0; k <= OS_OTHER; k++) flt.os[k] = alloses && !o->filter.oses.len;
        for (iz i = 0; i < o->filter.oses.len; i++) {
            Str n = o->filter.oses[i];
            flt.os[OS_WINDOWS] |= n == "windows";
            flt.os[OS_MAC]     |= n == "mac";
            flt.os[OS_LINUX]   |= n == "linux";
        }
    }
    flt.langs  = o->filter.langs;
    flt.extras = !o->filter.noextras;
    return flt;
}

static i32 scanreport(App *app, Arena scratch, Opts *o, Library *lib, Scan *s)
{
    Str   dir = s->root;
    Arena tmp = carve(&scratch, (iz)64<<20);
    if (!s->listed) {
        print(app->err, "magog: cannot list ");
        print(app->err, dir);
        putbyte(app->err, '\n');
        return 1;
    }

    iz  counts[5] = {};
    i64 needbytes = 0;
    iz  nold      = 0;
    iz  nlisted   = 0;
    i64 oldbytes  = 0;
    iz  nofolder  = 0;
    iz  current   = 0;
    iz  nsuspect  = 0;  // the right size, but sparse: never ok

    // Old verdicts are the view's: by game, each old file's row
    ViewFilter flt  = clifilter(&scratch, o, 1);
    View       v    = computeview(&scratch, lib, s, &flt);
    OldRow   **olds = alloc<OldRow *>(&scratch, lib->games.len);
    for (iz gi = 0; gi < lib->games.len; gi++) {
        olds[gi] = alloc<OldRow>(&scratch, s->games[gi].old.len);
        for (iz k = 0; k < s->games[gi].old.len; k++) {
            olds[gi][k].kind = OLD_MAYBE;
        }
    }
    for (iz i = 0; i < v.old.len; i++) {
        if (v.old[i].kind != OLD_ARCHIVED) {
            olds[v.old[i].game][v.old[i].index] = v.old[i];
        }
    }

    for (iz gi = 0; gi < lib->games.len; gi++) {
        Game     *g  = &lib->games[gi];
        GameScan *gs = s->games + gi;
        if (!gs->nwanted) continue;
        nofolder += !gs->folder;

        // Every wanted file, in listing order
        Arena t = tmp;
        Buf   report(&t);
        b32   suspects = 0;
        for (i32 k = 0; k < g->nfile; k++) {
            LibFile   *d  = &lib->files[g->file+k];
            FileState *fs = s->files + g->file + k;
            if (!fs->wanted) continue;
            i32 status  = fs->status;
            b32 suspect = status==FILE_OK && fs->sparse;
            counts[status] += !suspect;
            nsuspect       += suspect;
            suspects       |= suspect;
            if ((status!=FILE_OK || suspect) && d->bytes>0) {
                needbytes += d->bytes;
            }
            if (status==FILE_OK && !suspect && !o->verbose) continue;

            Str note = {};
            if (suspect) {
                note = "sparse: suspect";
            } else if (status==FILE_PARTIAL && fs->download) {
                Buf nb(&t, 64);
                if (!fs->partial.hasstate) {
                    print(&nb, "not started");
                } else if (!fs->partial.valid) {
                    print(&nb, "unreadable .state");
                } else {
                    print(&nb, (i64)fs->partial.done);
                    putbyte(&nb, '/');
                    print(&nb, (i64)fs->partial.chunks);
                    print(&nb, " chunks done");
                    if (fs->partial.started) {
                        print(&nb, ", ");
                        print(&nb, (i64)fs->partial.started);
                        print(&nb, " in progress");
                    }
                }
                note = finish(&nb);
            } else if (status == FILE_PARTIAL) {
                note = "finished in !Temp, not moved";
            } else if (fs->elsewhere) {
                note = concat(&t, "in ", fs->dir);
            }

            static Str marks[] = {"ok     ", "missing", "size   ", "partial", "unknown"};
            print(&report, "    ");
            print(&report, marks[status]);
            print(&report, "  ");
            print(&report, d->resolved ? d->filename : d->url);
            if (d->kind != KIND_EXTRA) {
                print(&report, "  [");
                print(&report, d->osname);
                print(&report, " ");
                print(&report, d->version);
                print(&report, "]");
            }
            if (note.len) {
                print(&report, "  (");
                print(&report, note);
                print(&report, ")");
            }
            putbyte(&report, '\n');
        }

        // Until every download has a name, one might be any of these
        // files, so then they're only probably old
        for (iz k = 0; k < gs->old.len; k++) {
            static Str words[] = {"    superseded ", "    only copy  ", "    old?       "};
            OldRow *r = &olds[gi][k];
            nold++;
            oldbytes += gs->old[k].size;
            print(&report, words[r->kind]);
            if (gs->old[k].dir.len) {
                print(&report, gs->old[k].dir);
                putbyte(&report, '/');
            }
            print(&report, gs->old[k].name);
            print(&report, r->suspect ? Str("  (sparse: suspect)\n") : Str("\n"));
        }
        for (iz k = 0; k < gs->archived.len; k++) {
            nold++;
            oldbytes += gs->archived[k].size;
            print(&report, "    archived   ");
            print(&report, gs->archived[k].sub);
            putbyte(&report, '/');
            print(&report, gs->archived[k].name);
            print(&report, gs->archived[k].sparse ? Str("  (sparse: suspect)\n") : Str("\n"));
        }

        for (iz k = 0; k < gs->elsewhere.len; k++) {
            OldFile *e = &gs->elsewhere[k];
            nlisted++;
            print(&report, "    listed   ");
            print(&report, e->name);
            print(&report, "  (by ");
            print(&report, lib->games[e->lister].title);
            print(&report, e->samesize ? Str(")\n") : Str(", another build)\n"));
        }

        current += gs->complete && !suspects;
        if (report.len) {
            print(app->out, g->title);
            print(app->out, "  (");
            print(app->out, g->slug);
            if (gs->aliased) {
                print(app->out, ", in ");
                print(app->out, gs->dirname);
            }
            for (iz k = 0; k < gs->others.len; k++) {
                print(app->out, k ? Str(", ") : Str(", also "));
                print(app->out, gs->others[k]);
            }
            print(app->out, gs->folder ? Str(")\n") : Str(", no folder)\n"));
            print(app->out, finish(&report));
        }
    }

    for (iz k = 0; k < s->strays.len; k++) {
        if (!k) print(app->out, "Folders not matching a library slug:\n");
        print(app->out, "    ");
        print(app->out, s->strays[k]);
        putbyte(app->out, '\n');
    }

    print(app->out, "\n");
    print(app->out, (i64)lib->games.len);
    print(app->out, " games, ");
    print(app->out, (i64)current);
    print(app->out, " complete, ");
    print(app->out, (i64)nofolder);
    print(app->out, " without a folder\nfiles: ");
    print(app->out, (i64)counts[FILE_OK]);
    print(app->out, " ok, ");
    if (nsuspect) {
        print(app->out, (i64)nsuspect);
        print(app->out, " suspect, ");
    }
    print(app->out, (i64)counts[FILE_MISSING]);
    print(app->out, " missing, ");
    print(app->out, (i64)counts[FILE_SIZE]);
    print(app->out, " wrong size, ");
    print(app->out, (i64)counts[FILE_PARTIAL]);
    print(app->out, " partial, ");
    print(app->out, (i64)counts[FILE_UNKNOWN]);
    print(app->out, " unresolved; ");
    printsize(app->out, needbytes);
    print(app->out, " to fetch\n");
    print(app->out, (i64)nold);
    print(app->out, " older installer files (");
    printsize(app->out, oldbytes);
    print(app->out, "), ");
    print(app->out, (i64)s->strays.len);
    print(app->out, " stray folders\n");
    if (nlisted) {
        print(app->out, (i64)nlisted);
        print(app->out, " installer files listed by other games\n");
    }
    if (!lib->named) {
        // An unnamed file of another game might be any local file, so
        // no verdict of "old" is final until every file has a name
        print(app->out, "\"old?\" until every download has a name: ");
        if (lib->unnamed) {
            print(app->out, (i64)lib->unnamed);
            print(app->out, lib->unnamed==1 ? Str(" file") : Str(" files"));
        }
        if (lib->missing) {
            print(app->out, lib->unnamed ? Str(" and ") : Str(""));
            print(app->out, (i64)lib->missing);
            print(app->out, lib->missing==1 ? Str(" game's details") : Str(" games' details"));
        }
        print(app->out, lib->unnamed||lib->missing ? Str(" missing (magog sync --names)\n")
                                                   : Str(" the listing is incomplete (magog sync)\n"));
    }
    if (lib->gone) {
        print(app->out, "GOG has no file for ");
        print(app->out, (i64)lib->gone);
        print(app->out, lib->gone==1 ? Str(" download it lists\n") : Str(" downloads it lists\n"));
    }
    return 0;
}

// The counts on the window's view tabs, and what their actions take,
// for "magog status": filters from the options, else the window's.
static i32 statusreport(App *app, Arena scratch, Opts *o, Library *lib, Scan *s,
                        Installs *inst)
{
    ViewFilter flt = clifilter(&scratch, o, 0);
    Marks      mk  = {};
    mk.inst = inst;
    View       v   = computeview(&scratch, lib, s, &flt, &mk);
    for (i32 i = 0; i < VIEW_COUNT; i++) {
        print(app->out, viewkeys[i]);
        putbyte(app->out, ' ');
        print(app->out, (i64)v.counts[i]);
        putbyte(app->out, '\n');
    }
    i32 views[] = {VIEW_UPDATES, VIEW_MISSING};
    Str names[] = {"update all", "download all missing"};
    for (i32 i = 0; i < countof(views); i++) {
        Slice<i32> games = viewgames(&scratch, &v, views[i], "", SORT_TITLE, 0);
        ActionSum  sum   = actionsum(&v, games, views[i]);
        print(app->out, names[i]);
        print(app->out, ": ");
        print(app->out, (i64)sum.games);
        print(app->out, " games, ");
        print(app->out, (i64)sum.sets);
        print(app->out, " sets, ");
        print(app->out, (i64)sum.files);
        print(app->out, " files, ");
        print(app->out, sum.bytes);
        print(app->out, " bytes");
        if (sum.galaxy) {
            print(app->out, ", ");
            print(app->out, (i64)sum.galaxy);
            print(app->out, " sets in Galaxy skipped");
        }
        if (sum.unresolved) {
            print(app->out, ", ");
            print(app->out, (i64)sum.unresolved);
            print(app->out, " files of unknown size skipped");
        }
        putbyte(app->out, '\n');
    }
    return 0;
}

static i32 cmdscan(App *app, Arena scratch, Opts *o, b32 status)
{
    if (o->args.len != 1) {
        usage(app->err);
        return 1;
    }
    Str dir = scanroot(&scratch, o->args[0]);

    // Everything from the cache: a scan never needs the network unless
    // something was never synced, and never renews the session, which
    // would rotate the refresh token under a concurrent sync. Nor does it
    // take engine.lock, so it runs during a sync.
    app->norenew = 1;
    loadtoken(app, &scratch, 0);
    i32 counts[POOL_COUNT] = {};
    counts[POOL_DISK] = 1;
    counts[POOL_AUX]  = 1;
    Engine *e = newengine(app, counts, 1);
    if (!e) {
        print(app->err, "magog: could not start the engine\n");
        return 1;
    }
    JobSpec build = {};
    build.kind = JOB_LIBRARY;
    build.n[0] = I64MAX;
    JobOut lo = runone(e, &scratch, POOL_AUX, build);
    if (!lo.snap) {
        print(app->err, "magog: ");
        print(app->err, lo.err);
        putbyte(app->err, '\n');
        enginequit(e);
        return 1;
    }
    Library *lib = &lo.snap->lib;
    for (iz i = 0; i < lib->errs.len; i++) {
        print(app->err, "magog: ");
        print(app->err, lib->errs[i]);
        putbyte(app->err, '\n');
    }

    JobSpec sc = {};
    sc.kind = JOB_SCAN;
    sc.ref  = lo.snap;
    sc.s[0] = dir;
    // The view applies its own filter to every file's state
    sc.s[1] = status ? Str{} : joinlist(&scratch, o->filter.oses);
    sc.s[2] = status ? Str{} : joinlist(&scratch, o->filter.langs);
    sc.n[0] = status ? 0 : o->filter.noextras;
    Config cfg = loadconfig(app, &scratch);
    sc.s[3] = rootaliases(&scratch, &cfg, dir);
    if (sc.s[0].len+sc.s[1].len+sc.s[2].len+sc.s[3].len > JOB_BYTES) {
        print(app->err, "magog: the folder's path, aliases and filter are too long\n");
        release(lo.snap);
        enginequit(e);
        return 1;
    }
    JobOut so = runone(e, &scratch, POOL_DISK, sc);
    JobOut io = {};
    if (status && MAGOG_INSTALLS) {
        JobSpec ij = {};
        ij.kind = JOB_INSTALLS;
        io = runone(e, &scratch, POOL_AUX, ij);
    }
    i32    r  = 1;
    if (so.snap) {
        Scan *s = &so.snap->scan;
        r = status ? statusreport(app, scratch, o, lib, s, io.snap ? &io.snap->inst : 0)
                   : scanreport(app, scratch, o, lib, s);
    }
    release(io.snap);
    if (!so.snap) {
        print(app->err, "magog: ");
        print(app->err, so.err);
        putbyte(app->err, '\n');
    }
    release(so.snap);
    release(lo.snap);
    enginequit(e);
    return r;
}

static i32 cmdversion(App *app)
{
    print(app->out, "Magog " MAGOG_VERSION);
    print(app->out, MAGOG_DEVGUARD ? Str(", a development build\n") : Str("\n"));
    return 0;
}

// What one ranged request saw, keeping no body.
struct Probe {
    HttpHead head;
    Arena   *a;
    i64      bytes;
    b32      stop;  // end the request after the head
};

static b32 probehead(void *ctx, HttpHead h)
{
    Probe *p = (Probe *)ctx;
    p->head          = h;
    p->head.headers  = clone(p->a, h.headers);
    p->head.location = {};
    return !p->stop && h.status==206;  // never a whole file
}

static b32 probebody(void *ctx, Str data)
{
    Probe *p = (Probe *)ctx;
    p->bytes += data.len;
    return p->bytes <= 1<<16;
}

static Probe proberange(App *app, Arena *a, Str cdn, Str range, Str ifrange, b32 stop)
{
    Probe p = {};
    p.a    = a;
    p.stop = stop;
    Buf h(a);
    if (range.len) {
        print(&h, "Range: bytes=");
        print(&h, range);
        print(&h, "\r\n");
    }
    if (ifrange.len) {
        print(&h, "If-Range: ");
        print(&h, ifrange);
        print(&h, "\r\n");
    }
    HttpReq req = {};
    req.method  = "GET";
    req.url     = cdn;
    req.headers = finish(&h);
    req.raw     = 1;
    HttpSink   sink = {probehead, probebody, &p};
    Arena      hs   = carve(a, (iz)1<<20);  // apart from what probehead keeps
    HttpResult r    = os_http(app->os, hs, req, &sink, 0);
    __atomic_fetch_add(&app->requests, 1, __ATOMIC_RELAXED);
    if (r.err && r.err!=HTTP_EABORT) {
        p.head.status = -1;
    }
    return p;
}

static void printprobe(App *app, Str name, Probe p)
{
    static Str keys[] = {
        "Content-Range", "Content-Length", "Accept-Ranges", "ETag",
        "Last-Modified", "Content-Encoding",
    };
    print(app->out, name);
    print(app->out, ": HTTP ");
    print(app->out, (i64)p.head.status);
    print(app->out, ", ");
    print(app->out, p.bytes);
    print(app->out, " bytes of body\n");
    for (iz i = 0; i < countof(keys); i++) {
        Str v = header(p.head.headers, keys[i]);
        if (v.data) {
            print(app->out, "    ");
            print(app->out, keys[i]);
            print(app->out, ": ");
            print(app->out, v);
            putbyte(app->out, '\n');
        }
    }
}

// How GOG's CDN answers ranged requests for one download, by manualUrl
// (/downloads/...): a range, the same range under its validator, and
// under a stale one. Only the CDN's host is shown, never the signed URL.
static i32 cmdprobe(App *app, Arena a, Slice<Str> args)
{
    if (args.len!=3 || !startswith(args[2], "/downloads/")) {
        print(app->err, "usage: magog probe /downloads/GAME/ID\n");
        return 1;
    }
    if (!loadtoken(app, &a, 1)) {
        return 1;
    }
    HttpResp r = gogget(app, &a, concat(&a, "https://embed.gog.com", args[2]), 1<<16, 0);
    if (r.err.data || r.status/100!=3 || !startswith(r.location, "https://")) {
        print(app->err, "magog: no redirect to the CDN\n");
        return 1;
    }
    Str cdn = r.location;
    print(app->out, "CDN host: ");
    print(app->out, urlhost(cdn));
    print(app->out, "\nfile: ");
    print(app->out, urldecode(&a, urlbasename(cdn), 0));
    putbyte(app->out, '\n');

    Probe first = proberange(app, &a, cdn, "0-99", {}, 0);
    printprobe(app, "bytes=0-99", first);
    Str etag = header(first.head.headers, "ETag");
    Str last = header(first.head.headers, "Last-Modified");
    Str v    = etag.len ? etag : last;
    if (v.len) {
        printprobe(app, "bytes=100-199 If-Range current",
                   proberange(app, &a, cdn, "100-199", v, 0));
        Str stale = etag.len ? Str{"\"magog-stale\""} : Str{"Thu, 01 Jan 2004 00:00:00 GMT"};
        printprobe(app, "bytes=100-199 If-Range stale",
                   proberange(app, &a, cdn, "100-199", stale, 1));
    } else {
        print(app->out, "no validator (ETag or Last-Modified)\n");
    }
    printprobe(app, "bytes=99999999-", proberange(app, &a, cdn, "99999999-", {}, 1));
    return first.head.status==206 ? 0 : 1;
}

// Take "--datadir DIR" and "--tokendir DIR" out of the arguments,
// wherever they are.
static Slice<Str> takedatadir(Arena *a, App *app, Slice<Str> args)
{
    Slice<Str> r = {};
    for (iz i = 0; i < args.len; i++) {
        b32 data  = args[i]=="--datadir";
        b32 token = args[i]=="--tokendir";
        if ((data || token) && i+1<args.len) {
            Str d = args[++i];
            for (iz k = 0; k < d.len; k++) {
                d[k] = d[k]=='\\' ? '/' : d[k];
            }
            for (; d.len>1 && d[d.len-1]=='/'; d.len--) {}
            *(data ? &app->datadir : &app->tokendir) = d;
        } else {
            r = push(a, r, args[i]);
        }
    }
    return r;
}

#include "commands.cpp"

#if MAGOG_GUI
// Whether these arguments open the window: none, "gui", or options
// alone, as gui_main takes them. --datadir and --tokendir, with their
// values, go with either, so they don't count.
static b32 guiwanted(Slice<Str> args)
{
    Str first = {};
    for (iz i = 1; !first.data && i < args.len; i++) {
        if ((args[i]=="--datadir" || args[i]=="--tokendir") && i+1<args.len) {
            i++;
        } else {
            first = args[i];
        }
    }
    return !first.data || first=="gui" || startswith(first, "--");
}
#endif

static i32 app_main(Os *os, Arena a, Slice<Str> args)
{
    App app = {};
    app.os      = os;
    app.out     = newout(&a, os, 1);
    app.err     = newout(&a, os, 2);
    app.datadir = os_datadir(os, &a);
    appinit(&app, &a);
    args = takedatadir(&a, &app, args);
    Str d = app.datadir;
    Str t = app.tokendir.len ? app.tokendir : d;
    app.tokendir = t;
    if (!d.len) {
        print(app.err, "magog: no place for its data (" MAGOG_DATAHOME " is unknown here)\n");
        flush(app.err);
        return 1;
    } else if (!absolute(d) || !absolute(t)) {
        print(app.err, "magog: --datadir and --tokendir must be absolute paths\n");
        flush(app.err);
        return 1;
    } else if (t!=d && !os_stat(os, a, t).isdir) {
        print(app.err, "magog: no such --tokendir: ");
        print(app.err, t);
        putbyte(app.err, '\n');
        flush(app.err);
        return 1;
    }

    i32  r   = 1;
    Str  cmd = args.len>1 ? args[1] : Str{};
    #if MAGOG_GUI
    if (guiwanted(args)) {
        r = gui_main(&app, a, args);
        tokenflush(&app, a);
        flush(app.out);
        flush(app.err);
        return r;
    }
    #endif
    Opts o   = parseopts(&a, app.err, args);
    if (!o.ok) {
        // already reported
    } else if (cmd == "login") {
        r = cmdlogin(&app, a, args);
    } else if (cmd == "get") {
        r = cmdget(&app, a, args);
    } else if (cmd == "sync") {
        r = cmdsync(&app, a, &o);
    } else if (cmd == "scan") {
        r = cmdscan(&app, a, &o, 0);
    } else if (cmd == "status") {
        r = cmdscan(&app, a, &o, 1);
    } else if (cmd == "version") {
        r = cmdversion(&app);
    } else if (cmd == "selftest") {
        r = cmdselftest(&app, a, args);
    } else if (cmd == "probe") {
        r = cmdprobe(&app, a, args);
    } else if (cmd == "allow") {
        r = cmdallow(&app, a, &o);
    } else if (cmd == "plan") {
        r = cmdplan(&app, a, &o);
    } else if (cmd == "fetch") {
        r = cmdfetch(&app, a, &o);
    } else if (cmd == "queue") {
        r = cmdqueue(&app, a, &o);
    } else if (cmd == "verify") {
        r = cmdverify(&app, a, &o);
    } else if (cmd == "adopt") {
        r = cmdadopt(&app, a, &o);
    } else if (cmd == "recycle") {
        r = cmdtrash(&app, a, &o, 0);
    } else if (cmd == "delete") {
        r = cmdtrash(&app, a, &o, 1);
    } else if (cmd == "alias") {
        r = cmdalias(&app, a, &o);
    } else if (cmd == "ignore") {
        r = cmdignore(&app, a, &o);
    } else if (cmd == "installed") {
        r = cmdinstalled(&app, a, &o);
    } else if (cmd == "run") {
        r = cmdrun(&app, a, &o);
    } else if (cmd == "install") {
        r = cmdinstall(&app, a, &o);
    } else if (cmd == "uninstall") {
        r = cmduninstall(&app, a, &o);
    } else if (cmd == "upgrade") {
        r = cmdupgrade(&app, a, &o);
    #if MAGOG_DEBUG
    } else if (cmd == "fixture") {
        r = cmdfixture(&app, a, args);
    #endif
    } else {
        usage(app.err);
    }

    if (!tokenflush(&app, a)) {
        print(app.err, "magog: could not save the renewed token, the next run may need: magog login\n");
        r = r ? r : 1;
    }
    flush(app.out);
    flush(app.err);
    return app.out->err ? 1 : r;
}
