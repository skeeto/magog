// Data folder: where magog keeps its credentials and cache, and the only
// place it writes so far
// This is free and unencumbered software released into the public domain.

// Whether path names something strictly inside the data directory:
// below it, with no empty, ".", or ".." components and no backslash or
// colon that could lead elsewhere.
static b32 inside(Str dir, Str path)
{
    if (!dir.len || path.len<=dir.len+1 || !startswith(path, dir) || path[dir.len]!='/') {
        return 0;
    }
    for (Str rest = cuthead(path, dir.len+1); rest.len;) {
        Cut c = cut(rest, '/');
        if (!c.head.len || c.head=="." || c.head==".." ||
                cut(c.head, '\\').ok || cut(c.head, ':').ok) {
            return 0;
        }
        if (c.ok && !c.tail.len) {
            return 0;  // trailing slash
        }
        rest = c.tail;
    }
    return 1;
}

static b32 indatadir(App *app, Str path)
{
    return inside(app->datadir, path);
}

// A token file directly in the token folder (--tokendir, by default the
// data folder): token.json, token.lock, and the token set aside.
static b32 intokendir(App *app, Str path)
{
    Str dir = app->tokendir;
    if (!inside(dir, path)) {
        return 0;
    }
    Str name = cuthead(path, dir.len+1);
    return !cut(name, '/').ok && startswith(name, "token");
}

// Write a file under the data directory, or a token file in the token
// folder, the only places magog writes outside a library. Refuses, at
// run time, any other path.
static b32 savefile(App *app, Arena scratch, Str path, Str data)
{
    if (intokendir(app, path) && !indatadir(app, path)) {
        return os_write(app->os, scratch, path, data);  // the folder exists
    }
    if (!indatadir(app, path)) {
        // Straight to stderr: this may run on any thread
        Buf b(&scratch);
        print(&b, "magog: refusing to write outside the data folder: ");
        print(&b, path);
        putbyte(&b, '\n');
        os_print(app->os, 2, finish(&b));
        return 0;
    }
    Str dir = path;
    for (; dir.len && dir[dir.len-1]!='/'; dir.len--) {}
    os_mkdirs(app->os, scratch, cuttail(dir, 1));
    return os_write(app->os, scratch, path, data);
}

// The data folder itself, for the logs and locks kept in it.
static b32 makedatadir(App *app, Arena scratch);

// Append one record, a line, to verify.log. Only the coordinator calls
// this, so records never interleave.
static b32 verifylog(App *app, Arena scratch, Str record)
{
    Str path = concat(&scratch, app->datadir, "/verify.log");
    if (!indatadir(app, path) || !makedatadir(app, scratch)) {
        return 0;
    }
    iz fd = os_logopen(app->os, scratch, path);
    if (fd == -1) {
        return 0;
    }
    Str line = endswith(record, "\n") ? record : concat(&scratch, record, "\n");
    b32 ok   = os_logwrite(app->os, fd, line) && os_logsync(app->os, fd);
    os_fclose(app->os, fd);
    return ok;
}

// Replace verify.log with a compacted copy (compactverified), atomically.
static b32 verifyrewrite(App *app, Arena scratch, Str text)
{
    Str path = concat(&scratch, app->datadir, "/verify.log");
    return indatadir(app, path) && os_write(app->os, scratch, path, text);
}

static b32 makedatadir(App *app, Arena scratch)
{
    return app->datadir.len && os_mkdirs(app->os, scratch, app->datadir);
}

// The data folder's logs folder, made if need be (installers' logs), or
// null if it can't be.
static Str makelogsdir(App *app, Arena *a)
{
    Str dir = concat(a, app->datadir, "/logs");
    return indatadir(app, dir) && os_mkdirs(app->os, *a, dir) ? dir : Str{};
}

// What every App needs before its first request.
static void appinit(App *app, Arena *perm)
{
    os_lockinit(&app->tokenlock);
    os_lockinit(&app->renewlock);
    os_lockinit(&app->fslock);
    os_lockinit(&app->spacelock);
    app->tokenmem  = carve(perm, 1<<16);
    app->tokenbase = app->tokenmem.beg;
}

// A lock file in an existing folder, waiting up to ms for another holder
// to let go, or less if c is stopped: -1 if it doesn't, or the folder is
// missing, so a lock that can never be taken fails at once.
static iz lockwait(App *app, Arena scratch, Str dir, Str name, i32 ms, Cancel *c)
{
    if (!os_stat(app->os, scratch, dir).isdir) {
        return -1;
    }
    Str path = concat(&scratch, concat(&scratch, dir, "/"), name);
    for (i32 waited = 0;; waited += 50) {
        iz h = os_lockfile(app->os, scratch, path);
        if (h!=-1 || waited>=ms || (c && __atomic_load_n(&c->stop, __ATOMIC_RELAXED))) {
            return h;
        }
        os_sleep(app->os, 50);
    }
}

enum : i32 {
    TOKEN_WAIT = 200*1000,  // longer than the slowest refresh can take
};

// token.lock, beside token.json: every writer of it holds this. The
// data folder is made if it holds them (another --tokendir must exist).
static iz tokenlock(App *app, Arena scratch, Cancel *c)
{
    if (app->tokendir==app->datadir && !makedatadir(app, scratch)) {
        return -1;
    }
    return lockwait(app, scratch, app->tokendir, "token.lock", TOKEN_WAIT, c);
}

enum : iz {
    LOCK_HELD   = -1,  // enginelock: another process has it, or it failed
    LOCK_NODATA = -2,  // enginelock: no data folder, and none can be made
};

// engine.lock in the data folder: one engine at a time, held until exit.
static iz enginelock(App *app, Arena scratch)
{
    if (!makedatadir(app, scratch)) {
        return LOCK_NODATA;
    }
    return lockwait(app, scratch, app->datadir, "engine.lock", 0, 0);
}

static Str tokenpath(App *app, Arena *a)
{
    return concat(a, app->tokendir, "/token.json");
}

// The cache file of a GOG API response, named after its URL.
static Str cachepath(App *app, Arena *a, Str url)
{
    Str name = cuthead(url, (iz)sizeof("https://")-1);
    Buf b(a);
    print(&b, app->datadir);
    print(&b, "/cache/");
    for (iz i = 0; i < name.len; i++) {
        u8 c = name[i];
        putbyte(&b, alnum(c) || c=='.' || c=='-' || c=='_' ? c : '_');
    }
    print(&b, ".json");
    return finish(&b);
}

// A checksum XML, kept by the MD5 of its file (32 hex digits).
static Str xmlpath(App *app, Arena *a, Str md5)
{
    Buf b(a);
    print(&b, app->datadir);
    print(&b, "/cache/xml/");
    print(&b, md5);
    print(&b, ".xml");
    return finish(&b);
}

// The cache file of one download, named after its manualUrl: what
// resolving it found (".json"). Earlier versions also kept its checksum
// XML there (".xml"), now kept by MD5 (xmlpath).
static Str filecache(App *app, Arena *a, Str url, Str ext)
{
    Buf b(a);
    print(&b, app->datadir);
    print(&b, "/cache/files/");
    for (iz i = 0; i < url.len; i++) {
        u8 c = url[i];
        putbyte(&b, alnum(c) || c=='.' || c=='-' || c=='_' ? c : '_');
    }
    print(&b, ext);
    return finish(&b);
}


// Whether path is strictly below dir, both absolute, in any letter case
// and with either separator, with no "." or ".." on the way. A relative
// path is never below an absolute folder.
static b32 belowdir(Str path, Str dir)
{
    iz given = dir.len;  // "/" strips to nothing, yet holds everything
    for (; dir.len && (dir[dir.len-1]=='/' || dir[dir.len-1]=='\\'); dir.len--) {}
    if (!given || path.len<=dir.len+1) {
        return 0;
    }
    for (iz i = 0; i < dir.len; i++) {
        u8 a = path[i]=='\\' ? '/' : lowercase(path[i]);
        u8 b = dir[i]=='\\'  ? '/' : lowercase(dir[i]);
        if (a != b) return 0;
    }
    u8 sep = path[dir.len];
    if (sep!='/' && sep!='\\') {
        return 0;
    }
    for (Str rest = cuthead(path, dir.len+1); rest.len;) {
        iz i = 0;
        for (; i<rest.len && rest[i]!='/' && rest[i]!='\\'; i++) {}
        Str c = takehead(rest, i);
        if (c=="." || c=="..") return 0;
        rest = cuthead(rest, i<rest.len ? i+1 : i);
    }
    return 1;
}


// config.json: the library folders and what magog may do in them
//
// {"libraries": [{"root": "F:/gog", "writable": false,
//                 "volume": 1234, "index": 5678, "allow": ["slug"],
//                 "filter": {"on": ["linux"], "off": ["windows"],
//                            "langs": ["English"]}}]}
//
// A folder is read-only unless writable is true, and even then only
// while its volume and file index are the ones recorded when changes
// were allowed. An allow list, even an empty one, limits changes to
// those game folders. A config that can't be read makes every folder read-only.
// The filter is the GUI's for that folder, as view.cpp names its switches.

// A folder of the library confirmed as a game's, though not named after
// its slug: its write target if the slug folder doesn't exist, else one
// of its other folders, which are scanned but never written to.
struct Alias {
    Str folder;  // as named on disk, one level below the root
    i64 game;    // the game's id
};

// A filter as saved: its switches on and off by name, and its
// languages, none meaning all. A switch named in neither keeps its
// default if it was added later, else is off (view.cpp's filterwords).
struct SavedFilter {
    Slice<Str> on;
    Slice<Str> off;
    Slice<Str> langs;
    b32        ok;  // one was saved
};

struct LibConfig {
    Str          root;
    FileId       rootid;
    Slice<Str>   allow;
    b32          limited;   // allow was given: only those, maybe none
    b32          writable;
    Slice<Alias> aliases;
    SavedFilter  filter;    // the GUI's for this folder, if ok
};

// The aliases as a scan job takes them: "<game id> <folder>" lines,
// at most ALIAS_BYTES of them. With a root of at most ROOT_BYTES, they
// fit a job (JOB_BYTES) with room for the filter's lists. Adding an
// alias past that is refused (aliasroom), and so is a longer root.
enum { ALIAS_BYTES = 2048, ROOT_BYTES = 1024 };

static b32 aliasroom(Slice<Alias> as, Str folder)
{
    iz total = folder.len + 22;
    for (iz i = 0; i < as.len; i++) {
        total += as[i].folder.len + 22;  // id, space, newline
    }
    return total <= ALIAS_BYTES;
}

static Str renderaliases(Arena *a, Slice<Alias> as)
{
    Buf b(a);
    iz  total = 0;
    for (iz i = 0; i < as.len; i++) {
        total += as[i].folder.len + 22;
        if (total > ALIAS_BYTES) break;
        print(&b, as[i].game);
        putbyte(&b, ' ');
        print(&b, as[i].folder);
        putbyte(&b, '\n');
    }
    return finish(&b);
}

static Slice<Alias> parsealiases(Arena *a, Str s)
{
    Slice<Alias> r = {};
    for (Str rest = s; rest.len;) {
        Cut line = cut(rest, '\n');
        rest = line.tail;
        Cut w = cut(line.head, ' ');
        Int id = parseint(w.head);
        if (w.ok && id.ok && id.val>0 && w.tail.len) {
            Alias al = {};
            al.game   = id.val;
            al.folder = w.tail;
            r = push(a, r, al);
        }
    }
    return r;
}

// An installed game's remembered program (installs.cpp's Program),
// found again by its path and arguments, else by its name.
struct RunChoice {
    i64 game;  // the registration's id
    Str name;
    Str path;
    Str args;
};

struct Config {
    Slice<LibConfig> libs;
    Slice<Str>       ignore;  // keys the user ignores (view.cpp's Marks)
    Slice<RunChoice> run;     // by game, one each
    i32              parallel; // downloads at once, 1 to 6, or 0: the default
    b32              names;   // syncs name every file (the Old view's index)
    Str              installdir;  // where Install puts games, or null: the
                                  //   default (install.cpp's installroot)
    Str              err;     // why it couldn't be read, null if it could
};

static Str configpath(App *app, Arena *a)
{
    return concat(a, app->datadir, "/config.json");
}

// A list of names, or null if any isn't a name.
static Slice<Str> namelist(Arena *perm, Json *j, b32 *ok)
{
    Slice<Str> r = {};
    if (j->type != JSON_ARRAY) {
        *ok = 0;
        return r;
    }
    for (Json *e = j->child; e; e = e->next) {
        if (e->type!=JSON_STRING || !e->str.len) {
            *ok = 0;
            return {};
        }
        r = push(perm, r, e->str);
    }
    return r;
}

// A library's filter: one malformed is as if none were saved, since it
// only changes what the GUI shows.
static SavedFilter parsefilter(Arena *perm, Json *j)
{
    SavedFilter r = {};
    if (j->type != JSON_OBJECT) {
        return r;
    }
    b32 ok = 1;
    r.on    = namelist(perm, jsonget(j, "on"), &ok);
    r.off   = namelist(perm, jsonget(j, "off"), &ok);
    r.langs = namelist(perm, jsonget(j, "langs"), &ok);
    if (!ok) {
        return {};
    }
    r.ok = 1;
    return r;
}

static Config parseconfig(Arena *perm, Str src)
{
    Config  r   = {};
    JsonDoc doc = jsonparse(perm, src);
    if (!doc.ok) {
        r.err = "config.json is not valid JSON";
        return r;
    }
    for (Json *j = jsonget(doc.root, "libraries")->child; j; j = j->next) {
        LibConfig c = {};
        c.root      = jsonstr(jsonget(j, "root"));
        c.writable  = jsonbool(jsonget(j, "writable"), 0);
        // Saved as signed integers, so any bit pattern round-trips
        Json *vol   = jsonget(j, "volume");
        Json *idx   = jsonget(j, "index");
        if (!c.root.len) {
            r = {};
            r.err = "config.json lists a library without a root";
            return r;
        }
        if (vol->type==JSON_NUMBER && idx->type==JSON_NUMBER) {
            c.rootid.volume = (u64)jsonint(vol, 0);
            c.rootid.index  = (u64)jsonint(idx, 0);
            c.rootid.ok     = 1;
        }
        c.writable &= c.rootid.ok;
        // Present but malformed must not mean "everything"
        Json *allow = jsonget(j, "allow");
        if (allow->type != JSON_MISSING) {
            if (allow->type != JSON_ARRAY) {
                r = {};
                r.err = "config.json has an allow that isn't a list";
                return r;
            }
            c.limited = 1;
            for (Json *e = allow->child; e; e = e->next) {
                if (e->type!=JSON_STRING || !e->str.len) {
                    r = {};
                    r.err = "config.json has an allow entry that isn't a name";
                    return r;
                }
                c.allow = push(perm, c.allow, e->str);
            }
        }
        // Folder names are checked where they're used (safename)
        for (Json *m = jsonget(j, "aliases")->child; m; m = m->next) {
            i64 id = jsonint(m, 0);
            if (m->key.len && id>0) {
                Alias al = {};
                al.folder = m->key;
                al.game   = id;
                c.aliases = push(perm, c.aliases, al);
            }
        }
        c.filter = parsefilter(perm, jsonget(j, "filter"));
        r.libs = push(perm, r.libs, c);
    }
    i64 par = jsonint(jsonget(doc.root, "parallel"), 0);
    r.parallel = par>=1 && par<=6 ? (i32)par : 0;  // 6: XFER_MAX, checked there
    r.names    = jsonbool(jsonget(doc.root, "names"), 0);
    r.installdir = jsonstr(jsonget(doc.root, "installdir"));  // checked where used
    for (Json *e = jsonget(doc.root, "ignore")->child; e; e = e->next) {
        Str k = jsonstr(e);
        if (k.len) {
            r.ignore = push(perm, r.ignore, k);
        }
    }
    for (Json *m = jsonget(doc.root, "run")->child; m; m = m->next) {
        Int       id = parseint(m->key);
        RunChoice rc = {};
        rc.game = id.ok ? id.val : 0;
        rc.name = jsonstr(jsonget(m, "name"));
        rc.path = jsonstr(jsonget(m, "path"));
        rc.args = jsonstr(jsonget(m, "args"));
        if (rc.game>0 && m->type==JSON_OBJECT && (rc.name.len || rc.path.len)) {
            r.run = push(perm, r.run, rc);
        }
    }
    return r;
}

// A game's remembered program, or null.
static RunChoice *findrun(Config *c, i64 game)
{
    for (iz i = 0; i < c->run.len; i++) {
        if (c->run[i].game == game) {
            return &c->run[i];
        }
    }
    return 0;
}

// Remember a game's program, in place of any before; with a null
// name and path, forget it.
static void setrun(Arena *a, Config *c, RunChoice rc)
{
    Slice<RunChoice> keep = {};
    for (iz i = 0; i < c->run.len; i++) {
        if (c->run[i].game != rc.game) {
            keep = push(a, keep, c->run[i]);
        }
    }
    if (rc.name.len || rc.path.len) {
        keep = push(a, keep, rc);
    }
    c->run = keep;
}

static void putnames(JsonOut *w, Str key, Slice<Str> names)
{
    putkey(w, key);
    putarray(w);
    for (iz i = 0; i < names.len; i++) {
        putstr(w, names[i]);
    }
    putend(w);
}

static Str renderconfig(Arena *a, Config c)
{
    Buf     b(a);
    JsonOut w = {&b};
    putobject(&w);
    putkey(&w, "libraries");
    putarray(&w);
    for (iz i = 0; i < c.libs.len; i++) {
        LibConfig *l = &c.libs[i];
        putobject(&w);
        putstrkey(&w, "root", l->root);
        putkey(&w, "writable");
        putbool(&w, l->writable && l->rootid.ok);
        if (l->rootid.ok) {
            putintkey(&w, "volume", (i64)l->rootid.volume);
            putintkey(&w, "index", (i64)l->rootid.index);
        }
        if (l->limited || l->allow.len) {
            putkey(&w, "allow");
            putarray(&w);
            for (iz k = 0; k < l->allow.len; k++) {
                putstr(&w, l->allow[k]);
            }
            putend(&w);
        }
        if (l->aliases.len) {
            putkey(&w, "aliases");
            putobject(&w);
            for (iz k = 0; k < l->aliases.len; k++) {
                putintkey(&w, l->aliases[k].folder, l->aliases[k].game);
            }
            putend(&w);
        }
        if (l->filter.ok) {
            putkey(&w, "filter");
            putobject(&w);
            putnames(&w, "on", l->filter.on);
            putnames(&w, "off", l->filter.off);
            putnames(&w, "langs", l->filter.langs);
            putend(&w);
        }
        putend(&w);
    }
    putend(&w);
    if (c.parallel) {
        putintkey(&w, "parallel", c.parallel);
    }
    if (c.names) {
        putkey(&w, "names");
        putbool(&w, 1);
    }
    if (c.installdir.len) {
        putstrkey(&w, "installdir", c.installdir);
    }
    if (c.ignore.len) {
        putkey(&w, "ignore");
        putarray(&w);
        for (iz i = 0; i < c.ignore.len; i++) {
            putstr(&w, c.ignore[i]);
        }
        putend(&w);
    }
    if (c.run.len) {
        putkey(&w, "run");
        putobject(&w);
        for (iz i = 0; i < c.run.len; i++) {
            RunChoice *rc = &c.run[i];
            u8 id[24];
            putkey(&w, idkeyin(id, rc->game));
            putobject(&w);
            putstrkey(&w, "name", rc->name);
            putstrkey(&w, "path", rc->path);
            putstrkey(&w, "args", rc->args);
            putend(&w);
        }
        putend(&w);
    }
    putend(&w);
    putbyte(&b, '\n');
    return finish(&b);
}

// The saved config, empty if there is none yet.
static Config loadconfig(App *app, Arena *perm)
{
    Str path = configpath(app, perm);
    Str src  = os_read(app->os, perm, path, 1<<20);
    if (!src.data) {
        Stat st = os_stat(app->os, *perm, path);
        Config r = {};
        if (st.exists) {
            r.err = "config.json could not be read";
        }
        return r;
    }
    return parseconfig(perm, src);
}

static b32 sameroot(Str a, Str b)
{
    for (; a.len>1 && (a[a.len-1]=='/' || a[a.len-1]=='\\'); a.len--) {}
    for (; b.len>1 && (b[b.len-1]=='/' || b[b.len-1]=='\\'); b.len--) {}
    if (a.len != b.len) {
        return 0;
    }
    for (iz i = 0; i < a.len; i++) {
        u8 x = a[i]=='\\' ? '/' : a[i];
        u8 y = b[i]=='\\' ? '/' : b[i];
        x = x>='A' && x<='Z' ? (u8)(x + 32) : x;
        y = y>='A' && y<='Z' ? (u8)(y + 32) : y;
        if (x != y) {
            return 0;
        }
    }
    return 1;
}

// The library folder in the config, or a new read-only entry for it.
static LibConfig *findlib(Arena *perm, Config *c, Str root)
{
    for (iz i = 0; i < c->libs.len; i++) {
        if (sameroot(c->libs[i].root, root)) {
            return c->libs.data + i;
        }
    }
    LibConfig l = {};
    l.root  = root;
    c->libs = push(perm, c->libs, l);
    return c->libs.data + c->libs.len - 1;
}

// The library folder's aliases as a scan job takes them, if it is in
// the config: unlike findlib, never adds it.
static Str rootaliases(Arena *a, Config *c, Str root)
{
    for (iz i = 0; i < c->libs.len; i++) {
        if (sameroot(c->libs[i].root, root)) {
            return renderaliases(a, c->libs[i].aliases);
        }
    }
    return {};
}

static b32 saveconfig(App *app, Arena scratch, Config c)
{
    if (c.err.len) {
        return 0;  // never write over a config.json that wasn't read
    }
    Str path = configpath(app, &scratch);
    Str text = renderconfig(&scratch, c);
    return savefile(app, scratch, path, text);
}
