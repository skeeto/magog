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
    FileId  partid;    // FILE_PARTIAL: the file's identity, for ownership
    b32     listed;    // FILE_SIZE: another product lists this name at
    i32     other;     //   the local size, its file here: not a reissue
    b32     elsewhere; // found only in one of its game's other folders
    Str     dir;       // the folder it was found in, on disk
};

struct OldFile {
    i32 lister;    // a game listing this name, or -1 if none does
    b32 samesize;  // with lister: one of its files has this size
    b32 sizeknown; // with lister: that file's size is known
    b32 sparse;    // suspect: never recycled as an old installer
    Str sub;       // "old/<date>" for a file of an archived set, else null
    Str dir;       // the game's other folder it is in, else null
    Str name;
    i64 size;
    i64 mtime;
};

struct GameScan {
    i32            nwanted;   // files passing the filter
    b32            folder;    // its folder exists
    b32            complete;  // every wanted file is ok
    b32            allnamed;  // every file's name is known
    Str            dirname;   // its folder's name on disk, if it exists:
                              //   the write target
    b32            aliased;   // dirname is an alias, not the slug
    b32            guessed;   // a stray folder's files suggest this game
    Slice<Str>     others;    // its other folders (aliases), scanned only
    Slice<OldFile> old;       // installer-looking files GOG doesn't list,
                              //   in folder listing order
    Slice<OldFile> archived;  // files in its old/<date>/ folders, the sets
                              //   reissues displaced
    Slice<OldFile> elsewhere; // installer-looking files another game
                              //   lists, so never old
};

// A stray folder whose files only one game lists.
struct Guess {
    Str folder;
    i32 game;   // -1 if none
    i32 hits;   // its files that game lists
};

struct Scan {
    Library   *lib;
    Str        root;
    b32        listed;  // the root could be listed
    FileState *files;   // one per lib->files
    GameScan  *games;   // one per lib->games
    Slice<Str> strays;  // folders matching no game, in listing order
    Slice<Guess> guesses; // strays whose files suggest a game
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

// Installer-looking files of a folder of the game that GOG doesn't list
// for it: old, or listed by another game. dir is the folder's name on disk
// for one of the game's other folders, else null.
static void scanold(Arena *perm, Arena tmp, Library *lib, GameScan *gs, Map<b32> **known,
                    Dirent *entries, Str dir)
{
    for (Dirent *f = entries; f; f = f->next) {
        if (f->isdir || upsert(known, foldcase(&tmp, f->name), 0) ||
                !installerlike(f->name)) {
            continue;
        }
        OldFile o = {};
        o.lister = -1;
        o.name   = f->name;
        o.dir    = dir;
        o.size   = f->size;
        o.mtime  = f->mtime;
        o.sparse = f->sparse;
        // Any product of any game listing the name makes it current
        // somewhere, perhaps at another size: never old. The same
        // size is preferred, then a known size, then a name alone.
        Slice<i32> hits = lookupname(lib, tmp, f->name);
        for (iz h = 0; h < hits.len; h++) {
            LibFile *lf    = &lib->files[hits[h]];
            b32      known = lf->bytes >= 0;
            b32      same  = known && lf->bytes==f->size;
            if (o.lister<0 || (!o.samesize && same) || (!o.sizeknown && known)) {
                o.lister    = lf->game;
                o.samesize  = same;
                o.sizeknown = known;
            }
        }
        if (o.lister < 0) {
            gs->old = push(perm, gs->old, o);
        } else {
            gs->elsewhere = push(perm, gs->elsewhere, o);
        }
    }
}

// The one game a folder's files name, if only one: by the names GOG
// lists, ignoring names more than one game lists. -1 if none or several.
static Guess guessfolder(Os *os, Arena scratch, Library *lib, Str dir, Str name)
{
    Guess r = {};
    r.game  = -1;
    r.folder = name;
    for (Dirent *f = os_list(os, &scratch, dir); f; f = f->next) {
        if (f->isdir) continue;
        Slice<i32> hits = lookupname(lib, scratch, f->name);
        i32 game = -1;
        b32 one  = hits.len > 0;
        for (iz h = 0; h < hits.len; h++) {
            i32 gi = lib->files[hits[h]].game;
            one &= game<0 || gi==game;
            game = gi;
        }
        if (!one) {
            continue;  // unknown, or shared between games
        } else if (r.game>=0 && r.game!=game) {
            r.game = -1;  // names of two games: no guess
            r.hits = 0;
            return r;
        }
        r.game = game;
        r.hits++;
    }
    return r;
}

// The guess for a stray folder, if its files suggest a game.
static Guess *strayguess(Scan *scan, Str folder)
{
    for (iz i = 0; i < scan->guesses.len; i++) {
        if (scan->guesses[i].folder == folder) {
            return scan->guesses.data + i;
        }
    }
    return 0;
}

// Compare root with the library. Results go in perm; scratch must not
// overlap it. aliases name folders confirmed as games' (config.cpp).
static Scan scanfolder(Os *os, Arena *perm, Arena scratch, Library *lib, Filter *flt, Str root,
                       Slice<Alias> aliases = {})
{
    Scan r = {};
    r.lib   = lib;
    r.root  = root;
    r.files = alloc<FileState>(perm, lib->files.len);
    r.games = alloc<GameScan>(perm, lib->games.len);

    Dirent *list = os_list(os, perm, root);
    r.listed = list || os_isempty(os, scratch, root);  // empty is listed
    Map<Dirent *> *folders = 0;
    for (Dirent *e = list; e; e = e->next) {
        if (e->isdir) addentry(&folders, perm, e);
    }

    // Each existing alias folder, by game; and every alias folder
    Map<i32> *byid = 0;
    for (iz gi = 0; gi < lib->games.len; gi++) {
        Buf b(&scratch, 24);
        print(&b, lib->games[gi].id);
        *upsert(&byid, finish(&b), &scratch) = (i32)gi;
    }
    Slice<Dirent *> *aliased  = alloc<Slice<Dirent *>>(&scratch, lib->games.len);
    Map<b32>        *isalias  = 0;
    for (iz i = 0; i < aliases.len; i++) {
        Alias *al = aliases.data + i;
        Buf    b(&scratch, 24);
        print(&b, al->game);
        i32    *gi = upsert(&byid, finish(&b), 0);
        Dirent *e  = safename(al->folder) ? findentry(&folders, scratch, al->folder) : 0;
        i32    *owner = e ? upsert(&lib->byslug, foldcase(&scratch, e->name), 0) : 0;
        if (!gi || !e || e->reparse || (owner && *owner!=*gi)) {
            continue;  // a game no longer listed, a folder gone, a link,
                       // or another game's own folder
        }
        *upsert(&isalias, foldcase(&scratch, e->name), &scratch) = 1;
        if (!equalfold(e->name, lib->games[*gi].slug)) {
            aliased[*gi] = push(&scratch, aliased[*gi], e);
        }
    }

    for (iz gi = 0; gi < lib->games.len; gi++) {
        Game     *g   = &lib->games[gi];
        GameScan *gs  = r.games + gi;
        Arena     tmp = scratch;
        Dirent   *fe  = safename(g->slug) ? findentry(&folders, tmp, g->slug) : 0;
        iz        nal = aliased[gi].len;
        // The write target: the slug folder, else its first alias
        Dirent   *pe  = fe ? fe : nal ? aliased[gi][0] : 0;
        Str       dir = join(&tmp, root, pe ? pe->name : g->slug);
        gs->folder  = pe != 0;
        gs->aliased = !fe && nal;
        gs->dirname = pe ? pe->name : Str{};
        for (iz k = fe ? 0 : 1; k < nal; k++) {
            gs->others = push(perm, gs->others, aliased[gi][k]->name);
        }

        Dirent        *entries = 0;
        Map<Dirent *> *local   = 0;
        Map<Dirent *> *parts   = 0;
        Str            tempdir = join(&tmp, join(&tmp, dir, "!Temp"), g->slug);
        b32 hastemp = 0;  // what the listing says is there, so no
        b32 hasold  = 0;  //   failed opens for the rest
        if (gs->folder) {
            entries = os_list(os, perm, dir);
            for (Dirent *f = entries; f; f = f->next) {
                if (!f->isdir) {
                    addentry(&local, &tmp, f);
                } else if (equalfold(f->name, "!Temp")) {
                    hastemp = 1;
                } else if (equalfold(f->name, "old")) {
                    hasold = 1;
                }
            }
            for (Dirent *f = hastemp ? os_list(os, &tmp, tempdir) : 0; f; f = f->next) {
                if (!f->isdir) addentry(&parts, &tmp, f);
            }
        }
        // Its other folders, files only: the first holding a name wins
        Dirent       **oentries = alloc<Dirent *>(&tmp, gs->others.len);
        Map<Dirent *> *olocal   = 0;
        Map<Str>      *odir     = 0;
        for (iz k = 0; k < gs->others.len; k++) {
            oentries[k] = os_list(os, perm, join(&tmp, root, gs->others[k]));
            for (Dirent *f = oentries[k]; f; f = f->next) {
                Str key = foldcase(&tmp, f->name);
                if (!f->isdir && !upsert(&olocal, key, 0)) {
                    *upsert(&olocal, key, &tmp) = f;
                    *upsert(&odir, key, &tmp)   = gs->others[k];
                }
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
        Str fallback = fallbacklang(flt->langs, lib, g);
        for (i32 k = 0; k < g->nfile; k++) {
            LibFile   *d  = &lib->files[g->file+k];
            FileState *fs = r.files + g->file + k;
            fs->wanted  = wanted(flt, fallback, d);
            gs->nwanted += fs->wanted;
            fs->status  = FILE_UNKNOWN;
            if (d->resolved) {
                Dirent *f  = findentry(&local, tmp, d->filename);
                Dirent *p  = findentry(&parts, tmp, d->filename);
                Str     dl = concat(&tmp, d->filename, ".download");
                Dirent *q  = findentry(&parts, tmp, dl);
                Str     sn = concat(&tmp, d->filename, ".state");
                Dirent *qs = findentry(&parts, tmp, sn);
                if (!f && !p && !q) {
                    // Present in one of its other folders, perhaps
                    f = findentry(&olocal, tmp, d->filename);
                    if (f) {
                        fs->elsewhere = 1;
                        fs->dir = *upsert(&odir, foldcase(&tmp, d->filename), 0);
                    }
                } else if (f) {
                    fs->dir = gs->dirname;
                }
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
                    // A name shared with another product, at the size
                    // that one lists, is that file: never a reissue
                    Slice<i32> hits = lookupname(lib, tmp, d->filename);
                    for (iz h = 0; h < hits.len && !fs->listed; h++) {
                        LibFile *o = &lib->files[hits[h]];
                        if (hits[h]!=g->file+k && o->bytes==f->size &&
                                (o->game!=d->game || o->product!=d->product)) {
                            fs->listed = 1;
                            fs->other  = hits[h];
                        }
                    }
                } else if (q || p) {
                    fs->status   = FILE_PARTIAL;
                    fs->download = q != 0;
                    Str at       = join(&tmp, tempdir, q ? q->name : p->name);
                    fs->partid   = os_fileid(os, tmp, at);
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

        // Local installer-looking files GOG no longer lists, in every
        // folder of the game
        scanold(perm, tmp, lib, gs, &known, entries, {});
        for (iz k = 0; k < gs->others.len; k++) {
            scanold(perm, tmp, lib, gs, &known, oentries[k], gs->others[k]);
        }

        // Archived sets, which magog moved into old/<date>/ itself
        Str olddir = join(&tmp, dir, "old");
        for (Dirent *d = hasold ? os_list(os, perm, olddir) : 0; d; d = d->next) {
            if (!d->isdir || d->reparse || !olddate(d->name)) {
                continue;
            }
            Str sub = concat(perm, "old/", d->name);
            for (Dirent *f = os_list(os, perm, join(&tmp, olddir, d->name)); f; f = f->next) {
                if (f->isdir || f->reparse) {
                    continue;
                }
                OldFile o = {};
                o.lister = -1;
                o.name   = f->name;
                o.sub    = sub;
                o.size   = f->size;
                o.mtime  = f->mtime;
                o.sparse = f->sparse;
                gs->archived = push(perm, gs->archived, o);
            }
        }
    }

    // Folders matching no game, and the game their files suggest: no new
    // folder is made for that game until the guess is confirmed
    for (Dirent *e = list; e; e = e->next) {
        Str key = foldcase(&scratch, e->name);
        if (!e->isdir || upsert(&lib->byslug, key, 0) || upsert(&isalias, key, 0)) {
            continue;
        }
        r.strays = push(perm, r.strays, e->name);
        if (e->reparse || !safename(e->name)) {
            continue;
        }
        Str   at = join(&scratch, root, e->name);
        Guess gu = guessfolder(os, scratch, lib, at, e->name);
        if (gu.game >= 0) {
            gu.folder = e->name;
            r.guesses = push(perm, r.guesses, gu);
            r.games[gu.game].guessed = 1;
        }
    }
    return r;
}

// A file's path relative to the root: in the folder it was found in,
// else where it would be placed.
static Str filerel(Arena *a, Library *lib, Scan *scan, i32 fi)
{
    LibFile   *f   = &lib->files[fi];
    FileState *fs  = scan->files + fi;
    GameScan  *gs  = scan->games + f->game;
    Str        dir = fs->dir.len     ? fs->dir
                   : gs->dirname.len ? gs->dirname
                   :                   lib->games[f->game].slug;
    return concat(a, concat(a, dir, "/"), f->filename);
}


// Letters and digits only, lowercased: "Heroes_3 HD" is "heroes3hd".
static Str squash(Arena *a, Str s)
{
    Str r = {};
    r.data = alloc<u8>(a, s.len);
    for (iz i = 0; i < s.len; i++) {
        u8 c = s[i];
        c = c>='A' && c<='Z' ? (u8)(c + 32) : c;
        if ((c>='a' && c<='z') || (c>='0' && c<='9')) {
            r.data[r.len++] = c;
        }
    }
    return r;
}

// A squashed name's letter pairs, counted once for comparing with many.
struct Pairs {
    Str       name;
    Map<i32> *count;
};

static Pairs newpairs(Arena *perm, Str name)
{
    Pairs r = {};
    r.name = name;
    for (iz i = 0; i+1 < name.len; i++) {
        (*upsert(&r.count, Str{name.data+i, 2}, perm))++;
    }
    return r;
}

// How alike two squashed names are, 0 to 100: Dice's coefficient over
// their letter pairs.
static i32 likeness(Arena scratch, Pairs p, Str b)
{
    Str a = p.name;
    if (a.len<2 || b.len<2) {
        return a.len && a==b ? 100 : 0;
    }
    Map<i32> *used   = 0;
    iz        common = 0;
    for (iz i = 0; i+1 < b.len; i++) {
        Str  pair = {b.data+i, 2};
        i32 *n    = upsert(&p.count, pair, 0);
        if (n) {
            i32 *u = upsert(&used, pair, &scratch);
            if (*u < *n) {
                (*u)++;
                common++;
            }
        }
    }
    return (i32)(200*common / (a.len - 1 + b.len - 1));
}

static i32 likeness(Arena scratch, Str a, Str b)
{
    Pairs p = newpairs(&scratch, a);  // before scratch is copied
    return likeness(scratch, p, b);
}

struct Suggestion {
    i32 game;
    i32 score;  // likeness, 0 to 100
};

// Games without a folder whose slug or title is most like a stray
// folder's name, best first: at most max, each at least 50 alike.
static Slice<Suggestion> suggestgames(Arena *perm, Library *lib, Scan *scan, Str folder, iz max)
{
    Slice<Suggestion> r = {};
    r.data = alloc<Suggestion>(perm, max);
    r.cap  = max;
    Pairs name = newpairs(perm, squash(perm, folder));  // once for all
    for (iz gi = 0; gi < lib->games.len; gi++) {
        if (scan->games[gi].folder) continue;
        Game *g     = &lib->games[gi];
        Arena tmp   = *perm;  // after the last of perm's allocations
        Str   bys   = squash(&tmp, g->slug);
        Str   byt   = squash(&tmp, g->title);
        i32   slug  = likeness(tmp, name, bys);
        i32   title = likeness(tmp, name, byt);
        i32   score = slug>title ? slug : title;
        if (score < 50) continue;
        // Into the short list, sorted
        iz at = r.len;
        for (; at>0 && r.data[at-1].score<score; at--) {}
        if (at >= max) continue;
        r.len += r.len < max;
        for (iz k = r.len-1; k > at; k--) {
            r.data[k] = r.data[k-1];
        }
        r.data[at].game  = (i32)gi;
        r.data[at].score = score;
    }
    return r;
}
