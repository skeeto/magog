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
        "  version           print the version and build\n"
        "  selftest DIR      check the platform in DIR, in the temporary folder\n"
        "  probe MANUALURL   how GOG's CDN answers ranged requests for a file\n"
        "options:\n"
        "  -f                ignore the cache (sync)\n"
        "  -o OS,...         only windows, mac, linux (default: all)\n"
        "  -l LANG,...       only these languages (default: English)\n"
        "  -x                skip extras\n"
        "  -j N              parallel requests (default: 8)\n"
        "  -v                list every file, not only differences (scan)\n"
        "  --datadir DIR     keep data in DIR, not in LOCALAPPDATA/magog\n"
    );
}

struct Opts {
    Slice<Str> args;   // positional, after the command
    Filter     filter;
    i32        jobs;
    b32        force;
    b32        verbose;
    b32        ok;
};

static Slice<Str> splitlist(Arena *a, Str s)
{
    Slice<Str> r = {};
    while (s.len) {
        Cut c = cut(s, ',');
        if (c.head.len) r = push(a, r, c.head);
        s = c.tail;
    }
    return r;
}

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
            if (!n.ok || n.val<1 || n.val>32) {
                print(err, "magog: -j must be 1 to 32\n");
                return o;
            }
            o.jobs = (i32)n.val;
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
        print(app->out,
            "Opening GOG's sign-in page in your browser. Once signed in, GOG\n"
            "shows a blank page: copy its address from the address bar and\n"
            "magog will notice it on the clipboard.\n");
        flush(app->out);
        if (!os_openurl(app->os, scratch, AUTH_URL)) {
            print(app->out, "Could not open a browser. Visit:\n  ");
            print(app->out, AUTH_URL);
            putbyte(app->out, '\n');
            flush(app->out);
        }
        u32 seq = os_clipseq(app->os);
        for (i32 waited = 0; !code.len; waited += 250) {
            if (waited > 10*60*1000) {
                print(app->err, "magog: gave up waiting for the sign-in address\n");
                return 1;
            }
            os_sleep(app->os, 250);
            u32 now = os_clipseq(app->os);
            if (now != seq) {
                seq = now;
                Arena tmp = scratch;
                Str   txt = os_clipboard(app->os, &tmp);
                code = logincode(&scratch, txt);
            }
        }
    }

    if (!tokenrequest(app, scratch, "authorization_code", code)) {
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
    HttpResp r = gogget(app, &scratch, url, 1<<26);
    if (r.err.data) {
        print(app->err, "magog: ");
        print(app->err, r.err);
        putbyte(app->err, '\n');
        return 1;
    }
    print(app->err, "HTTP ");
    print(app->err, (i64)r.status);
    putbyte(app->err, '\n');
    print(app->err, r.headers);
    flush(app->err);
    print(app->out, r.body);
    putbyte(app->out, '\n');
    return r.status>=200 && r.status<300 ? 0 : 1;
}

static i32 cmdsync(App *app, Arena scratch, Opts *o)
{
    i64 maxage = o->force ? 0 : (i64)MAXAGE;
    if (!loadtoken(app, &scratch, 1)) {
        return 1;
    }
    importxmls(app, scratch);
    Arena   tmp = carve(&scratch, (iz)64<<20);
    Library lib = listgames(app, &scratch, tmp, maxage);
    if (!lib.ok) {
        return 1;
    }
    print(app->err, "library: ");
    print(app->err, (i64)lib.games.len);
    print(app->err, " games\n");
    flush(app->err);

    loaddetails(app, &scratch, tmp, &lib, maxage);
    iz failed = lib.missing;
    print(app->err, "details: ");
    print(app->err, (i64)app->requests);
    print(app->err, " requests so far\n");
    flush(app->err);

    // Every wanted file, as the cache already resolved it or not
    Slice<ResolveJob *> jobs = {};
    for (iz i = 0; i < lib.files.len; i++) {
        LibFile *f = &lib.files[i];
        if (wanted(&o->filter, f)) {
            ResolveJob *j = alloc<ResolveJob>(&scratch);
            j->url     = f->url;
            j->version = f->version;
            j->size    = f->size;
            j->extra   = f->kind == KIND_EXTRA;
            jobs = push(&scratch, jobs, j);
        }
    }
    failed += resolveall(app, &scratch, jobs, o->force, o->jobs);
    print(app->err, "done, ");
    print(app->err, (i64)app->requests);
    print(app->err, " requests, ");
    print(app->err, (i64)failed);
    print(app->err, " failed\n");
    return failed ? 1 : 0;
}

static i32 cmdscan(App *app, Arena scratch, Opts *o)
{
    if (o->args.len != 1) {
        usage(app->err);
        return 1;
    }
    Str dir = scanroot(&scratch, o->args[0]);

    // Everything from the cache: a scan never needs the network unless
    // something was never synced, and never renews the session, which
    // would rotate the refresh token under a concurrent sync.
    loadtoken(app, &scratch, 0);
    Arena   tmp = carve(&scratch, (iz)64<<20);
    Library lib = buildlibrary(app, &scratch, tmp, I64MAX);
    Scan    s   = scanfolder(app->os, &scratch, tmp, &lib, &o->filter, dir);
    if (!s.listed) {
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
    for (iz gi = 0; gi < lib.games.len; gi++) {
        Game     *g  = &lib.games[gi];
        GameScan *gs = s.games + gi;
        if (!gs->nwanted) continue;
        nofolder += !gs->folder;

        // Every wanted file, in listing order
        Arena t = tmp;
        Buf   report(&t);
        for (i32 k = 0; k < g->nfile; k++) {
            LibFile   *d  = &lib.files[g->file+k];
            FileState *fs = s.files + g->file + k;
            if (!fs->wanted) continue;
            i32 status = fs->status;
            counts[status]++;
            if (status!=FILE_OK && d->bytes>0) {
                needbytes += d->bytes;
            }
            if (status==FILE_OK && !o->verbose) continue;

            Str note = {};
            if (status==FILE_PARTIAL && fs->download) {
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
                }
                note = finish(&nb);
            } else if (status == FILE_PARTIAL) {
                note = "finished in !Temp, not moved";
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

        // Unnamed downloads (never synced, as with other languages) might
        // be one of these files, so then they're only probably old
        for (iz k = 0; k < gs->old.len; k++) {
            nold++;
            oldbytes += gs->old[k].size;
            print(&report, gs->allnamed ? Str("    old      ") : Str("    old?     "));
            print(&report, gs->old[k].name);
            putbyte(&report, '\n');
        }

        for (iz k = 0; k < gs->elsewhere.len; k++) {
            OldFile *e = &gs->elsewhere[k];
            nlisted++;
            print(&report, "    listed   ");
            print(&report, e->name);
            print(&report, "  (by ");
            print(&report, lib.games[e->lister].title);
            print(&report, e->samesize ? Str(")\n") : Str(", another build)\n"));
        }

        current += gs->complete;
        if (report.len) {
            print(app->out, g->title);
            print(app->out, "  (");
            print(app->out, g->slug);
            print(app->out, gs->folder ? Str(")\n") : Str(", no folder)\n"));
            print(app->out, finish(&report));
        }
    }

    for (iz k = 0; k < s.strays.len; k++) {
        if (!k) print(app->out, "Folders not matching a library slug:\n");
        print(app->out, "    ");
        print(app->out, s.strays[k]);
        putbyte(app->out, '\n');
    }

    print(app->out, "\n");
    print(app->out, (i64)lib.games.len);
    print(app->out, " games, ");
    print(app->out, (i64)current);
    print(app->out, " complete, ");
    print(app->out, (i64)nofolder);
    print(app->out, " without a folder\nfiles: ");
    print(app->out, (i64)counts[FILE_OK]);
    print(app->out, " ok, ");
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
    print(app->out, (i64)s.strays.len);
    print(app->out, " stray folders\n");
    if (nlisted) {
        print(app->out, (i64)nlisted);
        print(app->out, " installer files listed by other games\n");
    }
    if (lib.unnamed) {
        // An unnamed file of another game might be any local file, so
        // no verdict of "old" is final until every file has a name
        print(app->out, (i64)lib.unnamed);
        print(app->out, " files in the library have no name yet, so \"old\" is provisional\n");
    }
    return 0;
}

static i32 cmdversion(App *app)
{
    print(app->out, "magog 0.1.0, development guard ");
    print(app->out, MAGOG_DEVGUARD ? Str("on\n") : Str("off\n"));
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
    HttpResult r    = os_http(app->os, *a, req, &sink, 0);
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
    HttpResp r = gogget(app, &a, concat(&a, "https://embed.gog.com", args[2]), 1<<16);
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

// Take "--datadir DIR" out of the arguments, wherever it is.
static Slice<Str> takedatadir(Arena *a, App *app, Slice<Str> args)
{
    Slice<Str> r = {};
    for (iz i = 0; i < args.len; i++) {
        if (args[i]=="--datadir" && i+1<args.len) {
            Str d = args[++i];
            for (iz k = 0; k < d.len; k++) {
                d[k] = d[k]=='\\' ? '/' : d[k];
            }
            for (; d.len>1 && d[d.len-1]=='/'; d.len--) {}
            app->datadir = d;
        } else {
            r = push(a, r, args[i]);
        }
    }
    return r;
}

static i32 app_main(Os *os, Arena a, Slice<Str> args)
{
    App app = {};
    app.os      = os;
    app.out     = newout(&a, os, 1);
    app.err     = newout(&a, os, 2);
    app.datadir = os_datadir(os, &a);
    args = takedatadir(&a, &app, args);
    Str d = app.datadir;
    if (!d.len) {
        print(app.err, "magog: no place for its data (LOCALAPPDATA unset)\n");
        flush(app.err);
        return 1;
    } else if (!(d.len>=3 && letter(d[0]) && d[1]==':' && d[2]=='/')) {
        print(app.err, "magog: --datadir must be an absolute path\n");
        flush(app.err);
        return 1;
    }

    i32  r   = 1;
    Str  cmd = args.len>1 ? args[1] : Str{};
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
        r = cmdscan(&app, a, &o);
    } else if (cmd == "version") {
        r = cmdversion(&app);
    } else if (cmd == "selftest") {
        r = cmdselftest(&app, a, args);
    } else if (cmd == "probe") {
        r = cmdprobe(&app, a, args);
    } else {
        usage(app.err);
    }

    flush(app.out);
    flush(app.err);
    return app.out->err ? 1 : r;
}
