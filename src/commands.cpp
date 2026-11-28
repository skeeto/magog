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
    View       view;
    Config     cfg;
    LibConfig *lc;
    Str        root;
    iz         lock;  // engine.lock, or -1
};

static void complain(App *app, Str a, Str b = {}, Str c = {})
{
    print(app->err, "magog: ");
    print(app->err, a);
    print(app->err, b);
    print(app->err, c);
    putbyte(app->err, '\n');
}

static void closesession(Session *s, Arena scratch)
{
    if (s->e) {
        if (s->q) {
            s->q->quitting = 1;
        }
        enginequit(s->e, scratch);
        if (s->q && !endqueue(s->q)) {
            complain(s->app, "could not save queue.json");
        }
    }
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
    }

    i32 counts[POOL_COUNT] = {};
    counts[POOL_NET]  = o->jobs;
    counts[POOL_DISK] = 1;
    counts[POOL_AUX]  = 1;
    counts[POOL_XFER] = XFER_MAX;
    counts[POOL_BULK] = 1;
    s->e = newengine(app, counts, 1);
    if (!s->e) {
        complain(app, "could not start the engine");
        closesession(s, *perm);
        return 0;
    }
    s->fs        = libfs(app, perm, s->lc);
    s->fs->faults = loadfaults(app, perm, s->fs->root);
    app->faults  = s->fs->faults;
    s->q = newqueue(app, s->e, s->fs, perm);
    if (!s->q) {
        complain(app, "could not start the queue");
        closesession(s, *perm);
        return 0;
    }
    s->q->xferlimit = o->jobsset ? (o->jobs<XFER_MAX ? o->jobs : XFER_MAX)
                    : s->cfg.parallel ? s->cfg.parallel : 3;
    Str err = queueload(s->q);
    if (err.data) {
        complain(app, err);
        closesession(s, *perm);
        return 0;
    }

    if (flags & SESS_VIEW) {
        JobSpec build = {};
        build.kind = JOB_LIBRARY;
        build.n[0] = I64MAX;
        JobOut lo = runone(s->e, perm, POOL_AUX, build);
        s->lib = lo.snap;
        if (!s->lib) {
            complain(app, lo.err);
            closesession(s, *perm);
            return 0;
        }
        JobSpec sc = {};
        sc.kind = JOB_SCAN;
        sc.ref  = s->lib;
        sc.s[0] = s->fs->root;
        JobOut so = runone(s->e, perm, POOL_DISK, sc);
        s->scan = so.snap;
        if (!s->scan) {
            complain(app, so.err);
            closesession(s, *perm);
            return 0;
        }
        if (!os_stat(app->os, *perm, s->fs->root).isdir) {
            complain(app, s->fs->root, " is not available");
            closesession(s, *perm);
            return 0;
        }
        Marks *mk = alloc<Marks>(perm);
        mk->queued   = queuemarks(s->q, perm);
        mk->ignored  = ignoremarks(&s->cfg, perm);
        mk->verified = loadverified(app, perm);
        ViewFilter flt = optfilter(perm, o);
        s->view = computeview(perm, &s->lib->lib, &s->scan->scan, &flt, mk);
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
            Slice<i32> games = viewgames(&t, v, view, "", SORT_TITLE, 0);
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
    a.queued     += b.queued;
    a.galaxy     += b.galaxy;
    a.unresolved += b.unresolved;
    a.blocked    += b.blocked;
    a.toolong    += b.toolong;
    a.removing   += b.removing;
    a.longest     = utf16len(b.longest)>utf16len(a.longest) ? b.longest : a.longest;
    return a;
}

static void printskipped(Out *o, AddSum s, iz budget)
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
    if (s.toolong) {
        print(o, "    refused ");
        print(o, (i64)s.toolong);
        print(o, s.toolong==1 ? Str(" set") : Str(" sets"));
        print(o, ": a path would pass ");
        print(o, (i64)budget);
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
        Buf   kb(a);
        print(&kb, it->id);
        i32  *was = upsert(shown, finish(&kb), a);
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
        Buf kb(&mem);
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
            i64 at = queuewake(q);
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
        closesession(s, scratch);
        return 1;
    }
    Picked p = pick(app, &scratch, &s->view, o->args);
    if (!p.ok) {
        closesession(s, scratch);
        return 1;
    }
    AddSum sum = addsums(queueadd(s->q, &s->view, p.sets, 0),
                         queueadd(s->q, &s->view, p.exact, 1));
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
    printskipped(out, sum, pathbudget(s->fs->faults));
    flush(out);
    i32 r = runqueue(s, scratch);
    closesession(s, scratch);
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
        closesession(s, scratch);
        return 1;
    }
    Out   *out    = app->out;
    View  *v      = &s->view;
    iz     budget = pathbudget(s->fs->faults);
    i64    now    = os_time(app->os);
    AddSum sum    = {};
    i64    moved  = 0;
    i32    items  = 0;
    for (i32 pass = 0; pass < 2; pass++) {
        Slice<i32> sets = pass ? p.exact : p.sets;
        for (iz i = 0; i < sets.len; i++) {
            Arena t  = scratch;
            Item  it = planitem(&t, v, sets[i], pass, now, &sum, s->q->next+items, budget);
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
                FileState *fs = 0;
                for (iz fi = 0; fi < v->lib->files.len; fi++) {
                    LibFile *f = &v->lib->files[fi];
                    if (f->game==v->lib->sets[sets[i]].game && f->resolved &&
                            equalfold(f->filename, m->rec.file)) {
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
            }
        }
    }
    print(out, "==> ");
    print(out, (i64)items);
    print(out, items==1 ? Str(" item, ") : Str(" items, "));
    print(out, (i64)sum.files);
    print(out, " files, ");
    printsize(out, sum.bytes);
    print(out, " added");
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
        }
    }
    putbyte(out, '\n');
    if (!s->fs->writable) {
        print(out, "    ");
        print(out, s->fs->root);
        print(out, " is read-only to magog: nothing would change until magog allow\n");
    }
    printskipped(out, sum, budget);
    closesession(s, scratch);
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
            closesession(s, scratch);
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
            for (;;) {
                queuefeed(q);
                Item *it = itembyid(q, id.val);
                if (!it || (!it->removing && !q->t.pending)) {
                    break;  // gone, or blocked saying why
                }
                enginepump(s->e, 100);
            }
            Item *it = itembyid(q, id.val);
            if (it) {
                complain(app, "item ", o->args[1], concat(&scratch, " was not removed: ", it->why));
                r = 1;
            }
            q->paused = was;
            q->dirty  = 1;
            queuefeed(q);
        }
    }
    closesession(s, scratch);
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
        closesession(s, scratch);
        return 1;
    }
    QueueTask *q   = s->q;
    View      *v   = &s->view;
    Library   *lib = v->lib;
    Out       *out = app->out;
    i32        n   = 0;
    i64        bytes = 0;
    for (iz i = 0; i < p.files.len; i++) {
        i32        fi = p.files[i];
        LibFile   *f  = &lib->files[fi];
        FileState *fs = v->scan->files + fi;
        if (fs->status!=FILE_OK && fs->status!=FILE_SIZE) {
            continue;
        }
        n++;
        bytes += fs->size;
        Str rel = concat(&scratch, concat(&scratch, lib->games[f->game].slug, "/"), f->filename);
        while (!queueverify(q, rel, f->md5, lib->games[f->game].title)) {
            enginepump(s->e, 100);  // BULK's queue is full
        }
    }
    print(out, "==> Verifying ");
    print(out, (i64)n);
    print(out, n==1 ? Str(" file (") : Str(" files ("));
    printsize(out, bytes);
    print(out, ")\n");
    flush(out);
    i32 shown = 0, bad = 0;
    while (shown < q->verifies.len) {
        if (os_interrupted(app->os)) {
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
    closesession(s, scratch);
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
        closesession(s, scratch);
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
        closesession(s, scratch);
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
               "It never replaces or deletes your files.\n");
    print(out, (i64)games);
    print(out, " of its ");
    print(out, (i64)dirs);
    print(out, " folders are games in your library.\n");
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
        closesession(s, scratch);
        return 1;
    } else if (!o->yes) {
        print(out, "To allow it, run this again with --yes.\n");
        closesession(s, scratch);
        return 0;
    }
    lc->rootid   = ac.rootid;
    lc->writable = 1;
    if (o->args.len) {
        lc->allow   = {};
        lc->limited = 1;
        for (iz i = 0; i < o->args.len; i++) {
            lc->allow = push(&scratch, lc->allow, o->args[i]);
        }
    }
    b32 ok = saveconfig(app, scratch, s->cfg);
    print(out, ok ? Str("Allowed.\n") : Str("Could not save config.json.\n"));
    closesession(s, scratch);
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
    closesession(s, scratch);
    return !ok;
}
