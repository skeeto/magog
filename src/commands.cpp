// Commands over a library folder and the download queue: allow, plan,
// fetch, queue, verify, ignore
//
// Each opens a session: the folder (from --root, or the first in
// config.json), the engine, the queue, and for most the library and a
// scan of the folder from the cache, as the window's view sees them.
// Every command that writes queue.json, a sidecar, config.json,
// verify.log or the folder holds engine.lock; plan and "queue list"
// only read.
//
// This is free and unencumbered software released into the public domain.

struct Session {
    App       *app;
    Engine    *e;
    Fs        *fs;
    QueueTask *q;
    Snapshot  *lib;
    Snapshot  *scan;
    Snapshot  *inst;  // SESS_INSTALLS: the games installed
    View       view;
    ViewFilter flt;   // the view's
    Marks     *marks; //   and what else it knows
    Config     cfg;
    LibConfig *lc;
    Str        root;
    iz         lock;  // engine.lock, or -1
    VerifyLog  verlog;
    Arena      verscratch;
};

static void complain(App *app, Str a, Str b = {}, Str c = {})
{
    print(app->err, "magog: ");
    print(app->err, a);
    print(app->err, b);
    print(app->err, c);
    putbyte(app->err, '\n');
}

static void closesession(Session *s)
{
    if (s->e) {
        if (s->q) {
            s->q->quitting = 1;
        }
        enginequit(s->e);
        if (s->q && !endqueue(s->q)) {
            complain(s->app, "could not save queue.json");
        }
    }
    release(s->inst);
    release(s->scan);
    release(s->lib);
    if (s->lock >= 0) {
        os_fclose(s->app->os, s->lock);
    }
}

enum : i32 {
    SESS_WRITE = 1,  // take engine.lock
    SESS_VIEW  = 2,  // load the library and scan the folder
    SESS_NET   = 4,  // sign in: the session may renew the token
    SESS_INSTALLS = 8,  // read the games installed (installs.cpp)
};

// The view's filter from the command's -o, -l and -x.
static ViewFilter optfilter(Arena *a, Opts *o)
{
    ViewFilter flt = defaultfilter(a);
    if (o->filter.oses.len) {
        for (i32 k = 0; k <= OS_OTHER; k++) flt.os[k] = 0;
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

static Session *opensession(App *app, Arena *perm, Opts *o, i32 flags)
{
    Session *s = alloc<Session>(perm);
    s->app  = app;
    s->lock = -1;
    s->cfg  = loadconfig(app, perm);
    if (s->cfg.err.data) {
        complain(app, s->cfg.err);
        return 0;
    }
    if (o->root.len) {
        s->root = normroot(perm, o->root);
    } else if (s->cfg.libs.len) {
        s->root = s->cfg.libs[0].root;
    } else {
        complain(app, "no library folder: give one with --root DIR");
        return 0;
    }
    if (s->root.len > ROOT_BYTES) {
        complain(app, "the library folder's path is too long");
        return 0;
    }
    s->lc = findlib(perm, &s->cfg, s->root);

    if (flags & SESS_NET) {
        if (!loadtoken(app, perm, 1)) {
            return 0;
        }
    } else {
        app->norenew = 1;
        loadtoken(app, perm, 0);
    }
    if (flags & SESS_WRITE) {
        s->lock = enginelock(app, *perm);
        if (s->lock == LOCK_NODATA) {
            complain(app, "cannot create the data folder ", app->datadir);
            s->lock = -1;
            return 0;
        } else if (s->lock == LOCK_HELD) {
            complain(app, "cannot take engine.lock, is another magog running?");
            s->lock = -1;
            return 0;
        }
        // Read verify.log once, and compact it if it is mostly
        // superseded: the lock holder is the only writer, before it appends
        s->verscratch = carve(perm, VERIFY_ROOM);
        readverified(app, perm, s->verscratch, &s->verlog);
        compactverified(app, &s->verlog);
    }

    i32 counts[POOL_COUNT] = {};
    counts[POOL_NET]  = o->jobs;
    counts[POOL_DISK] = 1;
    counts[POOL_AUX]  = 1;
    counts[POOL_XFER] = XFER_MAX;
    counts[POOL_BULK] = 1;
    counts[POOL_PROC] = 1;
    s->e = newengine(app, counts, 1);
    if (!s->e) {
        complain(app, "could not start the engine");
        closesession(s);
        return 0;
    }
    s->fs        = libfs(app, perm, s->lc);
    s->fs->faults = loadfaults(app, perm, s->fs->root);
    app->faults  = s->fs->faults;
    s->q = newqueue(app, s->e, s->fs, perm);
    if (!s->q) {
        complain(app, "could not start the queue");
        closesession(s);
        return 0;
    }
    s->q->xferlimit = o->jobsset ? (o->jobs<XFER_MAX ? o->jobs : XFER_MAX)
                    : s->cfg.parallel ? s->cfg.parallel : 3;
    Str err = queueload(s->q);
    if (err.data) {
        complain(app, err);
        closesession(s);
        return 0;
    }

    if (flags & SESS_INSTALLS) {
        JobSpec ij = {};
        ij.kind = JOB_INSTALLS;
        JobOut io = runone(s->e, perm, POOL_AUX, ij);
        s->inst = io.snap;
        if (!s->inst) {
            complain(app, io.err);
            closesession(s);
            return 0;
        }
    }

    if (flags & SESS_VIEW) {
        JobSpec build = {};
        build.kind = JOB_LIBRARY;
        build.n[0] = I64MAX;
        JobOut lo = runone(s->e, perm, POOL_AUX, build);
        s->lib = lo.snap;
        if (!s->lib) {
            complain(app, lo.err);
            closesession(s);
            return 0;
        }
        JobSpec sc = {};
        sc.kind = JOB_SCAN;
        sc.ref  = s->lib;
        sc.s[0] = s->fs->root;
        sc.s[3] = renderaliases(perm, s->lc->aliases);
        JobOut so = runone(s->e, perm, POOL_DISK, sc);
        s->scan = so.snap;
        if (!s->scan) {
            complain(app, so.err);
            closesession(s);
            return 0;
        }
        if (!os_stat(app->os, *perm, s->fs->root).isdir) {
            complain(app, s->fs->root, " is not available");
            closesession(s);
            return 0;
        }
        Marks *mk = alloc<Marks>(perm);
        mk->owned    = queuemarks(s->q, perm);
        mk->ignored  = ignoremarks(&s->cfg, perm);
        if (!s->verscratch.beg) {
            s->verscratch = carve(perm, VERIFY_ROOM);
        }
        if (!readverified(app, perm, s->verscratch, &s->verlog)) {
            s->verlog = {};  // replaced since: its old map is garbage
            readverified(app, perm, s->verscratch, &s->verlog);
        }
        mk->verified = s->verlog.map;
        mk->inst     = s->inst ? &s->inst->inst : 0;
        s->flt   = optfilter(perm, o);
        s->marks = mk;
        s->view  = computeview(perm, &s->lib->lib, &s->scan->scan, &s->flt, mk);
    }
    return s;
}


// Selectors

struct Picked {
    Slice<i32> sets;     // through the filter
    Slice<i32> exact;    // named by file: outside the filter too
    Slice<i32> files;    // every file picked (verify)
    b32        ok;       // every selector matched something
};

// What selectors name: updates, missing, all, a game's slug, a file's
// name, or a manualUrl.
static Picked pick(App *app, Arena *perm, View *v, Slice<Str> sels)
{
    Picked   r     = {};
    Library *lib   = v->lib;
    b32     *seen  = alloc<b32>(perm, lib->sets.len);
    b32     *fseen = alloc<b32>(perm, lib->files.len);
    r.ok = 1;
    for (iz i = 0; i < sels.len; i++) {
        Str  sel = sels[i];
        b32  any = 0;
        Arena t  = *perm;
        if (sel=="updates" || sel=="missing" || sel=="all") {
            i32 view = sel=="updates" ? VIEW_UPDATES : sel=="missing" ? VIEW_MISSING : VIEW_ALL;
            // In perm, not t: the pushes below allocate from perm
            Slice<i32> games = viewgames(perm, v, view, "", SORT_TITLE, 0);
            for (iz g = 0; g < games.len; g++) {
                for (i32 si = v->setbeg[games[g]]; si < v->setbeg[games[g]+1]; si++) {
                    u8  c  = v->setcat[si];
                    b32 in = view==VIEW_UPDATES ? updating(c) :
                             view==VIEW_MISSING ? c==CAT_NEW  : 1;
                    if (in && !seen[si]) {
                        seen[si] = 1;
                        r.sets   = push(perm, r.sets, si);
                    }
                    for (i32 m = 0; in && m < lib->sets[si].nmember; m++) {
                        i32 fi = lib->members[lib->sets[si].member+m];
                        if (v->wanted[fi] && !fseen[fi]) {
                            fseen[fi] = 1;
                            r.files   = push(perm, r.files, fi);
                        }
                    }
                    any |= in;
                }
            }
            any |= games.len > 0;
            continue;
        }

        i32 *slug = upsert(&lib->byslug, foldcase(&t, sel), 0);
        if (slug) {
            i32 g = *slug;
            for (i32 si = v->setbeg[g]; si < v->setbeg[g+1]; si++) {
                b32 shown = 0;
                for (i32 m = 0; m < lib->sets[si].nmember; m++) {
                    i32 fi = lib->members[lib->sets[si].member+m];
                    shown |= v->wanted[fi];
                    if (v->wanted[fi] && !fseen[fi]) {
                        fseen[fi] = 1;
                        r.files   = push(perm, r.files, fi);
                    }
                }
                if (shown && !seen[si]) {
                    seen[si] = 1;
                    r.sets   = push(perm, r.sets, si);
                }
            }
            continue;
        }

        for (iz fi = 0; fi < lib->files.len; fi++) {
            LibFile *f = &lib->files[fi];
            b32 hit = startswith(sel, "/") ? f->url==sel
                                           : f->resolved && equalfold(f->filename, sel);
            if (!hit) {
                continue;
            }
            any = 1;
            if (!fseen[fi]) {
                fseen[fi] = 1;
                r.files   = push(perm, r.files, (i32)fi);
            }
            if (!seen[f->set]) {
                seen[f->set] = 1;
                r.exact = push(perm, r.exact, f->set);
            }
        }
        if (!any) {
            complain(app, "nothing in the library matches ", sel);
            r.ok = 0;
        }
    }
    return r;
}

static AddSum addsums(AddSum a, AddSum b)
{
    a.items      += b.items;
    a.resumed    += b.resumed;
    a.files      += b.files;
    a.bytes      += b.bytes;
    a.checks     += b.checks;
    a.outside    += b.outside;
    a.queued     += b.queued;
    a.galaxy     += b.galaxy;
    a.unresolved += b.unresolved;
    a.blocked    += b.blocked;
    a.toolong    += b.toolong;
    a.removing   += b.removing;
    a.guessed    += b.guessed;
    if (b.longest.data && (!a.longest.data || b.limit<a.limit ||
                           (b.limit==a.limit && utf16len(b.longest)>utf16len(a.longest)))) {
        a.longest = b.longest;
        a.limit   = b.limit;
    }
    return a;
}

static void printskipped(Out *o, AddSum s)
{
    if (s.galaxy) {
        print(o, "    skipped ");
        print(o, (i64)s.galaxy);
        print(o, s.galaxy==1 ? Str(" set Galaxy is downloading\n") : Str(" sets Galaxy is downloading\n"));
    }
    if (s.unresolved) {
        print(o, "    skipped ");
        print(o, (i64)s.unresolved);
        print(o, s.unresolved==1 ? Str(" set") : Str(" sets"));
        print(o, " with a file of unknown size (run: magog sync)\n");
    }
    if (s.guessed) {
        print(o, "    skipped ");
        print(o, (i64)s.guessed);
        print(o, s.guessed==1 ? Str(" set") : Str(" sets"));
        print(o, " of a game whose folder may be a stray one (run: magog alias)\n");
    }
    if (s.outside) {
        print(o, "    skipped ");
        print(o, (i64)s.outside);
        print(o, s.outside==1 ? Str(" set") : Str(" sets"));
        print(o, " in game folders magog may not change (run: magog allow)\n");
    }
    if (s.toolong) {
        print(o, "    refused ");
        print(o, (i64)s.toolong);
        print(o, s.toolong==1 ? Str(" set") : Str(" sets"));
        print(o, ": a path would pass ");
        print(o, (i64)s.limit);
        print(o, " characters, such as\n      ");
        print(o, s.longest);
        putbyte(o, '\n');
    }
}


// Running the queue

static Str memberline(Arena *a, Item *it, Member *m)
{
    Buf b(a);
    print(&b, it->title);
    print(&b, " > ");
    print(&b, m->rec.file);
    return finish(&b);
}

// Report items that reached an end since the last call.
static void reportitems(Session *s, Map<i32> **shown, Arena *a)
{
    Out *o = s->app->out;
    for (iz i = 0; i < s->q->items.len; i++) {
        Item *it  = s->q->items.data + i;
        Arena u   = *a;  // a key is kept only when new: this runs often
        Buf   kb(&u, 24);
        print(&kb, it->id);
        Str   key = finish(&kb);
        i32  *was = upsert(shown, key, 0);
        if (!was) {
            was = upsert(shown, clone(a, key), a);
        }
        if (*was == it->state+1) {
            continue;
        }
        *was = it->state + 1;
        Arena t = *a;
        switch (it->state) {
        case I_DONE:
            for (iz k = 0; k < it->members.len; k++) {
                Member *m = it->members.data + k;
                print(o, "ok  ");
                print(o, memberline(&t, it, m));
                print(o, "  ");
                printsize(o, m->rec.bytes);
                if (m->state == M_KEEP) {
                    print(o, ", unchanged: kept");
                } else {
                    print(o, ", fetched ");
                    print(o, m->rec.fetched);
                    print(o, " of ");
                    print(o, chunkcount(m->rec.bytes));
                    print(o, " chunks");
                }
                putbyte(o, '\n');
            }
            break;
        case I_FAILED:
        case I_BLOCKED:
        case I_HELD:
            print(o, it->state==I_FAILED ? Str("failed  ") :
                     it->state==I_HELD   ? Str("held  ")   : Str("needs you  "));
            print(o, it->title);
            print(o, " (");
            print(o, it->setkey);
            print(o, "): ");
            print(o, it->why);
            putbyte(o, '\n');
            for (iz k = 0; k < it->members.len; k++) {
                Member *m = it->members.data + k;
                if (m->note.len) {
                    print(o, "    ");
                    print(o, m->rec.file);
                    print(o, ": ");
                    print(o, m->note);
                    putbyte(o, '\n');
                }
            }
            break;
        }
    }
    flush(o);
}

// The bytes the unfinished items have, and want.
static void queuebytes(QueueTask *q, i64 *done, i64 *total, i32 *active)
{
    *done = *total = 0;
    *active = 0;
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        if (it->gone || it->state==I_DONE) {
            continue;
        }
        for (iz k = 0; k < it->members.len; k++) {
            Member *m = it->members.data + k;
            if (m->state == M_KEEP) {
                continue;
            }
            *total += m->rec.bytes;
            if (m->state==M_DOWNLOADED || m->state==M_STAGED || m->state==M_PLACED) {
                *done += m->rec.bytes;
            } else if (m->job && m->jobkind==JOB_FETCH) {
                *done   += m->done;
                *active += 1;
            }
        }
    }
}

// Run the queue until nothing runs and nothing waits, printing as items
// end and a progress line every 2 s. Ctrl+C stops, keeping everything
// for "magog queue resume". 0 if every item is done.
static i32 runqueue(Session *s, Arena scratch)
{
    App       *app = s->app;
    Os        *os  = app->os;
    QueueTask *q   = s->q;
    Arena      mem = carve(&scratch, (iz)4<<20);
    Map<i32>  *shown = 0;
    for (iz i = 0; i < q->items.len; i++) {
        Buf kb(&mem, 24);
        print(&kb, q->items[i].id);
        *upsert(&shown, finish(&kb), &mem) = q->items[i].state + 1;  // old news
    }
    i64 last = os_ticks(os);
    i64 lastdone = -1;
    b32 stopped = 0;
    for (;;) {
        if (os_interrupted(os)) {
            stopped = 1;
            break;
        }
        queuefeed(q);
        reportitems(s, &shown, &mem);
        if (!q->t.pending) {
            i64 at = queuewake(q, 0);  // not for a held sweep: next time
            if (!at) {
                break;
            }
            i64 ms = at - os_time(os);
            enginepump(s->e, (i32)(ms<1000 ? ms<1 ? 1 : ms : 1000));
            continue;
        }
        enginepump(s->e, 250);
        queueshown(q);
        i64 now = os_ticks(os);
        if (now-last >= 2000000) {
            i64 done, total;
            i32 active;
            queuebytes(q, &done, &total, &active);
            if (lastdone>=0 && total) {
                Out *o = app->out;
                print(o, "    ");
                printsize(o, done);
                print(o, " of ");
                printsize(o, total);
                if (done > lastdone) {
                    print(o, ", ");
                    printsize(o, (done-lastdone)*1000000/(now-last));
                    print(o, "/s");
                }
                print(o, ", ");
                print(o, (i64)active);
                print(o, " active\n");
                flush(o);
            }
            lastdone = done;
            last     = now;
        }
    }

    i32 failed = 0, done = 0, waiting = 0;
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        failed  += it->state==I_FAILED || it->state==I_BLOCKED;
        done    += it->state==I_DONE;
        waiting += it->state==I_PAUSED || it->state==I_QUEUED;
    }
    Out *o = app->out;
    print(o, "==> ");
    if (stopped) {
        print(o, "Stopped: continue with magog queue resume\n");
    } else {
        print(o, (i64)done);
        print(o, " done");
        if (failed) {
            print(o, ", ");
            print(o, (i64)failed);
            print(o, " need you (magog queue)");
        }
        if (waiting) {
            print(o, ", ");
            print(o, (i64)waiting);
            print(o, q->paused ? Str(" paused") : Str(" waiting"));
        }
        putbyte(o, '\n');
        i64 held = 0;
        for (iz i = 0; i < q->leftover.len; i++) {
            held += q->leftover[i].due && q->leftover[i].heldtill>os_time(os);
        }
        if (held) {
            print(o, "    ");
            print(o, held);
            print(o, held==1 ? Str(" empty folder waits") : Str(" empty folders wait"));
            print(o, " for Galaxy to close: the next run removes ");
            print(o, held==1 ? Str("it\n") : Str("them\n"));
        }
    }
    flush(o);
    return stopped || failed || waiting;
}


// The commands

static i32 cmdfetch(App *app, Arena scratch, Opts *o)
{
    if (!o->args.len) {
        complain(app, "fetch what? updates, missing, a game, a file name or a manualUrl");
        return 1;
    }
    Session *s = opensession(app, &scratch, o, SESS_WRITE|SESS_VIEW|SESS_NET);
    if (!s) {
        return 1;
    }
    if (!s->fs->writable) {
        complain(app, s->fs->root, " is read-only to magog; see: magog allow --root ", s->fs->root);
        closesession(s);
        return 1;
    }
    Picked p = pick(app, &scratch, &s->view, o->args);
    if (!p.ok) {
        closesession(s);
        return 1;
    }
    AddSum sum = queueadd(s->q, &s->view, p.sets, 0);  // in plan's order
    sum = addsums(sum, queueadd(s->q, &s->view, p.exact, 1));
    s->q->paused = 0;
    Out *out = app->out;
    print(out, "==> Fetching ");
    print(out, (i64)sum.files);
    print(out, sum.files==1 ? Str(" file (") : Str(" files ("));
    printsize(out, sum.bytes);
    print(out, ") into ");
    print(out, s->fs->root);
    putbyte(out, '\n');
    if (sum.checks) {
        print(out, "    checking ");
        print(out, (i64)sum.checks);
        print(out, sum.checks==1 ? Str(" present part first\n") : Str(" present parts first\n"));
    }
    if (sum.queued || sum.resumed) {
        print(out, "    ");
        print(out, (i64)(sum.queued + sum.resumed));
        print(out, " already in the queue\n");
    }
    if (sum.removing) {
        print(out, "    ");
        print(out, (i64)sum.removing);
        print(out, " still being removed: add again once that is done\n");
    }
    printskipped(out, sum);
    flush(out);
    i32 r = runqueue(s, scratch);
    closesession(s);
    return r;
}

// What fetching would do, changing nothing.
static i32 cmdplan(App *app, Arena scratch, Opts *o)
{
    Session *s = opensession(app, &scratch, o, SESS_VIEW);
    if (!s) {
        return 1;
    }
    Slice<Str> sels = o->args;
    if (!sels.len) {
        sels = push(&scratch, sels, Str("updates"));
        sels = push(&scratch, sels, Str("missing"));
    }
    Picked p = pick(app, &scratch, &s->view, sels);
    if (!p.ok) {
        closesession(s);
        return 1;
    }
    Out   *out    = app->out;
    View  *v      = &s->view;
    iz     budget = pathbudget(s->fs->faults);
    i64    now    = os_time(app->os);
    AddSum sum    = {};
    i64    moved  = 0;
    i64    maybe  = 0;  // checked parts, fetched only if they differ
    i32    items  = 0;
    Arena  keep   = carve(&scratch, 1<<14);  // the longest path outlives t
    for (i32 pass = 0; pass < 2; pass++) {
        Slice<i32> sets = pass ? p.exact : p.sets;
        for (iz i = 0; i < sets.len; i++) {
            Arena t       = scratch;
            u8   *prior   = sum.longest.data;
            Item  it      = planitem(&t, s->fs, v, sets[i], pass, 0, now, &sum, s->q->next+items, budget);
            if (sum.longest.data != prior) {
                Arena k = keep;  // only the latest is kept
                sum.longest = clone(&k, sum.longest);
            }
            if (!it.members.len) {
                continue;
            }
            items++;
            print(out, "==> ");
            print(out, it.title);
            print(out, " (");
            print(out, it.setkey);
            print(out, ") into ");
            print(out, it.folder);
            putbyte(out, '\n');
            for (iz k = 0; k < it.members.len; k++) {
                Member *m = it.members.data + k;
                print(out, m->check ? Str("    check  ") : Str("    fetch  "));
                print(out, m->rec.file);
                print(out, "  ");
                printsize(out, m->rec.bytes);
                FileState *fs  = 0;  // the set's own files, as planconfirm
                FileSet   *set = &v->lib->sets[sets[i]];
                for (i32 j = 0; j < set->nmember; j++) {
                    i32      fi = v->lib->members[set->member+j];
                    LibFile *f  = &v->lib->files[fi];
                    if (f->resolved && equalfold(f->filename, m->rec.file)) {
                        fs = v->scan->files + fi;
                    }
                }
                if (fs && (fs->status==FILE_SIZE || fs->status==FILE_OK) && !m->check) {
                    print(out, ", yours moves to old/<date>/");
                    moved += fs->size;
                } else if (m->check) {
                    print(out, ", kept if identical, else replaced");
                }
                putbyte(out, '\n');
                sum.files += !m->check;
                sum.bytes += m->check ? 0 : m->rec.bytes;
                sum.checks += m->check;
                maybe      += m->check ? m->rec.bytes : 0;
            }
        }
    }
    print(out, "==> ");
    print(out, (i64)items);
    print(out, items==1 ? Str(" item, ") : Str(" items, "));
    print(out, (i64)sum.files);
    print(out, sum.files==1 ? Str(" file, ") : Str(" files, "));
    printsize(out, sum.bytes);
    print(out, " added");
    if (maybe) {
        print(out, " (up to ");
        printsize(out, maybe);
        print(out, " more if checked parts differ)");
    }
    if (moved) {
        print(out, ", ");
        printsize(out, moved);
        print(out, " of yours kept in old/");
    }
    i64 avail = os_diskfree(app->os, scratch, s->fs->root);
    if (avail >= 0) {
        print(out, ", ");
        printsize(out, avail);
        print(out, " free");
        if (sum.bytes > avail-SPACE_MARGIN) {
            print(out, " (not enough)");
        } else if (sum.bytes+maybe > avail-SPACE_MARGIN) {
            print(out, " (not enough if checked parts differ)");
        }
    }
    putbyte(out, '\n');
    if (!s->fs->writable) {
        print(out, "    ");
        print(out, s->fs->root);
        print(out, " is read-only to magog: nothing would change until magog allow\n");
    }
    printskipped(out, sum);
    closesession(s);
    return sum.toolong ? 1 : 0;
}

static void printitem(Out *o, Item *it)
{
    print(o, it->id);
    print(o, "  ");
    print(o, itemstates[it->state]);
    if (it->paused && it->state!=I_PAUSED) {
        print(o, " (paused)");
    }
    print(o, "  ");
    print(o, it->title);
    print(o, " (");
    print(o, it->setkey);
    print(o, ")");
    i64 bytes = 0;
    for (iz k = 0; k < it->members.len; k++) {
        bytes += it->members[k].state==M_KEEP ? 0 : it->members[k].rec.bytes;
    }
    print(o, "  ");
    print(o, (i64)it->members.len);
    print(o, it->members.len==1 ? Str(" file, ") : Str(" files, "));
    printsize(o, bytes);
    if (it->why.len) {
        print(o, ": ");
        print(o, it->why);
    }
    putbyte(o, '\n');
}

static i32 cmdqueue(App *app, Arena scratch, Opts *o)
{
    Str  sub   = o->args.len ? o->args[0] : Str("list");
    b32  list  = sub == "list";
    Int  id    = o->args.len>1 ? parseint(o->args[1]) : Int{};
    b32  needid = sub=="remove" || sub=="retry";
    if (needid && !id.ok) {
        complain(app, "queue ", sub, " needs an item number (see: magog queue)");
        return 1;
    } else if (!list && !needid && sub!="resume" && sub!="pause" && sub!="clear-done") {
        complain(app, "queue: list, resume, pause, remove ID, retry ID, clear-done");
        return 1;
    }
    Session *s = opensession(app, &scratch, o, list ? 0 : sub=="resume" ? SESS_WRITE|SESS_NET : SESS_WRITE);
    if (!s) {
        return 1;
    }
    QueueTask *q = s->q;
    Out       *out = app->out;
    i32        r = 0;
    if (list) {
        if (q->paused) {
            print(out, "the queue is paused\n");
        }
        for (iz i = 0; i < q->items.len; i++) {
            printitem(out, q->items.data + i);
        }
    } else if (sub == "pause") {
        queuepause(q, 1);
    } else if (sub == "resume") {
        if (!s->fs->writable) {
            complain(app, s->fs->root, " is read-only to magog; see: magog allow --root ", s->fs->root);
            closesession(s);
            return 1;
        }
        queuepause(q, 0);
        for (iz i = 0; i < q->items.len; i++) {
            queueitempause(q, q->items[i].id, 0);
        }
        print(out, "==> Resuming the queue in ");
        print(out, s->fs->root);
        putbyte(out, '\n');
        flush(out);
        r = runqueue(s, scratch);
    } else if (sub == "retry") {
        if (!queueretry(q, id.val)) {
            complain(app, "no failed, blocked or held item ", o->args[1]);
            r = 1;
        }
    } else if (sub == "clear-done") {
        print(out, (i64)queuecleardone(q));
        print(out, " done items cleared\n");
    } else if (sub == "remove") {
        Str err = queueremove(q, id.val);
        if (err.data) {
            complain(app, "can't remove item ", o->args[1], concat(&scratch, ": ", err));
            r = 1;
        } else {
            // Only the removal runs (and reconciling): discarding its files
            b32 was = q->paused;
            q->paused = 1;
            b32 stopped = 0;
            for (;;) {
                queuefeed(q);
                Item *it = itembyid(q, id.val);
                if (!it ? !q->sweep : (!it->removing && !q->t.pending)) {
                    break;  // gone and its folders swept, or blocked saying why
                } else if (os_interrupted(app->os)) {
                    stopped = 1;  // e.g. held while Galaxy has the folder
                    break;
                }
                enginepump(s->e, 100);
            }
            Item *it = itembyid(q, id.val);
            if (stopped) {
                complain(app, "interrupted: item ", o->args[1], " is not yet removed");
                r = 1;
            } else if (it) {
                complain(app, "item ", o->args[1], concat(&scratch, " was not removed: ", it->why));
                r = 1;
            }
            // As it was, without a feed that would start others' jobs
            // just before the session quits
            if (was) {
                q->paused = 1;
                q->dirty  = 1;
            } else {
                queuepause(q, 0);
            }
        }
    }
    closesession(s);
    return r;
}

// Continue Galaxy's partials of these sets in magog. Without --yes it
// only looks: each chunk Galaxy marked done or begun is checked against
// GOG's checksums, changing nothing.
static i32 cmdadopt(App *app, Arena scratch, Opts *o)
{
    if (!o->args.len) {
        complain(app, "adopt what? a game's slug, a file name or a manualUrl");
        return 1;
    }
    i32      flags = SESS_WRITE|SESS_VIEW|(o->yes ? SESS_NET : 0);
    Session *s     = opensession(app, &scratch, o, flags);
    if (!s) {
        return 1;
    }
    if (o->yes && !s->fs->writable) {
        complain(app, s->fs->root, " is read-only to magog; see: magog allow --root ", s->fs->root);
        closesession(s);
        return 1;
    }
    Picked p = pick(app, &scratch, &s->view, o->args);
    if (!p.ok) {
        closesession(s);
        return 1;
    }
    Slice<i32> sets = p.sets;
    for (iz i = 0; i < p.exact.len; i++) {
        sets = push(&scratch, sets, p.exact[i]);
    }
    QueueTask *q   = s->q;
    Out       *out = app->out;

    if (!o->yes) {
        b32 was = q->paused;
        q->paused = 1;  // only the looks run
        if (!queueadoptlook(q, &s->view, sets)) {
            complain(app, "nothing of Galaxy's to look at in ", o->args[0]);
            q->paused = was;
            closesession(s);
            return 1;
        }
        while (!looksdone(q) && !os_interrupted(app->os)) {
            queuefeed(q);
            enginepump(s->e, 100);
        }
        // A save while it looked (after the load-time reconcile, say)
        // wrote the pause: save again with the queue as it was
        q->paused = was;
        q->dirty  = 1;
        i32 r = 0, can = 0;
        for (iz i = 0; i < q->looks.len; i++) {
            AdoptLook *l = q->looks.data + i;
            print(out, "==> ");
            print(out, l->it.title);
            putbyte(out, '\n');
            for (iz k = 0; k < l->it.members.len; k++) {
                Member *m = l->it.members.data + k;
                if (!m->note.len) continue;
                print(out, "    ");
                print(out, m->rec.file);
                print(out, ": ");
                print(out, m->note);
                putbyte(out, '\n');
            }
            if (l->status == OUT_ADOPTED) {
                can++;
            } else {
                print(out, "    can't continue it: ");
                print(out, l->err.len ? l->err : Str("it could not be looked at"));
                putbyte(out, '\n');
                r = 1;
            }
        }
        if (can) {
            print(out, "nothing changed; to continue in magog: magog adopt");
            for (iz i = 0; i < o->args.len; i++) {
                putbyte(out, ' ');
                print(out, o->args[i]);
            }
            print(out, " --yes\n");
        }
        flush(out);
        closesession(s);
        return r;
    }

    AddSum sum = queueadopt(q, &s->view, sets);
    q->paused = 0;
    print(out, "==> Continuing ");
    print(out, (i64)sum.adopted);
    print(out, sum.adopted==1 ? Str(" set from Galaxy in ") : Str(" sets from Galaxy in "));
    print(out, s->fs->root);
    putbyte(out, '\n');
    if (sum.notgalaxy) {
        print(out, "    skipped ");
        print(out, (i64)sum.notgalaxy);
        print(out, sum.notgalaxy==1 ? Str(" set with nothing of Galaxy's (magog fetch it)\n")
                                    : Str(" sets with nothing of Galaxy's (magog fetch them)\n"));
    }
    if (sum.queued || sum.resumed) {
        print(out, "    ");
        print(out, (i64)(sum.queued + sum.resumed));
        print(out, " already in the queue\n");
    }
    printskipped(out, sum);
    flush(out);
    i32 r = sum.adopted ? runqueue(s, scratch) : 1;
    closesession(s);
    return r;
}

static Str oldkindname(u8 kind)
{
    switch (kind) {
    case OLD_SUPERSEDED: return "superseded";
    case OLD_ONLYCOPY:   return "only copy";
    case OLD_ARCHIVED:   return "replaced";
    }
    return "old?";
}

static void printtrashfile(Out *out, Arena scratch, TrashFile *f, Str word)
{
    print(out, "    ");
    print(out, word);
    for (iz n = word.len; n < 9; n++) {
        putbyte(out, ' ');
    }
    print(out, f->rel);
    if (f->id.ok) {
        print(out, "  ");
        printsize(out, f->id.size);
        print(out, "  ");
        print(out, datestr(&scratch, f->id.mtime));
    }
    if (f->title.len) {
        print(out, "  ");
        print(out, oldkindname(f->kind));
    }
    if (f->id.links > 1) {
        print(out, "  (");
        print(out, (i64)f->id.links);
        print(out, " hard links)");
    }
    putbyte(out, '\n');
}

// Recycle, or with del delete for good, old installers the Old
// view lists. Their games are checked with GOG first. Without --yes it
// only shows what would happen.
static i32 cmdtrash(App *app, Arena scratch, Opts *o, b32 del)
{
    Str verb = del ? Str("delete") : Str("recycle");
    if (!o->args.len) {
        complain(app, verb, " what? old installers' paths, as magog scan lists them");
        return 1;
    }
    Session *s = opensession(app, &scratch, o, SESS_WRITE|SESS_VIEW|SESS_NET);
    if (!s) {
        return 1;
    }
    Out *out = app->out;
    print(out, "==> Checking with GOG first\n");
    flush(out);
    TrashTask *t = starttrash(s->e, &scratch, s->fs, app->err, &o->filter, &s->flt,
                              s->marks, &s->view, o->args, del, o->onlycopy,
                              renderaliases(&scratch, s->lc->aliases));
    while (t->stage<TR_READY && !os_interrupted(app->os)) {
        trashstep(t);
        if (t->stage < TR_READY) {
            enginepump(s->e, 100);
        }
    }
    if (t->stage != TR_READY) {
        complain(app, t->fail.data ? t->fail : Str("interrupted"));
        // Ended first, so their stopped jobs are dropped, not reported
        if (t->sync && !t->sync->t.finished) {
            syncfinish(t->sync, 1);
        }
        endtask(&t->t);
        closesession(s);
        return 1;
    }

    TrashPlan *p = &t->plan;
    i32        r = p->nrefused ? 1 : 0;
    if (!del && (p->binwhy.data || !p->bin.nolimit)) {
        print(out, "==> " MAGOG_BIN " on this drive: ");
        if (p->binwhy.data) {
            print(out, p->binwhy);
        } else {
            printsize(out, p->bin.used);
            print(out, " of ");
            printsize(out, p->bin.capacity);
            print(out, " used");
        }
        putbyte(out, '\n');
    }
    for (iz i = 0; i < p->files.len; i++) {
        TrashFile *f = p->files.data + i;
        Str word = f->status==TF_RECYCLE  ? Str("recycle")
                 : f->status==TF_DELETE   ? Str("delete")
                 : tfdeletable(f->status) ? Str("delete?")
                 : Str("refused");
        printtrashfile(out, scratch, f, word);
        if (word!="recycle" && word!="delete") {
            print(out, "             ");
            print(out, tfwhy(f->status));
            if (f->note.len) {
                print(out, ": ");
                print(out, f->note);
            }
            putbyte(out, '\n');
        }
    }
    if (p->nrecycle) {
        print(out, "    recycling puts ");
        printsize(out, p->binbytes);
        print(out, " in the " MAGOG_BIN " and frees ");
        printsize(out, p->binfreed);
        print(out, " on disk\n");
    }
    if (del && p->ndelete) {
        print(out, "    deleting for good frees ");
        printsize(out, p->delfreed);
        print(out, " on disk; it can't be undone\n");
    } else if (!del && p->ndelete) {
        print(out, "    ");
        print(out, (i64)p->ndelete);
        print(out, p->ndelete==1 ? Str(" file can only be deleted for good: magog delete PATH --yes\n")
                                 : Str(" files can only be deleted for good: magog delete PATH... --yes\n"));
    }
    i32 n = del ? p->ndelete : p->nrecycle;
    if (!n) {
        print(out, "nothing to ");
        print(out, verb);
        putbyte(out, '\n');
        trashcancel(t);
        closesession(s);
        return 1;
    } else if (!o->yes) {
        print(out, "nothing changed; to go ahead: magog ");
        print(out, verb);
        for (iz i = 0; i < o->args.len; i++) {
            putbyte(out, ' ');
            print(out, o->args[i]);
        }
        print(out, o->onlycopy ? Str(" --only-copy --yes\n") : Str(" --yes\n"));
        trashcancel(t);
        closesession(s);
        return r;
    } else if (!s->fs->writable) {
        complain(app, s->fs->root, " is read-only to magog; see: magog allow --root ", s->fs->root);
        trashcancel(t);
        closesession(s);
        return 1;
    }

    flush(out);
    trashgo(t, 0);
    while (t->stage != TR_DONE) {
        if (os_interrupted(app->os)) {
            trashcancel(t);
        }
        trashstep(t);
        if (t->stage != TR_DONE) {
            enginepump(s->e, 100);
        }
    }
    for (iz i = 0; i < p->files.len; i++) {
        TrashFile *f = p->files.data + i;
        if (f->result == -2) {
            continue;
        } else if (f->result == TRASH_OK) {
            printtrashfile(out, scratch, f, del ? Str("deleted") : Str("recycled"));
        } else if (f->result == TRASH_NUKED) {
            printtrashfile(out, scratch, f, "DELETED");
            print(out, "             deleted for good, not recycled\n");
        } else {
            printtrashfile(out, scratch, f, "failed");
            print(out, "             ");
            print(out, f->err.len ? f->err : Str("it could not be removed"));
            putbyte(out, '\n');
        }
    }
    print(out, "==> ");
    print(out, (i64)(t->nrecycled + t->ndeleted + t->nnuked));
    print(out, " removed, ");
    printsize(out, t->bytes);
    print(out, ", ");
    print(out, (i64)t->nfailed);
    print(out, " failed\n");
    r |= t->nfailed || t->nnuked;
    closesession(s);
    return r;
}

static i32 cmdverify(App *app, Arena scratch, Opts *o)
{
    if (!o->args.len) {
        complain(app, "verify what? all, updates, a game, a file name or a manualUrl");
        return 1;
    }
    Session *s = opensession(app, &scratch, o, SESS_WRITE|SESS_VIEW);
    if (!s) {
        return 1;
    }
    Picked p = pick(app, &scratch, &s->view, o->args);
    if (!p.ok) {
        closesession(s);
        return 1;
    }
    QueueTask *q   = s->q;
    View      *v   = &s->view;
    Library   *lib = v->lib;
    Out       *out = app->out;
    i32        n   = 0;
    i64        bytes = 0;
    for (iz i = 0; i < p.files.len; i++) {
        FileState *fs = v->scan->files + p.files[i];
        if (fs->status==FILE_OK || fs->status==FILE_SIZE) {
            n++;
            bytes += fs->size;
        }
    }
    print(out, "==> Verifying ");
    print(out, (i64)n);
    print(out, n==1 ? Str(" file (") : Str(" files ("));
    printsize(out, bytes);
    print(out, ")\n");
    flush(out);

    // Queue as BULK takes them, and report each as it finishes
    i32 shown = 0, bad = 0;
    iz  next  = 0;
    for (;;) {
        if (os_interrupted(app->os)) {
            complain(app, "interrupted");
            break;
        }
        for (; next < p.files.len; next++) {
            i32        fi = p.files[next];
            LibFile   *f  = &lib->files[fi];
            FileState *fs = v->scan->files + fi;
            if (fs->status!=FILE_OK && fs->status!=FILE_SIZE) {
                continue;
            }
            Arena t   = scratch;
            Str   rel = filerel(&t, lib, v->scan, fi);
            if (!queueverify(q, rel, f->md5, lib->games[f->game].title)) {
                break;  // BULK's queue is full
            }
        }
        if (next==p.files.len && shown==q->verifies.len) {
            break;
        }
        enginepump(s->e, 250);
        for (; shown<q->verifies.len && q->verifies[shown].state>=V_DONE; shown++) {
            Verify *vf = q->verifies.data + shown;
            b32     ok = vf->state==V_DONE && vf->match;
            b32     un = vf->state==V_DONE && vf->unknown;
            bad += !ok && !un;
            print(out, ok ? Str("ok  ") : un ? Str("unknown  ") : Str("differs  "));
            print(out, vf->title);
            print(out, " > ");
            print(out, vf->path);
            print(out, "  ");
            print(out, vf->note);
            putbyte(out, '\n');
            flush(out);
        }
    }
    closesession(s);
    return bad || shown<n;
}

static i32 cmdallow(App *app, Arena scratch, Opts *o)
{
    Session *s = opensession(app, &scratch, o, SESS_WRITE);
    if (!s) {
        return 1;
    }
    Out       *out = app->out;
    LibConfig *lc  = s->lc;
    Str        root = s->fs->root;
    if (o->off) {
        lc->writable = 0;
        b32 ok = saveconfig(app, scratch, s->cfg);
        print(out, ok ? Str("magog won't change ") : Str("could not save config.json for "));
        print(out, root);
        putbyte(out, '\n');
        closesession(s);
        return !ok;
    }

    // A folder few of whose subfolders are games may be the wrong one
    JobSpec build = {};
    build.kind = JOB_LIBRARY;
    build.n[0] = I64MAX;
    JobOut     lo = runone(s->e, &scratch, POOL_AUX, build);
    AllowCheck ac = allowcheck(app, scratch, lc, lo.snap ? &lo.snap->lib : 0);
    release(lo.snap);
    if (ac.why.data) {
        complain(app, "won't allow changes to ", root, concat(&scratch, ", since ", ac.why));
        closesession(s);
        return 1;
    }
    i32 dirs = ac.dirs, games = ac.games;
    b32 driveroot = ac.driveroot;
    b32 doubtful  = ac.doubtful;

    print(out, "Allowing changes to ");
    print(out, root);
    print(out, " lets magog:\n"
               "    create game folders, and !Temp inside them for partial downloads\n"
               "    place finished downloads in the game folders\n"
               "    move a file a download replaces into <game>/old/<date>/\n"
               "It never replaces your files. It recycles or deletes old installers\n"
               "only when you ask (magog recycle, magog delete), after listing them.\n");
    print(out, (i64)games);
    print(out, " of its ");
    print(out, (i64)dirs);
    print(out, " folders are games in your library.\n");
    if (!o->args.len && lc->limited) {
        print(out, "Every game folder may change, not only those allowed so far.\n");
    }
    if (o->args.len) {
        print(out, "Only these game folders may change:");
        for (iz i = 0; i < o->args.len; i++) {
            putbyte(out, ' ');
            print(out, o->args[i]);
        }
        putbyte(out, '\n');
    }
    if (doubtful && !o->sure) {
        print(out, driveroot ? Str("That is a whole drive") : Str("That is few"));
        print(out, ": is it the right folder? If so, add --force.\n");
        closesession(s);
        return 1;
    } else if (!o->yes) {
        print(out, "To allow it, run this again with --yes.\n");
        closesession(s);
        return 0;
    }
    lc->rootid   = ac.rootid;
    lc->writable = 1;
    for (iz i = 0; i < o->args.len; i++) {
        if (!safename(o->args[i])) {
            complain(app, "not a game folder's name: ", o->args[i]);
            closesession(s);
            return 1;
        }
    }
    lc->allow   = {};
    lc->limited = o->args.len > 0;
    for (iz i = 0; i < o->args.len; i++) {
        lc->allow = push(&scratch, lc->allow, o->args[i]);
    }
    b32 ok = saveconfig(app, scratch, s->cfg);
    print(out, ok ? Str("Allowed.\n") : Str("Could not save config.json.\n"));
    closesession(s);
    return !ok;
}

// A game by its slug or its id, or -1.
static i32 findgame(Library *lib, Arena scratch, Str s)
{
    i32 *gi = upsert(&lib->byslug, foldcase(&scratch, s), 0);
    if (gi) {
        return *gi;
    }
    Int id = parseint(s);
    for (iz i = 0; id.ok && i < lib->games.len; i++) {
        if (lib->games[i].id == id.val) {
            return (i32)i;
        }
    }
    return -1;
}

static void printstrays(Out *out, Arena scratch, Library *lib, Scan *scan)
{
    if (!scan->strays.len) {
        return;
    }
    print(out, "Folders matching no game:\n");
    for (iz i = 0; i < scan->strays.len; i++) {
        Str folder = scan->strays[i];
        print(out, "    ");
        print(out, folder);
        Guess *gu = strayguess(scan, folder);
        if (gu) {
            Game *g = &lib->games[gu->game];
            print(out, "  holds files of ");
            print(out, g->title);
            print(out, scan->games[gu->game].folder ? Str("\n") :
                       Str(" (no new folder is made for it until you answer)\n"));
            print(out, "        magog alias ");
            print(out, folder);
            putbyte(out, ' ');
            print(out, g->slug);
            putbyte(out, '\n');
            continue;
        }
        Slice<Suggestion> ss = suggestgames(&scratch, lib, scan, folder, 3);
        if (!ss.len) {
            print(out, "\n");
            continue;
        }
        print(out, "  perhaps:\n");
        for (iz k = 0; k < ss.len; k++) {
            Game *g = &lib->games[ss[k].game];
            print(out, "        magog alias ");
            print(out, folder);
            putbyte(out, ' ');
            print(out, g->slug);
            print(out, "  (");
            print(out, g->title);
            print(out, ")\n");
        }
    }
}

// List the library folder's aliases and the folders matching no game;
// FOLDER GAME confirms a folder as a game's, FOLDER --undo forgets it.
static i32 cmdalias(App *app, Arena scratch, Opts *o)
{
    b32 list = !o->args.len;
    if (!list && o->args.len!=(o->undo ? 1 : 2)) {
        complain(app, "usage: magog alias [FOLDER GAME | FOLDER --undo]");
        return 1;
    }
    Session *s = opensession(app, &scratch, o, list ? SESS_VIEW : SESS_VIEW|SESS_WRITE);
    if (!s) {
        return 1;
    }
    Out     *out  = app->out;
    Library *lib  = &s->lib->lib;
    Scan    *scan = &s->scan->scan;
    LibConfig *lc = s->lc;

    if (list) {
        if (lc->aliases.len) {
            print(out, "Aliases:\n");
        }
        for (iz i = 0; i < lc->aliases.len; i++) {
            Alias *al = lc->aliases.data + i;
            print(out, "    ");
            print(out, al->folder);
            print(out, "  is ");
            Arena t  = scratch;
            Buf   b(&t, 24);
            print(&b, al->game);
            i32   gi = findgame(lib, t, finish(&b));
            if (gi < 0) {
                print(out, "game ");
                print(out, al->game);
                print(out, ", no longer in the library");
            } else {
                print(out, lib->games[gi].title);
                if (scan->games[gi].folder && !equalfold(scan->games[gi].dirname, al->folder)) {
                    print(out, " (another folder of it: scanned, never written to)");
                }
            }
            putbyte(out, '\n');
        }
        printstrays(out, scratch, lib, scan);
        if (!lc->aliases.len && !scan->strays.len) {
            print(out, "Every folder is a game's.\n");
        }
        closesession(s);
        return 0;
    }

    Str folder = o->args[0];
    for (; folder.len && folder[folder.len-1]=='/'; folder.len--) {}
    Slice<Alias> keep  = {};
    b32          had   = 0;
    Str          prior = {};
    for (iz i = 0; i < lc->aliases.len; i++) {
        if (equalfold(lc->aliases[i].folder, folder)) {
            had   = 1;
            prior = lc->aliases[i].folder;
        } else {
            keep = push(&scratch, keep, lc->aliases[i]);
        }
    }

    if (had && queuedinto(app, scratch, prior)) {
        complain(app, "downloads are queued into ", prior,
                 ": finish or remove them first (magog queue)");
        closesession(s);
        return 1;
    } else if (o->undo) {
        if (!had) {
            print(out, folder);
            print(out, " is no alias\n");
            closesession(s);
            return 1;
        }
    } else {
        i32 gi = findgame(lib, scratch, o->args[1]);
        // The folder as named on disk, if it is a stray (or this alias)
        Str disk = prior;
        for (iz i = 0; i < scan->strays.len; i++) {
            if (equalfold(scan->strays[i], folder)) disk = scan->strays[i];
        }
        Dirent *e = 0;
        for (Dirent *d = disk.len ? os_list(app->os, &scratch, s->root) : 0; d; d = d->next) {
            if (d->isdir && d->name==disk) e = d;
        }
        Str why = {};
        if (gi < 0) {
            why = concat(&scratch, concat(&scratch, "no game ", o->args[1]), " in the library");
        } else if (!e) {
            why = concat(&scratch, folder, " is not a folder matching no game");
        } else if (e->reparse || !safename(e->name)) {
            why = concat(&scratch, folder, " is a link or an unusual name: magog won't use it");
        } else if (!aliasroom(keep, e->name)) {
            why = "too many aliases";
        }
        if (why.len) {
            complain(app, why);
            closesession(s);
            return 1;
        }
        Alias al = {};
        al.folder = e->name;
        al.game   = lib->games[gi].id;
        keep = push(&scratch, keep, al);
    }

    lc->aliases = keep;
    b32 ok = saveconfig(app, scratch, s->cfg);
    if (!ok) {
        print(out, "could not save config.json\n");
    } else if (o->undo) {
        print(out, folder);
        print(out, " is no longer an alias\n");
    } else {
        i32 gi = findgame(lib, scratch, o->args[1]);
        print(out, keep[keep.len-1].folder);
        print(out, " is now ");
        print(out, lib->games[gi].title);
        print(out, scan->games[gi].folder ? Str("'s other folder: scanned, never written to\n")
                                          : Str("'s folder: downloads go there\n"));
    }
    closesession(s);
    return !ok;
}

// Ignore a game (its slug, or g:ID), a file (its name), or a key as the
// view keys them; --undo stops ignoring it.
static i32 cmdignore(App *app, Arena scratch, Opts *o)
{
    if (o->args.len != 1) {
        complain(app, "ignore what? a game's slug, a file's name, or a key");
        return 1;
    }
    Session *s = opensession(app, &scratch, o, SESS_WRITE);
    if (!s) {
        return 1;
    }
    Str key = o->args[0];
    JobSpec build = {};
    build.kind = JOB_LIBRARY;
    build.n[0] = I64MAX;
    JobOut lo = runone(s->e, &scratch, POOL_AUX, build);
    if (lo.snap && !cut(key, ':').ok) {
        Library *lib  = &lo.snap->lib;
        i32     *slug = upsert(&lib->byslug, foldcase(&scratch, key), 0);
        if (slug) {
            Buf b(&scratch);
            print(&b, "g:");
            print(&b, lib->games[*slug].id);
            key = finish(&b);
        } else {
            Slice<i32> *hits = upsert(&lib->byname, foldcase(&scratch, key), 0);
            if (hits && hits->len) {
                LibFile *f = &lib->files[(*hits)[0]];
                key = filemark(&scratch, lib->games[f->game].id, f->filename);
            }
        }
    }
    release(lo.snap);

    Slice<Str> keys = {};
    b32        had  = 0;
    for (iz i = 0; i < s->cfg.ignore.len; i++) {
        if (s->cfg.ignore[i] == key) {
            had = 1;
        } else {
            keys = push(&scratch, keys, s->cfg.ignore[i]);
        }
    }
    if (!o->undo) {
        keys = push(&scratch, keys, key);
    }
    s->cfg.ignore = keys;
    b32 ok = saveconfig(app, scratch, s->cfg);
    Out *out = app->out;
    print(out, !ok ? Str("could not save config.json\n") :
               o->undo ? (had ? Str("no longer ignoring ") : Str("wasn't ignoring "))
                       : Str("ignoring "));
    if (ok) {
        print(out, key);
        putbyte(out, '\n');
    }
    closesession(s);
    return !ok;
}


// Installed games

struct InstRow {
    Str key;   // the title, case-folded, to sort by
    Str title;
    i32 inst;  // in Installs.list
};

static b32 instrowless(InstRow *a, InstRow *b)
{
    i32 c = compare(a->key, b->key);
    return c ? c<0 : a->inst<b->inst;
}

// What a registration is, in a word: "upgrade" too, where the view
// has a downloaded installer of another version to install over it.
static Str inststate(Install *in)
{
    if (!in->present) {
        return in->kind==INST_GALAXY ? Str("leftover") : Str("gone");
    }
    return in->kind==INST_GALAXY ? Str("galaxy") : Str("installed");
}

static void printinstall(Out *out, Arena scratch, Install *in, Str title, Str indent,
                         b32 upgrade = 0)
{
    print(out, indent);
    print(out, in->id);
    print(out, "  ");
    print(out, upgrade ? Str("upgrade") : inststate(in));
    print(out, "  ");
    print(out, title.len ? title : in->name);
    print(out, "  ");
    print(out, in->ver.len ? in->ver : Str("(no version)"));
    print(out, "  ");
    print(out, in->path.len ? shownpath(&scratch, in->path) : Str("(no folder)"));
    putbyte(out, '\n');
}

// The games of the library installed here, each with its id, state,
// version and folder; with --all, their DLCs too, and the registrations
// of games outside the library, and those whose folders are gone.
static i32 cmdinstalled(App *app, Arena scratch, Opts *o)
{
    if (o->args.len) {
        complain(app, "usage: magog installed [--all]");
        return 1;
    } else if (!MAGOG_INSTALLS) {
        complain(app, "installed games are found on Windows only");
        return 1;
    }
    Session *s = opensession(app, &scratch, o, SESS_VIEW|SESS_INSTALLS);
    if (!s) {
        return 1;
    }
    Out      *out  = app->out;
    Library  *lib  = &s->lib->lib;
    Installs *ins  = &s->inst->inst;
    iz        n    = ins->list.len;
    b32      *done = alloc<b32>(&scratch, n);
    InstRow  *rows = alloc<InstRow>(&scratch, n);
    iz        nrow = 0;
    for (iz i = 0; i < n; i++) {
        Install *in = &ins->list[i];
        i32      g  = instgame(lib, in);
        if (!in->base && g>=0 && (in->present || o->all)) {
            InstRow *r = rows + nrow++;
            r->title = lib->games[g].title;
            r->key   = foldcase(&scratch, r->title);
            r->inst  = (i32)i;
        }
    }
    sort(rows, nrow, instrowless, scratch);
    for (iz i = 0; i < nrow; i++) {
        Install *in = &ins->list[rows[i].inst];
        i32      g  = instgame(lib, in);
        printinstall(out, scratch, in, rows[i].title, "", in->present && upgradable(&s->view, g));
        done[rows[i].inst] = 1;
        for (iz k = 0; o->all && k < n; k++) {
            Install *d = &ins->list[k];
            if (d->base == in->id) {
                i32 g = instgame(lib, d);
                i32 p = instproduct(lib, g, d);
                printinstall(out, scratch, d, p>=0 ? lib->products[p].title : Str{}, "    ");
                done[k] = 1;
            }
        }
    }
    iz rest = 0;
    for (iz i = 0; i < n; i++) {
        rest += !done[i];
    }
    if (rest && o->all) {
        print(out, "Not in the library as last synced, or DLCs without their game:\n");
        for (iz i = 0; i < n; i++) {
            if (!done[i]) {
                printinstall(out, scratch, &ins->list[i], {}, "    ");
            }
        }
    } else if (rest) {
        print(out, rest);
        print(out, rest==1 ? Str(" more registration") : Str(" more registrations"));
        print(out, " (DLCs, Galaxy's leftovers, games outside the library): magog installed --all\n");
    }
    closesession(s);
    return 0;
}

// An installed game's programs: play the default (the remembered one,
// else GOG's primary), or program N; list them; or remember N as the
// default, which takes engine.lock, as config.json's other writers do.
static i32 cmdrun(App *app, Arena scratch, Opts *o)
{
    if (o->args.len<1 || o->args.len>2 || (o->remember && o->args.len!=2)) {
        complain(app, "usage: magog run GAME [N] [--list | --remember]");
        return 1;
    } else if (!MAGOG_INSTALLS) {
        complain(app, "installed games are found on Windows only");
        return 1;
    }
    i32 flags = SESS_INSTALLS | (o->remember ? SESS_WRITE : 0);
    Session *s = opensession(app, &scratch, o, flags);
    if (!s) {
        return 1;
    }

    // The game: an id, else a slug or title of the library
    Str  sel = o->args[0];
    Int  id  = parseint(sel);
    Str  title = {};
    JobSpec build = {};
    build.kind = JOB_LIBRARY;
    build.n[0] = I64MAX;
    JobOut lo = runone(s->e, &scratch, POOL_AUX, build);
    if (lo.snap) {
        Library *lib = &lo.snap->lib;
        i32      gi  = findgame(lib, scratch, sel);
        if (gi >= 0) {
            id    = {lib->games[gi].id, 1};
            title = clone(&scratch, lib->games[gi].title);
        }
    }
    release(lo.snap);

    Installs *ins = &s->inst->inst;
    i32       at  = id.ok ? findinstall(ins, id.val) : -1;
    Install  *in  = at>=0 ? &ins->list[at] : 0;
    if (!in || !in->present || in->base) {
        complain(app, sel, in && in->base ? Str(" is a DLC: run its game")
                                          : Str(" is not installed here"));
        closesession(s);
        return 1;
    } else if (!in->progs.len) {
        complain(app, "no program of ", title.len ? title : in->name, " is known");
        closesession(s);
        return 1;
    }
    RunChoice *rc  = findrun(&s->cfg, in->id);
    i32        def = defaultprogram(in, rc);
    Out       *out = app->out;

    i32 pick = def;
    if (o->args.len == 2) {
        Int n = parseint(o->args[1]);
        if (!n.ok || n.val<1 || n.val>in->progs.len) {
            Buf b(&scratch, 64);
            print(&b, "N must be 1 to ");
            print(&b, (i64)in->progs.len);
            print(&b, ": magog run GAME --list");
            complain(app, finish(&b));
            closesession(s);
            return 1;
        }
        pick = (i32)n.val - 1;
    }

    i32 r = 0;
    if (o->list) {
        for (iz i = 0; i < in->progs.len; i++) {
            Program *p = &in->progs[i];
            print(out, (i64)i+1);
            print(out, "  ");
            print(out, p->name.len ? p->name : Str("(unnamed)"));
            print(out, i==def ? Str("  [default]") : Str(""));
            print(out, p->tool ? Str("  [tool]") : Str(""));
            print(out, "\n   ");
            print(out, shownpath(&scratch, p->path));
            if (p->args.len) {
                putbyte(out, ' ');
                print(out, p->args);
            }
            putbyte(out, '\n');
        }
    } else if (o->remember) {
        setrun(&scratch, &s->cfg, runchoice(in, &in->progs[pick]));
        b32 ok = saveconfig(app, scratch, s->cfg);
        print(out, ok ? Str("default program: ") : Str("could not save config.json\n"));
        if (ok) {
            print(out, in->progs[pick].name);
            putbyte(out, '\n');
        }
        r = !ok;
    } else {
        Program *p = &in->progs[pick];
        if (playprogram(app->os, scratch, p)) {
            print(out, "running ");
            print(out, p->name.len ? p->name : shownpath(&scratch, p->path));
            putbyte(out, '\n');
        } else {
            complain(app, "could not start ", shownpath(&scratch, p->path));
            r = 1;
        }
    }
    closesession(s);
    return r;
}


// One step of an install as the CLI shows it: what, where from, how.
static void printstep(Out *out, Arena scratch, InstallStep *st, b32 cmdline)
{
    Str kinds[] = {"game", "DLC", "extra"};
    print(out, "    ");
    print(out, kinds[st->kind]);
    for (iz n = kinds[st->kind].len; n < 7; n++) {
        putbyte(out, ' ');
    }
    print(out, st->title);
    if (st->lang.len) {
        print(out, " \xc2\xb7 ");
        print(out, langenglish(st->lang));
    }
    if (st->ver.len) {
        print(out, " \xc2\xb7 ");
        print(out, st->ver);
    }
    if (st->set >= 0) {
        print(out, " \xc2\xb7 ");
        print(out, (i64)st->nparts);
        print(out, st->nparts==1 ? Str(" file, ") : Str(" files, "));
        printsize(out, st->bytes);
    } else if (st->bytes >= 0) {
        print(out, " \xc2\xb7 about ");  // an uninstall, as Inno estimated it
        printsize(out, st->bytes);
    }
    putbyte(out, '\n');
    if (cmdline) {
        print(out, "           \"");
        print(out, backslashed(&scratch, st->exe));
        print(out, "\" ");
        print(out, st->args);
        putbyte(out, '\n');
    }
}

static i32 runplan(App *, Arena, Session *, Opts *, u8, i32, i32, Str);

// Install a game with its downloaded DLC, or one installer; or
// uninstall a game with its DLC: the plan and its command lines, and
// with --yes, each program in turn.
static i32 runinstall(App *app, Arena scratch, Opts *o, u8 mode)
{
    b32 un = mode == PLAN_UNINSTALL;
    if (o->args.len!=1 || (un && o->dir.len)) {
        complain(app, un ? Str("usage: magog uninstall GAME [--yes]")
                         : Str("usage: magog install SEL [--dir DIR] [--yes]"));
        return 1;
    } else if (!MAGOG_INSTALLS) {
        complain(app, "games are installed on Windows only");
        return 1;
    }
    i32 flags = SESS_VIEW | SESS_INSTALLS | (o->yes ? SESS_WRITE : 0);
    Session *s = opensession(app, &scratch, o, flags);
    if (!s) {
        return 1;
    }
    Library *lib = &s->lib->lib;
    Str      sel = o->args[0];
    i32      gi  = findgame(lib, scratch, sel);
    i32      set = -1;
    if (gi<0 && un) {
        complain(app, sel, " is no game of the library");
        closesession(s);
        return 1;
    } else if (gi < 0) {
        Slice<i32> fs = lookupname(lib, scratch, sel);
        if (fs.len) {
            set = lib->files[fs[0]].set;
            gi  = lib->files[fs[0]].game;
        }
    }
    if (gi < 0) {
        complain(app, sel, " is no game or file of the library");
        closesession(s);
        return 1;
    }

    // The command that goes ahead
    Buf again(&scratch);
    print(&again, un ? Str("magog uninstall ") : Str("magog install "));
    print(&again, sel);
    if (o->dir.len) {
        // A trailing backslash would escape the closing quote
        Str dir = o->dir;
        for (; dir.len>3 && (dir[dir.len-1]=='\\' || dir[dir.len-1]=='/'); dir.len--) {}
        b32 q = find(dir, " ") >= 0;
        print(&again, q ? Str(" --dir \"") : Str(" --dir "));
        print(&again, dir);
        print(&again, q ? Str("\"") : Str(""));
    }
    print(&again, o->window && !un ? Str(" --window --yes") : Str(" --yes"));
    i32 r = !!runplan(app, scratch, s, o, mode, gi, set, finish(&again));
    closesession(s);
    return r;
}

// One plan, from the session's library: printed, and with --yes, run
// to its end. again is the command line that goes ahead. Non-zero if
// it was refused, or a step didn't succeed.
static i32 runplan(App *app, Arena scratch, Session *s, Opts *o, u8 mode, i32 gi, i32 set,
                   Str again)
{
    Library *lib = &s->lib->lib;
    b32      un  = mode == PLAN_UNINSTALL;
    InstallAsk ask = {};
    ask.mode    = mode;
    ask.game    = gi;
    ask.set     = set;
    ask.langs   = s->flt.langs;
    ask.root    = o->dir.len ? o->dir : s->cfg.installdir.len ? s->cfg.installdir : INSTALL_ROOT;
    ask.datadir = app->datadir;
    ask.tempdir = os_tempdir(app->os, &scratch);
    ask.keep    = keepclear(&scratch, app, &s->cfg);
    ask.window  = o->window && !un;
    b32 busy = queuegamebusy(s->q, lib->games[gi].id);
    InstallTask *t = startinstall(s->e, &scratch, s->fs, renderaliases(&scratch, s->lc->aliases),
                                  &s->flt, s->marks, s->lib, ask, busy, o->yes);
    t->canlog = s->lock >= 0;
    Out *out = app->out;
    if (o->yes && !un) {
        print(out, "==> Checking the installers first\n");
        flush(out);
    }
    while (t->stage<IN_READY && !os_interrupted(app->os)) {
        installstep(t);
        if (t->stage < IN_READY) {
            enginepump(s->e, 100);
        }
    }
    if (t->stage != IN_READY) {
        if (t->stage != IN_DONE) {
            installfinish(t, "interrupted");  // its jobs dropped, not reported
        }
        complain(app, t->fail.data ? t->fail : Str("interrupted"));
        return 1;
    }

    InstallPlan *p = &t->plan;
    print(out, "==> ");
    print(out, p->title);
    putbyte(out, '\n');
    if (p->refuse.len) {
        complain(app, concat(&scratch, concat(&scratch, "cannot ", stepword(IS_READY, p->mode)), " "),
                 p->title, concat(&scratch, ": ", p->refuse));
        installcancel(t);
        return 2;  // refused: nothing ran
    }
    installlogs(t, concat(&scratch, app->datadir, "/logs"));  // as named when run
    print(out, un ? Str("    from ") : p->mode!=PLAN_INSTALL ? Str("    in ") : Str("    into "));
    print(out, shownpath(&scratch, p->target));
    putbyte(out, '\n');
    for (iz i = 0; i < p->steps.len; i++) {
        printstep(out, scratch, p->steps.data+i, 1);
    }
    for (iz i = 0; i < p->notes.len; i++) {
        print(out, "    ");
        print(out, p->notes[i]);
        putbyte(out, '\n');
    }
    if (p->warn.len) {
        print(out, "    warning: ");
        print(out, p->warn);
        putbyte(out, '\n');
    }
    if (!o->yes) {
        if (t->nunverified) {
            print(out, "    ");
            print(out, (i64)t->nunverified);
            print(out, t->nunverified==1 ? Str(" part is") : Str(" parts are"));
            print(out, " verified against GOG's checksums first\n");
        }
        print(out, "nothing changed; to go ahead: ");
        print(out, again);
        putbyte(out, '\n');
        installcancel(t);
        return 0;
    }

    switch (p->mode) {
    case PLAN_UNINSTALL:
        print(out, "==> Uninstalling: Windows asks for consent to each uninstaller,"
                   " and GOG's asks about saved games\n");
        break;
    case PLAN_UPGRADE:
        print(out, "==> Upgrading: Windows asks for consent to each installer\n");
        break;
    case PLAN_REINSTALL:
        print(out, "==> Reinstalling: Windows asks for consent to each installer\n");
        break;
    default:
        print(out, "==> Installing: Windows asks for consent to each installer\n");
    }
    flush(out);
    installgo(t);
    i32 seen = -1;
    while (t->stage != IN_DONE) {
        if (os_interrupted(app->os) && !t->cancel) {
            print(out, un ? Str("==> Stopping after this uninstaller (magog never stops one)\n")
                          : Str("==> Stopping after this installer (magog never stops one)\n"));
            flush(out);
            installcancel(t);
        }
        installstep(t);
        if (t->stage!=IN_DONE && t->next!=seen && t->next<p->steps.len) {
            seen = (i32)t->next;
            print(out, "    running ");
            print(out, p->steps[t->next].title);
            putbyte(out, '\n');
            flush(out);
        }
        if (t->stage != IN_DONE) {
            enginepump(s->e, 250);
        }
    }
    if (t->fail.data) {
        complain(app, t->fail);
    }
    i32 r = !!t->fail.data;
    for (iz i = 0; i < p->steps.len; i++) {
        InstallStep *st = p->steps.data + i;
        if (st->status == IS_OFF) {
            continue;
        }
        print(out, "    ");
        print(out, stepword(st->status, p->mode));
        print(out, "  ");
        print(out, st->title);
        if (st->note.len) {
            print(out, ": ");
            print(out, st->note);
        }
        putbyte(out, '\n');
        if (st->status == IS_FAILED && st->log.len) {
            print(out, "      its log: ");
            print(out, shownpath(&scratch, st->log));
            putbyte(out, '\n');
        }
        r |= st->status != IS_DONE;
    }
    if (p->left.len) {
        print(out, "    its folder stays: ");
        print(out, shownpath(&scratch, p->left));
        putbyte(out, '\n');
    }
    WindowRetry w = windowretry(t);
    if (w.ok && w.mode==PLAN_INSTALL && w.set==set) {
        Str go = again;  // the same, with its --dir
        go.len -= endswith(go, " --yes") ? 6 : 0;
        print(out, "    to install with its window: ");
        print(out, go);
        print(out, " --window --yes\n");
    } else if (w.ok && w.mode==PLAN_INSTALL) {
        FileSet *ws = &lib->sets[w.set];  // a DLC or extra alone
        print(out, "    to install it with its window: magog install \"");
        print(out, lib->files[lib->members[ws->member]].filename);
        print(out, "\" --window --yes\n");
    } else if (w.ok) {
        print(out, "    to ");
        print(out, w.mode==PLAN_UPGRADE ? Str("upgrade") : Str("reinstall"));
        print(out, " it with its window: magog upgrade ");
        print(out, lib->games[gi].slug);
        print(out, " --window --yes\n");
    }
    return r;
}

static i32 cmdinstall(App *app, Arena scratch, Opts *o)
{
    return runinstall(app, scratch, o, PLAN_INSTALL);
}

static i32 cmduninstall(App *app, Arena scratch, Opts *o)
{
    return runinstall(app, scratch, o, PLAN_UNINSTALL);
}

static b32 hasgame(Slice<i32> games, i32 g)
{
    for (iz i = 0; i < games.len; i++) {
        if (games[i] == g) {
            return 1;
        }
    }
    return 0;
}

// Upgrade games, each in its turn: GOG's installer over the install,
// or the same version's again (Reinstall). "all" is each game with an
// upgrade ready. With --yes, the first that runs and doesn't succeed
// stops the rest; a refused one is passed over.
static i32 cmdupgrade(App *app, Arena scratch, Opts *o)
{
    if (!o->args.len || o->dir.len) {
        complain(app, "usage: magog upgrade GAME...|all [--yes]");
        return 1;
    } else if (!MAGOG_INSTALLS) {
        complain(app, "games are installed on Windows only");
        return 1;
    }
    i32 flags = SESS_VIEW | SESS_INSTALLS | (o->yes ? SESS_WRITE : 0);
    Session *s = opensession(app, &scratch, o, flags);
    if (!s) {
        return 1;
    }
    Library   *lib   = &s->lib->lib;
    Slice<i32> games = {};
    b32        all   = 0;
    for (iz i = 0; i < o->args.len; i++) {
        if (o->args[i] == "all") {
            all = 1;
            for (i32 g = 0; g < (i32)lib->games.len; g++) {
                if (upgradable(&s->view, g) && !hasgame(games, g)) {
                    games = push(&scratch, games, g);
                }
            }
            continue;
        }
        i32 g = findgame(lib, scratch, o->args[i]);
        if (g < 0) {
            complain(app, o->args[i], " is no game of the library");
            closesession(s);
            return 1;
        }
        games = hasgame(games, g) ? games : push(&scratch, games, g);
    }
    if (!games.len && all) {
        print(app->out, "no installed game has an upgrade ready\n");
        closesession(s);
        return 0;
    }

    Buf again(&scratch);
    print(&again, "magog upgrade");
    for (iz i = 0; i < o->args.len; i++) {
        print(&again, " ");
        print(&again, o->args[i]);
    }
    print(&again, o->window ? Str(" --window --yes") : Str(" --yes"));
    Str go = finish(&again);

    // A refused game is passed over, as in the window, but one that
    // ran and didn't succeed, or Ctrl+C, stops the rest
    i32 r = 0;
    iz  i = 0;
    for (; i < games.len && !os_interrupted(app->os); i++) {
        i32 one = runplan(app, scratch, s, o, PLAN_UPGRADE, games[i], -1, go);
        r |= !!one;
        if (one==1 && o->yes) {
            i++;
            break;
        }
    }
    if (i < games.len) {
        print(app->out, "==> Stopping: the rest aren't upgraded\n");
        r = 1;
    }
    closesession(s);
    return r;
}
