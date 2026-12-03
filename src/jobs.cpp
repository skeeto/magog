// Jobs: what workers run, by kind
//
// Each job reads only its JobSpec (strings in its own arena) and the
// snapshot it was handed, and reports through its JobOut. None prints:
// messages go into err for the coordinator. The outcome's n[3] echoes
// the spec's n[3], a tag the coordinator chose.
//
// This is free and unencumbered software released into the public domain.

enum : i32 {
    JOB_WAIT = 1,  // n[0] ms: sleep, unless stopped (tests, selftest)
    JOB_API,       // s[0] URL, n[0] maxage, n[1] a listing page, n[2]
                   //   API_*: a cached API response. out n[0] fetched,
                   //   n[1] listing pages, data the ids API_* asked for,
                   //   status GOG's HTTP status if it failed
    JOB_IMPORT,    // checksum XMLs kept the old way, once
    JOB_LISTED,    // the cached listing's games, with pending.json,
                   //   icons.json and owned.json, as a snapshot
    JOB_LIBRARY,   // n[0] maxage, n[1] with record times: the library
    JOB_RESOLVE,   // s[0] manualUrl, s[1] version, s[2] size, n[0] extra,
                   //   n[1] force, n[2] only its name
    JOB_ICONS,     // s[0] product ids, comma-separated: "id url" lines
    JOB_SAVE,      // s[0] path, ref a blob: save it in the data folder
    JOB_SCAN,      // ref a library, s[0] root, s[1] OSes, s[2] languages,
                   //   n[0] no extras, s[3] aliases (renderaliases): a
                   //   scan snapshot
    JOB_LOGIN,     // s[0] a login code: sign in, saving token.json
    JOB_ICON,      // s[0] image URL, n[0] game id: its icon, from
                   //   cache/icons/<id>.png or fetched into it, as
                   //   ICON_PX square RGBA pixels
    JOB_FETCH,     // fs, s[0] folder, s[1] slug, ref a member's record:
                   //   download it into its partial (transfer.cpp)
    JOB_READBACK,  // likewise: read the partial back and stage it
    JOB_DISCARD,   // likewise, n[0] keep folders: remove its own files
    JOB_CHECK,     // fs, ref an item: hash its present parts (finalize.cpp)
    JOB_VERIFY,    // fs, s[0] a path, s[1] its MD5: hash it in place
    JOB_FINALIZE,  // fs, ref an item, n[0] may remove folders: place it
    JOB_RECONCILE, // fs, ref an item: find its files after an unclean exit
    JOB_ADOPT,     // fs, ref an item, n[0] look only: take over Galaxy's
                   //   partials of its members marked adopt
    JOB_TRASHSTAT, // fs, s[0] relative paths, one per line: each one's
                   //   identity as a data line, and the bin: n[0]
                   //   capacity, n[1] used, n[2] items, status ok |
                   //   nuke<<1 | nolimit<<2 | maxpath<<3
    JOB_TRASH,     // fs, s[0] relative path, s[1] its game folder, n[0]
                   //   and n[1] its volume and index, n[2] 1 to delete
                   //   for good: status TRASH_*, or -1 refused (err)
    JOB_SWEEP,     // fs, s[0] folders magog made, one per line: remove
                   //   those empty, innermost first, unless Galaxy runs
                   //   (err, n[0] 1); data: those still there, one per
                   //   line; not ok if one was refused
    JOB_INSTALLS,  // the games installed (installs.cpp), as a snapshot
    JOB_INSTALL,   // s[0] a program, s[1] its arguments, s[2] the folder
                   //   it runs in, s[3] the folder it changes, n[1] 1
                   //   if it must be Inno Setup's: run it and wait for
                   //   it and all it starts; status OUT_EXITED with n[0]
                   //   the exit code, OUT_DETACHED if the job was
                   //   stopped first, or OUT_FAILED (err). With n[2]
                   //   (--fixture, Debug builds), nothing runs: after a
                   //   while n[0] registers as s[1] "base|name|ver" in
                   //   the fixture's registry, at s[3]; with n[2] 2,
                   //   n[0]'s registration goes instead. Unless n[3]
                   //   (its window), the fixture's older setup stops,
                   //   logging to s[2], and exits with 1
};

enum : i32 {
    OUT_EXITED   = 64,  // JOB_INSTALL: clear of transfer's and finalize's
    OUT_DETACHED,       // it still runs, unwatched
};

enum : i32 {
    INSTALL_POLL = 250,  // ms between looks at a running installer
};

// What a JOB_API returns in data, comma-separated
enum : i64 {
    API_OWNED    = 1,  // user/data/games: the owned product ids
    API_REQUIRES = 2,  // a v2 game: the games a DLC requires
};

enum : i32 {
    ICON_PX  = 64,       // pixels on a side, twice its logical size
    ICON_MAX = 1<<20,    // bytes of PNG
};

enum : iz {
    SNAP_RESERVE = (iz)1<<30,  // address space per snapshot, 64-bit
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

static Str joinlist(Arena *a, Slice<Str> list)
{
    Buf b(a);
    for (iz i = 0; i < list.len; i++) {
        if (i) putbyte(&b, ',');
        print(&b, list[i]);
    }
    return finish(&b);
}

static Str pendingpath(App *app, Arena *a)
{
    return concat(a, app->datadir, "/cache/pending.json");
}

static Str iconspath(App *app, Arena *a)
{
    return concat(a, app->datadir, "/cache/icons.json");
}

static Str ownedpath(App *app, Arena *a)
{
    return concat(a, app->datadir, "/cache/owned.json");
}

// The product ids user/data/games lists, comma-separated.
static Str ownedids(Arena *a, Str body)
{
    JsonDoc doc   = jsonparse(a, body);
    Json   *owned = jsonget(doc.root, "owned");
    Buf     b(a);
    i32     n = 0;
    for (Json *p = owned->type==JSON_ARRAY ? owned->child : 0; p; p = p->next) {
        i64 id = jsonint(p, 0);
        if (id <= 0) continue;
        if (n++) putbyte(&b, ',');
        print(&b, id);
    }
    return finish(&b);
}

// The ids of the games a v2 game (a DLC) requires, comma-separated, from
// links such as "https://api.gog.com/v2/games/1435068351?locale=en-US".
static Str requiredids(Arena *a, Str body)
{
    JsonDoc doc  = jsonparse(a, body);
    Json   *reqs = jsonget(jsonget(doc.root, "_links"), "requiresGames");
    Buf     b(a);
    i32     n = 0;
    for (Json *p = reqs->type==JSON_ARRAY ? reqs->child : 0; p; p = p->next) {
        Cut c = cut(jsonstr(jsonget(p, "href")), '?');
        Str s = c.head;
        iz  i = s.len;
        for (; i>0 && s[i-1]>='0' && s[i-1]<='9'; i--) {}
        Str digits = cuthead(s, i);
        if (!digits.len || !endswith(takehead(s, i), "/games/")) continue;
        if (n++) putbyte(&b, ',');
        print(&b, digits);
    }
    return finish(&b);
}

static Snapshot *jobsnapshot(Worker *w, i32 kind, JobOut *o)
{
    Snapshot *s = newsnapshot(w->e->app, kind, reservesize(SNAP_RESERVE));
    if (!s) {
        o->err = "out of address space";
    }
    return s;
}

static void jobapi(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    App   *app = w->e->app;
    Cached c   = cachedget(app, a, j->s[0], j->n[0], &w->cancel);
    o->ok     = c.body.data != 0;
    o->err    = c.err;
    o->status = c.status;
    o->n[0]   = c.fresh;
    if (c.body.data && j->n[1]) {
        JsonDoc doc = jsonparse(a, c.body);
        o->n[1] = jsonint(jsonget(doc.root, "totalPages"), 0);
    }
    if (c.body.data && j->n[2]==API_OWNED) {
        o->data = ownedids(a, c.body);
    } else if (c.body.data && j->n[2]==API_REQUIRES) {
        o->data = requiredids(a, c.body);
    }
}

static void joblisted(Worker *w, Arena *a, JobOut *o)
{
    App      *app = w->e->app;
    Snapshot *s   = jobsnapshot(w, SNAP_LIBRARY, o);
    if (!s) return;
    s->lib     = listgames(app, &s->mem, *a, CACHE_ONLY);
    s->pending = os_read(app->os, &s->mem, pendingpath(app, a), 1<<24);
    Str  ip    = iconspath(app, a);
    Stat st    = os_stat(app->os, *a, ip);
    s->icons      = os_read(app->os, &s->mem, ip, 1<<24);
    s->iconsmtime = st.exists ? st.mtime : 0;
    s->owned      = os_read(app->os, &s->mem, ownedpath(app, a), 1<<24);
    o->ok   = s->lib.ok;
    o->snap = s;
    if (!o->ok) {
        o->err = "the cached listing is incomplete";
    }
}

static void joblibrary(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    App      *app = w->e->app;
    Snapshot *s   = jobsnapshot(w, SNAP_LIBRARY, o);
    if (!s) return;
    s->lib = buildlibrary(app, &s->mem, *a, j->n[0]);
    if (j->n[1]) {
        // The records' times from one listing of their folder, or by
        // a look at each if it can't be listed whole
        Arena     t     = *a;
        Map<i64> *times = 0;
        Str       dir   = concat(&t, app->datadir, "/cache/files");
        Dirent   *list  = os_list(app->os, &t, dir);
        for (Dirent *e = list; e; e = e->next) {
            if (!e->isdir) *upsert(&times, e->name, &t) = e->mtime;
        }
        s->recmtime = alloc<i64>(&s->mem, s->lib.files.len);
        for (iz i = 0; i < s->lib.files.len; i++) {
            LibFile *f = &s->lib.files[i];
            if (!f->resolved) continue;
            Arena u = t;
            Str   p = filecache(app, &u, f->url, ".json");
            if (list) {
                i64 *m = upsert(&times, cuthead(p, dir.len+1), 0);
                s->recmtime[i] = m ? *m : 0;
            } else {
                s->recmtime[i] = os_stat(app->os, u, p).mtime;
            }
        }
    }
    o->ok   = 1;
    o->snap = s;
}

static void jobresolve(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    ResolveJob r = {};
    r.url     = j->s[0];
    r.version = j->s[1];
    r.size    = j->s[2];
    r.extra    = (b32)j->n[0];
    r.nameonly = (b32)j->n[2];
    Arena scratch = carve(a, (iz)16<<20);
    resolve(w->e->app, a, scratch, &r, (b32)j->n[1], &w->cancel);
    o->ok   = r.r.ok;
    o->err  = r.r.err;
    o->n[0] = r.r.gone;
}

// The icon of each product: images.icon, or else its sidebar icon,
// absolute, or empty if it has neither.
static void jobicons(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    App    *app = w->e->app;
    HttpReq req = {};
    req.method  = "GET";
    req.url     = concat(a, "https://api.gog.com/products?ids=", j->s[0]);
    // No token: the icon list is public, and fetch never adds one
    __atomic_fetch_add(&app->requests, 1, __ATOMIC_RELAXED);
    HttpResp r = fetch(app->os, a, req, API_MAX, &w->cancel);
    if (r.err.data || r.status!=200) {
        Buf b(a);
        print(&b, "icons: ");
        if (r.err.data) {
            print(&b, r.err);
        } else {
            print(&b, "HTTP status ");
            print(&b, (i64)r.status);
        }
        o->err = finish(&b);
        return;
    }
    JsonDoc doc = jsonparse(a, r.body);
    Buf     b(a);
    for (Json *p = doc.root->child; doc.root->type==JSON_ARRAY && p; p = p->next) {
        i64 id = jsonint(jsonget(p, "id"), 0);
        if (id <= 0) continue;
        Json *img = jsonget(p, "images");
        Str   url = jsonstr(jsonget(img, "icon"));
        if (!url.len) url = jsonstr(jsonget(img, "sidebarIcon2x"));
        if (startswith(url, "//")) url = concat(a, "https:", url);
        if (cut(url, ' ').ok || cut(url, '\n').ok) url = {};
        print(&b, id);
        putbyte(&b, ' ');
        print(&b, url);
        putbyte(&b, '\n');
    }
    o->data = finish(&b);
    o->ok   = 1;
}

// One line per path: "-" for one that isn't a plain file, else
// "<volume> <index> <size> <mtime> <links> <sparse>". Reads only.
static void jobtrashstat(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    Os   *os = w->e->app->os;
    Arena t  = carve(a, 1<<20);
    Buf   b(a);
    for (Str rest = j->ref ? j->ref->blob : j->s[0]; rest.len;) {
        Cut c = cut(rest, '\n');
        rest  = c.tail;
        Arena  u  = t;
        Str    p  = concat(&u, concat(&u, j->fs->root, "/"), c.head);
        FileId id = os_fileid(os, u, p);
        if (!id.ok || id.isdir || id.reparse) {
            print(&b, "-\n");
            continue;
        }
        print(&b, (i64)id.volume);  putbyte(&b, ' ');
        print(&b, (i64)id.index);   putbyte(&b, ' ');
        print(&b, id.size);         putbyte(&b, ' ');
        print(&b, id.mtime);        putbyte(&b, ' ');
        print(&b, (i64)id.links);   putbyte(&b, ' ');
        print(&b, (i64)id.sparse);  putbyte(&b, '\n');
    }
    o->data = finish(&b);
    TrashInfo bin = os_trashinfo(os, t, j->fs->root);
    o->n[0]   = bin.capacity;
    o->n[1]   = bin.used;
    o->n[2]   = bin.items;
    o->status = bin.ok | bin.nuke<<1 | bin.nolimit<<2 | bin.maxpath<<3;
    o->ok     = 1;
}

// Recycle or delete one confirmed file, unless Galaxy is at work in its
// folder.
static void jobtrash(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    Fs fs  = *j->fs;
    fs.err = 0;
    FileId want = {};
    want.volume = (u64)j->n[0];
    want.index  = (u64)j->n[1];
    want.ok     = 1;
    o->status   = -1;
    Str why = galaxygate(w->e->app->os, a, fs.root, j->s[1], {}, 0);
    if (why.data) {
        o->err = why;
        return;
    }
    if (j->n[2]) {
        b32 ok = fsdeletefile(&fs, *a, j->s[0], want);
        o->status = ok ? TRASH_OK : -1;
        o->err    = ok ? Str{} : fs.why.data ? fs.why : Str{"it could not be deleted"};
    } else {
        o->status = fstrash(&fs, *a, j->s[0], want);
        o->err    = o->status==TRASH_OK ? Str{} : fs.why;
    }
    o->ok = o->status == TRASH_OK;
}

// JOB_SWEEP: fs, s[0] folders, one per line, all in game folder s[1],
// s[2] what magog owns there; each line of s[0] is the identity magog
// recorded when it made the folder (or nothing), a tab, then its path.
// Remove the empty ones, innermost first: a folder's path is longer than
// its parent's. safefs removes only paths magog made, and a folder there
// now that isn't the one magog made is someone else's (Galaxy may have
// made it anew, to download into): never removed, nor listed as left.
// While Galaxy runs, held (n[0] set) if the folder's !Temp holds anything
// magog doesn't own, as for any write there, or if a folder's identity
// was never recorded. data: the listed folders still there.
static void jobsweep(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    Os *os  = w->e->app->os;
    Fs  fs  = *j->fs;
    fs.err  = 0;
    Str why = galaxygate(os, a, fs.root, j->s[1], j->s[2], 0);
    if (why.data) {
        o->err  = why;
        o->n[0] = 1;
        return;
    }
    Arena t = carve(a, 1<<20);
    Slice<Str>    ds  = {};
    Slice<FileId> ids = {};
    b32           unknown = 0;
    for (Str rest = j->s[0]; rest.len;) {
        Cut c = cut(rest, '\n');
        rest  = c.tail;
        Cut e = cut(c.head, '\t');
        if (e.ok && e.tail.len) {
            FileId id = parseid(e.head);
            ds      = push(a, ds, e.tail);
            ids     = push(a, ids, id);
            unknown |= !id.ok;
        }
    }
    Str exe = unknown ? galaxyrunning(os, t) : Str{};
    if (exe.data) {
        o->err  = concat(a, concat(a, "waiting for Galaxy to close (", exe), " is running)");
        o->n[0] = 1;
        return;
    }
    for (iz i = 1; i < ds.len; i++) {
        for (iz k = i; k>0 && ds[k].len>ds[k-1].len; k--) {
            Str    s = ds[k];  ds[k]  = ds[k-1];  ds[k-1]  = s;
            FileId d = ids[k]; ids[k] = ids[k-1]; ids[k-1] = d;
        }
    }
    Buf b(a);
    b32 failed = 0;
    for (iz i = 0; i < ds.len; i++) {
        Arena u   = t;
        Str   abs = concat(&u, concat(&u, fs.root, "/"), ds[i]);
        FileId at = os_fileid(os, u, abs);
        if (ids[i].ok && at.ok && !sameid(at, ids[i])) {
            continue;  // made anew by someone else: theirs
        }
        Stat  st  = os_stat(os, u, abs);
        if (st.exists && st.isdir && os_isempty(os, u, abs)) {
            if (faultat(fs.faults, "sweep") == "exit") {
                os_exit(os, 3);
            }
            // Empty, so only a refusal (read-only, not allowed) or the
            // OS fails it: kept, to try again
            failed |= !fsrmdir(&fs, u, ds[i]);
        }
        if (os_stat(os, u, abs).exists) {
            print(&b, ds[i]);
            putbyte(&b, '\n');
        }
    }
    o->data = finish(&b);
    o->ok   = !failed;
    o->err  = failed ? Str{"a leftover folder could not be removed"} : Str{};
}

static void jobscan(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    Snapshot *lib = j->ref;
    Snapshot *s   = jobsnapshot(w, SNAP_SCAN, o);
    if (!s) return;
    Filter f = {};
    f.oses     = splitlist(&s->mem, j->s[1]);
    f.langs    = splitlist(&s->mem, j->s[2]);
    f.noextras = (b32)j->n[0];
    s->base = retain(lib);
    Slice<Alias> al = parsealiases(&s->mem, keep(&s->mem, j->s[3]));
    s->scan = scanfolder(w->e->app->os, &s->mem, *a, &lib->lib, &f, keep(&s->mem, j->s[0]), al);
    o->ok   = 1;
    o->snap = s;
}

// Installs: from the registry, or with s[0], the fixture's stand-in
// (registry.json), where a missing file means none, never the real ones.
static void jobinstalls(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    Snapshot *s = jobsnapshot(w, SNAP_INSTALLS, o);
    if (!s) return;
    Os  *os   = w->e->app->os;
    b32  fake = j->s[0].len > 0;
    Str  src  = fake ? os_read(os, a, j->s[0], 1<<24) : Str{};
    s->inst = readinstalls(os, &s->mem, *a, src, fake);
    o->ok   = 1;
    o->snap = s;
}

// Whether a program is an Inno Setup installer: its loader's offset
// table (Inno 5.1.5 and later) early in the file.
static b32 innosetup(Os *os, Arena scratch, Str path)
{
    Str head = os_readat(os, &scratch, path, 0, 1<<20);
    return find(head, "rDlPtS")>=0 && find(head, "Inno Setup Setup Data")>=0;
}

#if MAGOG_DEBUG
static b32 fixinstall(App *, Arena, Str target, i64 id, i64 base, Str name, Str ver);
static b32 fixuninstall(App *, Arena, Str target, i64 id);
static b32 fixstopsilent(App *, Arena, Str exe, Str log);
#endif

// An installer played for the window's tests (--fixture).
static void jobsiminstall(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    for (i32 i = 0; i < 12; i++) {
        if (jobsleep(w, INSTALL_POLL)) {
            o->status = OUT_DETACHED;
            o->ok     = 1;
            return;
        }
    }
    o->status = OUT_FAILED;
    o->err    = "no installer is played in this build";
    #if MAGOG_DEBUG
    if (j->n[2]==1 && !j->n[3] && fixstopsilent(w->e->app, *a, j->s[0], j->s[2])) {
        o->status = OUT_EXITED;
        o->n[0]   = 1;  // as GOG's older setups exit, unattended
        o->ok     = 1;
        o->err    = {};
        return;
    }
    Cut base = cut(j->s[1], '|');
    Cut name = cut(base.tail, '|');
    b32 ok   = j->n[2]==2
             ? fixuninstall(w->e->app, *a, j->s[3], j->n[0])
             : fixinstall(w->e->app, *a, j->s[3], j->n[0], parseint(base.head).val,
                          name.head, name.tail);
    if (ok) {
        o->status = OUT_EXITED;
        o->n[0]   = 0;
        o->ok     = 1;
        o->err    = {};
    }
    #else
    (void)a;
    #endif
}

// A program held in a job with all it starts, which magog never ends:
// a stop, quitting included, only stops the watching. An installer's
// exit code says little (GOG's setups crash after a good install), so
// the caller judges by the registration.
static void jobinstall(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    Os *os = w->e->app->os;
    if (j->n[2]) {
        jobsiminstall(w, a, j, o);
        return;
    }
    if (j->n[1] && !innosetup(os, *a, j->s[0])) {
        o->status = OUT_FAILED;
        o->err    = "it isn't an Inno Setup installer";
        return;
    }
    Proc p = os_spawn(os, *a, j->s[0], j->s[1], j->s[2], j->s[3]);
    if (!p.ok) {
        o->status = OUT_FAILED;
        o->err    = "the program could not be started";
        return;
    }
    for (;;) {
        if (os_procpoll(os, &p)) {
            o->status = OUT_EXITED;
            o->n[0]   = p.code;
            break;
        } else if (jobsleep(w, INSTALL_POLL)) {
            o->status = OUT_DETACHED;
            break;
        }
    }
    os_procfree(os, &p);
    o->ok = 1;
}

// Only GOG's image servers, over https: https://images-N.gog-statics.com/
static b32 iconurlok(Str url)
{
    Str pre = "https://images-";
    if (!startswith(url, pre)) {
        return 0;
    }
    Str rest = cuthead(url, pre.len);
    iz  n    = 0;
    for (; n<rest.len && digit(rest[n]); n++) {}
    rest = cuthead(rest, n);
    if (!n || n>2 || !startswith(rest, ".gog-statics.com/")) {
        return 0;
    }
    for (iz i = 0; i < url.len; i++) {
        u8 c = url[i];
        if (c<=' ' || c>=0x7f || c=='\\') return 0;
    }
    return endswith(url, ".png");
}

static Str iconpath(App *app, Arena *a, i64 id)
{
    Buf b(a, 128);
    print(&b, app->datadir);
    print(&b, "/cache/icons/");
    print(&b, id);
    print(&b, ".png");
    return finish(&b);
}

static void jobicon(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    App *app  = w->e->app;
    Str  path = iconpath(app, a, j->n[0]);
    o->n[0]   = j->n[0];  // the game, failed or not
    Str  png  = os_read(app->os, a, path, ICON_MAX);
    if (!png.data || !ispng(png)) {
        if (!iconurlok(j->s[0])) {
            o->err = "not an image address of GOG's";
            return;
        }
        HttpReq req = {};
        req.method  = "GET";
        req.url     = j->s[0];
        HttpResp r  = fetch(app->os, a, req, ICON_MAX, &w->cancel);
        if (r.err.data || r.status!=200 || !ispng(r.body)) {
            o->err = r.err.data ? r.err : Str{"not a PNG"};
            return;
        }
        png = r.body;
        savefile(app, *a, path, png);  // else fetched again next time
    }
    Image img = decodepng(a, png);
    if (img.err.data) {
        o->err = img.err;
        return;
    }
    o->data = {resample(a, img, ICON_PX), (iz)ICON_PX*ICON_PX*4};
    o->ok   = 1;
}

static JobOut runjob(Worker *w, Arena *a, JobSpec *j)
{
    JobOut o = {};
    App   *app = w->e->app;
    switch (j->kind) {
    case JOB_WAIT:
        __atomic_store_n(&w->slot.total, j->n[0], __ATOMIC_RELAXED);
        o.ok = !jobsleep(w, (i32)j->n[0]);
        break;
    case JOB_API:     jobapi(w, a, j, &o);     break;
    case JOB_IMPORT:  importxmls(app, *a); o.ok = 1; break;
    case JOB_LISTED:  joblisted(w, a, &o);     break;
    case JOB_LIBRARY: joblibrary(w, a, j, &o); break;
    case JOB_RESOLVE: jobresolve(w, a, j, &o); break;
    case JOB_ICONS:   jobicons(w, a, j, &o);   break;
    case JOB_SAVE:
        o.ok  = j->ref && savefile(app, *a, j->s[0], j->ref->blob);
        o.err = o.ok ? Str{} : concat(a, "could not save ", j->s[0]);
        break;
    case JOB_SCAN:    jobscan(w, a, j, &o);    break;
    case JOB_ICON:    jobicon(w, a, j, &o);    break;
    case JOB_FETCH:   jobfetch(w, a, j, &o);   break;
    case JOB_READBACK:jobreadback(w, a, j, &o);break;
    case JOB_DISCARD: jobdiscard(w, a, j, &o); break;
    case JOB_CHECK:   jobcheck(w, a, j, &o);   break;
    case JOB_VERIFY:  jobverify(w, a, j, &o);  break;
    case JOB_FINALIZE:jobfinalize(w, a, j, &o);break;
    case JOB_RECONCILE:jobreconcile(w, a, j, &o);break;
    case JOB_ADOPT:   jobadopt(w, a, j, &o);   break;
    case JOB_TRASHSTAT:jobtrashstat(w, a, j, &o);break;
    case JOB_TRASH:   jobtrash(w, a, j, &o);   break;
    case JOB_SWEEP:   jobsweep(w, a, j, &o);   break;
    case JOB_INSTALLS:jobinstalls(w, a, j, &o);break;
    case JOB_INSTALL: jobinstall(w, a, j, &o); break;
    case JOB_LOGIN:
        o.err = tokenlogin(app, *a, j->s[0]);
        o.err = o.err.data ? o.err : Str{};
        o.ok  = !o.err.data;
        break;
    default:
        o.err = "unknown job";
    }
    o.n[3] = j->n[3];
    return o;
}
