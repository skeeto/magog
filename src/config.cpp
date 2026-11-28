// Data folder: where magog keeps its credentials and cache, and the only
// place it writes so far
// This is free and unencumbered software released into the public domain.

// Whether path names something strictly inside the data directory:
// below it, with no empty, ".", or ".." components and no backslash or
// colon that could lead elsewhere.
static b32 indatadir(App *app, Str path)
{
    Str dir = app->datadir;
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

// Write a file under the data directory, which is the only place magog
// ever writes in this version. Refuses, at run time, any other path.
static b32 savefile(App *app, Arena scratch, Str path, Str data)
{
    if (!indatadir(app, path)) {
        print(app->err, "magog: refusing to write outside the data folder: ");
        print(app->err, path);
        putbyte(app->err, '\n');
        return 0;
    }
    Str dir = path;
    for (; dir.len && dir[dir.len-1]!='/'; dir.len--) {}
    os_mkdirs(app->os, scratch, cuttail(dir, 1));
    return os_write(app->os, scratch, path, data);
}

// The data folder itself, for the logs and locks kept in it.
static b32 makedatadir(App *app, Arena scratch)
{
    return app->datadir.len && os_mkdirs(app->os, scratch, app->datadir);
}

static Str tokenpath(App *app, Arena *a)
{
    return concat(a, app->datadir, "/token.json");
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
//                 "volume": 1234, "index": 5678, "allow": ["slug"]}]}
//
// A folder is read-only unless writable is true, and even then only
// while its volume and file index are the ones recorded when changes
// were allowed. An allow list, even an empty one, limits changes to
// those game folders. A config that can't be read makes every folder read-only.

struct LibConfig {
    Str        root;
    FileId     rootid;
    Slice<Str> allow;
    b32        limited;   // allow was given: only those, maybe none
    b32        writable;
};

struct Config {
    Slice<LibConfig> libs;
    Str              err;  // why it couldn't be read, null if it could
};

static Str configpath(App *app, Arena *a)
{
    return concat(a, app->datadir, "/config.json");
}

static Config parseconfig(Arena *perm, Str src)
{
    Config  r   = {};
    JsonDoc doc = jsonparse(perm, src);
    if (!doc.ok) {
        r.err = "config.json is not valid JSON";
        return r;
    }
    Json *libs = jsonget(doc.root, "libraries");
    for (iz i = 0; i < jsonlen(libs); i++) {
        Json     *j = jsonat(libs, i);
        LibConfig c = {};
        c.root      = jsonstr(jsonget(j, "root"));
        c.writable  = jsonbool(jsonget(j, "writable"), 0);
        i64 vol     = jsonint(jsonget(j, "volume"), -1);
        i64 idx     = jsonint(jsonget(j, "index"), -1);
        if (!c.root.len) {
            r = {};
            r.err = "config.json lists a library without a root";
            return r;
        }
        if (vol>=0 && idx>=0) {
            c.rootid.volume = (u64)vol;
            c.rootid.index  = (u64)idx;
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
            for (iz k = 0; k < jsonlen(allow); k++) {
                Json *e = jsonat(allow, k);
                if (e->type!=JSON_STRING || !e->str.len) {
                    r = {};
                    r.err = "config.json has an allow entry that isn't a name";
                    return r;
                }
                c.allow = push(perm, c.allow, e->str);
            }
        }
        r.libs = push(perm, r.libs, c);
    }
    return r;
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
        putend(&w);
    }
    putend(&w);
    putend(&w);
    putbyte(&b, '\n');
    return finish(&b);
}

// The saved config, empty if there is none yet.
static Config loadconfig(App *app, Arena *perm)
{
    Str src = os_read(app->os, perm, configpath(app, perm), 1<<20);
    if (!src.data) {
        Stat st = os_stat(app->os, *perm, configpath(app, perm));
        Config r = {};
        if (st.exists) {
            r.err = "config.json could not be read";
        }
        return r;
    }
    return parseconfig(perm, src);
}

static b32 saveconfig(App *app, Arena scratch, Config c)
{
    return savefile(app, scratch, configpath(app, &scratch), renderconfig(&scratch, c));
}
