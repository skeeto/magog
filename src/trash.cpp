// Recycling and deleting old installers, on request
// This is free and unencumbered software released into the public domain.
//
// Only files the Old view lists qualify: Superseded, Only copy (with
// its own consent), and the sets magog archived into old/<date>/. Before
// anything is offered, the games are checked with GOG again (details and
// every file name), the library rebuilt and the folder scanned, so a
// verdict that changed drops its file. A game that can't be checked
// leaves its files out, with the reason, and the rest go on (a download
// GOG has nothing behind is settled, not a failure). Each file is then
// identified, and
// the bin (MAGOG_BIN) read: a file is recycled only if it fits what the bin
// has free, so Windows never erases older items to make room. What doesn't
// fit, or a bin that deletes at once, is offered for deleting for good,
// which needs a second confirmation.

enum : u8 {
    TF_RECYCLE,   // goes into the bin (MAGOG_BIN)
    TF_DELETE,    // deleted for good (magog delete)
    TF_TOOBIG,    // more than the bin has free: delete only
    TF_TOOLONG,   // a path the bin can't take: delete only
    TF_NOBIN,     // the bin deletes at once, or its size is unknown:
                  //   delete only
    TF_SUSPECT,   // sparse: never
    TF_CONSENT,   // the only copy, not confirmed as such: never
    TF_MAYBE,     // Old? until every file in the library is named: never
    TF_UNCHECKED, // its game could not be checked with GOG (note): never
    TF_NOTOLD,    // not an old installer (any more): never
    TF_GONE,      // not a plain file (any more): never
};

static Str tfwhy(u8 status)
{
    switch (status) {
    case TF_RECYCLE: return "recycle";
    case TF_DELETE:  return "delete for good";
    case TF_TOOBIG:  return "more than the " MAGOG_BIN " has free";
    case TF_TOOLONG: return "path too long for the " MAGOG_BIN;
    case TF_NOBIN:   return "the " MAGOG_BIN " can't take it";
    case TF_SUSPECT: return "sparse file (suspect): left alone";
    case TF_CONSENT: return "the only installer present: needs --only-copy";
    case TF_MAYBE:   return "Old? until every file is named (magog sync --names)";
    case TF_UNCHECKED: return "could not check its game with GOG";
    case TF_NOTOLD:  return "not an old installer magog lists";
    case TF_GONE:    return "not a plain file";
    }
    return "?";
}

static b32 tfdeletable(u8 status)
{
    return status==TF_TOOBIG || status==TF_TOOLONG || status==TF_NOBIN;
}

struct TrashFile {
    Str    rel;      // from the library root, '/' separated
    Str    folder;   // its game folder
    Str    title;    // its game's
    i64    gameid;
    u8     kind;     // OLD_*
    u8     preset;   // TF_RECYCLE, or a refusal found before planning
    u8     status;   // TF_*, as planned
    Str    note;     // TF_UNCHECKED: why
    b32    sparse;
    FileId id;       // with size, mtime and links
    i32    result;   // once run: TRASH_*, -1 failed, -2 not tried
    Str    err;
};

struct TrashPlan {
    Slice<TrashFile> files;
    TrashInfo bin;
    b32 del;         // delete for good, not recycle
    i32 nrecycle;
    i64 binbytes;    // what recycling puts in the bin
    i64 binfreed;    //   and frees on disk (not files linked elsewhere)
    i32 ndelete;     // TF_DELETE, or delete-only after recycling
    i64 delbytes;
    i64 delfreed;
    i32 nrefused;
    Str binwhy;      // why the bin takes nothing, or null
};

// The files of one identity in a plan: hard links to one file.
struct LinkGroup {
    LinkGroup *next;
    i64        size;
    i32        links;  // the file's, as stat'd
    i32        n;      // of them in the set
};

// Bytes freed on disk by removing these files: a file with other hard
// links outside the set frees nothing. Linear: files are grouped by
// identity in scratch.
static i64 freedbytes(Arena scratch, Slice<TrashFile> fs, b32 (*in)(TrashFile *, void *), void *ctx)
{
    i64              freed  = 0;
    Map<LinkGroup *> *byid  = 0;
    LinkGroup        *groups = 0;
    for (iz i = 0; i < fs.len; i++) {
        TrashFile *f = fs.data + i;
        if (!in(f, ctx)) {
            continue;
        } else if (!f->id.ok) {
            freed += 0>=f->id.links ? f->id.size : 0;  // matches nothing
            continue;
        }
        u64 raw[2] = {f->id.volume, f->id.index};
        Str key    = {(u8 *)raw, (iz)sizeof(raw)};
        LinkGroup **g = upsert(&byid, key, 0);
        if (!g) {
            g  = upsert(&byid, clone(&scratch, key), &scratch);
            *g = alloc<LinkGroup>(&scratch);
            (*g)->next  = groups;
            (*g)->size  = f->id.size;
            (*g)->links = f->id.links;
            groups = *g;
        }
        (*g)->n++;
    }
    for (LinkGroup *g = groups; g; g = g->next) {
        freed += g->n>=g->links ? g->size : 0;
    }
    return freed;
}

static b32 inrecycle(TrashFile *f, void *) { return f->status == TF_RECYCLE; }
static b32 indelete(TrashFile *f, void *)
{
    return f->status==TF_DELETE || tfdeletable(f->status);
}

// Decide each file's fate. Files come with their identity, and preset
// to a refusal (TF_NOTOLD, TF_MAYBE, TF_GONE) or TF_RECYCLE. Pure but
// for each status: the bin as read, the root for path lengths. Planning
// again (other consent) starts over from the presets.
static TrashPlan trashplan(Arena scratch, Slice<TrashFile> files, TrashInfo bin, Str root, b32 del, b32 onlycopy)
{
    TrashPlan p = {};
    p.files = files;
    p.bin   = bin;
    p.del   = del;
    b32 sized = bin.capacity>=0 && bin.used>=0;
    b32 nobin = !bin.ok || bin.nuke || (!bin.nolimit && !sized);
    if (!del && nobin) {
        p.binwhy = !bin.ok  ? Str{"this drive has no " MAGOG_BIN " to use"}
                 : bin.nuke ? Str{"the " MAGOG_BIN " on this drive deletes at once"}
                 :            Str{"the " MAGOG_BIN "'s size on this drive is unknown"};
    }
    i64 avail = nobin || bin.nolimit ? 0 : bin.capacity - bin.used;
    for (iz i = 0; i < files.len; i++) {
        TrashFile *f = files.data + i;
        f->status = f->preset;
        if (f->status != TF_RECYCLE) {
            // refused already
        } else if (f->sparse || f->id.sparse) {
            f->status = TF_SUSPECT;
        } else if (f->kind==OLD_ONLYCOPY && !onlycopy) {
            f->status = TF_CONSENT;
        } else if (del) {
            f->status = TF_DELETE;
        } else if (nobin) {
            f->status = TF_NOBIN;
        } else if (bin.maxpath && utf16len(root)+1+utf16len(f->rel)>=bin.maxpath) {
            f->status = TF_TOOLONG;
        } else if (bin.nolimit) {
            // moved into a folder on the same volume: any size fits
        } else if (f->id.size > avail) {
            f->status = TF_TOOBIG;
        } else {
            avail -= f->id.size;
        }
    }
    for (iz i = 0; i < files.len; i++) {
        TrashFile *f = files.data + i;
        if (f->status == TF_RECYCLE) {
            p.nrecycle++;
            p.binbytes += f->id.size;
        } else if (indelete(f, 0)) {
            p.ndelete++;
            p.delbytes += f->id.size;
        } else {
            p.nrefused++;
        }
    }
    p.binfreed = freedbytes(scratch, files, inrecycle, 0);
    p.delfreed = freedbytes(scratch, files, indelete, 0);
    return p;
}

// What to do with a planned file: 0 nothing, 1 recycle, 2 delete. The
// delete-only files go only with the second confirmation (deleterest).
static i32 trashaction(TrashFile *f, b32 deleterest)
{
    if (f->status == TF_RECYCLE) {
        return 1;
    } else if (f->status == TF_DELETE) {
        return 2;
    } else if (deleterest && tfdeletable(f->status)) {
        return 2;
    }
    return 0;
}


// The task

enum : i32 {
    TR_SYNC,    // checking the games with GOG
    TR_BUILD,   // the library from the cache
    TR_SCAN,    // the folder
    TR_STAT,    // each file, and the bin
    TR_READY,   // the plan, waiting for trashgo or trashcancel
    TR_RUN,     // one file at a time
    TR_DONE,
};

struct TrashTask {
    Task       t;
    App       *app;
    Arena     *perm;
    Fs        *fs;
    Str        aliases;   // the library's, for its scan
    Out       *err;       // the sync's lines
    Filter    *filter;
    ViewFilter vf;
    Marks     *marks;
    Slice<Str> want;      // relative paths, deduplicated
    b32        del;
    b32        onlycopy;
    i32        stage;
    SyncTask  *sync;
    Snapshot  *lib;
    Snapshot  *scan;
    TrashPlan  plan;
    Str        fail;      // why it ended before the plan, or null
    Map<b32>  *checked;   // game ids (idkey) checked with GOG
    Map<Str>  *uncheck;   //   and why each other one wasn't
    iz         next;      // the file to run next
    b32        deleterest;
    b32        cancel;
    i32        nrecycled;
    i32        ndeleted;
    i32        nfailed;
    i32        nnuked;    // recycled but deleted for good anyway
    i64        bytes;     // removed from the folder
    JobSpec    retry;     // a job its pool had no room for, sent again
    i32        retrypool; //   by trashstep
    b32        retrying;
};

// A path the user gave, relative to root: '/' separated, with the root
// stripped if it was given in full.
static Str trashrel(Arena *a, Str root, Str path)
{
    Str p = clone(a, path);
    for (iz i = 0; i < p.len; i++) {
        p.data[i] = p[i]=='\\' ? '/' : p[i];
    }
    Str r = clone(a, root);
    for (iz i = 0; i < r.len; i++) {
        r.data[i] = r[i]=='\\' ? '/' : r[i];
    }
    for (; r.len && r[r.len-1]=='/'; r.len--) {}
    if (r.len && p.len>r.len && p[r.len]=='/' && equalfold(takehead(p, r.len), r)) {
        p = cuthead(p, r.len+1);
    }
    for (; p.len && p[0]=='/'; p = cuthead(p, 1)) {}
    return p;
}

static void trashfinish(TrashTask *t, Str fail)
{
    t->fail  = fail.data ? keep(t->perm, fail) : fail;
    t->stage = TR_DONE;
    if (t->retrying) {
        release(t->retry.ref);
        t->retrying = 0;
    }
    for (iz i = 0; i < t->plan.files.len; i++) {
        fsdoomed(t->fs, t->plan.files[i].rel, 0);
    }
    release(t->scan);
    release(t->lib);
    t->scan = t->lib = 0;
    endtask(&t->t);
}

// The rows of the view old installers are in, by relative path: as it
// is under "=" + path, and folded under the folded path.
static Map<OldRow> *oldrows(Arena *perm, View *v)
{
    Map<OldRow> *m = 0;
    for (iz i = 0; i < v->old.len; i++) {
        Str rel = oldrel(perm, v->scan, v->old.data+i);
        *upsert(&m, concat(perm, "=", rel), perm) = v->old[i];
        *upsert(&m, foldcase(perm, rel), perm) = v->old[i];
    }
    return m;
}

// A wanted path's row: the file of exactly that name, else one whose
// name differs only in case. Null if neither.
static OldRow *oldfind(Arena scratch, Map<OldRow> **rows, Str want)
{
    OldRow *o = upsert(rows, concat(&scratch, "=", want), 0);
    return o ? o : upsert(rows, foldcase(&scratch, want), 0);
}

static b32 hascontrol(Str s)
{
    for (iz i = 0; i < s.len; i++) {
        if (s[i] < 0x20) {
            return 1;
        }
    }
    return 0;
}

// The files asked for, in the rebuilt view: their status preset for
// trashplan, and the paths to identify, one per line.
static Str trashmatch(TrashTask *t, View *v)
{
    Arena        *a    = t->perm;
    Map<OldRow>  *rows = oldrows(a, v);
    Slice<TrashFile> fs = {};
    for (iz i = 0; i < t->want.len; i++) {
        TrashFile f = {};
        f.rel    = t->want[i];
        f.result = -2;
        OldRow *o = oldfind(*a, &rows, t->want[i]);
        if (!o) {
            f.preset = TF_NOTOLD;
        } else {
            Game     *g  = &v->lib->games[o->game];
            GameScan *gs = v->scan->games + o->game;
            OldFile  *of = oldfile(v->scan, o);
            f.rel    = oldrel(a, v->scan, o);  // as it is on disk
            f.folder = clone(a, of->dir.len ? of->dir : gs->dirname);
            f.title  = clone(a, g->title);
            f.gameid = g->id;
            f.kind   = o->kind;
            f.sparse = of->sparse;
            f.preset = o->kind==OLD_MAYBE ? TF_MAYBE : TF_RECYCLE;
            Arena s  = *a;
            Str  key = idkey(&s, g->id);
            if (f.preset==TF_RECYCLE && !upsert(&t->checked, key, 0)) {
                Str *w   = upsert(&t->uncheck, key, 0);
                f.preset = TF_UNCHECKED;
                f.note   = w ? *w : Str{"not in GOG's listing any more"};
            }
        }
        fs = push(a, fs, f);
    }
    t->plan.files = fs;
    Buf b(a);
    for (iz i = 0; i < fs.len; i++) {
        // One line each: a path that would break its line is never
        // identified, so never acted on
        if (hascontrol(fs[i].rel)) {
            fs[i].preset = fs[i].preset==TF_NOTOLD ? TF_NOTOLD : TF_GONE;
        } else if (fs[i].preset != TF_NOTOLD) {
            print(&b, fs[i].rel);
        }
        putbyte(&b, '\n');
    }
    return finish(&b);
}

static void trashstats(TrashTask *t, JobOut *o)
{
    Slice<TrashFile> fs = t->plan.files;
    Str rest = o->data;
    for (iz i = 0; i < fs.len; i++) {
        Cut line = cut(rest, '\n');
        rest = line.tail;
        TrashFile *f = fs.data + i;
        if (line.head == "-") {
            f->preset = f->preset==TF_RECYCLE ? (u8)TF_GONE : f->preset;
            continue;
        }
        i64 v[6] = {};
        Str  s   = line.head;
        b32  ok  = line.ok;
        for (i32 k = 0; k < 6; k++) {
            Cut w = cut(s, ' ');
            Int n = parseint(w.head);
            ok &= n.ok;
            v[k] = n.val;
            s = w.tail;
        }
        if (!ok) {
            f->preset = f->preset==TF_RECYCLE ? (u8)TF_GONE : f->preset;
            continue;
        }
        f->id.volume = (u64)v[0];
        f->id.index  = (u64)v[1];
        f->id.size   = v[2];
        f->id.mtime  = v[3];
        f->id.links  = (i32)v[4];
        f->id.sparse = (b32)v[5];
        f->id.ok     = 1;
    }
    TrashInfo bin = {};
    bin.capacity = o->n[0];
    bin.used     = o->n[1];
    bin.items    = o->n[2];
    bin.ok       = o->status & 1;  // jobtrashstat's packing
    bin.nuke     = o->status>>1 & 1;
    bin.nolimit  = o->status>>2 & 1;
    bin.maxpath  = o->status >> 3;
    t->plan = trashplan(*t->perm, fs, bin, t->fs->root, t->del, t->onlycopy);
}

static void trashfeed(TrashTask *t)
{
    if (t->stage!=TR_RUN || t->t.pending) {
        return;
    }
    Slice<TrashFile> fs = t->plan.files;
    for (; t->next<fs.len && !trashaction(fs.data+t->next, t->deleterest); t->next++) {}
    if (t->cancel || t->next>=fs.len) {
        trashfinish(t, {});
        return;
    }
    TrashFile *f = fs.data + t->next;
    JobSpec spec = {};
    spec.kind = JOB_TRASH;
    spec.fs   = t->fs;
    spec.s[0] = f->rel;
    spec.s[1] = f->folder;
    spec.n[0] = (i64)f->id.volume;
    spec.n[1] = (i64)f->id.index;
    spec.n[2] = trashaction(f, t->deleterest) == 2;
    fsdoomed(t->fs, f->rel, 1);
    if (!enqueue(t->t.e, &t->t, POOL_DISK, spec)) {
        fsdoomed(t->fs, f->rel, 0);  // tried again on the next feed
    }
}

static void trashsend(TrashTask *, i32, JobSpec);
static void trashdone(Task *task, JobDone *d)
{
    TrashTask *t = (TrashTask *)task;
    JobOut    *o = &d->out;
    switch (d->kind) {
    case JOB_LIBRARY: {
        release(t->lib);
        t->lib = o->snap;
        if (!t->lib || !t->lib->lib.ok) {
            trashfinish(t, o->err.len ? o->err : Str{"the library could not be built"});
            return;
        }
        JobSpec spec = {};
        spec.kind = JOB_SCAN;
        spec.ref  = t->lib;
        spec.s[0] = t->fs->root;
        spec.s[3] = t->aliases;
        trashsend(t, POOL_DISK, spec);
        t->stage = TR_SCAN;
    } break;

    case JOB_SCAN: {
        release(t->scan);
        t->scan = o->snap;
        if (!t->scan) {
            trashfinish(t, o->err.len ? o->err : Str{"the folder could not be scanned"});
            return;
        } else if (!os_stat(t->app->os, *t->perm, t->fs->root).isdir) {
            trashfinish(t, concat(t->perm, t->fs->root, " is not available"));
            return;
        }
        View v = computeview(t->perm, &t->lib->lib, &t->scan->scan, &t->vf, t->marks);
        Str  paths = trashmatch(t, &v);
        JobSpec spec = {};
        spec.kind = JOB_TRASHSTAT;
        spec.fs   = t->fs;
        spec.ref  = newblob(t->app, paths);
        trashsend(t, POOL_DISK, spec);
        release(spec.ref);  // the job, or the retry, holds its own
        t->stage = TR_STAT;
    } break;

    case JOB_TRASHSTAT:
        if (!o->ok) {
            trashfinish(t, o->err.len ? o->err : Str{"the files could not be identified"});
            return;
        }
        trashstats(t, o);
        t->stage = TR_READY;
        break;

    case JOB_TRASH: {
        TrashFile *f = t->plan.files.data + t->next;
        f->result = o->stopped ? (i32)TRASH_FAIL : o->status;  // never ran
        f->err    = keep(t->perm, o->err);
        if (f->result == TRASH_OK) {
            t->bytes += f->id.size;
            if (trashaction(f, t->deleterest) == 2) {
                t->ndeleted++;
            } else {
                t->nrecycled++;
            }
        } else if (f->result == TRASH_NUKED) {
            t->bytes += f->id.size;
            t->nnuked++;
        } else {
            t->nfailed++;
        }
        t->next++;
        trashfeed(t);
    } break;
    }
}

// Queue a job of the checks, or when its pool is full keep it for
// trashstep to send again: the task never waits on a job never queued.
// Its strings must outlive the task's stage (root, aliases).
static void trashsend(TrashTask *t, i32 pool, JobSpec spec)
{
    if (!enqueue(t->t.e, &t->t, pool, spec)) {
        t->retry     = spec;
        t->retrypool = pool;
        t->retrying  = 1;
        retain(spec.ref);
    }
}

// Advance the task: called by its owner each pump, as queuefeed is.
static void trashstep(TrashTask *t)
{
    if (t->stage==TR_SYNC && t->sync && t->sync->t.finished) {
        SyncTask *s = t->sync;
        t->sync = 0;
        // Games that failed are left out, each with its reason: one bad
        // game among many shouldn't hold back the rest
        t->checked = s->refetched;
        t->uncheck = s->refetchwhy;
        if (s->nrefetch && !t->checked) {
            Str why = s->firsterr.len ? s->firsterr : Str{"no answer"};
            trashfinish(t, concat(t->perm, "could not check these games with GOG: ", why));
            return;
        }
        JobSpec spec = {};
        spec.kind = JOB_LIBRARY;
        spec.n[0] = CACHE_ONLY;  // the cache, as the sync left it
        trashsend(t, POOL_AUX, spec);
        t->stage = TR_BUILD;
    }
    if (t->retrying && t->cancel) {
        trashfinish(t, {});
        return;
    } else if (t->retrying && enqueue(t->t.e, &t->t, t->retrypool, t->retry)) {
        release(t->retry.ref);  // the job holds its own
        t->retrying = 0;
    }
    trashfeed(t);
}

// Recycle (or with del, delete) these files of the library, given as
// paths relative to its root or in full. Starts with checking their
// games with GOG; the plan is ready at TR_READY. v is the current view,
// whose games those are.
static TrashTask *starttrash(Engine *e, Arena *perm, Fs *fs, Out *err, Filter *filter,
                             ViewFilter *vf, Marks *mk, View *v, Slice<Str> paths,
                             b32 del, b32 onlycopy, Str aliases)
{
    TrashTask *t = alloc<TrashTask>(perm);
    t->app      = e->app;
    t->perm     = perm;
    t->fs       = fs;
    t->err      = err;
    t->filter   = filter;
    t->vf       = *vf;
    t->marks    = mk;
    t->del      = del;
    t->onlycopy = onlycopy;
    t->aliases  = clone(perm, aliases);
    Map<b32> *dup = 0;
    for (iz i = 0; i < paths.len; i++) {
        Str rel = trashrel(perm, fs->root, paths[i]);  // folded only to match
        if (rel.len && !upsert(&dup, rel, 0)) {
            upsert(&dup, rel, perm);
            t->want = push(perm, t->want, rel);
        }
    }
    if (!addtask(e, &t->t, trashdone)) {
        t->fail  = "too many tasks";
        t->stage = TR_DONE;
        t->t.finished = 1;
        return t;
    }

    // Their games, refetched in a sync that also completes the names
    Map<OldRow> *rows    = oldrows(perm, v);
    Map<b32>    *refetch = 0;
    iz           nrefetch = 0;
    for (iz i = 0; i < t->want.len; i++) {
        OldRow *o = oldfind(*perm, &rows, t->want[i]);
        if (o) {
            Str key = idkey(perm, v->lib->games[o->game].id);
            nrefetch += !upsert(&refetch, key, 0);
            *upsert(&refetch, key, perm) = 1;
        }
    }
    t->sync = startsync(e, perm, err, filter, 0, 1);
    t->sync->refetch  = refetch;
    t->sync->nrefetch = nrefetch;
    t->stage = TR_SYNC;
    if (t->sync->t.finished) {
        trashfinish(t, "the check with GOG could not start");
    }
    return t;
}

// Plan again with or without consent to recycle the only copies.
static void trashconsent(TrashTask *t, b32 onlycopy)
{
    if (t->stage==TR_READY && onlycopy!=t->onlycopy) {
        t->onlycopy = onlycopy;
        t->plan = trashplan(*t->perm, t->plan.files, t->plan.bin, t->fs->root, t->del, onlycopy);
    }
}

// Go ahead with the plan: what it recycles (or deletes), and with
// deleterest the delete-only files too.
static b32 trashgo(TrashTask *t, b32 deleterest)
{
    if (t->stage != TR_READY) {
        return 0;
    }
    t->deleterest = deleterest;
    t->stage      = TR_RUN;
    trashfeed(t);
    return 1;
}

// Stop: before the plan runs nothing changes; while it runs, the file
// in hand finishes.
static void trashcancel(TrashTask *t)
{
    t->cancel = 1;
    if (t->stage == TR_READY) {
        trashfinish(t, {});
    }
}
