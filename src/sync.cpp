// magog sync on the engine: the listing, every game's details, the file
// names, and the icons, as a task the coordinator advances one outcome
// at a time
//
// Stages, each waiting for every job before it:
//  1. NET: listing page 1, then the rest, and the owned product ids;
//     DISK: the one-time XML import.
//  2. AUX: the listed games from the cache, pending.json and owned.json.
//     GOG's "updated" flags become marks, saved (AUX) before anything
//     else.
//  3. NET: the game each product owned since the last sync requires,
//     unless it is a listed game itself: a DLC just bought or given.
//  4. NET: each game's details, refetched for a marked game or one with
//     such a DLC.
//  5. AUX: the library from the cache, with each record's time.
//  6. NET: resolve every wanted file without a record, plus every file
//     of a marked game and the oldest thirtieth of the rest (a rolling
//     refresh), or everything with -f.
//  7. NET: the icon list, for games without one, or all once a day.
//  8. AUX: save the marks, icons and owned products.
// A mark is cleared only once its game's details were refetched and its
// files resolved again, so a flag GOG drops early loses nothing. Neither
// the listing nor a game's "updated" flag tells of a new DLC, so a new
// product counts as known only once its game's details were refetched.
// Output
// goes to err in the order the CLI always printed it, whatever order the
// jobs finish in.
//
// This is free and unencumbered software released into the public domain.

enum : i32 {
    SYNC_LISTING,
    SYNC_LISTED,
    SYNC_MARKS,
    SYNC_PARENTS,
    SYNC_DETAILS,
    SYNC_BUILT,
    SYNC_RESOLVE,
    SYNC_ICONS,
    SYNC_SAVE,
    SYNC_DONE,
};

enum : i32 {
    ICON_BATCH = 50,  // products per request
    REFRESH    = 30,  // a sync refreshes one in this many records
};

// GOG flagged a game as updated (seen, when the listing saying so was
// sent); it is marked until its files are resolved again after that.
struct Mark {
    i64 seen;
    i64 cleared;
};

// A product owned since the last sync, and the listed games it requires
struct NewOwned {
    i64        id;
    b32        done;     // its lookup answered
    Slice<iz>  games;    // by place in the listing
};

struct SyncJob {
    i32 file;     // in the library
    b32 force;
    b32 keep;     // a cached record stands if this fails
    b32 nameonly; // an unwanted file, for the name index
    b32 ok;
    b32 gone;     // GOG has no file to name: settled, not failed
    Str err;
};

struct SyncTask {
    Task       t;
    App       *app;
    Arena     *perm;
    Out       *err;
    Filter    *filter;
    i64        maxage;
    b32        force;
    b32        stop;      // interrupted: what is still out ends it quietly
    b32        names;     // name every file, for the name index
    i32        stage;
    i32        status;    // the exit status, once finished
    iz         failed;

    i64        pages;     // known from page 1
    i64        nextpage;
    Str       *pageerr;   // by page, from 1
    Str        page1err;
    b32        pagefail;

    Snapshot  *listed;
    Snapshot  *built;
    Str        builderr;

    Map<Mark> *marks;     // by product id
    b32       *marked;    // by game
    Map<b32>  *refetch;   // game ids (idkey) to refetch and resolve
                          //   again as if marked: the trash check's
    iz         nrefetch;  //   how many: each must be in the listing
    b32        refetchok; // each of those was, every file resolved
    Map<b32>  *refetched; // of those, each checked: details and names
    Map<Str>  *refetchwhy;//   and why each other failed
    Str        firsterr;  // the first error reported, for a summary
    b32        marksdirty;

    Slice<i64> owned;     // from user/data/games, if it answered
    b32        ownedok;
    Str        ownederr;
    Map<iz>   *gameat;    // listed game id (idkey) to its place
    NewOwned  *news;
    iz         nnews;
    iz         nextnew;
    b32       *newdlc;    // by game: a new product requires it

    iz         nextgame;
    Str       *detailerr; // by game
    b32       *detailnew; // by game: fetched in this sync

    SyncJob   *jobs;
    iz         njobs;
    iz         nextjob;
    iz         nwanted;
    iz         nresolved; // wanted files done, for the progress lines
    iz         nnames;    // unwanted files to name
    iz         nnamed;    //   of which done
    iz         namefail;  //   of which failed (not "gone")
    iz         ngone;     // files GOG has nothing to name for

    Map<Str>  *icons;     // by product id
    Slice<Str> batches;
    iz         nextbatch;
    Slice<Str> iconerr;
    b32        iconsdirty;
};

static Str idkey(Arena *a, i64 id)
{
    Buf b(a, 24);
    print(&b, id);
    return finish(&b);
}

// A key in buf (24 bytes), for loops that are growing a Buf in an arena
// at the same time: a key taken from that arena's front would be in the
// way of the Buf's growth, and overwritten.
static Str idkeyin(u8 *buf, i64 id)
{
    u8 *end = buf + 24;
    u8 *p   = end;
    u64 v   = id<0 ? -(u64)id : (u64)id;
    do {
        *--p = (u8)('0' + v%10);
        v /= 10;
    } while (v);
    if (id < 0) {
        *--p = '-';
    }
    return {p, (iz)(end-p)};
}

static void syncline(SyncTask *s, Str prefix, Str msg, Str suffix)
{
    if (!s->firsterr.data && msg.len) {
        s->firsterr = clone(s->perm, msg);
    }
    print(s->err, prefix);
    print(s->err, msg);
    print(s->err, suffix);
    putbyte(s->err, '\n');
}

static void nameprogress(SyncTask *s)
{
    iz n = ++s->nnamed;
    if (n%100==0 || n==s->nnames) {
        print(s->err, "names ");
        print(s->err, (i64)n);
        putbyte(s->err, '/');
        print(s->err, (i64)s->nnames);
        putbyte(s->err, '\n');
        flush(s->err);
    }
}

static void syncprogress(SyncTask *s)
{
    iz n = ++s->nresolved;
    if (n%100==0 || n==s->nwanted) {
        print(s->err, (i64)n);
        putbyte(s->err, '/');
        print(s->err, (i64)s->nwanted);
        putbyte(s->err, '\n');
        flush(s->err);
    }
}

// Queue whatever the current stage still has to queue, as room allows.
static void syncfeed(SyncTask *s)
{
    Engine *e = s->t.e;
    if (s->stage == SYNC_LISTING) {
        while (s->nextpage>1 && s->nextpage<=s->pages) {
            Arena   tmp  = *s->perm;
            JobSpec spec = {};
            spec.kind = JOB_API;
            spec.s[0] = listingurl(&tmp, s->nextpage);
            spec.n[0] = s->maxage<LISTAGE ? s->maxage : (i64)LISTAGE;
            spec.n[3] = s->nextpage;
            if (!enqueue(e, &s->t, POOL_NET, spec)) break;
            s->nextpage++;
        }
    } else if (s->stage == SYNC_PARENTS) {
        while (s->nextnew < s->nnews) {
            Arena   tmp  = *s->perm;
            JobSpec spec = {};
            spec.kind = JOB_API;
            spec.s[0] = v2gameurl(&tmp, s->news[s->nextnew].id);
            spec.n[0] = s->maxage;
            spec.n[2] = API_REQUIRES;
            spec.n[3] = s->nextnew;
            if (!enqueue(e, &s->t, POOL_NET, spec)) break;
            s->nextnew++;
        }
    } else if (s->stage == SYNC_DETAILS) {
        Library *lib = &s->listed->lib;
        while (s->nextgame < lib->games.len) {
            Game   *g    = &lib->games[s->nextgame];
            Arena   tmp  = *s->perm;
            JobSpec spec = {};
            b32     now  = s->marked[s->nextgame] || s->newdlc[s->nextgame];
            spec.kind = JOB_API;
            spec.s[0] = detailsurl(&tmp, g->id);
            spec.n[0] = now ? 0 : s->maxage;
            spec.n[3] = s->nextgame;
            if (!enqueue(e, &s->t, POOL_NET, spec)) break;
            s->nextgame++;
        }
    } else if (s->stage == SYNC_RESOLVE) {
        Library *lib = &s->built->lib;
        while (s->nextjob < s->njobs) {
            SyncJob *j    = s->jobs + s->nextjob;
            LibFile *f    = &lib->files[j->file];
            JobSpec  spec = {};
            spec.kind = JOB_RESOLVE;
            spec.s[0] = f->url;
            spec.s[1] = f->version;
            spec.s[2] = f->size;
            spec.n[0] = f->kind == KIND_EXTRA;
            spec.n[1] = j->force;
            spec.n[2] = j->nameonly;
            spec.n[3] = s->nextjob;
            if (!enqueue(e, &s->t, POOL_NET, spec)) break;
            s->nextjob++;
        }
    } else if (s->stage == SYNC_ICONS) {
        while (s->nextbatch < s->batches.len) {
            JobSpec spec = {};
            spec.kind = JOB_ICONS;
            spec.s[0] = s->batches[s->nextbatch];
            spec.n[3] = s->nextbatch;
            if (!enqueue(e, &s->t, POOL_NET, spec)) break;
            s->nextbatch++;
        }
    }
}

// The marks from pending.json, updated by the listing's flags.
static void syncmarks(SyncTask *s)
{
    Library *lib = &s->listed->lib;
    JsonDoc  doc = jsonparse(s->perm, s->listed->pending);
    for (Json *m = jsonget(doc.root, "marks")->child; m; m = m->next) {
        Mark *k = upsert(&s->marks, m->key, s->perm);
        k->seen    = jsonint(jsonget(m, "seen"), 0);
        k->cleared = jsonint(jsonget(m, "cleared"), 0);
    }
    s->marked = alloc<b32>(s->perm, lib->games.len);
    for (iz i = 0; i < lib->games.len; i++) {
        Game *g   = &lib->games[i];
        Str   key = idkey(s->perm, g->id);
        Mark *k   = upsert(&s->marks, key, g->updated ? s->perm : 0);
        if (k && g->updated && g->listedat>k->seen) {
            k->seen = g->listedat;
            s->marksdirty = 1;
        }
        s->marked[i] = k && k->seen>k->cleared;
        s->marked[i] |= upsert(&s->refetch, key, 0) != 0;
    }
}

static Str rendermarks(SyncTask *s, Arena *a)
{
    Library *lib = &s->listed->lib;
    Buf      b(a);
    JsonOut  w = {&b};
    putobject(&w);
    putkey(&w, "marks");
    putobject(&w);
    for (iz i = 0; i < lib->games.len; i++) {
        Game *g = &lib->games[i];
        u8    kb[24];
        Str   key = idkeyin(kb, g->id);
        Mark *k   = upsert(&s->marks, key, 0);
        if (k && (g->updated || k->seen>k->cleared)) {
            putkey(&w, key);
            putobject(&w);
            putintkey(&w, "seen", k->seen);
            putintkey(&w, "cleared", k->cleared);
            putend(&w);
        }
    }
    putend(&w);
    putend(&w);
    putbyte(&b, '\n');
    return finish(&b);
}

// The products owned since owned.json was saved (all of them without
// one), but for the listed games: each one's games to look up.
static void syncowned(SyncTask *s)
{
    Library *lib = &s->listed->lib;
    s->newdlc = alloc<b32>(s->perm, lib->games.len);
    for (iz i = 0; i < lib->games.len; i++) {
        *upsert(&s->gameat, idkey(s->perm, lib->games[i].id), s->perm) = i;
    }
    if (!s->ownedok) {
        return;
    }
    Map<b32> *known = 0;
    JsonDoc   doc   = jsonparse(s->perm, s->listed->owned);
    Json     *ids   = jsonget(doc.root, "owned");
    for (Json *p = ids->type==JSON_ARRAY ? ids->child : 0; p; p = p->next) {
        *upsert(&known, idkey(s->perm, jsonint(p, 0)), s->perm) = 1;
    }
    s->news = alloc<NewOwned>(s->perm, s->owned.len);
    for (iz i = 0; i < s->owned.len; i++) {
        Arena t   = *s->perm;
        Str   key = idkey(&t, s->owned[i]);
        if (!upsert(&known, key, 0) && !upsert(&s->gameat, key, 0)) {
            s->news[s->nnews++].id = s->owned[i];
        }
    }
}

// owned.json: every owned product but those still to settle, a new one
// whose lookup failed or one of whose games' details weren't refetched.
static Str renderowned(SyncTask *s, Arena *a)
{
    Map<b32> *unsettled = 0;
    for (iz k = 0; k < s->nnews; k++) {
        NewOwned *n  = s->news + k;
        b32       ok = n->done;
        for (iz g = 0; g < n->games.len; g++) {
            ok &= s->detailnew[n->games[g]] && !s->detailerr[n->games[g]].data;
        }
        if (!ok) {
            *upsert(&unsettled, idkey(a, n->id), a) = 1;
        }
    }
    Buf     b(a);
    JsonOut w = {&b};
    putobject(&w);
    putkey(&w, "owned");
    putarray(&w);
    for (iz i = 0; i < s->owned.len; i++) {
        u8 kb[24];
        if (!upsert(&unsettled, idkeyin(kb, s->owned[i]), 0)) {
            putint(&w, s->owned[i]);
        }
    }
    putend(&w);
    putend(&w);
    putbyte(&b, '\n');
    return finish(&b);
}

static Str rendericons(SyncTask *s, Arena *a)
{
    Library *lib = &s->listed->lib;
    Buf      b(a);
    JsonOut  w = {&b};
    putobject(&w);
    for (iz i = 0; i < lib->games.len; i++) {
        u8    kb[24];
        Str   key = idkeyin(kb, lib->games[i].id);
        Str  *url = upsert(&s->icons, key, 0);
        if (url) {
            putstrkey(&w, key, *url);
        }
    }
    putend(&w);
    putbyte(&b, '\n');
    return finish(&b);
}

static b32 syncsave(SyncTask *s, Str path, Str data)
{
    Snapshot *blob = newblob(s->app, data);
    if (!blob) {
        syncline(s, "magog: could not save ", path, "");
        return 0;
    }
    JobSpec spec = {};
    spec.kind = JOB_SAVE;
    spec.s[0] = path;
    spec.ref  = blob;
    b32 ok = enqueue(s->t.e, &s->t, POOL_AUX, spec) != 0;
    release(blob);  // the job holds its own reference
    return ok;
}

// By record time, then by place in the library.
static b32 olderrecord(i64 **a, i64 **b)
{
    return (*a)[0]<(*b)[0] || ((*a)[0]==(*b)[0] && (*a)[1]<(*b)[1]);
}

// Every wanted file to resolve, and the progress for those already done.
static void syncplan(SyncTask *s)
{
    Library *lib   = &s->built->lib;
    i64     *mtime = s->built->recmtime;
    s->jobs = alloc<SyncJob>(s->perm, lib->files.len);

    // Each game's fallback language, as the view takes it
    Str *fb = alloc<Str>(s->perm, lib->games.len);
    for (iz gi = 0; gi < lib->games.len; gi++) {
        fb[gi] = fallbacklang(s->filter->langs, lib, &lib->games[gi]);
    }

    // The oldest thirtieth of the records not refetched anyway
    Slice<i64 *> cand = {};
    for (iz i = 0; i < lib->files.len; i++) {
        LibFile *f = &lib->files[i];
        if (wanted(s->filter, fb[f->game], f) && f->resolved && !f->nameonly &&
            !s->force && !s->marked[f->game]) {
            i64 *pair = alloc<i64>(s->perm, 2);
            pair[0] = mtime[i];
            pair[1] = i;
            cand = push(s->perm, cand, pair);
        }
    }
    sort(cand.data, cand.len, olderrecord, *s->perm);
    b32 *refresh = alloc<b32>(s->perm, lib->files.len);
    for (iz k = 0; k < (cand.len+REFRESH-1)/REFRESH; k++) {
        refresh[cand[k][1]] = 1;
    }

    for (iz i = 0; i < lib->files.len; i++) {
        // A marked game's files all, whatever the filter, so its mark
        // can be cleared
        LibFile *f = &lib->files[i];
        if (!wanted(s->filter, fb[f->game], f) && !s->marked[f->game]) {
            // -f tries a refused one again: it may have been passing
            if (s->names && !f->resolved && (!f->gone || s->force)) {
                SyncJob *j = s->jobs + s->njobs++;
                j->file     = (i32)i;
                j->nameonly = 1;
                j->force    = s->force;
                s->nnames++;
            }
            continue;
        }
        s->nwanted++;
        b32 force = s->force || s->marked[f->game] || refresh[i];
        if (f->resolved && !f->nameonly && !force) {
            continue;  // its record stands, as resolve would find
        }
        SyncJob *j = s->jobs + s->njobs++;
        j->file  = (i32)i;
        j->force = force;
        j->keep  = f->resolved && !f->nameonly && !s->force;  // a whole record
    }
    for (iz n = s->nwanted - (s->njobs - s->nnames); n > 0; n--) {
        syncprogress(s);
    }
}

// The icons to fetch: those missing, or every one once icons.json ages.
static void syncicons(SyncTask *s)
{
    Library *lib = &s->listed->lib;
    JsonDoc  doc = jsonparse(s->perm, s->listed->icons);
    for (Json *m = doc.root->type==JSON_OBJECT ? doc.root->child : 0; m; m = m->next) {
        *upsert(&s->icons, m->key, s->perm) = m->str;
    }
    i64 now   = os_time(s->app->os);
    b32 fresh = s->listed->icons.data && !s->force && now-s->listed->iconsmtime<s->maxage;
    Buf b(s->perm);
    i32 n = 0;
    for (iz i = 0; i < lib->games.len; i++) {
        u8  kb[24];
        Str key = idkeyin(kb, lib->games[i].id);
        if (fresh && upsert(&s->icons, key, 0)) {
            continue;
        }
        if (n == ICON_BATCH) {
            s->batches = push(s->perm, s->batches, finish(&b));
            b = Buf(s->perm);
            n = 0;
        }
        if (n++) putbyte(&b, ',');
        print(&b, lib->games[i].id);
    }
    if (n) {
        s->batches = push(s->perm, s->batches, finish(&b));
    }
}

// Clear the marks of games refetched and resolved again in this sync,
// every file of them (syncplan takes them all, whatever the filter).
static void syncclear(SyncTask *s)
{
    // A file GOG has nothing behind (403, 404, 410) is settled: it has
    // no name to know, as the sync's summary says, not a failure
    Library *lib = &s->built->lib;
    b32     *bad = alloc<b32>(s->perm, lib->games.len);
    Str     *why = alloc<Str>(s->perm, lib->games.len);
    for (iz k = 0; k < s->njobs; k++) {
        SyncJob *j = s->jobs + k;
        i32      g = lib->files[j->file].game;
        if (!j->ok && !j->gone) {
            if (!bad[g]) {
                LibFile *f = &lib->files[j->file];
                Str name = f->filename.len ? f->filename : f->url;
                why[g] = concat(s->perm, concat(s->perm, name, ": "),
                                j->err.len ? j->err : Str{"could not be checked"});
            }
            bad[g] = 1;
        }
    }
    i64 now = os_time(s->app->os);
    iz  nrefetch = 0, nchecked = 0;
    for (iz i = 0; i < lib->games.len; i++) {
        Arena t   = *s->perm;
        b32   ref = upsert(&s->refetch, idkey(&t, lib->games[i].id), 0) != 0;
        b32   ok  = s->detailnew[i] && !bad[i] && !lib->games[i].nodetails;
        nrefetch += ref;
        nchecked += ref && ok;
        if (ref && ok) {
            *upsert(&s->refetched, idkey(s->perm, lib->games[i].id), s->perm) = 1;
        } else if (ref) {
            Str w = bad[i]                ? why[i]
                  : s->detailerr[i].len   ? s->detailerr[i]
                  :                         Str{"its details could not be fetched"};
            *upsert(&s->refetchwhy, idkey(s->perm, lib->games[i].id), s->perm) = w;
        }
        if (s->marked[i] && s->detailnew[i] && !bad[i] && !lib->games[i].nodetails) {
            Arena t = *s->perm;
            Mark *k = upsert(&s->marks, idkey(&t, lib->games[i].id), 0);
            if (k) {
                k->cleared = now;
                s->marksdirty = 1;
            }
        }
    }
    s->refetchok = nchecked==nrefetch && nrefetch==s->nrefetch;
}

static void syncfinish(SyncTask *s, i32 status)
{
    s->status = status;
    s->stage  = SYNC_DONE;
    release(s->listed);
    release(s->built);
    s->listed = s->built = 0;
    flush(s->err);
    endtask(&s->t);
}

// Move on through every stage whose jobs are all done.
static void syncadvance(SyncTask *s)
{
    while (!s->t.pending && s->stage!=SYNC_DONE) {
        Engine *e = s->t.e;
        switch (s->stage) {
        case SYNC_LISTING: {
            if (s->page1err.data) {
                syncline(s, "magog: ", s->page1err, "");
            }
            for (i64 p = 2; p <= s->pages; p++) {
                if (s->pageerr[p].data) syncline(s, "magog: ", s->pageerr[p], "");
            }
            if (s->pagefail) {
                syncfinish(s, 1);
                return;
            }
            JobSpec spec = {};
            spec.kind = JOB_LISTED;
            enqueue(e, &s->t, POOL_AUX, spec);
            s->stage = SYNC_LISTED;
        } break;

        case SYNC_LISTED: {
            if (!s->listed || !s->listed->lib.ok) {
                syncline(s, "magog: ", s->builderr.data ? s->builderr : Str{"no listing"}, "");
                syncfinish(s, 1);
                return;
            }
            print(s->err, "library: ");
            print(s->err, (i64)s->listed->lib.games.len);
            print(s->err, " games\n");
            flush(s->err);
            if (s->ownederr.data) {
                syncline(s, "magog: ", s->ownederr, "");
            }
            syncmarks(s);
            syncowned(s);
            s->stage = SYNC_MARKS;
            if (s->marksdirty) {
                // Before anything else is fetched
                syncsave(s, pendingpath(s->app, s->perm), rendermarks(s, s->perm));
                s->marksdirty = 0;
            }
        } break;

        case SYNC_MARKS: {
            s->stage = SYNC_PARENTS;
            syncfeed(s);
        } break;

        case SYNC_PARENTS: {
            iz n = s->listed->lib.games.len;
            s->detailerr = alloc<Str>(s->perm, n);
            s->detailnew = alloc<b32>(s->perm, n);
            s->stage     = SYNC_DETAILS;
            syncfeed(s);
        } break;

        case SYNC_DETAILS: {
            for (iz i = 0; i < s->listed->lib.games.len; i++) {
                if (s->detailerr[i].data) syncline(s, "magog: ", s->detailerr[i], "");
            }
            print(s->err, "details: ");
            print(s->err, (i64)s->app->requests);
            print(s->err, " requests so far\n");
            flush(s->err);
            JobSpec spec = {};
            spec.kind = JOB_LIBRARY;
            spec.n[0] = CACHE_ONLY;
            spec.n[1] = 1;
            enqueue(e, &s->t, POOL_AUX, spec);
            s->stage = SYNC_BUILT;
        } break;

        case SYNC_BUILT: {
            // Its games must be the listing's, which marks are indexed by
            Library *lib = s->built ? &s->built->lib : 0;
            if (!lib || !lib->ok || lib->games.len!=s->listed->lib.games.len) {
                for (iz i = 0; lib && i < lib->errs.len; i++) {
                    syncline(s, "magog: ", lib->errs[i], "");
                }
                Str why = s->builderr.data ? s->builderr : Str{"the library could not be built"};
                syncline(s, "magog: ", why, "");
                syncfinish(s, 1);
                return;
            }
            s->failed = s->built->lib.missing;
            syncplan(s);
            s->stage = SYNC_RESOLVE;
            syncfeed(s);
        } break;

        case SYNC_RESOLVE: {
            Library *lib = &s->built->lib;
            for (iz k = 0; k < s->njobs; k++) {
                SyncJob *j = s->jobs + k;
                if (j->ok) {
                    continue;
                } else if (j->gone) {
                    s->ngone++;
                    continue;  // reported below
                } else if (j->nameonly) {
                    s->namefail++;
                    continue;
                }
                Str url = lib->files[j->file].url;
                if (!s->firsterr.data) {
                    s->firsterr = concat(s->perm, concat(s->perm, url, ": "), j->err);
                }
                print(s->err, "magog: ");
                print(s->err, url);
                print(s->err, ": ");
                print(s->err, j->err);
                print(s->err, j->keep ? Str(" (kept the cached record)\n") : Str("\n"));
                s->failed += !j->keep;
            }
            if (s->namefail) {
                print(s->err, "magog: ");
                print(s->err, (i64)s->namefail);
                print(s->err, s->namefail==1 ? Str(" download could not be named, try: magog sync --names\n")
                                             : Str(" downloads could not be named, try: magog sync --names\n"));
            }
            if (s->ngone) {
                print(s->err, "magog: GOG has no file for ");
                print(s->err, (i64)s->ngone);
                print(s->err, s->ngone==1 ? Str(" download it lists\n") : Str(" downloads it lists\n"));
            }
            syncclear(s);
            syncicons(s);
            s->stage = SYNC_ICONS;
            syncfeed(s);
        } break;

        case SYNC_ICONS: {
            for (iz k = 0; k < s->iconerr.len; k++) {
                syncline(s, "magog: ", s->iconerr[k], "");
            }
            s->stage = SYNC_SAVE;
            if (s->marksdirty) {
                syncsave(s, pendingpath(s->app, s->perm), rendermarks(s, s->perm));
            }
            if (s->iconsdirty) {
                syncsave(s, iconspath(s->app, s->perm), rendericons(s, s->perm));
            }
            if (s->ownedok) {
                Str owned = renderowned(s, s->perm);
                if (!(owned == s->listed->owned)) {
                    syncsave(s, ownedpath(s->app, s->perm), owned);
                }
            }
        } break;

        case SYNC_SAVE: {
            print(s->err, "done, ");
            print(s->err, (i64)s->app->requests);
            print(s->err, " requests, ");
            print(s->err, (i64)s->failed);
            print(s->err, " failed\n");
            syncfinish(s, s->failed ? 1 : 0);
        } return;
        }
    }
}

static void syncdone(Task *t, JobDone *d)
{
    SyncTask *s   = (SyncTask *)t;
    JobOut   *o   = &d->out;
    i64       tag = o->n[3];
    if (s->stop) {
        if (d->kind==JOB_LISTED || d->kind==JOB_LIBRARY) {
            release(o->snap);
        }
        if (!t->pending && s->stage!=SYNC_DONE) {
            syncfinish(s, 1);
        }
        return;
    }
    switch (d->kind) {
    case JOB_IMPORT:
        break;

    case JOB_API:
        if (s->stage==SYNC_LISTING && tag==0) {
            s->ownederr = keep(s->perm, o->err);
            s->ownedok  = o->ok;
            for (Str rest = o->data; o->ok && rest.len;) {
                Cut c  = cut(rest, ',');
                Int id = parseint(c.head);
                if (id.ok && id.val>0) s->owned = push(s->perm, s->owned, id.val);
                rest = c.tail;
            }
        } else if (s->stage == SYNC_LISTING) {
            if (tag == 1) {
                s->page1err = keep(s->perm, o->err);
                i64 n       = o->ok ? o->n[1] : 1;
                s->pages    = n<1 ? 1 : n>MAX_PAGES ? (i64)MAX_PAGES : n;
                s->pageerr  = alloc<Str>(s->perm, s->pages+1);
                s->nextpage = 2;
            } else if (tag>1 && tag<=s->pages) {
                s->pageerr[tag] = keep(s->perm, o->err);
            }
            s->pagefail |= !o->ok;
            syncfeed(s);
        } else if (s->stage == SYNC_PARENTS) {
            // Gone from the catalog: no game to find, ever
            NewOwned *n    = s->news + tag;
            b32       gone = !o->ok && o->status==404;
            n->done = o->ok || gone;
            for (Str rest = o->data; o->ok && rest.len;) {
                Cut  c  = cut(rest, ',');
                iz  *at = upsert(&s->gameat, c.head, 0);
                if (at) {
                    n->games = push(s->perm, n->games, *at);
                    s->newdlc[*at] = 1;
                }
                rest = c.tail;
            }
            if (o->err.data && !gone) {
                syncline(s, "magog: ", o->err, "");
            }
            syncfeed(s);
        } else if (s->stage == SYNC_DETAILS) {
            s->detailerr[tag] = keep(s->perm, o->err);
            s->detailnew[tag] = o->ok && o->n[0];
            syncfeed(s);
        }
        break;

    case JOB_LISTED:
    case JOB_LIBRARY:
        if (d->kind == JOB_LISTED) {
            s->listed = o->snap;
        } else {
            s->built = o->snap;
        }
        s->builderr = keep(s->perm, o->err);
        break;

    case JOB_RESOLVE: {
        SyncJob *j = s->jobs + tag;
        j->ok   = o->ok;
        j->gone = !o->stopped && o->n[0];  // a stopped one echoes its input
        j->err  = keep(s->perm, o->err);
        if (j->nameonly) {
            nameprogress(s);
        } else {
            syncprogress(s);
        }
        syncfeed(s);
    } break;

    case JOB_ICONS:
        if (!o->ok) {
            s->iconerr = push(s->perm, s->iconerr, keep(s->perm, o->err));
        }
        for (Str rest = o->data; rest.len;) {
            Cut line = cut(rest, '\n');
            Cut kv   = cut(line.head, ' ');
            if (kv.ok && kv.head.len) {
                *upsert(&s->icons, clone(s->perm, kv.head), s->perm) = clone(s->perm, kv.tail);
                s->iconsdirty = 1;
            }
            rest = line.tail;
        }
        syncfeed(s);
        break;

    case JOB_SAVE:
        if (!o->ok) {
            syncline(s, "magog: ", o->err, "");
        }
        break;
    }
    syncadvance(s);
}

// A sync task, started: run the engine until it finishes, then read its
// status. perm holds its state.
// With names, every file the filter leaves out is resolved to its name
// alone, completing the name index Old verdicts need.
static SyncTask *startsync(Engine *e, Arena *perm, Out *err, Filter *filter, b32 force, b32 names)
{
    SyncTask *s = alloc<SyncTask>(perm);
    s->app    = e->app;
    s->perm   = perm;
    s->err    = err;
    s->filter = filter;
    s->force  = force;
    s->names  = names;
    s->maxage = force ? 0 : (i64)MAXAGE;
    if (!addtask(e, &s->t, syncdone)) {
        s->status   = 1;
        s->t.finished = 1;
        return s;
    }

    JobSpec imp = {};
    imp.kind = JOB_IMPORT;
    enqueue(e, &s->t, POOL_DISK, imp);
    Arena   tmp  = *perm;
    JobSpec page = {};
    page.kind = JOB_API;
    page.s[0] = listingurl(&tmp, 1);
    page.n[0] = s->maxage<LISTAGE ? s->maxage : (i64)LISTAGE;
    page.n[1] = 1;
    page.n[3] = 1;
    enqueue(e, &s->t, POOL_NET, page);
    JobSpec owned = {};
    owned.kind = JOB_API;
    owned.s[0] = "https://embed.gog.com/user/data/games";
    owned.n[0] = page.n[0];
    owned.n[2] = API_OWNED;
    owned.n[3] = 0;
    enqueue(e, &s->t, POOL_NET, owned);
    s->stage = SYNC_LISTING;
    return s;
}
