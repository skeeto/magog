// Scan: compare a download folder with the library, reading only
// This is free and unencumbered software released into the public domain.

// Galaxy's partial downloads: <dir>/<slug>/!Temp/<slug>/<file>.download
// beside <file>.state. The .download is allocated at full size, and a
// .download without a .state was never started. The .state is a
// version byte (2) and a u32 count of 10 MiB chunks, then per chunk a
// record: its state (0 not started, 1 in progress, 2 done), a u32 count
// of sub-chunks, and one byte per sub-chunk. Galaxy writes one sub-chunk
// per chunk, flagged 1 unless not started: 00 01 00 00 00 00 for not
// started, 01 01 00 00 00 01 in progress, 02 01 00 00 00 01 done.

enum : u8 {
    CHUNK_TODO,
    CHUNK_STARTED,
    CHUNK_DONE,
};

struct ChunkStates {
    u8  *state;  // one per chunk
    i32  n;
    b32  ok;     // well formed, ending exactly after the last record
    b32  plain;  // every record in one of the three shapes Galaxy writes
};

static u32 load32(Str s, iz i)
{
    return (u32)s[i] | (u32)s[i+1]<<8 | (u32)s[i+2]<<16 | (u32)s[i+3]<<24;
}

static ChunkStates statedecode(Arena *a, Str s)
{
    ChunkStates r = {};
    if (s.len<5 || s[0]!=2) {
        return r;
    }
    u32 n = load32(s, 1);
    if (n > (u32)((s.len-5)/6)) {  // a record is at least 6 bytes
        return r;
    }
    u8 *state = alloc<u8>(a, n);
    b32 plain = 1;
    iz  i     = 5;
    for (u32 k = 0; k < n; k++) {
        if (s.len-i < 5) {
            return r;
        }
        u8  st = s[i];
        u32 m  = load32(s, i+1);
        i += 5;
        if (st>CHUNK_DONE || m>(u32)(s.len-i)) {
            return r;
        }
        plain &= m==1 && s[i]==(st!=CHUNK_TODO);
        state[k] = st;
        i += m;
    }
    if (i != s.len) {
        return r;
    }
    r.state = state;
    r.n     = (i32)n;
    r.ok    = 1;
    r.plain = plain;
    return r;
}

// A .state as Galaxy writes it, with each chunk done or not started:
// in-progress chunks are written as not started.
static Str stateencode(Arena *a, u8 *state, i32 n)
{
    Buf b(a, 5 + 6*(iz)n);
    putbyte(&b, 2);
    for (i32 i = 0; i < 4; i++) {
        putbyte(&b, (u8)((u32)n >> (8*i)));
    }
    for (i32 k = 0; k < n; k++) {
        b32 done = state[k] == CHUNK_DONE;
        putbyte(&b, done ? CHUNK_DONE : CHUNK_TODO);
        putbyte(&b, 1);  // one sub-chunk
        for (i32 i = 0; i < 3; i++) putbyte(&b, 0);
        putbyte(&b, (u8)done);
    }
    return finish(&b);
}

struct Partial {
    i64 size;      // of the .download
    i32 chunks;
    i32 done;
    i32 started;
    b32 hasstate;
    b32 valid;     // the .state could be read
};

static Partial parsestate(Arena scratch, Str state, i64 size)
{
    Partial r = {};
    r.size     = size;
    r.hasstate = state.data != 0;
    ChunkStates c = statedecode(&scratch, state);
    r.valid  = c.ok;
    r.chunks = c.n;
    for (i32 i = 0; i < c.n; i++) {
        r.done    += c.state[i] == CHUNK_DONE;
        r.started += c.state[i] == CHUNK_STARTED;
    }
    return r;
}

// Installer-looking file names, for spotting older versions.
static b32 installerlike(Str name)
{
    return endswithfold(name, ".exe") || endswithfold(name, ".bin") ||
           endswithfold(name, ".sh")  || endswithfold(name, ".pkg") ||
           endswithfold(name, ".dmg");
}

// Directory entries by case-folded name, since Windows and macOS file
// systems ignore case: a recased file is the same file.
static void addentry(Map<Dirent *> **m, Arena *a, Dirent *e)
{
    *upsert(m, foldcase(a, e->name), a) = e;
}

static Dirent *findentry(Map<Dirent *> **m, Arena scratch, Str name)
{
    Dirent **e = upsert(m, foldcase(&scratch, name), 0);
    return e ? *e : 0;
}

// What became of one expected file in the folder.
enum : i32 {
    FILE_OK,        // present with the expected size
    FILE_MISSING,
    FILE_SIZE,      // present with another size
    FILE_PARTIAL,   // a Galaxy partial download exists
    FILE_UNKNOWN,   // unresolved or of unknown size, so can't tell
};

struct FileState {
    i32     status;
    b32     wanted;    // passes the filter
    i64     size;      // of the local file, if present
    i64     mtime;
    b32     download;  // FILE_PARTIAL: a .download, else finished in !Temp
    b32     sparse;    // the local file is sparse: suspect, never OK
    Partial partial;   // of the .download
};

struct OldFile {
    i32 lister;    // a game listing this name, or -1 if none does
    b32 samesize;  // with lister: one of its files has this size
    Str name;
    i64 size;
    i64 mtime;
};

struct GameScan {
    i32            nwanted;   // files passing the filter
    b32            folder;    // its folder exists
    b32            complete;  // every wanted file is ok
    b32            allnamed;  // every file's name is known
    Slice<OldFile> old;       // installer-looking files GOG doesn't list,
                              //   in folder listing order
    Slice<OldFile> elsewhere; // installer-looking files another game
                              //   lists, so never old
};

struct Scan {
    Library   *lib;
    Str        root;
    b32        listed;  // the root could be listed
    FileState *files;   // one per lib->files
    GameScan  *games;   // one per lib->games
    Slice<Str> strays;  // folders matching no game, in listing order
};

// A folder given on the command line, without trailing separators, and
// a bare drive as the drive's root rather than its current directory.
static Str scanroot(Arena *a, Str dir)
{
    for (; dir.len>1 && (dir[dir.len-1]=='/' || dir[dir.len-1]=='\\'); dir.len--) {}
    if (dir.len==2 && dir[1]==':') {
        dir = concat(a, dir, "/");
    }
    return dir;
}

// Compare root with the library. Results go in perm; scratch must not
// overlap it.
static Scan scanfolder(Os *os, Arena *perm, Arena scratch, Library *lib, Filter *flt, Str root)
{
    Scan r = {};
    r.lib   = lib;
    r.root  = root;
    r.files = alloc<FileState>(perm, lib->files.len);
    r.games = alloc<GameScan>(perm, lib->games.len);

    Dirent *list = os_list(os, perm, root);
    r.listed = list || os_stat(os, scratch, root).isdir;  // empty is listed
    Map<Dirent *> *folders = 0;
    for (Dirent *e = list; e; e = e->next) {
        if (e->isdir) addentry(&folders, perm, e);
    }

    for (iz gi = 0; gi < lib->games.len; gi++) {
        Game     *g   = &lib->games[gi];
        GameScan *gs  = r.games + gi;
        Arena     tmp = scratch;
        Dirent   *fe  = safename(g->slug) ? findentry(&folders, tmp, g->slug) : 0;
        Str       dir = join(&tmp, root, fe ? fe->name : g->slug);
        gs->folder = fe != 0;

        Dirent        *entries = 0;
        Map<Dirent *> *local   = 0;
        Map<Dirent *> *parts   = 0;
        Str            tempdir = join(&tmp, join(&tmp, dir, "!Temp"), g->slug);
        if (gs->folder) {
            entries = os_list(os, perm, dir);
            for (Dirent *f = entries; f; f = f->next) {
                if (!f->isdir) addentry(&local, &tmp, f);
            }
            for (Dirent *f = os_list(os, &tmp, tempdir); f; f = f->next) {
                if (!f->isdir) addentry(&parts, &tmp, f);
            }
        }

        Map<b32> *known = 0;
        gs->allnamed = 1;
        for (i32 k = 0; k < g->nfile; k++) {
            LibFile *d = &lib->files[g->file+k];
            if (d->resolved) {
                *upsert(&known, foldcase(&tmp, d->filename), &tmp) = 1;
            } else {
                gs->allnamed = 0;
            }
        }

        gs->complete = 1;
        for (i32 k = 0; k < g->nfile; k++) {
            LibFile   *d  = &lib->files[g->file+k];
            FileState *fs = r.files + g->file + k;
            fs->wanted  = wanted(flt, d);
            gs->nwanted += fs->wanted;
            fs->status  = FILE_UNKNOWN;
            if (d->resolved) {
                Dirent *f  = findentry(&local, tmp, d->filename);
                Dirent *p  = findentry(&parts, tmp, d->filename);
                Str     dl = concat(&tmp, d->filename, ".download");
                Dirent *q  = findentry(&parts, tmp, dl);
                Str     sn = concat(&tmp, d->filename, ".state");
                Dirent *qs = findentry(&parts, tmp, sn);
                if (f) {
                    fs->size   = f->size;
                    fs->mtime  = f->mtime;
                    fs->sparse = f->sparse;
                }
                if (f && d->bytes<0) {
                    fs->status = FILE_UNKNOWN;
                } else if (f && f->size==d->bytes) {
                    fs->status = FILE_OK;
                } else if (f) {
                    fs->status = FILE_SIZE;
                } else if (q || p) {
                    fs->status   = FILE_PARTIAL;
                    fs->download = q != 0;
                    if (q) {
                        Str sp    = qs ? join(&tmp, tempdir, qs->name) : Str{};
                        Str state = qs ? os_read(os, &tmp, sp, 1<<20) : Str{};
                        fs->partial = parsestate(tmp, state, q->size);
                    }
                } else {
                    fs->status = FILE_MISSING;
                }
            }
            if (fs->wanted && fs->status!=FILE_OK) {
                gs->complete = 0;
            }
        }

        // Local installer-looking files GOG no longer lists
        for (Dirent *f = entries; f; f = f->next) {
            if (f->isdir || upsert(&known, foldcase(&tmp, f->name), 0) ||
                    !installerlike(f->name)) {
                continue;
            }
            OldFile o = {};
            o.lister = -1;
            o.name   = f->name;
            o.size   = f->size;
            o.mtime  = f->mtime;
            // Any product of any game listing the name makes it current
            // somewhere, perhaps at another size: never old
            Slice<i32> hits = lookupname(lib, tmp, f->name);
            for (iz h = 0; h < hits.len; h++) {
                LibFile *lf = &lib->files[hits[h]];
                if (o.lister<0 || (!o.samesize && lf->bytes==f->size)) {
                    o.lister   = lf->game;
                    o.samesize = lf->bytes == f->size;
                }
            }
            if (o.lister < 0) {
                gs->old = push(perm, gs->old, o);
            } else {
                gs->elsewhere = push(perm, gs->elsewhere, o);
            }
        }
    }

    for (Dirent *e = list; e; e = e->next) {
        if (e->isdir && !upsert(&lib->byslug, foldcase(&scratch, e->name), 0)) {
            r.strays = push(perm, r.strays, e->name);
        }
    }
    return r;
}
