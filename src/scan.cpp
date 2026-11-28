// Scan: compare a download folder with the library, reading only
// This is free and unencumbered software released into the public domain.

// Galaxy's partial downloads: <dir>/<slug>/!Temp/<slug>/<file>.download
// beside <file>.state. The .download file is allocated at full size; the
// .state file is a count (u32 after a tag byte) followed by six-byte
// records, one per 10 MiB chunk, whose first byte is 0 for not yet
// fetched, 1 for in progress, and 2 for done. Files without a .state
// appear to be complete but not yet moved into place.
struct Partial {
    i64 size;
    i32 chunks;
    i32 done;
    i32 started;
    b32 hasstate;
};

static Partial parsestate(Str state, i64 size)
{
    Partial r = {};
    r.size     = size;
    r.hasstate = state.data != 0;
    if (state.len < 5) {
        return r;
    }
    i64 n = state[1] | state[2]<<8 | state[3]<<16 | (i64)state[4]<<24;
    if (n > (state.len-5)/6) {
        return r;
    }
    r.chunks = (i32)n;
    for (i64 i = 0; i < n; i++) {
        switch (state[5 + 6*i]) {
        case 2: r.done++;    break;
        case 1: r.started++; break;
        }
    }
    return r;
}

// Installer-looking file names, for spotting older versions.
static b32 installerlike(Str name)
{
    return endswith(name, ".exe") || endswith(name, ".bin") ||
           endswith(name, ".sh")  || endswith(name, ".pkg") ||
           endswith(name, ".dmg");
}

// What became of one expected file in the folder.
enum : i32 {
    FILE_OK,        // present with the expected size
    FILE_MISSING,
    FILE_SIZE,      // present with another size
    FILE_PARTIAL,   // a Galaxy partial download exists
    FILE_UNKNOWN,   // could not be resolved, so can't tell
};

struct FileState {
    i32     status;
    b32     wanted;    // passes the filter
    i64     size;      // of the local file, if present
    i64     mtime;
    b32     download;  // FILE_PARTIAL: a .download, else finished in !Temp
    Partial partial;   // of the .download
};

struct OldFile {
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
    r.listed = list != 0;
    Map<Dirent *> *folders = 0;
    for (Dirent *e = list; e; e = e->next) {
        if (e->isdir) *upsert(&folders, e->name, perm) = e;
    }

    for (iz gi = 0; gi < lib->games.len; gi++) {
        Game     *g   = &lib->games[gi];
        GameScan *gs  = r.games + gi;
        Arena     tmp = scratch;
        Str       dir = join(&tmp, root, g->slug);
        gs->folder = upsert(&folders, g->slug, 0) != 0;

        Dirent        *entries = 0;
        Map<Dirent *> *local   = 0;
        Map<Dirent *> *parts   = 0;
        Str            tempdir = join(&tmp, join(&tmp, dir, "!Temp"), g->slug);
        if (gs->folder) {
            entries = os_list(os, perm, dir);
            for (Dirent *f = entries; f; f = f->next) {
                if (!f->isdir) *upsert(&local, f->name, &tmp) = f;
            }
            for (Dirent *f = os_list(os, &tmp, tempdir); f; f = f->next) {
                if (!f->isdir) *upsert(&parts, f->name, &tmp) = f;
            }
        }

        Map<b32> *known = 0;
        gs->allnamed = 1;
        for (i32 k = 0; k < g->nfile; k++) {
            LibFile *d = &lib->files[g->file+k];
            if (d->resolved) {
                *upsert(&known, d->filename, &tmp) = 1;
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
                Dirent **f = upsert(&local, d->filename, 0);
                Dirent **p = upsert(&parts, d->filename, 0);
                Str      dl = concat(&tmp, d->filename, ".download");
                Dirent **q = upsert(&parts, dl, 0);
                if (f) {
                    fs->size  = (*f)->size;
                    fs->mtime = (*f)->mtime;
                }
                if (f && (d->bytes<0 || (*f)->size==d->bytes)) {
                    fs->status = FILE_OK;
                } else if (f) {
                    fs->status = FILE_SIZE;
                } else if (q || p) {
                    fs->status   = FILE_PARTIAL;
                    fs->download = q != 0;
                    if (q) {
                        Str sp = join(&tmp, tempdir, concat(&tmp, d->filename, ".state"));
                        fs->partial = parsestate(os_read(os, &tmp, sp, 1<<20), (*q)->size);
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
            if (f->isdir || upsert(&known, f->name, 0) || !installerlike(f->name)) {
                continue;
            }
            OldFile o = {};
            o.name  = f->name;
            o.size  = f->size;
            o.mtime = f->mtime;
            gs->old = push(perm, gs->old, o);
        }
    }

    for (Dirent *e = list; e; e = e->next) {
        if (e->isdir && !upsert(&lib->byslug, e->name, 0)) {
            r.strays = push(perm, r.strays, e->name);
        }
    }
    return r;
}
