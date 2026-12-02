// Safe file system changes: every name that comes from GOG, and every
// change under a library folder, passes through here
// This is free and unencumbered software released into the public domain.

// For a message: control bytes escaped, since a name refused for holding
// them mustn't drive the terminal it's reported to.
static Str escaped(Arena *a, Str s)
{
    Buf b(a, s.len*4);
    for (iz i = 0; i < s.len; i++) {
        if (s[i]<0x20 || s[i]==0x7f) {
            print(&b, "\\x");
            printhex(&b, s[i], 2);
        } else {
            putbyte(&b, s[i]);
        }
    }
    return finish(&b);
}

// Whether name is usable as one path component on every platform magog
// supports, with no way to reach outside its directory: not empty, "."
// or "..", none of <>:"/\|?* or control characters, no trailing dot or
// space, not a Windows device name (with or without an extension),
// valid UTF-8, at most 255 UTF-16 units and 255 bytes, and nothing like
// an 8.3 alias.
static b32 safename(Str name)
{
    if (!name.len || name=="." || name=="..") {
        return 0;
    }
    u8 last = name[name.len-1];
    if (last=='.' || last==' ') {
        return 0;
    }

    iz units = 0;
    for (iz i = 0; i < name.len;) {
        u8 c = name[i];
        if (c<0x20 || c==0x7f) {
            return 0;
        }
        switch (c) {
        case '<': case '>': case ':': case '"': case '/':
        case '\\': case '|': case '?': case '*':
            return 0;
        }
        // Like an 8.3 alias (PROGRA~1), which may name another file
        if (c=='~' && i+1<name.len && name[i+1]>='0' && name[i+1]<='9') {
            return 0;
        }
        // utf8decode passes invalid bytes through, so check strictly:
        // no stray bytes, overlong forms, surrogates or values past
        // U+10FFFF
        iz  at  = i;
        i32 r   = utf8decode(name, &i);
        iz  n   = i - at;
        i32 min = n==2 ? 0x80 : n==3 ? 0x800 : n==4 ? 0x10000 : 0;
        if ((c>=0x80 && n==1) || r<min || r>0x10ffff || (r>=0xd800 && r<=0xdfff)) {
            return 0;
        }
        units += r>0xffff ? 2 : 1;
    }
    if (units>255 || name.len>255) {
        return 0;  // NTFS counts UTF-16 units, ext4 and APFS bytes
    }

    // Device names: the part before the first dot, ignoring trailing
    // spaces, as Windows compares them
    Str stem = trimright(cut(name, '.').head);
    static Str devices[] = {"con", "prn", "aux", "nul", "conin$", "conout$"};
    for (iz i = 0; i < countof(devices); i++) {
        if (equalfold(stem, devices[i])) return 0;
    }
    if (stem.len==4 && (equalfold(takehead(stem, 3), "com") ||
                        equalfold(takehead(stem, 3), "lpt"))) {
        u8 d = stem[3];
        if (d>='0' && d<='9') return 0;
    }
    // COM and LPT with superscript 1, 2 or 3 (U+00B9, U+00B2, U+00B3)
    if (stem.len==5 && (equalfold(takehead(stem, 3), "com") ||
                        equalfold(takehead(stem, 3), "lpt")) &&
            stem[3]==0xc2 && (stem[4]==0xb9 || stem[4]==0xb2 || stem[4]==0xb3)) {
        return 0;
    }
    return 1;
}


// Changes under a library folder
//
// Every change magog makes in a library goes through one of the fs*
// functions below, each a single primitive that never replaces a file.
// Each checks, in order, before any change: that the folder allows
// changes (and the game folder is on the allowlist, if there is one);
// that each path stays inside the root, one safe name per component,
// short enough to stay usable; that no component is a link and the root
// is still the folder changes were allowed on; and the operation's own
// rule about which paths it may touch. Then a "begin" record goes to
// actions.log, synced to disk, the primitive runs, and its outcome is
// logged. A refusal is logged too, and makes no call that changes
// anything. Any thread may call them: each holds app->fslock from its
// checks to its last log record. A worker uses its own copy of the Fs,
// with err null, and reads why after a refusal.

enum : iz {
    FS_MAXPATH = 240,   // UTF-16 units of anything magog creates, so an
                        // installer in old/<date>/ stays runnable
    FS_MAXTEMP = 1000,  // inside a game's !Temp, never run: Galaxy's
                        // paths there name the game three times
};

// What the copies of one Fs share and change, under app->fslock.
struct FsShared {
    Os       *os;
    Arena     mem;       // a carve, then a region of its own (fsmark)
    Map<b32> *newdirs;   // game folders magog may create (folded names)
    Map<b32> *created;   // directories magog created, which alone may be
                         //   removed (folded relative paths)
    Map<b32> *doomed;    // files the user confirmed recycling or deleting
                         //   (folded relative paths), each one attempt
};

struct Fs {
    App      *app;
    FsShared *sh;
    Str       root;      // absolute, forward slashes, no trailing slash
    FileId    rootid;    // the root's identity when changes were allowed
    b32       writable;  // changes allowed at all
    b32       limited;   // only the game folders in only may change
    Map<b32> *only;      // folded game folder names, fixed once made
    Out      *err;       // where refusals are reported, or null
    Str       why;       // the last refusal, a static string
    Faults   *faults;    // the fault plan for this folder, or null
};

// The path's components, or none if any is unsafe.
static Slice<Str> fssplit(Arena *a, Str rel)
{
    Slice<Str> r = {};
    if (!rel.len) {
        return r;
    }
    for (Str s = rel;;) {
        Cut c = cut(s, '/');
        if (!safename(c.head)) {
            return {};
        }
        r = push(a, r, c.head);
        if (!c.ok) {
            return r;
        }
        s = c.tail;
    }
}

static iz utf16len(Str s)
{
    iz n = 0;
    for (iz i = 0; i < s.len;) {
        n += utf8decode(s, &i)>0xffff ? 2 : 1;
    }
    return n;
}

// Whether the allowlist, if any, lets this game folder change.
static b32 folderallowed(Fs *fs, Arena scratch, Str folder)
{
    return !fs->limited || upsert(&fs->only, foldcase(&scratch, folder), 0);
}

// An old/ subfolder: YYYY-MM-DD, perhaps with -N after it.
static b32 olddate(Str s)
{
    if (s.len < 10) {
        return 0;
    }
    for (iz i = 0; i < 10; i++) {
        b32 dash = i==4 || i==7;
        if (dash ? s[i]!='-' : !digit(s[i])) {
            return 0;
        }
    }
    Str n = cuthead(s, 10);
    if (!n.len) {
        return 1;
    }
    Int v = parseint(cuthead(n, 1));
    return n[0]=='-' && n.len>1 && digit(n[1]) && v.ok && v.val>1;
}

// magog's own name for a partial before it becomes <file>.download.
static b32 owntemp(Str name)
{
    Cut c = {};
    for (iz i = name.len-1; i >= 0; i--) {
        if (name[i] == '.') {
            c.head = takehead(name, i);
            c.tail = cuthead(name, i+1);
            c.ok   = 1;
            break;
        }
    }
    if (!c.ok || !c.head.len || !startswith(c.tail, "magog-") || c.tail.len==6) {
        return 0;
    }
    for (iz i = 6; i < c.tail.len; i++) {
        if (!alnum(c.tail[i])) return 0;
    }
    return 1;
}

static Str ownbase(Str name)  // <file> of <file>.magog-<id>
{
    iz i = name.len - 1;
    for (; i>=0 && name[i]!='.'; i--) {}
    return takehead(name, i);
}

static b32 istemp(Str s)
{
    return equalfold(s, "!Temp");
}

// Inside !Temp/<slug>/: a partial's names.
static b32 partialname(Str n)
{
    return owntemp(n) || (endswith(n, ".download") && n.len>9) ||
           (endswith(n, ".state") && n.len>6);
}

enum : i32 {
    FS_MKDIR, FS_CREATE, FS_UPDATE, FS_STAGE, FS_PLACE, FS_ARCHIVE,
    FS_LINK, FS_REMOVE, FS_RMDIR, FS_DROP, FS_TRASH, FS_DELETE,
};

static Str fsopname(i32 op)
{
    static Str names[] = {
        "mkdir", "create", "update", "stage", "place", "archive",
        "link", "remove", "rmdir", "drop", "trash", "delete",
    };
    return names[op];
}

// Whether the operation's rule allows it, on paths already split into
// safe components. to is empty for one-path operations.
static Str fsrule(Fs *fs, Arena *a, i32 op, Slice<Str> p, Slice<Str> to, b32 hasid)
{
    iz n = p.len;
    switch (op) {
    case FS_MKDIR:
    case FS_RMDIR:
        if (n == 1) {
            if (op==FS_MKDIR && !upsert(&fs->sh->newdirs, foldcase(a, p[0]), 0)) {
                return "not a game folder magog may create";
            }
            return {};
        } else if (n==2 && (istemp(p[1]) || p[1]=="old")) {
            return {};
        } else if (n==3 && istemp(p[1])) {
            return {};
        } else if (n==3 && p[1]=="old" && olddate(p[2])) {
            return {};
        }
        return "not a folder magog makes";
    case FS_CREATE:
        if (n==4 && istemp(p[1]) && owntemp(p[3])) {
            return {};
        }
        return "not a new partial";
    case FS_UPDATE:
    case FS_REMOVE:
        if (!hasid) {
            return "not a file magog recorded";
        } else if (n==4 && istemp(p[1]) && partialname(p[3])) {
            return {};
        }
        return "not a partial";
    case FS_DROP:
        if (!hasid) {
            return "not a file magog recorded";
        } else if (n==4 && istemp(p[1]) && !partialname(p[3])) {
            return {};
        }
        return "not a finished download in !Temp";
    case FS_STAGE:
        if (!hasid) {
            return "not a file magog recorded";
        } else if (n!=4 || to.len!=4 || !istemp(p[1]) || p[0]!=to[0] ||
                   p[1]!=to[1] || p[2]!=to[2]) {
            return "not a rename inside !Temp";
        } else if (owntemp(p[3]) && !endswith(p[3], "s") &&
                   to[3]==concat(a, ownbase(p[3]), ".download")) {
            return {};
        } else if (owntemp(p[3]) && endswith(p[3], "s") &&
                   to[3]==concat(a, ownbase(p[3]), ".state")) {
            return {};
        } else if (endswith(p[3], ".download") && to[3]==cuttail(p[3], 9) &&
                   !partialname(to[3])) {
            return {};
        }
        return "not a step from partial to finished";
    case FS_PLACE:
        if (!hasid) {
            return "not a file magog recorded";
        } else if (n==4 && to.len==2 && istemp(p[1]) && p[0]==to[0] &&
                   p[3]==to[1] && !partialname(to[1])) {
            return {};
        }
        return "not a finished download going into its folder";
    case FS_ARCHIVE:
    case FS_LINK:
        if (!hasid) {
            return "not a file magog recorded";
        } else if (n==2 && to.len==4 && p[0]==to[0] && to[1]=="old" &&
                   olddate(to[2]) && p[1]==to[3]) {
            return {};
        }
        return "not a file going into old/<date>/";
    case FS_TRASH:
    case FS_DELETE:
        // Only files the user confirmed, which fsbegin checks
        if (!hasid) {
            return "not a file magog identified";
        } else if (n==2 && !istemp(p[1]) && p[1]!="old") {
            return {};
        } else if (n==4 && p[1]=="old" && olddate(p[2])) {
            return {};
        }
        return "not a file in a game folder or its old/";
    }
    return "unknown operation";
}

static void fslogid(JsonOut *w, Str key, FileId id)
{
    if (id.ok) {
        Buf *b = w->b;
        putkey(w, key);
        putsep(w);
        putbyte(b, '"');
        print(b, (i64)id.volume);
        putbyte(b, ':');
        print(b, (i64)id.index);
        putbyte(b, '"');
    }
}

// Append one record to actions.log and sync it. 0 if it could not be
// written, in which case nothing may be done.
static b32 actlog(App *app, Arena scratch, Str record)
{
    if (!app->actlogok) {
        Str path = concat(&scratch, app->datadir, "/actions.log");
        if (!indatadir(app, path) || !makedatadir(app, scratch)) {
            return 0;
        }
        app->actlog   = os_logopen(app->os, scratch, path);
        app->actlogok = app->actlog != -1;
        if (!app->actlogok) {
            return 0;
        }
    }
    return os_logwrite(app->os, app->actlog, record) &&
           os_logsync(app->os, app->actlog);
}

struct FsAct {
    Str        rel;
    Str        to;
    Slice<Str> p;
    Slice<Str> q;
    i64        seq;
    b32        ok;  // checked and logged: go ahead
};

static Str fsrecord(Arena *a, Fs *fs, i32 op, i64 seq, Str state, Str rel, Str to, FileId id, Str why)
{
    Buf     b(a);
    JsonOut w = {&b};
    putobject(&w);
    putintkey(&w, "seq", seq);
    putintkey(&w, "t", os_time(fs->app->os));
    putstrkey(&w, "op", fsopname(op));
    putstrkey(&w, "state", state);
    putstrkey(&w, "root", fs->root);
    putstrkey(&w, "path", rel);
    if (to.data) {
        putstrkey(&w, "to", to);
    }
    fslogid(&w, "id", id);
    if (why.data) {
        putstrkey(&w, "why", why);
    }
    putend(&w);
    putbyte(&b, '\n');
    return finish(&b);
}

// Run every check, then log the beginning. On a refusal, log it and
// report it on standard error.
static FsAct fsbegin(Fs *fs, Arena *a, i32 op, Str rel, Str to, FileId id)
{
    FsAct r   = {};
    App  *app = fs->app;
    r.rel = rel;
    r.to  = to;
    r.p   = fssplit(a, rel);
    r.q   = to.data ? fssplit(a, to) : Slice<Str>{};
    r.seq = ++app->actseq;

    Str why = {};
    if (!fs->writable) {
        why = "read-only";
    } else if (!r.p.len || (to.data && !r.q.len)) {
        why = "not a safe path inside the folder";
    } else if (fs->limited && !upsert(&fs->only, foldcase(a, r.p[0]), 0)) {
        why = "not on the allowlist";
    } else if (fs->limited && r.q.len && !upsert(&fs->only, foldcase(a, r.q[0]), 0)) {
        why = "not on the allowlist";
    }

    Str full = {};
    Str dest = {};
    if (!why.data) {
        full = join(a, fs->root, rel);
        dest = to.data ? join(a, fs->root, to) : Str{};
        b32        creates = op==FS_MKDIR || op==FS_CREATE || dest.data;
        Str        made    = dest.data ? dest : full;
        Slice<Str> parts   = dest.data ? r.q : r.p;
        b32        temp    = parts.len>=2 && equalfold(parts[1], "!Temp");
        if (creates && utf16len(made)>(temp ? FS_MAXTEMP : FS_MAXPATH)) {
            why = "path too long";
        }
    }
    if (!why.data) {
        why = fsrule(fs, a, op, r.p, r.q, id.ok);
    }
    if (!why.data && op==FS_RMDIR && !upsert(&fs->sh->created, foldcase(a, rel), 0)) {
        why = "not a folder this plan created";
    }
    if (!why.data && (op==FS_TRASH || op==FS_DELETE)) {
        b32 *d = upsert(&fs->sh->doomed, foldcase(a, rel), 0);
        if (!d || !*d) {
            why = "not a file you confirmed";
        }
    }
    if (!why.data) {
        FileId now = os_fileid(app->os, *a, fs->root);
        if (!sameid(now, fs->rootid) || now.reparse || !now.isdir) {
            why = "the folder is no longer the one changes were allowed on";
        } else if (os_haslink(app->os, *a, full, fs->root.len) ||
                   (dest.data && os_haslink(app->os, *a, dest, fs->root.len))) {
            why = "a link is in the way";
        }
    }

    fs->why = why;
    if (why.data) {
        Str rec = fsrecord(a, fs, op, r.seq, "refused", rel, to, id, why);
        actlog(app, *a, rec);
        if (fs->err) {
            print(fs->err, "magog: refused to ");
            print(fs->err, fsopname(op));
            print(fs->err, " ");
            print(fs->err, escaped(a, rel));
            print(fs->err, ": ");
            print(fs->err, why);
            putbyte(fs->err, '\n');
        }
        return r;
    }
    r.rel = full;
    r.to  = dest;
    Str rec = fsrecord(a, fs, op, r.seq, "begin", rel, to, id, {});
    r.ok = actlog(app, *a, rec);
    if (!r.ok) {
        fs->why = "could not write actions.log, so changed nothing";
        if (fs->err) {
            print(fs->err, "magog: ");
            print(fs->err, fs->why);
            putbyte(fs->err, '\n');
        }
    }
    return r;
}

// Whether some folder from path up to its drive (or /) is the folder
// with identity id.
static b32 hasancestor(App *app, Arena scratch, Str path, FileId id)
{
    if (!id.ok) {
        return 0;
    }
    for (iz end = path.len; end > 0; end--) {
        if (end<path.len && path[end]!='/') {
            continue;
        }
        Str    dir = takehead(path, end);
        b32    top = dir.len==2 && dir[1]==':';
        Str    at  = top ? concat(&scratch, dir, "/") : dir;
        FileId now = os_fileid(app->os, scratch, at);
        if (sameid(now, id)) {
            return 1;
        }
    }
    FileId top = os_fileid(app->os, scratch, "/");
    return path.len && path[0]=='/' && sameid(top, id);
}

// What magog may change in a library folder, by its config. A folder
// holding the data folder or inside it, by identity, is always
// read-only, as is a relative one or one with . or .. or an 8.3 name.
static Fs *libfs(App *app, Arena *perm, LibConfig *c)
{
    Fs *fs = alloc<Fs>(perm);
    fs->app      = app;
    fs->sh       = alloc<FsShared>(perm);
    fs->sh->os   = app->os;
    fs->sh->mem  = carve(perm, 1<<20);
    fs->err      = app->err;
    fs->root     = c->root;
    b32 trimmed = 0;
    for (; fs->root.len>1 && fs->root[fs->root.len-1]=='/'; fs->root.len--) {
        trimmed = 1;
    }
    if (trimmed && fs->root.len==2 && fs->root[1]==':') {
        fs->root.len++;  // F:/ is the drive, F: is wherever F: is now
    }
    fs->rootid   = c->rootid;
    fs->writable = c->writable && c->rootid.ok;
    fs->limited  = c->limited || c->allow.len;
    for (iz i = 0; i < c->allow.len; i++) {
        *upsert(&fs->only, foldcase(perm, c->allow[i]), perm) = 1;
    }

    Str  r        = fs->root;
    b32  plain    = 1;
    for (Cut p = {{}, r, 1}; p.ok;) {
        p = cut(p.tail, '/');
        plain &= p.head!="." && p.head!=".." && !cut(p.head, '~').ok &&
                 !cut(p.head, '\\').ok;
    }
    FileId data   = os_fileid(app->os, *perm, app->datadir);
    FileId here   = os_fileid(app->os, *perm, r);
    Str    mark   = concat(perm, r, "/.magog-fixture");
    Str    why    = {};
    if (!absolute(r)) {
        why = "it is not an absolute path";
    } else if (!plain) {
        why = "it has a ., .., 8.3 or backslashed name in it";
    } else if (os_stat(app->os, *perm, mark).exists) {
        why = "it is a test fixture";
    } else if (equalfold(app->datadir, r) || belowdir(app->datadir, r) ||
               belowdir(r, app->datadir) ||
               hasancestor(app, *perm, app->datadir, here) ||
               hasancestor(app, *perm, r, data)) {
        why = "it holds magog's data folder, or is inside it";
    }
    if (why.data && fs->writable) {
        print(app->err, "magog: won't change ");
        print(app->err, r);
        print(app->err, ", since ");
        print(app->err, why);
        putbyte(app->err, '\n');
    }
    fs->writable &= !why.data;
    fs->why       = why;
    return fs;
}

static b32 fsend(Fs *fs, Arena a, i32 op, FsAct *act, b32 ok)
{
    Str rec = fsrecord(&a, fs, op, act->seq, ok ? Str{"ok"} : Str{"fail"},
                       {}, {}, {}, {});
    actlog(fs->app, a, rec);
    return ok;
}

// Set a path's mark in one of the shared maps. The shared arena is
// fixed and lasts the session, so a path already there costs nothing
// and a cleared mark is never added.
static void fsmark(FsShared *sh, Map<b32> **m, Str rel, b32 on)
{
    // Marks are never freed, and a large first mirror makes thousands:
    // past the first carve, a region that grows, reserved once and kept
    // for the run, as the FsShared is
    iz need = rel.len + (iz)sizeof(Map<b32>) + 64;
    if (!sh->mem.region && !fits(&sh->mem, need)) {
        iz      cap = sizeof(void *)==8 ? (iz)1<<30 : (iz)64<<20;
        Region *r   = os_reserve(sh->os, cap);
        if (r) {
            sh->mem = newarena(r);  // the old marks stay where they are
        }
    }
    byte *mark = sh->mem.beg;
    Str   key  = foldcase(&sh->mem, rel);
    b32  *v    = upsert(m, key, 0);
    if (v) {
        sh->mem.beg = mark;  // already present: the copy is dropped
        *v = on;
    } else if (on) {
        *upsert(m, key, &sh->mem) = 1;
    } else {
        sh->mem.beg = mark;
    }
}

// A game folder magog may create, for the planner.
static void fsnewdir(Fs *fs, Str folder)
{
    os_lock(&fs->app->fslock);
    FsShared *sh = fs->sh;
    fsmark(sh, &sh->newdirs, folder, 1);
    os_unlock(&fs->app->fslock);
}

// A directory magog created in an earlier run, as its queue recorded,
// which it may now remove once empty.
static void fscreated(Fs *fs, Str rel)
{
    os_lock(&fs->app->fslock);
    FsShared *sh = fs->sh;
    fsmark(sh, &sh->created, rel, 1);
    os_unlock(&fs->app->fslock);
}

static b32 fsmkdir(Fs *fs, Arena scratch, Str rel)
{
    os_lock(&fs->app->fslock);
    FsAct act = fsbegin(fs, &scratch, FS_MKDIR, rel, {}, {});
    b32   ok  = act.ok && os_mkdir(fs->app->os, scratch, act.rel);
    if (ok) {
        FsShared *sh = fs->sh;
        fsmark(sh, &sh->created, rel, 1);
    }
    ok = act.ok && fsend(fs, scratch, FS_MKDIR, &act, ok);
    os_unlock(&fs->app->fslock);
    return ok;
}

// A new file for a partial, open for writing, or -1.
static iz fscreate(Fs *fs, Arena scratch, Str rel)
{
    os_lock(&fs->app->fslock);
    FsAct act = fsbegin(fs, &scratch, FS_CREATE, rel, {}, {});
    iz    f   = act.ok ? os_fopen(fs->app->os, scratch, act.rel, FOPEN_CREATE) : -1;
    if (act.ok) {
        fsend(fs, scratch, FS_CREATE, &act, f != -1);
    }
    os_unlock(&fs->app->fslock);
    return f;
}

// One of magog's partials, open for writing, or -1 if it is not the
// file want names.
static iz fsupdate(Fs *fs, Arena scratch, Str rel, FileId want)
{
    os_lock(&fs->app->fslock);
    FsAct act = fsbegin(fs, &scratch, FS_UPDATE, rel, {}, want);
    Os   *os  = fs->app->os;
    iz    f   = act.ok ? os_fopen(os, scratch, act.rel, FOPEN_UPDATE) : -1;
    if (f!=-1 && !sameid(os_ffileid(os, f), want)) {
        os_fclose(os, f);
        f = -1;
    }
    if (act.ok) {
        fsend(fs, scratch, FS_UPDATE, &act, f != -1);
    }
    os_unlock(&fs->app->fslock);
    return f;
}

static b32 fsrename(Fs *fs, Arena scratch, i32 op, Str from, Str to, FileId want)
{
    os_lock(&fs->app->fslock);
    FsAct act = fsbegin(fs, &scratch, op, from, to, want);
    b32   ok  = act.ok && os_move(fs->app->os, scratch, act.rel, act.to, want);
    ok = act.ok && fsend(fs, scratch, op, &act, ok);
    os_unlock(&fs->app->fslock);
    return ok;
}

// <file>.magog-<id> to <file>.download, or <file>.download to <file>,
// inside !Temp/<slug>/.
static b32 fsstage(Fs *fs, Arena scratch, Str from, Str to, FileId want)
{
    return fsrename(fs, scratch, FS_STAGE, from, to, want);
}

// A finished file from !Temp/<slug>/ into its game folder.
static b32 fsplace(Fs *fs, Arena scratch, Str from, Str to, FileId want)
{
    return fsrename(fs, scratch, FS_PLACE, from, to, want);
}

// A file of the game folder into old/<date>/.
static b32 fsarchive(Fs *fs, Arena scratch, Str from, Str to, FileId want)
{
    return fsrename(fs, scratch, FS_ARCHIVE, from, to, want);
}

// A hard link in old/<date>/ to a file of the game folder, which must be
// the file want names, as the new link must be too.
static b32 fslink(Fs *fs, Arena scratch, Str existing, Str link, FileId want)
{
    os_lock(&fs->app->fslock);
    FsAct act = fsbegin(fs, &scratch, FS_LINK, existing, link, want);
    Os   *os  = fs->app->os;
    b32   ok  = act.ok && sameid(os_fileid(os, scratch, act.rel), want) &&
                os_hardlink(os, scratch, act.rel, act.to);
    ok = ok && sameid(os_fileid(os, scratch, act.to), want);
    ok = act.ok && fsend(fs, scratch, FS_LINK, &act, ok);
    os_unlock(&fs->app->fslock);
    return ok;
}

static b32 fsdelete(Fs *fs, Arena scratch, i32 op, Str rel, FileId want)
{
    os_lock(&fs->app->fslock);
    FsAct act = fsbegin(fs, &scratch, op, rel, {}, want);
    b32   ok  = act.ok && os_remove(fs->app->os, scratch, act.rel, want);
    ok = act.ok && fsend(fs, scratch, op, &act, ok);
    os_unlock(&fs->app->fslock);
    return ok;
}

// One of magog's own partials, which must be the file want names.
static b32 fsremove(Fs *fs, Arena scratch, Str rel, FileId want)
{
    return fsdelete(fs, scratch, FS_REMOVE, rel, want);
}

// One of magog's own finished downloads in !Temp, which must be the file
// want names: identical to the one in place, or out of date.
static b32 fsdrop(Fs *fs, Arena scratch, Str rel, FileId want)
{
    return fsdelete(fs, scratch, FS_DROP, rel, want);
}

// Confirm (on) or withdraw a file the user chose to recycle or delete.
static void fsdoomed(Fs *fs, Str rel, b32 on)
{
    os_lock(&fs->app->fslock);
    FsShared *sh = fs->sh;
    fsmark(sh, &sh->doomed, rel, on);
    os_unlock(&fs->app->fslock);
}

static Str trashwhy(i32 r)
{
    switch (r) {
    case TRASH_OK:      return {};
    case TRASH_NOTFILE: return "not the file that was confirmed";
    case TRASH_TOOLONG: return "path too long for the " MAGOG_BIN;
    case TRASH_TOOBIG:  return "too big for the " MAGOG_BIN;
    case TRASH_NUKE:    return "the " MAGOG_BIN " on this drive deletes at once";
    case TRASH_NOBIN:   return "the " MAGOG_BIN "'s size is unknown";
    case TRASH_NUKED:   return "DELETED FOR GOOD, NOT RECYCLED";
    }
    return "the " MAGOG_BIN " refused it";
}

// Recycle a file the user confirmed, which must be the file want names:
// a TRASH_* code, or -1 if refused (fs->why says why). Its confirmation
// is used up either way.
static i32 fstrash(Fs *fs, Arena scratch, Str rel, FileId want)
{
    os_lock(&fs->app->fslock);
    FsAct act = fsbegin(fs, &scratch, FS_TRASH, rel, {}, want);
    i32   r   = -1;
    if (act.ok) {
        r = os_trash(fs->app->os, scratch, act.rel, want, 0);
        Str why = trashwhy(r);
        Str rec = fsrecord(&scratch, fs, FS_TRASH, act.seq,
                           r==TRASH_OK ? Str{"ok"} : Str{"fail"}, {}, {}, {}, why);
        actlog(fs->app, scratch, rec);
        fs->why = why;
    }
    FsShared *sh = fs->sh;
    fsmark(sh, &sh->doomed, rel, 0);
    os_unlock(&fs->app->fslock);
    return r;
}

// Delete for good a file the user confirmed twice, which must be the
// file want names. Its confirmation is used up either way.
static b32 fsdeletefile(Fs *fs, Arena scratch, Str rel, FileId want)
{
    os_lock(&fs->app->fslock);
    FsAct act = fsbegin(fs, &scratch, FS_DELETE, rel, {}, want);
    b32   ok  = act.ok && os_remove(fs->app->os, scratch, act.rel, want);
    ok = act.ok && fsend(fs, scratch, FS_DELETE, &act, ok);
    FsShared *sh = fs->sh;
    fsmark(sh, &sh->doomed, rel, 0);
    os_unlock(&fs->app->fslock);
    return ok;
}

// An empty directory magog created.
static b32 fsrmdir(Fs *fs, Arena scratch, Str rel)
{
    os_lock(&fs->app->fslock);
    FsAct act = fsbegin(fs, &scratch, FS_RMDIR, rel, {}, {});
    b32   ok  = act.ok && os_rmdir(fs->app->os, scratch, act.rel);
    ok = act.ok && fsend(fs, scratch, FS_RMDIR, &act, ok);
    os_unlock(&fs->app->fslock);
    return ok;
}
