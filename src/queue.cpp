// The download queue and its coordinator
//
// The queue holds the installer sets and single files to fetch into one
// library folder, as items (finalize.cpp), in queue.json. Only the
// coordinator writes queue.json; each member's durable record is its
// sidecar, written only by the job that owns the member at the time, and
// on loading the sidecar wins, except over a kept or placed member, which
// no job owns any more. Item ids are never reused.
//
// A pump, queuefeed, starts jobs while the pools have room and saves the
// queue when it changed. Outcomes arrive in queuedone, which applies them
// and starts nothing: stopjob may deliver an outcome synchronously, in
// the middle of any loop over the items.
//
// This is free and unencumbered software released into the public domain.

enum : i32 {
    NET_FAILS = 5,             // network failures in a row before a hold
    NET_PROBE = 2*MINUTE,      // between probes while held
    XFER_MAX  = 6,             // the XFER pool's workers
};
static_assert(XFER_MAX == 6);  // config.cpp, read first, bounds "parallel" by it

enum : i64 {
    QUEUE_VERSION = 1,     // of queue.json: a newer one isn't read
    QUEUE_SAVE    = 5000,  // ms: the most an outcome's change waits to be saved
};

enum : iz {
    QUEUE_RESERVE = (iz)1 << 30,
    QUEUE_COMPACT = (iz)4 << 20,  // compact past this, and twice the last
};

enum : u8 {
    V_WAITING,
    V_RUNNING,
    V_DONE,
    V_FAILED,
};

// A file to verify in place, against what GOG lists.
struct Verify {
    Str path;      // root-relative
    Str md5;       // GOG's
    Str title;
    u64 job;
    u8  state;     // V_*
    b32 match;
    b32 unknown;   // GOG lists no MD5 to compare with
    Str note;      // what it found, in words
    i64 done;
    i64 total;
};

// A look at Galaxy's partial of a set, before adopting it: the item as
// JOB_ADOPT found it, its members' notes saying what it found.
struct AdoptLook {
    i32  set;
    u64  job;
    b32  done;
    i32  status;   // OUT_ADOPTED, OUT_BLOCKED, OUT_GALAXY, ...
    Str  err;
    Item it;
};

// A folder an item made, left when it finished or went: removed once
// empty and nothing else in its game folder is at work.
struct Leftover {
    Str folder;    // the game folder, root-relative
    Str dir;       // root-relative, inside folder
    b32 due;       // to sweep: an item in folder left since the last one
    b32 sweeping;  // in the running sweep
    i64 heldtill;  // no sweep before (ms), after Galaxy held one
    FileId id;     // the directory magog made, if known: one at the
                   //   same path now is someone else's
};

struct QueueTask {
    Task          t;
    App          *app;
    Engine       *e;
    Fs           *fs;
    Region       *memr;
    Region       *tmpr;
    Arena         mem;        // items and their strings
    iz            used;       // in mem after the last compaction
    i64           next;       // the next item id
    b32           paused;     // the whole queue
    Slice<Item>   items;
    Slice<Verify> verifies;
    i32           xferlimit;  // downloads at once
    i32           netfails;   // network failures in a row
    i64           netuntil;   // held on the network until (ms)
    b32           dirty;      // queue.json to save, now
    b32           owed;       // to save within QUEUE_SAVE: outcomes only
    i64           savedat;    // ms: queue.json last saved
    b32           awake;      // keeping the computer awake
    b32           quitting;
    Str           err;        // queue.json could not be saved
    i32           changes;    // bumped by every outcome, for redraws
    i32           removed;    // items removed with their files, ever
    Slice<AdoptLook> looks;   // the latest queueadoptlook's
    Slice<Leftover>  leftover;  // saved in queue.json
    u64           sweep;      // the running JOB_SWEEP
    Str           sweepfolder;// its game folder: no job starts there
};

// What adding sets to the queue did, or would do.
struct AddSum {
    i32 items;       // new items
    i32 resumed;     // paused items it matched, resumed
    i32 files;       // to fetch
    i64 bytes;
    i32 checks;      // present parts to check before fetching
    i32 queued;      // sets already in the queue
    i32 galaxy;      // sets left to Galaxy
    i32 unresolved;  // sets with a file of unknown size
    i32 blocked;     // items blocked at once: names that disagree
    i32 toolong;     // sets refused: a path past the budget
    Str longest;     // the longest such path
    iz  limit;       // the limit it passes
    i32 removing;    // sets whose item is still being removed
    i32 adopted;     // of the new items, those taking over Galaxy's
    i32 notgalaxy;   // sets to adopt with nothing of Galaxy's
    i32 guessed;     // sets of games whose folder is only a guess
    i32 outside;     // sets in game folders not on the allowlist
};

enum : i64 {
    SWEEP_WAIT = 60000,  // ms after a sweep Galaxy held
};

enum : iz {
    PATH_BUDGET = 240,   // characters, so installers in old/ still run
    TEMP_BUDGET = 1000,  // in !Temp, as safefs allows (FS_MAXTEMP)
};

// The path budget, which a test's fault plan may lower (maxpath=N).
static iz pathbudget(Faults *f)
{
    Int n = parseint(faultvalue(f, "maxpath"));
    return n.ok && n.val>0 && n.val<PATH_BUDGET ? (iz)n.val : PATH_BUDGET;
}

struct LongPath {
    Str path;   // null if every path fits
    iz  limit;  // the one it passes
};

// A path magog would make for a member past its limit: its place, or
// old/<date>-N/ for a copy it may replace, past budget, or one of its
// temporaries in !Temp past TEMP_BUDGET.
static LongPath longestpath(Arena *a, Str root, Item *it, Member *m, iz budget)
{
    Str folder = concat(a, concat(a, root, "/"), it->folder);
    Str temp   = concat(a, tempfolder(a, folder, it->slug), "/");
    Str kept   = concat(a, concat(a, folder, "/old/0000-00-00-99/"), m->rec.file);
    Str temps[] = {
        concat(a, concat(a, temp, partname(a, &m->rec)), "s"),
        concat(a, concat(a, temp, m->rec.file), ".download"),
    };
    LongPath r = {};
    if (utf16len(kept) > budget) {
        r.path  = kept;
        r.limit = budget;
    }
    for (i32 i = 0; !r.path.data && i < countof(temps); i++) {
        if (utf16len(temps[i]) > TEMP_BUDGET) {
            r.path  = temps[i];
            r.limit = TEMP_BUDGET;
        }
    }
    return r;
}

static i32 poolof(i32 kind)
{
    switch (kind) {
    case JOB_FETCH:    return POOL_XFER;
    case JOB_READBACK:
    case JOB_CHECK:
    case JOB_ADOPT:
    case JOB_VERIFY:   return POOL_BULK;
    }
    return POOL_DISK;  // discard, finalize, reconcile, sweep
}

static Arena qscratch(QueueTask *q)
{
    return newarena(q->tmpr);
}


// Copies into the queue's memory

static Rec copyrec(Arena *a, Rec r)
{
    r.file      = clone(a, r.file);
    r.url       = clone(a, r.url);
    r.md5       = clone(a, r.md5);
    r.validator = clone(a, r.validator);
    r.host      = clone(a, r.host);
    r.candmd5   = clone(a, r.candmd5);
    r.chunkmd5s = clone(a, r.chunkmd5s);
    r.gotmd5    = clone(a, r.gotmd5);
    Slice<Str>    dirs = {};
    Slice<FileId> ids  = {};
    for (iz i = 0; i < r.dirs.len; i++) {
        dirs = push(a, dirs, clone(a, r.dirs[i]));
        ids  = push(a, ids, i<r.dirids.len ? r.dirids[i] : FileId{});
    }
    r.dirs   = dirs;
    r.dirids = ids;
    return r;
}

static Item copyitem(Arena *a, Item it)
{
    it.why    = clone(a, it.why);
    it.title  = clone(a, it.title);
    it.folder = clone(a, it.folder);
    it.slug   = clone(a, it.slug);
    it.setkey = clone(a, it.setkey);
    Slice<i64> sh = {alloc<i64>(a, it.shares.len), it.shares.len, it.shares.len};
    for (iz i = 0; i < sh.len; i++) {
        sh[i] = it.shares[i];
    }
    it.shares = sh;
    Slice<Member> ms = {alloc<Member>(a, it.members.len), 0, it.members.len};
    for (iz i = 0; i < it.members.len; i++) {
        Member m = it.members[i];
        m.rec  = copyrec(a, m.rec);
        m.note = clone(a, m.note);
        ms.data[ms.len++] = m;
    }
    it.members = ms;
    return it;
}

// Move everything into a fresh region once garbage dominates.
static void compact(QueueTask *q)
{
    iz used = q->mem.beg - q->memr->base;
    if (used<QUEUE_COMPACT || used<2*q->used) {
        return;
    }
    Region *r = reserve(q->app, reservesize(QUEUE_RESERVE));
    if (!r) {
        return;
    }
    Arena a = newarena(r);
    Slice<Item> items = {alloc<Item>(&a, q->items.len), 0, q->items.len};
    for (iz i = 0; i < q->items.len; i++) {
        items.data[items.len++] = copyitem(&a, q->items[i]);
    }
    Slice<Verify> vs = {alloc<Verify>(&a, q->verifies.len), 0, q->verifies.len};
    for (iz i = 0; i < q->verifies.len; i++) {
        Verify v = q->verifies[i];
        v.path  = clone(&a, v.path);
        v.md5   = clone(&a, v.md5);
        v.title = clone(&a, v.title);
        v.note  = clone(&a, v.note);
        vs.data[vs.len++] = v;
    }
    Slice<AdoptLook> looks = {alloc<AdoptLook>(&a, q->looks.len), 0, q->looks.len};
    for (iz i = 0; i < q->looks.len; i++) {
        AdoptLook l = q->looks[i];
        l.err = clone(&a, l.err);
        l.it  = copyitem(&a, l.it);
        looks.data[looks.len++] = l;
    }
    q->looks = looks;
    Slice<Leftover> lo = {alloc<Leftover>(&a, q->leftover.len), 0, q->leftover.len};
    for (iz i = 0; i < q->leftover.len; i++) {
        Leftover l = q->leftover[i];
        l.folder = clone(&a, l.folder);
        l.dir    = clone(&a, l.dir);
        lo.data[lo.len++] = l;
    }
    q->leftover    = lo;
    q->sweepfolder = clone(&a, q->sweepfolder);
    q->err = clone(&a, q->err);
    unreserve(q->app, q->memr);
    q->memr     = r;
    q->mem      = a;
    q->items    = items;
    q->verifies = vs;
    q->used     = a.beg - r->base;
}


// queue.json

static Str queuepath(App *app, Arena *a)
{
    return concat(a, app->datadir, "/queue.json");
}

static Str renderqueue(Arena *a, QueueTask *q)
{
    Buf     b(a);
    JsonOut w = {&b};
    putobject(&w);
    putintkey(&w, "version", QUEUE_VERSION);
    putstrkey(&w, "root", q->fs->root);
    putintkey(&w, "next", q->next);
    putkey(&w, "paused");
    putbool(&w, q->paused);
    putkey(&w, "items");
    putarray(&w);
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        if (!it->gone) {
            putitem(&w, it, 1);
        }
    }
    putend(&w);
    if (q->leftover.len) {
        putkey(&w, "leftover");
        putarray(&w);
        for (iz i = 0; i < q->leftover.len; i++) {
            putobject(&w);
            putstrkey(&w, "folder", q->leftover[i].folder);
            putstrkey(&w, "dir", q->leftover[i].dir);
            putid(&w, "id", q->leftover[i].id);
            putend(&w);
        }
        putend(&w);
    }
    putend(&w);
    putbyte(&b, '\n');
    return finish(&b);
}

static b32 queuesave(QueueTask *q)
{
    Arena scratch = qscratch(q);
    Str   path    = queuepath(q->app, &scratch);
    Str   text    = renderqueue(&scratch, q);
    b32   ok      = savefile(q->app, scratch, path, text);
    q->dirty   = !ok;
    q->owed    = 0;
    q->savedat = os_time(q->app->os);
    q->err     = ok ? Str{} : Str{"could not save queue.json"};
    return ok;
}

// The leading decimal digits of a name, or -1.
static i64 leadingid(Str name)
{
    i64 n = 0;
    iz  i = 0;
    for (; i<name.len && digit(name[i]) && n<(I64MAX-9)/10; i++) {
        n = n*10 + (name[i] - '0');
    }
    return i ? n : -1;
}

// Whether queue.json has an unfinished item writing into folder, as a
// command without the queue loaded checks before changing an alias.
// Unreadable counts as yes.
static b32 queuedinto(App *app, Arena scratch, Str folder)
{
    Str path = queuepath(app, &scratch);
    Str src  = os_read(app->os, &scratch, path, (iz)1<<26);
    if (!src.data) {
        return os_stat(app->os, scratch, path).exists;  // there, not read
    }
    JsonDoc d = jsonparse(&scratch, src);
    if (!d.ok || d.root->type!=JSON_OBJECT) {
        return 1;
    }
    Json *items = jsonget(d.root, "items");
    for (Json *it = items->child; it; it = it->next) {
        if (jsonstr(jsonget(it, "state")) != itemstates[I_DONE] &&
                equalfold(jsonstr(jsonget(it, "folder")), folder)) {
            return 1;
        }
    }
    return 0;
}

// Load queue.json, each unfinished member's sidecar winning over it.
// Every unfinished item is reconciled before anything else runs. Null,
// or why it could not be loaded.
// Whether path is folder or inside it.
static b32 indir(Str path, Str folder)
{
    return folder.len && startswith(path, folder) &&
           (path.len==folder.len || path[folder.len]=='/');
}

static void addleftover(QueueTask *q, Str folder, Str dir, FileId id)
{
    for (iz i = 0; i < q->leftover.len; i++) {
        Leftover *l = q->leftover.data + i;
        if (equalfold(l->dir, dir)) {
            l->due = 1;
            l->id  = id.ok ? id : l->id;  // made again since
            return;
        }
    }
    Leftover l = {};
    l.folder   = clone(&q->mem, folder);
    l.dir      = clone(&q->mem, dir);
    l.due      = 1;
    l.id       = id;
    q->leftover = push(&q->mem, q->leftover, l);
}

// An item finished or went: the folders its fetches made become
// leftovers, and its game folder is due a sweep.
static void leave(QueueTask *q, Item *it)
{
    for (iz k = 0; k < it->members.len; k++) {
        Rec *r = &it->members[k].rec;
        if (r->adopted) {
            continue;  // Galaxy's
        }
        for (iz d = 0; d < r->dirs.len; d++) {
            // A finished item's game folder holds what it placed
            b32 game = r->dirs[d].len == it->folder.len;
            if (indir(r->dirs[d], it->folder) && !(game && it->state==I_DONE)) {
                FileId id = d<r->dirids.len ? r->dirids[d] : FileId{};
                addleftover(q, it->folder, r->dirs[d], id);
            }
        }
        r->dirs   = {};
        r->dirids = {};
    }
    for (iz i = 0; i < q->leftover.len; i++) {
        Leftover *l = q->leftover.data + i;
        l->due |= equalfold(l->folder, it->folder);
    }
    q->dirty = 1;
}

static Str queueload(QueueTask *q)
{
    App  *app     = q->app;
    Os   *os      = app->os;
    Arena scratch = qscratch(q);
    q->next = q->next ? q->next : 1;

    Str path = queuepath(app, &scratch);
    Str src  = os_read(os, &scratch, path, (iz)1<<26);
    if (!src.data && os_stat(os, scratch, path).exists) {
        return "queue.json could not be read";  // never replaced by an empty one
    }
    if (src.data) {
        JsonDoc d = jsonparse(&scratch, src);
        if (!d.ok || d.root->type!=JSON_OBJECT) {
            return "queue.json is not valid JSON";
        } else if (jsonint(jsonget(d.root, "version"), 0) > QUEUE_VERSION) {
            return "queue.json is from a newer magog";
        }
        Json *items = jsonget(d.root, "items");
        Str   root  = jsonstr(jsonget(d.root, "root"));
        b32   any   = 0;
        // Siblings, not jsonat: indexing each would be quadratic
        for (Json *j = items->child; j; j = j->next) {
            any |= jsonstr(jsonget(j, "state")) != itemstates[I_DONE];
        }
        b32 foreign = root.len && !equalfold(root, q->fs->root);
        if (any && foreign) {
            return concat(&q->mem, "the queue belongs to ", clone(&q->mem, root));
        }
        q->next   = jsonint(jsonget(d.root, "next"), 1);
        q->paused = jsonbool(jsonget(d.root, "paused"), 0);
        Json *lo  = jsonget(d.root, "leftover");
        for (Json *l = foreign ? 0 : lo->child; l; l = l->next) {  // never another library's
            Str f  = jsonstr(jsonget(l, "folder"));
            Str dr = jsonstr(jsonget(l, "dir"));
            if (safename(f) && indir(dr, f)) {
                FileId id = parseid(jsonstr(jsonget(l, "id")));
                addleftover(q, f, dr, id);
            }
        }
        // Another library's finished items mean nothing here
        for (Json *j = foreign ? 0 : items->child; j; j = j->next) {
            b32  ok = 0;
            Item it = readitem(&scratch, j, &ok);
            if (!ok) {
                return "queue.json lists an item magog can't read";
            }
            for (iz k = 0; k < it.members.len; k++) {
                Member *m    = it.members.data + k;
                Str     path = recpath(app, &scratch, it.id, (i32)k);
                Str     side = os_read(os, &scratch, path, 1<<22);
                b32     rok  = 0;
                Rec     r    = side.data ? parserec(&scratch, side, &rok) : Rec{};
                // No job writes a kept or placed member's record: queue.json
                // has the only current copy, and a sidecar is older
                b32 done = m->state==M_KEEP || m->state==M_PLACED;
                if (rok && r.item==it.id && r.index==k && !done) {
                    // The job only raises these, the coordinator (retry)
                    // only lowers them, and saves them in queue.json
                    r.game   = it.game;
                    r.tries  = r.tries <m->rec.tries  ? r.tries  : m->rec.tries;
                    r.rounds = r.rounds<m->rec.rounds ? r.rounds : m->rec.rounds;
                    m->rec   = r;
                }
            }
            q->items = push(&q->mem, q->items, copyitem(&q->mem, it));
            q->next  = it.id>=q->next ? it.id+1 : q->next;
        }
    }

    // Sidecars of items since removed still hold their ids
    Str dir = concat(&scratch, app->datadir, "/items");
    for (Dirent *e = os_list(os, &scratch, dir); e; e = e->next) {
        i64 id = leadingid(e->name);
        q->next = id>=q->next ? id+1 : q->next;
    }

    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        if (it->state == I_DONE) {
            // What a finished item's fetches made became leftovers when it
            // finished. Older queue.json files may still list them here,
            // perhaps long since removed and made again by Galaxy: ignored
            for (iz k = 0; k < it->members.len; k++) {
                it->members[k].rec.dirs = {};
            }
            continue;
        }
        it->reconcile = 1;
        fsnewdir(q->fs, it->folder);
        for (iz k = 0; k < it->members.len; k++) {
            Rec *r = &it->members[k].rec;
            for (iz d = 0; d < r->dirs.len; d++) {
                fscreated(q->fs, r->dirs[d]);
            }
        }
    }
    for (iz i = 0; i < q->leftover.len; i++) {
        fscreated(q->fs, q->leftover[i].dir);
    }
    q->used = q->mem.beg - q->memr->base;
    return {};
}


// Making items from the view

// A file's category, even outside the filter (for selectors naming it).
static u8 filecat(View *v, i32 fi)
{
    if (v->wanted[fi]) {
        return v->cat[fi];
    }
    return basecat(&v->lib->files[fi], v->scan->files + fi);
}

// The item a set would be: its parts to fetch, and those present to
// check first. Null members if there is nothing to fetch, or it can't be
// fetched (sum says why). With anyfile, files outside the filter count.
static Item planitem(Arena *perm, Fs *fs, View *v, i32 si, b32 anyfile, b32 adopt,
                     i64 now, AddSum *sum, i64 id, iz budget)
{
    Item     r   = {};
    Library *lib = v->lib;
    FileSet *s   = &lib->sets[si];
    Game    *g   = &lib->games[s->game];

    b32 reissue = 0;
    b32 galaxy  = 0;
    for (i32 k = 0; k < s->nmember; k++) {
        i32 fi = lib->members[s->member+k];
        if (!anyfile && !v->wanted[fi]) continue;
        u8 c = filecat(v, fi);
        if (c==CAT_GALAXY && !adopt) {
            sum->galaxy++;
            return r;
        } else if (c==CAT_UNRESOLVED || c==CAT_SUSPECT) {
            sum->unresolved++;
            return r;
        }
        reissue |= c == CAT_REISSUE;
        galaxy  |= c == CAT_GALAXY;
    }
    if (adopt && !galaxy) {
        sum->notgalaxy++;
        return r;
    }
    // No new folder while a stray folder may be the game's
    GameScan *gs = v->scan->games + s->game;
    if (!gs->folder && gs->guessed) {
        sum->guessed++;
        return r;
    }

    r.game   = g->id;
    r.title  = g->title;
    r.folder = gs->aliased ? gs->dirname : g->slug;
    r.slug   = g->slug;
    r.setkey = s->key;
    r.added  = now;
    b32 fetch = 0;
    for (i32 k = 0; k < s->nmember; k++) {
        i32      fi = lib->members[s->member+k];
        LibFile *f  = &lib->files[fi];
        if (!anyfile && !v->wanted[fi]) continue;
        u8 c = filecat(v, fi);
        c = c==CAT_OK && reissue ? (u8)CAT_UNVERIFIED : c;
        if (!fetchable(c) && c!=CAT_UNVERIFIED && c!=CAT_GALAXY) {
            continue;
        }
        Member m = {};
        m.state     = M_TODO;
        m.check     = c == CAT_UNVERIFIED;
        m.adopt     = c == CAT_GALAXY;
        m.rec.index = (i32)r.members.len;
        m.rec.game  = g->id;
        m.rec.file  = f->filename;
        m.rec.url   = f->url;
        m.rec.bytes = f->bytes;
        m.rec.md5   = f->md5;
        r.members   = push(perm, r.members, m);
        fetch |= !m.check;
    }
    if (!fetch) {
        r.members = {};
    } else if (!folderallowed(fs, *perm, r.folder)) {
        sum->outside++;  // every step would be refused
        r.members = {};
    }

    r.id = id;
    for (iz k = 0; k < r.members.len; k++) {
        r.members[k].rec.item = id;
        LongPath p = longestpath(perm, v->scan->root, &r, r.members.data+k, budget);
        if (p.path.data) {
            sum->toolong++;
            if (!sum->longest.data || p.limit<sum->limit ||
                (p.limit==sum->limit && utf16len(p.path)>utf16len(sum->longest))) {
                sum->longest = p.path;
                sum->limit   = p.limit;
            }
            r.members = {};
            break;
        }
    }
    return r;
}

// Where a batch of sets meets the queue: items by game and set key, for
// finditem, and unfinished items by folder, for dropqueued, so each set
// costs its own members rather than the whole queue. Items are named by
// position, as the batch appends to the arrays holding them. In a region
// of its own, which the batch grows.
struct ItemRef {
    ItemRef *next;
    iz       at;       // in q->items, or in the batch's planned items
    b32      planned;
};

struct QueueIndex {
    Region          *r;
    Arena            a;
    Map<iz>         *sets;     // setref -> the first such item's index + 1
    Map<ItemRef *>  *folders;  // folded folder -> unfinished items there
};

static Str setref(Arena *a, i64 game, Str setkey, b32 done)
{
    Buf b(a, 24 + setkey.len);
    putbyte(&b, done ? 'd' : 'q');
    print(&b, game);
    putbyte(&b, ':');
    print(&b, setkey);
    return finish(&b);
}

// Index an item, queued (in q->items at at) or planned in this batch.
static void indexitem(QueueIndex *x, Item *it, iz at, b32 planned)
{
    if (it->gone) {
        return;
    }
    b32 done = it->state == I_DONE;
    if (!planned) {
        byte *mark = x->a.beg;
        Str   key  = setref(&x->a, it->game, it->setkey, done);
        if (upsert(&x->sets, key, 0)) {
            x->a.beg = mark;  // an earlier item comes first
        } else {
            *upsert(&x->sets, key, &x->a) = at + 1;
        }
    }
    if (!done) {
        ItemRef **head = upsert(&x->folders, foldcase(&x->a, it->folder), &x->a);
        ItemRef  *r    = alloc<ItemRef>(&x->a);
        r->next    = *head;
        r->at      = at;
        r->planned = planned;
        *head      = r;
    }
}

// An index of the queue as it is. Null-region (and empty) if no memory:
// then every lookup misses and dropqueued keeps every member.
static QueueIndex newqindex(QueueTask *q)
{
    QueueIndex x = {};
    x.r = reserve(q->app, reservesize(QUEUE_RESERVE));
    if (x.r) {
        x.a = newarena(x.r);
        for (iz i = 0; i < q->items.len; i++) {
            indexitem(&x, q->items.data+i, i, 0);
        }
    }
    return x;
}

static void endqindex(QueueTask *q, QueueIndex *x)
{
    unreserve(q->app, x->r);
    *x = {};
}

// The first unfinished (or done) item of this set.
static Item *finditem(QueueTask *q, QueueIndex *x, i64 game, Str setkey, b32 done)
{
    if (!x->r) {
        return 0;
    }
    Arena t  = x->a;
    iz   *at = upsert(&x->sets, setref(&t, game, setkey, done), 0);
    return at ? q->items.data + *at - 1 : 0;
}

// Whether a finished item already placed exactly these files, and they
// are still there: then a view showing them missing is older than that.
static b32 sameasdone(Fs *fs, Arena scratch, Item *done, Item *it)
{
    Os *os = fs->app->os;
    for (iz k = 0; k < it->members.len; k++) {
        Rec *r     = &it->members[k].rec;
        b32  found = 0;
        for (iz j = 0; !found && j < done->members.len; j++) {
            Rec *d = &done->members[j].rec;
            found  = equalfold(d->file, r->file) && d->bytes==r->bytes &&
                     equalfold(d->md5, r->md5);
        }
        if (!found) return 0;
        Arena  t   = scratch;
        Str    rel = concat(&t, concat(&t, done->folder, "/"), r->file);
        FileId at  = os_fileid(os, t, rootpath(&t, fs, rel));
        if (!at.ok || at.isdir || at.reparse || at.size!=r->bytes) {
            return 0;  // removed or changed since
        }
    }
    return 1;
}

// Add the given sets to the queue, saving it before anything starts.
// The same name queued in this folder by another item: the same file is
// fetched once, and another at that name blocks. Drops a planned item's
// members another item already fetches; 0 if it has none left to fetch.
static b32 dropqueued(QueueTask *q, QueueIndex *x, Arena *a, Item *it, Slice<Item> more)
{
    Slice<Member> keep = {};
    for (iz k = 0; k < it->members.len; k++) {
        Member *m   = it->members.data + k;
        b32     dup = 0;
        Arena     t    = *a;
        ItemRef **refs = x->r ? upsert(&x->folders, foldcase(&t, it->folder), 0) : 0;
        for (ItemRef *ref = refs ? *refs : 0; ref; ref = ref->next) {
            Item *o = ref->planned ? more.data+ref->at : q->items.data+ref->at;
            if (o->gone || o->state==I_DONE || !equalfold(o->folder, it->folder)) {
                continue;
            }
            for (iz n = 0; n < o->members.len; n++) {
                Rec *x = &o->members[n].rec;
                if (!equalfold(x->file, m->rec.file)) {
                    continue;
                } else if (o->removing) {
                    // Its copy is being discarded, under the same names
                    it->state = I_BLOCKED;
                    it->why   = concat(a, m->rec.file,
                                       " is being removed from the queue: add this again after");
                } else if (x->bytes==m->rec.bytes && equalfold(x->md5, m->rec.md5)) {
                    dup = 1;
                    b32 known = 0;
                    for (iz s = 0; s < it->shares.len; s++) {
                        known |= it->shares[s] == o->id;
                    }
                    if (!known && o->id) {
                        it->shares = push(a, it->shares, o->id);
                    }
                } else {
                    it->state = I_BLOCKED;
                    it->why   = concat(a, m->rec.file,
                                       " is queued at another size or checksum");
                }
            }
        }
        if (!dup) {
            m->rec.index = (i32)keep.len;
            keep = push(a, keep, *m);
        }
    }
    it->members = keep;
    b32 fetch   = 0;
    for (iz k = 0; k < keep.len; k++) {
        fetch |= !keep[k].check;
    }
    return fetch;
}

static AddSum addsets(QueueTask *q, View *v, Slice<i32> sets, b32 anyfile, b32 adopt)
{
    AddSum r   = {};
    i64    now = os_time(q->app->os);
    iz     at  = q->items.len;
    QueueIndex x = newqindex(q);
    for (iz i = 0; i < sets.len; i++) {
        Arena    scratch = qscratch(q);
        FileSet *s       = &v->lib->sets[sets[i]];
        Game    *g       = &v->lib->games[s->game];
        i32      refused = r.toolong;
        Item     it      = planitem(&scratch, q->fs, v, sets[i], anyfile, adopt, now, &r,
                                    q->next, pathbudget(q->fs->faults));
        if (r.toolong != refused) {
            r.longest = clone(&q->mem, r.longest);  // scratch is reset each turn
        }
        if (!it.members.len) {
            continue;
        }
        Item *have = finditem(q, &x, g->id, s->key, 0);
        if (have && have->removing) {
            r.removing++;  // its partial is still being discarded
            continue;
        } else if (have) {
            if (have->paused) {
                have->paused = 0;
                have->state  = have->state==I_PAUSED ? I_QUEUED : have->state;
                q->dirty     = 1;
                r.resumed++;
            } else {
                r.queued++;
            }
            continue;
        }
        Item *done = finditem(q, &x, g->id, s->key, 1);
        if (done && sameasdone(q->fs, scratch, done, &it)) {
            r.queued++;
            continue;
        }

        if (!dropqueued(q, &x, &scratch, &it, {})) {
            r.queued++;
            continue;
        }

        it.id = q->next++;
        i32 checks = 0;
        b32 waits  = it.state == I_BLOCKED;  // fetches nothing until then
        for (iz k = 0; k < it.members.len; k++) {
            Member *m = it.members.data + k;
            m->rec.item = it.id;
            checks     += m->check;
            r.files    += !m->check && !waits;
            r.bytes    += m->check||waits ? 0 : m->rec.bytes;
        }
        r.checks  += checks;
        it.state   = it.state==I_QUEUED && checks ? I_CHECKING : it.state;
        r.blocked += it.state == I_BLOCKED;
        r.adopted += itemadopted(&it);
        r.items++;
        if (!v->scan->games[s->game].folder) {
            fsnewdir(q->fs, it.folder);
        }
        q->items = push(&q->mem, q->items, copyitem(&q->mem, it));
        indexitem(&x, &q->items[q->items.len-1], q->items.len-1, 0);
    }
    endqindex(q, &x);
    if (q->items.len>at || r.resumed) {
        if (!queuesave(q)) {
            q->items.len = at;  // never started, never saved
            q->next     -= r.items;
            r = {};
        }
    }
    return r;
}

static AddSum queueadd(QueueTask *q, View *v, Slice<i32> sets, b32 anyfile)
{
    return addsets(q, v, sets, anyfile, 0);
}

// Continue Galaxy's partials of these sets in magog: whole sets, Galaxy's
// files checked and taken over before anything is fetched.
static AddSum queueadopt(QueueTask *q, View *v, Slice<i32> sets)
{
    return addsets(q, v, sets, 1, 1);
}


// Applying outcomes

static void block(QueueTask *q, Item *it, Str why)
{
    it->state = I_BLOCKED;
    it->why   = clone(&q->mem, why.len ? why : Str{"needs you"});
}

// Galaxy is running where the item writes: look again in a while.
static void galaxyhold(QueueTask *q, Item *it, Str why)
{
    it->unheld   = it->state==I_HELD ? it->unheld : it->state;
    it->state    = I_HELD;
    it->heldtill = os_time(q->app->os) + GALAXY_POLL;
    it->why      = clone(&q->mem, why.len ? why : Str{"waiting for Galaxy to close"});
}

static void memberfail(QueueTask *q, Member *m, Str why)
{
    m->state = M_FAILED;
    m->note  = clone(&q->mem, why.len ? why : Str{"failed"});
}

// Take a job's record of a member, if it is that member's.
static void takerec(QueueTask *q, Item *it, Member *m, Str data)
{
    Arena scratch = qscratch(q);
    b32   ok      = 0;
    Rec   r       = data.len ? parserec(&scratch, data, &ok) : Rec{};
    if (ok && r.item==it->id && r.index==m->rec.index) {
        r.game = it->game;
        m->rec = copyrec(&q->mem, r);
    }
}

// The item in a job's outcome, parsed into scratch, or null.
static Item *outitem(Arena *scratch, Item *it, Str data, b32 wrapped)
{
    JsonDoc d = jsonparse(scratch, data);
    Json   *j = d.ok && wrapped ? jsonget(d.root, "item") : d.root;
    b32     ok = 0;
    if (!d.ok || j->type!=JSON_OBJECT) {
        return 0;
    }
    Item *r = alloc<Item>(scratch);
    *r = readitem(scratch, j, &ok);
    return ok && r->id==it->id && r->members.len==it->members.len ? r : 0;
}

// After a network hold begins, the members it failed may try again.
static void netreset(QueueTask *q)
{
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        b32   any = 0;
        for (iz k = 0; k < it->members.len; k++) {
            Member *m = it->members.data + k;
            if (m->netfail && m->state==M_FAILED) {
                m->state     = M_TODO;
                m->netfail   = 0;
                m->note      = {};
                m->rec.tries = 0;
                any = 1;
            }
        }
        if (any && it->state==I_FAILED) {
            it->state = I_QUEUED;
            it->why   = {};
        }
    }
}

static void fetchdone(QueueTask *q, Item *it, Member *m, JobDone *d)
{
    takerec(q, it, m, d->out.data);
    m->kept = d->out.n[2]>=0 ? d->out.n[2] : m->kept;
    if (d->out.stopped) {
        return;  // paused, removed or quitting: as it was
    }
    Str err = d->out.err;
    switch (d->out.status) {
    case OUT_DOWNLOADED:
        m->state    = M_DOWNLOADED;
        m->note     = {};
        q->netfails = 0;
        break;
    case OUT_REISSUED:
        q->netfails = 0;  // the server answered: the network works
        m->state   = M_TODO;
        m->kept    = 0;
        m->discard = 1;
        m->note    = "GOG changed this file: fetching the new one";
        break;
    case OUT_GONE:
        q->netfails = 0;
        memberfail(q, m, err);
        break;
    case OUT_HELD:
        q->netfails  = 0;  // told to wait, by the server
        it->unheld   = it->state==I_HELD ? it->unheld : it->state;
        it->state    = I_HELD;
        it->heldtill = m->rec.heldtill;
        it->why      = clone(&q->mem, err);
        break;
    case OUT_BLOCKED:
        block(q, it, err);
        break;
    case OUT_GALAXY:
        galaxyhold(q, it, err);
        break;
    case OUT_PRESENT:
        it->reconcile = 1;  // finds it placed, and checks it
        break;
    case OUT_SPACE:
        block(q, it, err.len ? err : Str{"not enough free space"});
        break;
    default:
        if (d->out.n[1]) {
            q->netfails++;
            m->netfail = 1;
        }
        memberfail(q, m, err);
        if (q->netfails >= NET_FAILS) {
            q->netuntil = os_time(q->app->os) + NET_PROBE;
            netreset(q);
        }
    }
}

static void readbackdone(QueueTask *q, Item *it, Member *m, JobDone *d)
{
    takerec(q, it, m, d->out.data);
    if (d->out.stopped) {
        return;
    }
    switch (d->out.status) {
    case OUT_STAGED:    m->state = M_STAGED; m->note = {}; break;
    case OUT_BADCHUNKS: m->state = M_TODO;   break;
    case OUT_BLOCKED:   block(q, it, d->out.err); break;
    case OUT_GALAXY:    galaxyhold(q, it, d->out.err); break;
    case OUT_PRESENT:
        it->reconcile = 1;
        break;
    default:            memberfail(q, m, d->out.err);
    }
}

static void discarddone(QueueTask *q, Item *it, Member *m, JobDone *d)
{
    takerec(q, it, m, d->out.data);
    m->discard = 0;
    m->kept    = d->out.status==OUT_DISCARDED ? 0 : m->kept;
    if (d->out.status == OUT_DISCARDED) {
        // A finished part whose files went is to fetch again
        b32 ready = m->state==M_DOWNLOADED || m->state==M_STAGED;
        m->state  = ready ? M_TODO : m->state;
    }
    if (d->out.status==OUT_DISCARDED || d->out.stopped) {
        m->discard = d->out.stopped;
        return;
    } else if (d->out.status == OUT_GALAXY) {
        m->discard = 1;
        galaxyhold(q, it, d->out.err);
        return;
    }
    // Never fetched over what was to go: it waits on the user, and a
    // retry discards first. A removal that failed is called off, but
    // what it was discarding still goes before anything is fetched.
    Str why = concat(&q->mem, "could not remove its partial: ", clone(&q->mem, d->out.err));
    m->discard   = 1;
    it->removing = 0;
    block(q, it, why);
}

static void checkdone(QueueTask *q, Item *it, JobDone *d)
{
    if (d->out.stopped) {
        return;  // checked again later
    }
    Arena scratch = qscratch(q);
    Item *got     = d->out.status==OUT_CHECKED ? outitem(&scratch, it, d->out.data, 0) : 0;
    if (!got) {
        it->state = I_FAILED;
        it->why   = clone(&q->mem, d->out.err.len ? d->out.err : Str{"the check failed"});
        return;
    }
    for (iz k = 0; k < it->members.len; k++) {
        Member *m = it->members.data + k;
        if (m->check) {
            m->check = 0;
            m->note  = {};  // "checking it" is over
            m->state = got->members[k].state;
            m->rec   = copyrec(&q->mem, got->members[k].rec);
        }
    }
    it->state = I_QUEUED;
}

static void adoptdone(QueueTask *q, Item *it, JobDone *d)
{
    if (d->out.stopped) {
        return;  // looked at again later
    } else if (d->out.status == OUT_GALAXY) {
        galaxyhold(q, it, d->out.err);
        return;
    }
    Arena scratch = qscratch(q);
    Item *got     = outitem(&scratch, it, d->out.data, 0);
    if (!got || d->out.status!=OUT_ADOPTED) {
        // Nothing taken: it stays to adopt, after the user
        Str why = d->out.err.len ? d->out.err : Str{"could not take over Galaxy's partial"};
        block(q, it, why);
        return;
    }
    for (iz k = 0; k < it->members.len; k++) {
        Member *m = it->members.data + k;
        if (m->adopt) {
            m->adopt = 0;
            m->state = got->members[k].state;
            m->kept  = got->members[k].kept;
            m->note  = clone(&q->mem, got->members[k].note);
            m->rec   = copyrec(&q->mem, got->members[k].rec);
        }
    }
    it->state = I_QUEUED;
}

static void sweepdone(QueueTask *, JobDone *);

static void finalizedone(QueueTask *q, Item *it, JobDone *d)
{
    Arena scratch = qscratch(q);
    Item *got     = outitem(&scratch, it, d->out.data, 1);
    if (got) {
        it->planned = got->planned;
    }
    if (d->out.stopped) {
        return;  // finishes from its plan next time
    }
    switch (d->out.status) {
    case OUT_GALAXY:
        galaxyhold(q, it, d->out.err);
        break;
    case OUT_DONE: {
        it->state = I_DONE;
        it->why   = {};
        for (iz k = 0; got && k < it->members.len; k++) {
            it->members[k].state = got->members[k].state;
        }
        leave(q, it);
        JsonDoc doc = jsonparse(&scratch, d->out.data);
        Json   *vs  = jsonget(doc.root, "verified");
        for (Json *e = vs->child; e; e = e->next) {
            Arena   t = scratch;
            Buf     b(&t);
            JsonOut w = {&b};
            putjson(&w, e);
            verifylog(q->app, t, finish(&b));
        }
    } break;
    case OUT_RECHECK:
        for (iz k = 0; got && k < it->members.len; k++) {
            Member *m = it->members.data + k;
            Member *g = got->members.data + k;
            if (!g->changed) {
                continue;
            }
            if (m->rec.adopted) {
                // Galaxy's, never discarded: the user decides
                block(q, it, ADOPTED_CHANGED);
                continue;
            }
            m->discard   = m->state == M_STAGED;
            m->state     = M_TODO;
            m->rec.bytes = g->rec.bytes;
            m->rec.md5   = clone(&q->mem, g->rec.md5);
            m->note      = "GOG changed this file: fetching the new one";
        }
        it->state = it->state==I_BLOCKED ? I_BLOCKED : I_QUEUED;
        break;
    case OUT_BLOCKED:
        block(q, it, d->out.err);
        break;
    case OUT_HELD:
        // The recheck could not reach GOG: finalized again after a while
        it->unheld   = it->state==I_HELD ? it->unheld : it->state;
        it->state    = I_HELD;
        it->heldtill = os_time(q->app->os) + NET_PROBE;
        it->why      = clone(&q->mem, d->out.err);
        break;
    default:
        it->state = I_FAILED;
        it->why   = clone(&q->mem, d->out.err.len ? d->out.err : Str{"placing it failed"});
    }
}

static void reconciledone(QueueTask *q, Item *it, JobDone *d)
{
    if (d->out.status == OUT_GALAXY) {
        galaxyhold(q, it, d->out.err);  // reconciled once it may write
        return;
    } else if (d->out.stopped) {
        return;  // its records untouched: reconciled next run
    } else if (d->out.status == OUT_HELD) {
        // A staged file could not be read through: reconciled later
        it->unheld   = it->state==I_HELD ? it->unheld : it->state;
        it->state    = I_HELD;
        it->heldtill = os_time(q->app->os) + NET_PROBE;
        it->why      = clone(&q->mem, d->out.err);
        return;
    }
    it->reconcile = 0;
    Arena scratch = qscratch(q);
    Item *got     = d->out.status==OUT_RECONCILED ? outitem(&scratch, it, d->out.data, 0) : 0;
    for (iz k = 0; got && k < it->members.len; k++) {
        Member *m = it->members.data + k;
        m->state  = got->members[k].state;
        m->check  = got->members[k].check;
        m->note   = m->check ? clone(&q->mem, got->members[k].note) : m->note;
        m->rec    = copyrec(&q->mem, got->members[k].rec);
        m->kept   = m->rec.part.ok ? m->kept : 0;  // as reconcile found it
    }
    it->planned |= got && got->planned;
    if (it->state==I_ACTIVE || it->state==I_STAGED || it->state==I_FINALIZING) {
        it->state = it->planned ? I_STAGED : I_QUEUED;
    }
}

static void verifydone(QueueTask *q, Verify *v, JobDone *d)
{
    v->job = 0;
    if (d->out.status != OUT_VERIFIED) {
        v->state = d->out.stopped ? V_WAITING : V_FAILED;
        v->note  = clone(&q->mem, d->out.err);
        return;
    }
    Arena   scratch = qscratch(q);
    JsonDoc doc     = jsonparse(&scratch, d->out.data);
    Str     md5     = jsonstr(jsonget(doc.root, "md5"));
    verifylog(q->app, scratch, d->out.data);
    i64 nbad = d->out.n[0];
    i64 n    = d->out.n[1];
    v->state = V_DONE;
    v->match   = md5.len && equalfold(md5, v->md5);
    v->unknown = !v->md5.len;
    if (v->unknown) {
        v->note = "GOG lists no MD5";
    } else if (v->match) {
        v->note = "matches GOG's";
    } else if (n && nbad*2<n) {
        Buf b(&q->mem);
        print(&b, "corrupt: ");
        print(&b, nbad);
        print(&b, " of ");
        print(&b, n);
        print(&b, " chunks");
        v->note = finish(&b);
    } else if (!n) {
        v->note = "differs from GOG's";  // no chunks to tell which
    } else {
        v->note = "another build than GOG's";
    }
}

static void queuedone(Task *t, JobDone *d)
{
    QueueTask *q = (QueueTask *)t;
    q->changes++;
    if (d->id == q->sweep) {
        return sweepdone(q, d);
    }
    for (iz i = 0; i < q->verifies.len; i++) {
        Verify *v = q->verifies.data + i;
        if (v->job == d->id) {
            return verifydone(q, v, d);
        }
    }
    for (iz i = 0; i < q->looks.len; i++) {
        AdoptLook *l = q->looks.data + i;
        if (l->job == d->id) {
            Arena scratch = qscratch(q);
            Item *got     = outitem(&scratch, &l->it, d->out.data, 0);
            l->job    = 0;
            l->done   = 1;
            l->status = d->out.stopped ? OUT_FAILED : d->out.status;
            l->err    = clone(&q->mem, d->out.err.len ? d->out.err :
                                       d->out.stopped ? Str{"stopped"} : Str{});
            l->it     = got ? copyitem(&q->mem, *got) : l->it;
            return;
        }
    }
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        if (it->job == d->id) {
            it->job  = 0;
            q->owed  = 1;
            switch (d->kind) {
            case JOB_CHECK:     return checkdone(q, it, d);
            case JOB_ADOPT:     return adoptdone(q, it, d);
            case JOB_FINALIZE:  return finalizedone(q, it, d);
            case JOB_RECONCILE: return reconciledone(q, it, d);
            }
            return;
        }
        for (iz k = 0; k < it->members.len; k++) {
            Member *m = it->members.data + k;
            if (m->job != d->id) {
                continue;
            }
            m->job   = 0;
            m->done  = 0;
            q->owed  = 1;
            switch (d->kind) {
            case JOB_FETCH:    return fetchdone(q, it, m, d);
            case JOB_READBACK: return readbackdone(q, it, m, d);
            case JOB_DISCARD:  return discarddone(q, it, m, d);
            }
            return;
        }
    }
}


// The pump

// What magog owns in a folder's !Temp, as foreigntemp takes it: every
// file the folder's items recorded, and the names of files their running
// jobs (and the one starting) may create before their IDs come back; or
// "*" (nothing) if too many to say.
static Str ownedin(QueueTask *q, Arena *a, Str folder, Member *starting)
{
    Buf b(a);
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        if (it->gone || !equalfold(it->folder, folder)) {
            continue;
        }
        for (iz k = 0; k < it->members.len; k++) {
            Member *m     = it->members.data + k;
            Rec    *r     = &m->rec;
            FileId ids[3] = {r->part, r->statefile, r->staged};
            if ((m->job || m==starting) && !r->adopted && !m->adopt) {
                print(&b, "n:");
                print(&b, it->slug);
                putbyte(&b, '/');
                print(&b, r->file);
                putbyte(&b, '\n');
            }
            // An adopted member's files are Galaxy's too, which it may
            // resume: while Galaxy runs, they keep the folder held
            for (i32 n = 0; n < 3 && !r->adopted && !m->adopt; n++) {
                if (ids[n].ok) {
                    alignas(16) byte mem[64];
                    Arena t = {mem, mem+countof(mem)};
                    print(&b, idstr(&t, ids[n]));
                    putbyte(&b, '\n');
                }
            }
        }
    }
    Str r = finish(&b);
    return r.len > JOB_BYTES/2 ? Str{"*"} : r;
}

// Start a job for an item, or one member of it. 0 if the pool is full.
static u64 qstart(QueueTask *q, Item *it, Member *m, i32 kind, i64 n0)
{
    if (q->sweep && equalfold(q->sweepfolder, it->folder)) {
        return 0;  // after the sweep: it may remove an empty !Temp
    } else if (poolfull(q->e, poolof(kind))) {
        return 0;  // before the work below, which a full pool would waste
    } else if (kind==JOB_FINALIZE && q->owed) {
        // Once its plan is saved, reconcile takes the members' states
        // from queue.json: they must be the ones the plan was made from
        queuesave(q);
    }
    Arena   scratch = qscratch(q);
    JobSpec s       = {};
    s.kind = kind;
    s.fs   = q->fs;
    s.n[0] = n0;
    if (m) {
        s.s[0] = it->folder;
        s.s[1] = it->slug;
    }
    s.s[2] = ownedin(q, &scratch, it->folder, m);
    s.ref = newblob(q->app, m ? renderrec(&scratch, &m->rec) : renderitem(&scratch, it, 1));
    if (!s.ref) {
        return 0;
    }
    u64 id = enqueue(q->e, &q->t, poolof(kind), s);
    release(s.ref);
    if (m) {
        m->job     = id;
        m->jobkind = kind;
    } else {
        it->job     = id;
        it->jobkind = kind;
    }
    return id;
}

// Whether another unfinished item writes into this one's folder.
static b32 shared(QueueTask *q, Item *it)
{
    for (iz i = 0; i < q->items.len; i++) {
        Item *o = q->items.data + i;
        if (o!=it && !o->gone && o->state!=I_DONE && equalfold(o->folder, it->folder)) {
            return 1;
        }
    }
    return 0;
}

static b32 memberjobs(Item *it)
{
    for (iz k = 0; k < it->members.len; k++) {
        if (it->members[k].job) return 1;
    }
    return 0;
}

// Sweep one game folder's due leftovers, once no job is at work there:
// a fetch might be between making !Temp/<slug> and filling it.
static void sweepstart(QueueTask *q, i64 now)
{
    if (q->sweep || q->quitting) {
        return;
    }
    for (iz i = 0; i < q->leftover.len; i++) {
        Leftover *l = q->leftover.data + i;
        if (!l->due || now<l->heldtill) {
            continue;
        }
        b32 busy = 0;
        for (iz n = 0; !busy && n < q->items.len; n++) {
            Item *it = q->items.data + n;
            busy = !it->gone && equalfold(it->folder, l->folder) &&
                   (it->job || memberjobs(it));
        }
        if (busy) {
            continue;
        }
        // The three strings share one job's bytes: the list gets the rest
        Arena scratch = qscratch(q);
        Str   owned   = ownedin(q, &scratch, l->folder, 0);
        iz    room    = JOB_BYTES - owned.len - l->folder.len - 1;
        room = room<JOB_BYTES/2 ? room : JOB_BYTES/2;
        Buf   b(&scratch);
        for (iz k = 0; k < q->leftover.len; k++) {
            Leftover *o = q->leftover.data + k;
            if (o->due && now>=o->heldtill && equalfold(o->folder, l->folder) &&
                    b.len+o->dir.len+34 < room) {
                alignas(16) byte mem[64];
                Arena ia = {mem, mem+countof(mem)};
                print(&b, o->id.ok ? idstr(&ia, o->id) : Str{});
                putbyte(&b, '\t');
                print(&b, o->dir);
                putbyte(&b, '\n');
            }
        }
        if (!b.len) {
            continue;  // none fits: never an empty sweep, again and again
        }
        JobSpec s = {};
        s.kind = JOB_SWEEP;
        s.fs   = q->fs;
        s.s[0] = finish(&b);
        s.s[1] = l->folder;
        s.s[2] = owned;
        u64 id = enqueue(q->e, &q->t, poolof(JOB_SWEEP), s);
        if (!id) {
            return;
        }
        Str listed = s.s[0];
        for (iz k = 0; k < q->leftover.len; k++) {
            Leftover *o = q->leftover.data + k;
            Str       c = listed;
            b32       in = 0;
            while (c.len && !in) {
                Cut e = cut(c, '\n');
                in |= cut(e.head, '\t').tail == o->dir;  // id, tab, dir
                c   = e.tail;
            }
            o->sweeping = in;
            o->due      = o->due && !in;
        }
        q->sweep       = id;
        q->sweepfolder = clone(&q->mem, l->folder);
        return;
    }
}

// What a sweep left: folders still there stay leftovers, not due until
// another item leaves their game folder, while one may yet empty them;
// with none, they are someone else's now. Held by Galaxy, that folder's
// wait a while, and other folders are swept meanwhile; stopped
// (quitting), they stay due; refused (read-only, not
// allowed), they wait for the next item to leave that folder, so other
// folders are swept meanwhile.
static void sweepdone(QueueTask *q, JobDone *d)
{
    i64 now  = os_time(q->app->os);
    q->sweep = 0;
    b32   ok      = d->out.ok && !d->out.stopped;
    b32   held    = !ok && (d->out.stopped || d->out.n[0]);
    Str   left    = d->out.data;
    iz    n       = 0;
    b32   active  = 0;
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        active |= !it->gone && it->state!=I_DONE && equalfold(it->folder, q->sweepfolder);
    }
    b32 more = 0;  // due ones that didn't fit in this sweep
    for (iz i = 0; i < q->leftover.len; i++) {
        Leftover *o = q->leftover.data + i;
        more |= !o->sweeping && o->due && now>=o->heldtill &&
                equalfold(o->folder, q->sweepfolder);
    }
    for (iz i = 0; i < q->leftover.len; i++) {
        Leftover l = q->leftover[i];
        if (l.sweeping) {
            b32 there = !ok;
            for (Str c = left; c.len && !there;) {
                Cut e = cut(c, '\n');
                there |= e.head == l.dir;
                c      = e.tail;
            }
            l.due      = (l.due && ok) || held || more;
            l.sweeping = 0;
            l.heldtill = 0;
            if (!there || (ok && !active && !more)) {
                continue;  // removed, already gone, or never to be emptied
            }
        }
        q->leftover.data[n++] = l;
    }
    q->leftover.len = n;
    for (iz i = 0; held && !d->out.stopped && i < n; i++) {
        Leftover *l = q->leftover.data + i;
        if (equalfold(l->folder, q->sweepfolder)) {
            l->heldtill = now + SWEEP_WAIT;  // all of it
        }
    }
    q->sweepfolder  = {};
    q->owed         = 1;
}

// Removing: wait for its jobs, discard its files, then drop it.
static void feedremove(QueueTask *q, Item *it)
{
    if (it->job || memberjobs(it)) {
        return;
    } else if (it->reconcile) {
        // Its records are from queue.json: check them on disk first
        qstart(q, it, 0, JOB_RECONCILE, 0);
        return;
    } else if (it->planned && it->state!=I_BLOCKED && it->state!=I_FAILED) {
        it->removing = 0;  // the disk says its plan began: finish it
        it->why      = "its placing had begun, so it finishes instead";
        q->changes++;
        q->dirty = 1;
        return;
    }
    // The folders it made stay (a discard keeps them) for a sweep, once
    // nothing else is at work in its game folder
    b32 left = 0;
    for (iz k = 0; k < it->members.len; k++) {
        Member *m = it->members.data + k;
        Rec    *r = &m->rec;
        b32 own = m->state!=M_KEEP && m->state!=M_PLACED &&
                  (r->part.ok || r->statefile.ok || r->staged.ok);
        if (own && r->adopted) {
            // Galaxy's: left for it to finish, with a valid .state
            r->part = r->statefile = r->staged = {};
            r->dirs = {};
        } else if (own) {
            left = 1;
            m->discard = 1;
            if (!qstart(q, it, m, JOB_DISCARD, 1)) {
                return;
            }
        }
    }
    if (!left) {
        leave(q, it);
        it->gone = 1;
        q->dirty = 1;
        q->removed++;
        q->changes++;
    }
}

// What an item's state is now, from its members, when nothing else
// (blocked, failed, held, paused, done) decides it.
static void settle(QueueTask *q, Item *it)
{
    if (it->state==I_DONE || it->state==I_BLOCKED || it->state==I_HELD) {
        return;
    }
    if (q->paused || it->paused) {
        it->state = it->job||memberjobs(it) ? it->state : I_PAUSED;
        return;
    }
    i32 nfail = 0, nready = 0;
    for (iz k = 0; k < it->members.len; k++) {
        i32 s = it->members[k].state;
        nfail  += s == M_FAILED;
        nready += s==M_STAGED || s==M_KEEP || s==M_PLACED;
    }
    if (it->job) {
        it->state = it->jobkind==JOB_CHECK || it->jobkind==JOB_ADOPT ? I_CHECKING :
                    it->jobkind==JOB_FINALIZE ? I_FINALIZING : it->state;
    } else if (memberjobs(it)) {
        it->state = I_ACTIVE;
    } else if (nfail) {
        it->state = I_FAILED;
        if (!it->why.len) {
            Buf b(&q->mem);
            print(&b, (i64)nfail);
            print(&b, " of ");
            print(&b, (i64)it->members.len);
            print(&b, it->members.len==1 ? Str{" file failed"} : Str{" parts failed"});
            it->why = finish(&b);
        }
    } else if (nready == it->members.len) {
        it->state = I_STAGED;
    } else if (it->state != I_CHECKING && it->state != I_FAILED) {
        it->state = I_QUEUED;
    }
}

static i32 running(QueueTask *q, i32 kind)
{
    i32 n = 0;
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        for (iz k = 0; k < it->members.len; k++) {
            n += it->members[k].job && it->members[k].jobkind==kind;
        }
    }
    return n;
}

// Start what can start, drop removed items, and save if anything
// changed. Never from inside an outcome.
static void queuefeed(QueueTask *q)
{
    if (q->quitting) {
        return;
    }
    i64 now = os_time(q->app->os);

    iz n = 0;
    for (iz i = 0; i < q->items.len; i++) {
        if (!q->items[i].gone) {
            q->items.data[n++] = q->items[i];
        }
    }
    q->items.len = n;
    if (q->dirty || (q->owed && now-q->savedat>=QUEUE_SAVE)) {
        queuesave(q);  // outcomes' changes at most every QUEUE_SAVE:
    }                  //   sidecars and reconcile cover a crash between
    compact(q);

    i32 limit = q->xferlimit<1 ? 1 : q->xferlimit>XFER_MAX ? XFER_MAX : q->xferlimit;
    if (q->netfails >= NET_FAILS) {
        limit = now<q->netuntil ? 0 : 1;  // one probe at a time
    }
    i32 fetching = running(q, JOB_FETCH);

    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        if (it->state==I_HELD && now<it->heldtill) {
            continue;  // removing too: waits for Galaxy likewise
        } else if (it->removing) {
            if (it->state == I_HELD) {
                // A hold isn't a state removal decides on: a blocked or
                // failed item is still discarded, never finished
                it->state = it->unheld;
            }
            feedremove(q, it);
            continue;
        } else if (it->job || it->state==I_DONE || it->state==I_FAILED ||
                   it->state==I_BLOCKED) {
            continue;
        } else if (it->state == I_HELD) {
            it->state = I_QUEUED;
            it->why   = {};
        }
        if (it->reconcile) {
            if (!memberjobs(it)) {
                qstart(q, it, 0, JOB_RECONCILE, 0);  // after its parts stop
            }
            continue;
        } else if (q->paused || it->paused) {
            settle(q, it);
            continue;
        }

        b32 check = 0, fail = 0, adopt = 0;
        for (iz k = 0; k < it->members.len; k++) {
            check |= it->members[k].check;
            adopt |= it->members[k].adopt;
            fail  |= it->members[k].state == M_FAILED;
        }
        if (adopt) {
            if (!memberjobs(it)) {
                qstart(q, it, 0, JOB_ADOPT, 0);
            }
            settle(q, it);
            continue;
        } else if (check) {
            if (!memberjobs(it)) {
                qstart(q, it, 0, JOB_CHECK, 0);
            }
            settle(q, it);
            continue;
        }
        for (iz k = 0; !fail && k < it->members.len; k++) {
            Member *m = it->members.data + k;
            if (m->job) {
                continue;
            } else if (m->discard) {
                qstart(q, it, m, JOB_DISCARD, 1);
            } else if (m->state==M_TODO && fetching<limit) {
                fetching += qstart(q, it, m, JOB_FETCH, 0) != 0;
            } else if (m->state == M_DOWNLOADED) {
                qstart(q, it, m, JOB_READBACK, 0);
            }
        }
        settle(q, it);
        if (it->state == I_STAGED) {
            qstart(q, it, 0, JOB_FINALIZE, 0);  // its folders: leave()
            settle(q, it);
        }
    }

    sweepstart(q, now);

    b32 awake = q->t.pending > 0;
    if (awake != q->awake) {
        os_keepawake(q->app->os, awake);
        q->awake = awake;
    }
}

// Bytes still to download in the items that will fetch without help:
// a fetch in flight counts what it hasn't got, a waiting member what
// its partial lacks. A finished file being read back, and anything
// paused, failed, blocked or held, counts nothing.
static i64 bytesleft(Slice<Item> items)
{
    i64 left = 0;
    for (iz i = 0; i < items.len; i++) {
        Item *it   = items.data + i;
        b32   runs = it->state==I_QUEUED || it->state==I_CHECKING ||
                     it->state==I_ACTIVE;
        if (it->gone || it->removing || it->paused) continue;
        for (iz k = 0; k < it->members.len; k++) {
            Member *m = it->members.data + k;
            if (m->job && m->jobkind==JOB_FETCH) {
                left += m->rec.bytes - m->done;
            } else if (runs && m->state==M_TODO) {
                left += m->rec.bytes - m->kept;
            }
        }
    }
    return left;
}

// When something held may start again (ms), or 0 if nothing waits.
// When queue.json is due to be saved for outcomes' changes (ms), or 0.
static i64 queuesaveat(QueueTask *q)
{
    return q->owed ? q->savedat+QUEUE_SAVE : 0;
}

static i64 queuewake(QueueTask *q, b32 sweeps)
{
    // A held removal goes on while paused, as held sweeps do
    i64 r = 0;
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        b32   go = it->removing || (!q->paused && !it->paused);
        if (it->state==I_HELD && go && (!r || it->heldtill<r)) {
            r = it->heldtill;
        }
    }
    // The network hold, until it can start a probe: not while one runs
    b32 probe = q->netuntil>os_time(q->app->os) || !running(q, JOB_FETCH);
    if (!q->paused && q->netfails>=NET_FAILS && probe) {
        b32 todo = 0;
        for (iz i = 0; i < q->items.len; i++) {
            Item *it = q->items.data + i;
            for (iz k = 0; k < it->members.len; k++) {
                todo |= it->members[k].state==M_TODO && it->state==I_QUEUED;
            }
        }
        if (todo && (!r || q->netuntil<r)) {
            r = q->netuntil;
        }
    }
    for (iz i = 0; sweeps && !q->sweep && i < q->leftover.len; i++) {
        Leftover *l = q->leftover.data + i;
        if (l->due && l->heldtill>os_time(q->app->os)) {
            // A sweep Galaxy held, which runs even while paused
            r = !r || l->heldtill<r ? l->heldtill : r;
        }
    }
    return r;
}

// Copy running jobs' progress from the workers' slots.
static void queueshown(QueueTask *q)
{
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        for (iz k = 0; k < it->members.len; k++) {
            Member  *m = it->members.data + k;
            Progress p = slotof(q->e, poolof(m->jobkind), m->job);
            if (p.ok) {
                m->done  = p.done;
                m->total = p.total;
            }
        }
    }
    for (iz i = 0; i < q->verifies.len; i++) {
        Verify  *v = q->verifies.data + i;
        Progress p = slotof(q->e, POOL_BULK, v->job);
        if (p.ok) {
            v->done  = p.done;
            v->total = p.total;
        }
    }
}


// What the user does

static Item *itembyid(QueueTask *q, i64 id)
{
    for (iz i = 0; i < q->items.len; i++) {
        if (q->items[i].id==id && !q->items[i].gone) {
            return q->items.data + i;
        }
    }
    return 0;
}

// Stop an item's downloads and reads, keeping everything. Finalizing
// and reconciling finish on their own.
static void stopitem(QueueTask *q, Item *it, i32 why)
{
    if (it->job && it->jobkind==JOB_CHECK) {
        stopjob(q->e, it->job, why);
    }
    for (iz k = 0; k < it->members.len; k++) {
        Member *m = it->members.data + k;
        if (m->job && (m->jobkind==JOB_FETCH || m->jobkind==JOB_READBACK)) {
            stopjob(q->e, m->job, why);
        }
    }
}

static void queuepause(QueueTask *q, b32 on)
{
    q->paused = on;
    q->dirty  = 1;
    q->changes++;
    for (iz i = 0; on && i < q->items.len; i++) {
        stopitem(q, q->items.data + i, STOP_PAUSE);
    }
    q->netfails = on ? q->netfails : 0;  // resumed: try the network now
    for (iz i = 0; !on && i < q->items.len; i++) {
        Item *it = q->items.data + i;
        if (it->state==I_PAUSED && !it->paused) {
            it->state = I_QUEUED;
        }
    }
}

static b32 queueitempause(QueueTask *q, i64 id, b32 on)
{
    Item *it = itembyid(q, id);
    if (!it || it->state==I_DONE) {
        return 0;
    }
    it->paused = on;
    q->dirty   = 1;
    q->changes++;
    if (on) {
        stopitem(q, it, STOP_PAUSE);
    } else if (it->state == I_PAUSED) {
        it->state = I_QUEUED;
    }
    return 1;
}

// Remove an item, discarding its partials. Null, or why it can't be.
static Str queueremove(QueueTask *q, i64 id)
{
    Item *it = itembyid(q, id);
    if (!it) {
        return "no such item";
    } else if (it->job && it->jobkind==JOB_FINALIZE) {
        return "it is being placed in its folder";
    } else if (it->planned && it->state!=I_DONE && it->state!=I_BLOCKED &&
               it->state!=I_FAILED) {
        return "it is being placed in its folder";
    } else if (it->state == I_DONE) {
        it->gone = 1;
        q->dirty = 1;
        return {};
    }
    it->removing = 1;
    q->changes++;
    q->dirty = 1;  // a quit before it ends still removes it
    stopitem(q, it, STOP_USER);
    // Items that left files to it would otherwise finish without them
    for (iz i = 0; i < q->items.len; i++) {
        Item *o = q->items.data + i;
        for (iz s = 0; s < o->shares.len; s++) {
            if (o->shares[s]==id && !o->gone && !o->removing && o->state!=I_DONE) {
                Arena t = qscratch(q);
                Buf   b(&t);
                print(&b, "item ");
                print(&b, id);
                print(&b, " was fetching some of its files and was removed:"
                          " remove this and add it again");
                stopitem(q, o, STOP_USER);  // its outcome leaves it blocked
                block(q, o, finish(&b));
                break;
            }
        }
    }
    return {};
}

static b32 queueretry(QueueTask *q, i64 id)
{
    Item *it = itembyid(q, id);
    if (!it || (it->state!=I_FAILED && it->state!=I_BLOCKED && it->state!=I_HELD)) {
        return 0;
    }
    for (iz k = 0; k < it->members.len; k++) {
        Member *m = it->members.data + k;
        if (m->state == M_FAILED) {
            m->state      = M_TODO;
            m->rec.tries  = 0;
            m->rec.rounds = 0;
        }
        m->note    = {};
        m->netfail = 0;
    }
    it->state    = it->planned ? I_STAGED : I_QUEUED;
    it->why      = {};
    it->heldtill = 0;
    q->netfails  = 0;  // the user's word over the network hold
    q->dirty     = 1;
    q->changes++;
    return 1;
}

static i32 queuecleardone(QueueTask *q)
{
    i32 n = 0;
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        if (it->state==I_DONE && !it->gone) {
            it->gone = 1;
            n++;
        }
    }
    q->dirty |= n > 0;
    return n;
}

// Look at Galaxy's partials of these sets, changing nothing: each look
// ends in q->looks. 0 if none could start.
static i32 queueadoptlook(QueueTask *q, View *v, Slice<i32> sets)
{
    for (iz i = 0; i < q->looks.len; i++) {
        if (q->looks[i].job) {
            stopjob(q->e, q->looks[i].job, STOP_USER);
        }
    }
    q->looks = {};
    i32 n    = 0;
    i64 now  = os_time(q->app->os);
    for (iz i = 0; i < sets.len; i++) {
        Arena  scratch = qscratch(q);
        AddSum sum     = {};
        Item   it      = planitem(&scratch, q->fs, v, sets[i], 1, 1, now, &sum, q->next,
                                  pathbudget(q->fs->faults));
        if (!it.members.len) {
            continue;
        }
        JobSpec s = {};
        s.kind = JOB_ADOPT;
        s.fs   = q->fs;
        s.n[0] = 1;
        s.ref  = newblob(q->app, renderitem(&scratch, &it, 1));
        if (!s.ref) {
            continue;
        }
        AdoptLook l = {};
        l.set = sets[i];
        l.it  = copyitem(&q->mem, it);
        l.job = enqueue(q->e, &q->t, POOL_BULK, s);
        release(s.ref);
        if (l.job) {
            q->looks = push(&q->mem, q->looks, l);
            n++;
        }
    }
    q->changes++;
    return n;
}

// Whether every look has ended.
static b32 looksdone(QueueTask *q)
{
    for (iz i = 0; i < q->looks.len; i++) {
        if (!q->looks[i].done) return 0;
    }
    return 1;
}

// Verify a file in place against GOG's MD5. 0 if BULK is full.
static b32 queueverify(QueueTask *q, Str path, Str md5, Str title)
{
    JobSpec s = {};
    s.kind = JOB_VERIFY;
    s.fs   = q->fs;
    s.s[0] = path;
    s.s[1] = md5;
    u64 id = enqueue(q->e, &q->t, POOL_BULK, s);
    if (!id) {
        return 0;
    }
    Verify v = {};
    v.path  = clone(&q->mem, path);
    v.md5   = clone(&q->mem, md5);
    v.title = clone(&q->mem, title);
    v.job   = id;
    v.state = V_RUNNING;
    q->verifies = push(&q->mem, q->verifies, v);
    q->changes++;
    return 1;
}

static QueueTask *newqueue(App *app, Engine *e, Fs *fs, Arena *perm)
{
    QueueTask *q = alloc<QueueTask>(perm);
    q->app       = app;
    q->e         = e;
    q->fs        = fs;
    q->xferlimit = 3;
    q->next      = 1;
    q->memr      = reserve(app, reservesize(QUEUE_RESERVE));
    q->tmpr      = reserve(app, reservesize(QUEUE_RESERVE));
    if (!q->memr || !q->tmpr || !addtask(e, &q->t, queuedone)) {
        unreserve(app, q->memr);
        unreserve(app, q->tmpr);
        return 0;
    }
    q->mem = newarena(q->memr);
    return q;
}

// After the engine quit, with every outcome applied: save, and let go.
static b32 endqueue(QueueTask *q)
{
    b32 ok = !(q->dirty || q->owed) || queuesave(q);
    if (q->awake) {
        os_keepawake(q->app->os, 0);
        q->awake = 0;
    }
    endtask(&q->t);
    unreserve(q->app, q->memr);
    unreserve(q->app, q->tmpr);
    q->memr = q->tmpr = 0;
    return ok;
}


// Allowing changes to a library folder

static Str normroot(Arena *a, Str dir)
{
    dir = clone(a, dir);
    for (iz i = 0; i < dir.len; i++) {
        dir[i] = dir[i]=='\\' ? '/' : dir[i];
    }
    return scanroot(a, dir);
}

struct AllowCheck {
    FileId rootid;
    Str    why;        // why changes can't be allowed, or null
    i32    dirs;       // subfolders
    i32    games;      // of them, games in the library
    b32    driveroot;
    b32    doubtful;   // few games, or a whole drive: maybe the wrong one
};

// Whether changes to a library folder may be allowed. The library, if
// any, tells how many of its subfolders are games.
static AllowCheck allowcheck(App *app, Arena scratch, LibConfig *lc, Library *lib)
{
    AllowCheck r     = {};
    LibConfig  probe = *lc;
    probe.rootid   = os_fileid(app->os, scratch, lc->root);
    probe.writable = probe.rootid.ok;
    Fs *fs = libfs(app, &scratch, &probe);
    r.rootid = probe.rootid;
    r.why    = !probe.rootid.ok ? Str("it doesn't exist")
             : !fs->writable    ? fs->why
             : !os_volumeok(app->os, scratch, fs->root)
             ? Str("its volume has no hard links or file IDs")
             : Str{};
    for (Dirent *e = os_list(app->os, &scratch, fs->root); e; e = e->next) {
        if (!e->isdir || e->name=="!Temp") continue;
        r.dirs++;
        r.games += lib && upsert(&lib->byslug, foldcase(&scratch, e->name), 0);
    }
    r.driveroot = (fs->root.len==3 && fs->root[1]==':') || fs->root=="/";
    r.doubtful  = r.driveroot || r.games*2<r.dirs;
    return r;
}


// What the view needs to know of the queue, Ignore and Verify

// The identities of files magog owns in !Temp, as Marks.owned takes
// them: what items recorded, and what running downloads created but
// will report only when they end. Done items count too, since a scan
// from before they were placed still finds their files in !Temp, and
// an identity isn't reused while the placed file keeps it.
// Whether the queue holds an unfinished item of a game (by its GOG id):
// queued, running, paused, failed or blocked all count.
static b32 queuegamebusy(QueueTask *q, i64 game)
{
    for (iz i = 0; q && i < q->items.len; i++) {
        Item *it = q->items.data + i;
        if (!it->gone && it->state!=I_DONE && it->game==game) {
            return 1;
        }
    }
    return 0;
}

static Map<b32> *queuemarks(QueueTask *q, Arena *perm)
{
    Map<b32> *r = 0;
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        if (it->gone) {
            continue;
        }
        for (iz k = 0; k < it->members.len; k++) {
            Member  *m      = it->members.data + k;
            Rec     *rec    = &m->rec;
            Progress p      = {};
            if (m->job && m->jobkind==JOB_FETCH) {
                p = slotof(q->e, POOL_XFER, m->job);
            }
            FileId   ids[3] = {rec->part, rec->staged, p.file};
            for (i32 n = 0; n < 3; n++) {
                if (ids[n].ok) {
                    *upsert(&r, idstr(perm, ids[n]), perm) = 1;
                }
            }
        }
    }
    return r;
}

static Map<b32> *ignoremarks(Config *c, Arena *perm)
{
    Map<b32> *r = 0;
    for (iz i = 0; i < c->ignore.len; i++) {
        *upsert(&r, c->ignore[i], perm) = 1;
    }
    return r;
}

// verify.log as read so far: every file's latest Verify. Zero is empty.
// The log only grows, so a reader keeps this and reads only what was
// appended since (readverified).
struct VerifyLog {
    Map<Verified> *map;
    FileId         id;       // the file read, to notice a replacement
    i64            offset;   // bytes read: whole lines only
    i64            lines;    // lines read
    i64            dropped;  //   of which superseded or unreadable
};

enum : iz {
    VERIFY_PIECE = (iz)4 << 20,  // verify.log read at a time
    VERIFY_ROOM  = (iz)5 << 20,  // scratch readverified needs
};

// Bring v up to date with what verify.log gained since. Only new keys
// and their MD5s go in perm, about 300 bytes per file, and the rest in
// scratch, which needs VERIFY_ROOM. Returns 0, having read nothing, if
// the log is no longer the one v describes (replaced, or shorter): then
// read again from a zero VerifyLog in an emptied arena.
static b32 readverified(App *app, Arena *perm, Arena scratch, VerifyLog *v)
{
    Os    *os   = app->os;
    Str    path = concat(&scratch, app->datadir, "/verify.log");
    FileId id   = os_fileid(os, scratch, path);
    if (!id.ok) {
        return !v->offset;  // missing: nothing logged yet, or removed
    } else if (v->offset && (!sameid(id, v->id) || id.size<v->offset)) {
        return 0;
    }
    v->id = id;
    while (v->offset < id.size) {
        Arena t     = scratch;
        Str   piece = os_readat(os, &t, path, v->offset, VERIFY_PIECE);
        if (!piece.len) {
            break;  // unreadable: try again at the next update
        }
        iz used = piece.len;
        for (; used>0 && piece[used-1]!='\n'; used--) {}
        if (!used) {
            if (piece.len < VERIFY_PIECE) {
                break;  // a line still being written
            }
            used = piece.len;  // one absurdly long line: skipped
        }
        i64 base = v->offset;
        v->offset += used;
        for (Str rest = takehead(piece, used); rest.len;) {
            Cut c = cut(rest, '\n');
            rest  = c.tail;
            v->lines++;
            v->dropped++;  // until it proves to be a new file's
            Arena lt = t;
            if (!fits(&lt, 64*c.head.len + ((iz)1<<13))) {  // its Json nodes
                continue;
            }
            JsonDoc d = jsonparse(&lt, c.head);
            if (!d.ok || d.root->type!=JSON_OBJECT) {
                continue;
            }
            Str root  = jsonstr(jsonget(d.root, "root"));
            Str rel   = jsonstr(jsonget(d.root, "path"));
            Str md5   = jsonstr(jsonget(d.root, "md5"));
            i64 size  = jsonint(jsonget(d.root, "size"), -1);
            i64 mtime = jsonint(jsonget(d.root, "mtime"), 0);
            if (!root.len || !rel.len || md5.len!=32 || size<0) {
                continue;
            }
            Str       key = verifykey(&lt, root, rel, size, mtime);
            Verified *f   = upsert(&v->map, key, 0);
            if (!f) {
                f      = upsert(&v->map, clone(perm, key), perm);
                f->md5 = clone(perm, md5);  // decoded in scratch if escaped
                v->dropped--;
            } else {
                copybytes(f->md5.data, md5.data, 32);
            }
            f->t  = jsonint(jsonget(d.root, "t"), 0);
            f->at = base + (c.head.data - piece.data);
        }
    }
    // Replaced while read (compactverified, in another process): pieces
    // of two files may have been read, so read the new one from the start
    if (!sameid(os_fileid(os, scratch, path), id)) {
        return 0;
    }
    return 1;
}

enum : iz {
    COMPACT_MIN = 1000,  // superseded or unreadable lines worth a rewrite
};

// Each record's start, set as a bit per byte of the log.
static void markkept(Map<Verified> *m, u8 *bits)
{
    if (m) {
        bits[m->val.at>>3] |= (u8)(1 << (m->val.at&7));
        for (i32 i = 0; i < 4; i++) {
            markkept(m->child[i], bits);
        }
    }
}

// Where an old record start moved: the pairs are in order of old.
static i64 movedto(Slice<i64> olds, Slice<i64> news, i64 at)
{
    iz lo = 0;
    iz hi = olds.len;
    while (hi-lo > 1) {
        iz mid = lo + (hi-lo)/2;
        if (olds[mid] <= at) lo = mid; else hi = mid;
    }
    return news[lo];
}

static void moverecords(Map<Verified> *m, Slice<i64> olds, Slice<i64> news)
{
    if (m) {
        m->val.at = movedto(olds, news, m->val.at);
        for (i32 i = 0; i < 4; i++) {
            moverecords(m->child[i], olds, news);
        }
    }
}

// Rewrite verify.log with only each file's latest record, in log order,
// when at least half its lines, and COMPACT_MIN, are superseded or
// unreadable. v must be up to date (readverified), which counted them,
// so a log left as it is costs no read. The records kept are copied as
// they are, and v stays up to date with the new log. Only for the holder
// of engine.lock, the only writer, before it appends: the log is replaced
// atomically, so readers see the old file or the new. Returns the lines
// dropped, 0 if left as it was, or -1 if the rewrite failed.
static iz compactverified(App *app, VerifyLog *v)
{
    if (v->dropped<COMPACT_MIN || v->dropped*2<v->lines) {
        return 0;
    }
    Os     *os = app->os;
    Region *r  = reserve(app, reservesize((iz)1<<30));
    if (!r) {
        return -1;
    }
    Arena a    = newarena(r);
    Str   path = concat(&a, app->datadir, "/verify.log");
    Str   src  = os_read(os, &a, path, r->cap/4);
    iz    n    = -1;
    if (src.data && src.len>=v->offset && sameid(os_fileid(os, a, path), v->id)) {
        u8 *bits = alloc<u8>(&a, (iz)(v->offset/8 + 1));
        markkept(v->map, bits);

        Slice<i64> olds = {alloc<i64>(&a, (iz)v->lines), 0, (iz)v->lines};
        Slice<i64> news = {alloc<i64>(&a, (iz)v->lines), 0, (iz)v->lines};
        Buf out(&a, src.len);
        Str read = takehead(src, (iz)v->offset);
        for (Str rest = read; rest.len;) {
            Cut c  = cut(rest, '\n');
            rest   = c.tail;
            i64 at = c.head.data - read.data;
            if (bits[at>>3] & (1 << (at&7))) {
                olds.data[olds.len++] = at;
                news.data[news.len++] = out.len;
                print(&out, c.head);
                putbyte(&out, '\n');
            }
        }
        i64 kept = out.len;
        print(&out, cuthead(src, (iz)v->offset));  // a line being written
        if (verifyrewrite(app, a, finish(&out))) {
            moverecords(v->map, olds, news);
            n          = (iz)v->dropped;
            v->id      = os_fileid(os, a, path);
            v->offset  = kept;
            v->lines  -= v->dropped;
            v->dropped = 0;
        }
    }
    unreserve(app, r);
    return n;
}

// Every file's latest Verify, from verify.log, read whole.
static Map<Verified> *loadverified(App *app, Arena *perm)
{
    VerifyLog v       = {};
    Arena     scratch = carve(perm, VERIFY_ROOM);
    readverified(app, perm, scratch, &v);
    return v.map;
}
