// View model: what each file is to the user, which games each view
// lists, the counts on the view tabs, what the primary action would
// take, and the rows of the game table
//
// Pure: a Library and the Scan of a folder in, plain data out, so the
// GUI and "magog status" agree, and the tests cover it all. Filters are
// applied here rather than in the scan, since a file's state in the
// folder doesn't depend on them: changing a filter is instant.
//
// Categories, for wanted files only (CAT_NONE otherwise):
//   OK          name and exact size match
//   Unverified  size matches, but another part of its set is a reissue
//   Reissue     same name, another size
//   New version missing, but the folder has older installers for the
//               same OS, or other parts of its set (installers only)
//   New         missing, and none of that
//   In Galaxy   a partial download in !Temp; Galaxy's, until magog keeps
//               its own (phase 5)
//   Unresolved  no exact size yet, so can't tell
//   Suspect     a sparse local file: never OK
//   Partial     magog's own partial download, in its queue
//   Ignored     marked by the user: out of the counts and actions
//   Another build  another size (or MD5) in one of the game's other
//               folders (aliases): shown, never fetched
// A file whose latest Verify found another MD5 than GOG lists, at the
// same size, is a Reissue too.
//
// Views: Updates (any Reissue, Unverified, New version or In Galaxy),
// Missing (any New), Downloaded (local files, none of those and nothing
// suspect), Installed (registered here, installs.cpp), All, and Old
// (installers no product lists, by verdict). The tab counts follow the
// filter, not the search; the actions follow both. Installed ignores
// the languages and ignore marks, which are about downloads.
//
// This is free and unencumbered software released into the public domain.

enum : u8 {
    CAT_NONE,
    CAT_OK,
    CAT_UNVERIFIED,
    CAT_REISSUE,
    CAT_NEWVERSION,
    CAT_NEW,
    CAT_GALAXY,
    CAT_UNRESOLVED,
    CAT_SUSPECT,
    CAT_PARTIAL,
    CAT_IGNORED,
    CAT_LISTED,      // another product lists this name at the local size
    CAT_ELSEWHERE,   // another build, in one of the game's other folders
    CAT_COUNT,
};

static Str catnames[] = {
    "", "OK", "Unverified", "Reissue", "New version", "New", "In Galaxy",
    "Unresolved", "Suspect", "Partial", "Ignored", "Listed elsewhere",
    "Another build",
};
static_assert(countof(catnames) == CAT_COUNT);

enum : i32 {
    VIEW_UPDATES,
    VIEW_MISSING,
    VIEW_DOWNLOADED,
    VIEW_INSTALLED,
    VIEW_ALL,
    VIEW_OLD,
    VIEW_COUNT,
};

static Str viewnames[] = {"Updates", "Missing", "Downloaded", "Installed", "All", "Old"};
static Str viewkeys[]  = {"updates", "missing", "downloaded", "installed", "all", "old"};
static_assert(countof(viewnames) == VIEW_COUNT);

enum : u8 {
    OLD_SUPERSEDED,  // a current installer set for its OS is in place
    OLD_ONLYCOPY,    // none is: the only installer for that OS
    OLD_MAYBE,       // the library isn't fully named, so no verdict
    OLD_ARCHIVED,    // in old/<date>/, where magog moved a reissued set
    OLD_COUNT,       // as a heading's: the folders matching no game
};

[[maybe_unused]] static Str oldnames[] = {"Superseded", "Only copy", "Old?", "Replaced"};

// What each verdict means, for its tooltip.
[[maybe_unused]] static Str oldhelp[] = {
    "The current installer for this OS is in place, so this one isn't needed to install the game",
    "Your only installer for this OS: recycling it means downloading the current one to install again",
    "No verdict until every file in the library has its name: syncing finishes that",
    "An earlier build of an installer GOG rebuilt under the same name, which Magog moved to old/<date>/",
    "Folders matching no game: right-click one to say which game it holds",
};
static_assert(countof(oldnames) == OLD_COUNT);
static_assert(countof(oldhelp) == OLD_COUNT+1);

struct ViewFilter {
    b32        os[OS_OTHER+1];  // by OS_*; extras (OS_NONE) always pass
    Slice<Str> langs;           // GOG's names; empty means all
    b32        installers;
    b32        dlc;
    b32        patches;
    b32        extras;
    b32        mp3;             // extras whose names say MP3
    b32        flac;            //   or FLAC, WAV, OGG: any one of
    b32        wav;             //   those it says passes
    b32        ogg;
    b32        hidden;          // games GOG hides from its listing
    b32        showignored;     // list ignored games in the views
};

// A file's latest Verify, by root, path, size and mtime.
struct Verified {
    Str md5;
    i64 t;    // when (ms)
    i64 at;   // where its record starts in verify.log (compactverified)
};

// What the view knows beyond the library and the scan.
struct Marks {
    Map<b32>      *owned;     // idstr of the partial and staged files
                              //   unfinished queue items recorded
    Map<b32>      *ignored;   // "g:<game id>", "<game id>:<set key>",
                              //   "<game id>:<folded filename>"
    Map<Verified> *verified;  // verifykey
    Installs      *inst;      // the games installed, or null
};

// Lowercase what was printed into b since at: foldcase, in place.
static void foldfrom(Buf *b, iz at)
{
    for (iz i = at; i < b->len; i++) {
        b->data[i] = lowercase(b->data[i]);
    }
}

static Str filemark(Arena *a, i64 game, Str filename)
{
    Buf b(a, 21 + filename.len);  // sign, 19 digits, ':'
    print(&b, game);
    putbyte(&b, ':');
    iz at = b.len;
    print(&b, filename);
    foldfrom(&b, at);
    return finish(&b);
}

static Str verifykey(Arena *a, Str root, Str rel, i64 size, i64 mtime)
{
    Buf b(a, root.len + rel.len + 44);  // 2 x (sign, 19 digits), 3 x '|'
    print(&b, root);
    putbyte(&b, '|');
    print(&b, rel);
    foldfrom(&b, 0);
    putbyte(&b, '|');
    print(&b, size);
    putbyte(&b, '|');
    print(&b, mtime);
    return finish(&b);
}

static b32 marked(Map<b32> **m, Str key)
{
    return *m && upsert(m, key, 0);
}

// Whether the user ignores a file, its set or its game.
static b32 ignored(Marks *mk, Arena scratch, Library *lib, i32 fi)
{
    if (!mk || !mk->ignored) {
        return 0;
    }
    LibFile *f = &lib->files[fi];
    Game    *g = &lib->games[f->game];
    Buf b(&scratch);
    print(&b, "g:");
    print(&b, g->id);
    if (marked(&mk->ignored, finish(&b))) {
        return 1;
    }
    Buf s(&scratch);
    print(&s, g->id);
    putbyte(&s, ':');
    print(&s, lib->sets[f->set].key);
    return marked(&mk->ignored, finish(&s)) ||
           (f->resolved && marked(&mk->ignored, filemark(&scratch, g->id, f->filename)));
}

static b32 gameignored(Marks *mk, Arena scratch, Game *g)
{
    if (!mk || !mk->ignored) {
        return 0;
    }
    Buf b(&scratch);
    print(&b, "g:");
    print(&b, g->id);
    return marked(&mk->ignored, finish(&b));
}

// This system's own installers (MAGOG_HOSTOS), English, DLC and extras
// in every audio format: patches and the other systems off.
static ViewFilter defaultfilter(Arena *a)
{
    ViewFilter f = {};
    f.os[MAGOG_HOSTOS] = 1;
    f.langs      = push(a, f.langs, Str("English"));
    f.installers = 1;
    f.dlc        = 1;
    f.extras     = 1;
    f.mp3        = 1;
    f.flac       = 1;
    f.wav        = 1;
    f.ogg        = 1;
    f.hidden     = 1;
    return f;
}


// The filter's switches by name, as gui.ini and config.json list those
// that are on, then those that are off. A switch added since the first
// gui.ini, missing from a saved one, keeps its default; any other is off.
struct FilterWord {
    Str  name;
    iz   offset;  // of its b32 in ViewFilter
    b32  added;
};

static FilterWord const filterwords[] = {
    {"windows",    __builtin_offsetof(ViewFilter, os) + OS_WINDOWS*sizeof(b32), 0},
    {"mac",        __builtin_offsetof(ViewFilter, os) + OS_MAC*sizeof(b32), 0},
    {"linux",      __builtin_offsetof(ViewFilter, os) + OS_LINUX*sizeof(b32), 0},
    {"installers", __builtin_offsetof(ViewFilter, installers), 0},
    {"dlc",        __builtin_offsetof(ViewFilter, dlc), 0},
    {"patches",    __builtin_offsetof(ViewFilter, patches), 0},
    {"extras",     __builtin_offsetof(ViewFilter, extras), 0},
    {"mp3",        __builtin_offsetof(ViewFilter, mp3), 0},
    {"flac",       __builtin_offsetof(ViewFilter, flac), 0},
    {"wav",        __builtin_offsetof(ViewFilter, wav), 1},
    {"ogg",        __builtin_offsetof(ViewFilter, ogg), 1},
    {"hidden",     __builtin_offsetof(ViewFilter, hidden), 0},
    {"ignored",    __builtin_offsetof(ViewFilter, showignored), 0},
};

static b32 *filterword(ViewFilter *f, i32 i)
{
    return (b32 *)((u8 *)f + filterwords[i].offset);
}

// A filter as saved. Its languages are copied into a.
static SavedFilter savefilter(Arena *a, ViewFilter *f)
{
    SavedFilter r = {};
    for (i32 i = 0; i < countof(filterwords); i++) {
        if (*filterword(f, i)) {
            r.on  = push(a, r.on, filterwords[i].name);
        } else {
            r.off = push(a, r.off, filterwords[i].name);
        }
    }
    for (iz i = 0; i < f->langs.len; i++) {
        r.langs = push(a, r.langs, clone(a, f->langs[i]));
    }
    r.ok = 1;
    return r;
}

// A saved filter as the view takes it, its languages copied into a.
// Names it doesn't know are ignored.
static ViewFilter restorefilter(Arena *a, SavedFilter s)
{
    ViewFilter d = defaultfilter(a);
    ViewFilter r = {};
    for (i32 i = 0; i < countof(filterwords); i++) {
        if (filterwords[i].added) *filterword(&r, i) = *filterword(&d, i);
    }
    for (i32 on = 1; on >= 0; on--) {
        Slice<Str> names = on ? s.on : s.off;
        for (iz k = 0; k < names.len; k++) {
            for (i32 i = 0; i < countof(filterwords); i++) {
                if (names[k] == filterwords[i].name) *filterword(&r, i) = on;
            }
        }
    }
    for (iz i = 0; i < s.langs.len; i++) {
        r.langs = push(a, r.langs, clone(a, s.langs[i]));
    }
    return r;
}

struct OldRow {
    i32 game;
    i32 index;   // in its GameScan's old
    u8  kind;    // OLD_*
    u8  os;      // OS_* by its name
    b32 suspect; // sparse: never offered for recycling
};

// The file an Old row is about: its game's old, or archived files.
static OldFile *oldfile(Scan *scan, OldRow *o)
{
    GameScan *gs = scan->games + o->game;
    return o->kind==OLD_ARCHIVED ? gs->archived.data+o->index : gs->old.data+o->index;
}

// Its path relative to the library root.
static Str oldrel(Arena *a, Scan *scan, OldRow *o)
{
    OldFile *f = oldfile(scan, o);
    Str      r = concat(a, f->dir.len ? f->dir : scan->games[o->game].dirname, "/");
    if (f->sub.len) {
        r = concat(a, concat(a, r, f->sub), "/");
    }
    return concat(a, r, f->name);
}

struct GameView {
    u32 views;            // 1<<VIEW_* bits
    i32 ncat[CAT_COUNT];  // wanted files by category
    i32 updatesets;       // sets Update all takes
    i64 updatebytes;      // what it fetches for them
    i32 newsets;          // sets of New files
    i64 newbytes;
    i32 nwanted;
    b32 haslocal;         // a wanted file is present, at least partly
    i32 nold;             // old files, including those in old/<date>/
    // The second line of an updated game: yours, then GOG's
    i64 yours;            // newest file date of what it replaces, or 0
    Str gogversion;
    Str gogbuilt;         // as the checksum XML has it, or null
    // Installed here: its registration, present, in View.inst, or -1
    i32 inst;
    i32 ndlc;             // its DLCs registered, present
    i32 upset;            // the set Upgrade or Reinstall would run: its
                          //   own Windows installer in the installed
                          //   language, the installed version's if
                          //   listed, else the only one; or -1
    b32 upgrade;          // upset's version isn't the installed one
    b32 upready;          // upset is wholly in the folder
};

struct View {
    Library   *lib;
    Scan      *scan;
    ViewFilter filter;
    u8        *cat;       // per library file
    b32       *wanted;    // per library file
    u8        *setcat;    // per set: its most pressing member's
    GameView  *games;
    i32       *setbeg;    // per game and one past: its sets are
                          //   sets[setbeg[g] .. setbeg[g+1])
    Slice<OldRow> old;    // Superseded, then Only copy, then Old?
    Installs  *inst;      // the games installed, or null
    i32        counts[VIEW_COUNT];
    b32        named;     // every file of the library has a name
};

// What an action would take, over the games a view lists.
struct ActionSum {
    i32 games;
    i32 sets;
    i32 files;
    i64 bytes;
    i32 galaxy;      // sets left to Galaxy, skipped
    i32 unresolved;  // files skipped, size unknown
};


// The operating system an installer's name suggests, for old files.
static u8 osfromfilename(Str name)
{
    if (endswithfold(name, ".exe") || endswithfold(name, ".bin")) {
        return OS_WINDOWS;
    } else if (endswithfold(name, ".pkg") || endswithfold(name, ".dmg")) {
        return OS_MAC;
    } else if (endswithfold(name, ".sh") || endswithfold(name, ".deb")) {
        return OS_LINUX;
    }
    return OS_OTHER;
}

static b32 isdlc(Library *lib, LibFile *f)
{
    return f->product != lib->games[f->game].product;
}

// Whether a file passes the filter's kinds and OS, and an extra its
// audio formats. Languages are per game: see langwanted.
static b32 kindwanted(ViewFilter *flt, Library *lib, LibFile *f)
{
    if (f->kind == KIND_EXTRA) {
        i32 audio = audioformats(f->name) | audioformats(f->filename);
        return flt->extras && (!audio || (audio&AUDIO_MP3 && flt->mp3) ||
                                         (audio&AUDIO_FLAC && flt->flac) ||
                                         (audio&AUDIO_WAV && flt->wav) ||
                                         (audio&AUDIO_OGG && flt->ogg));
    } else if (f->kind == KIND_PATCH && !flt->patches) {
        return 0;
    } else if (f->kind==KIND_INSTALLER && !(isdlc(lib, f) ? flt->dlc : flt->installers)) {
        return 0;
    }
    return f->os<=OS_OTHER && flt->os[f->os];
}

// An extra passes when its name gives no language, or one of the
// filter's (or the game's fallback).
static b32 extralangwanted(ViewFilter *flt, Str fallback, LibFile *f)
{
    ExtraLangs el = extralangs(f->name);
    for (i32 i = 0; i < el.len; i++) {
        if (fallback.len) {
            if (el.lang[i] == langbase(langenglish(fallback))) return 1;
            continue;
        }
        for (iz k = 0; k < flt->langs.len; k++) {
            if (el.lang[i] == langbase(langenglish(flt->langs[k]))) return 1;
        }
    }
    return !el.len;
}

static b32 langwanted(ViewFilter *flt, Str fallback, LibFile *f)
{
    if (!flt->langs.len) {
        return 1;
    } else if (f->kind == KIND_EXTRA) {
        return extralangwanted(flt, fallback, f);
    } else if (!f->lang.len) {
        return 1;
    }
    return fallback.len ? f->lang==fallback : member(flt->langs, f->lang);
}

// How pressing a category is, for a set's or a game's summary.
static i32 catrank(u8 c)
{
    static i32 const rank[] = {0, 2, 6, 9, 7, 5, 4, 3, 10, 8, 1, 2, 3};
    static_assert(countof(rank) == CAT_COUNT);
    return rank[c];
}

static b32 fetchable(u8 c)
{
    return c==CAT_REISSUE || c==CAT_NEWVERSION || c==CAT_NEW || c==CAT_PARTIAL;
}

// What Update all takes: a set in one of these.
static b32 updating(u8 c)
{
    return c==CAT_REISSUE || c==CAT_NEWVERSION || c==CAT_UNVERIFIED || c==CAT_PARTIAL;
}

static b32 present(FileState *fs)
{
    return fs->status==FILE_OK || fs->status==FILE_SIZE || fs->status==FILE_PARTIAL;
}

// A file's category from its scan alone, before marks and sets.
static u8 basecat(LibFile *f, FileState *fs)
{
    if (!f->resolved || f->nameonly || fs->status==FILE_UNKNOWN) {
        return CAT_UNRESOLVED;
    } else if (fs->sparse) {
        return CAT_SUSPECT;
    }
    switch (fs->status) {
    case FILE_OK:      return CAT_OK;
    case FILE_SIZE:    return fs->listed    ? (u8)CAT_LISTED
                            : fs->elsewhere ? (u8)CAT_ELSEWHERE
                            :                 (u8)CAT_REISSUE;
    case FILE_PARTIAL: return CAT_GALAXY;
    case FILE_MISSING: return CAT_NEW;
    }
    return CAT_UNRESOLVED;
}

// A game's own installer sets for Windows (not a DLC's): what can be
// installed as the game, or over it.
static b32 gameinstaller(Library *lib, FileSet *s)
{
    return s->kind==KIND_INSTALLER && s->os==OS_WINDOWS &&
           s->product==lib->games[s->game].product;
}

// Whether a registered version is an installer set's: the version GOG
// lists, or the one in its file name. GOG lists older installers by
// build alone ("(gog-4)"), while they register the version their name
// carries (setup_avernum_2.1.0.4.exe registers "2.1.0.4").
static b32 setversion(Library *lib, i32 set, Str ver)
{
    LibFile *f = &lib->files[lib->members[lib->sets[set].member]];
    if (!ver.len) {
        return 0;
    } else if (f->version == ver) {
        return 1;
    }
    Str name = f->filename;
    for (iz i; (i = find(name, ver)) >= 0;) {
        Str after = cuthead(name, i+ver.len);
        if (i && name[i-1]=='_' &&
                (startswith(after, ".exe") || startswith(after, "_("))) {
            return 1;
        }
        name = cuthead(name, i+1);
    }
    return 0;
}

// Whether a set is wholly in the folder: every part, the size GOG lists.
static b32 setinfolder(Library *lib, Scan *scan, i32 set)
{
    FileSet *s = &lib->sets[set];
    for (i32 m = 0; m < s->nmember; m++) {
        FileState *fs = scan->files + lib->members[s->member+m];
        if (fs->status!=FILE_OK || fs->sparse) {
            return 0;
        }
    }
    return 1;
}

// A game's registration, and for one magog may install over (offline,
// not ignored), the set that would: the installed version's, else the
// only one in the installed language. The filter plays no part.
static void instverdict(View *v, i32 game, b32 ign)
{
    GameView *gv  = v->games + game;
    Library  *lib = v->lib;
    Game     *g   = &lib->games[game];
    gv->inst  = -1;
    gv->upset = -1;
    if (!v->inst) {
        return;
    }
    for (iz i = 0; i < v->inst->list.len; i++) {
        Install *in = &v->inst->list[i];
        gv->ndlc += in->base==g->id && in->present;
    }
    i32 at = findinstall(v->inst, g->id);
    if (at<0 || v->inst->list[at].base || !v->inst->list[at].present) {
        return;
    }
    gv->inst = at;
    Install *in = &v->inst->list[at];
    if (in->kind!=INST_OFFLINE || ign) {
        return;
    }
    i32 same = -1, only = -1, n = 0;
    for (i32 si = v->setbeg[game]; si < v->setbeg[game+1]; si++) {
        FileSet *s = &lib->sets[si];
        LibFile *f = &lib->files[lib->members[s->member]];
        if (!gameinstaller(lib, s) ||
                (f->lang.len && !langmatch(f->lang, in->lang, in->code))) {
            continue;
        }
        same = same<0 && setversion(lib, si, in->ver) ? si : same;
        only = si;
        n++;
    }
    gv->upset   = same>=0 ? same : n==1 ? only : -1;
    gv->upgrade = same<0 && gv->upset>=0;
    gv->upready = gv->upset>=0 && setinfolder(lib, v->scan, gv->upset);
}

static View computeview(Arena *perm, Library *lib, Scan *scan, ViewFilter *flt,
                        Marks *mk = 0)
{
    View r = {};
    r.lib    = lib;
    r.scan   = scan;
    r.filter = *flt;
    r.cat    = alloc<u8>(perm, lib->files.len);
    r.wanted = alloc<b32>(perm, lib->files.len);
    r.setcat = alloc<u8>(perm, lib->sets.len);
    r.games  = alloc<GameView>(perm, lib->games.len);
    r.setbeg = alloc<i32>(perm, lib->games.len+1);
    r.named  = lib->named;
    r.inst   = mk ? mk->inst : 0;
    for (iz gi = 0; gi < lib->games.len; gi++) {
        r.games[gi].inst  = -1;  // until instverdict finds it
        r.games[gi].upset = -1;
    }

    // Sets come grouped by game, in game order
    for (iz gi = 0, si = 0; gi <= lib->games.len; gi++) {
        for (; si<lib->sets.len && lib->sets[si].game<gi; si++) {}
        r.setbeg[gi] = (i32)si;
    }

    // Wanted files, and their categories before sets are considered
    for (iz gi = 0; gi < lib->games.len; gi++) {
        Game *g        = &lib->games[gi];
        Str   fallback = fallbacklang(flt->langs, lib, g);
        if (g->hidden && !flt->hidden) continue;
        for (i32 k = 0; k < g->nfile; k++) {
            i32        fi = g->file + k;
            LibFile   *f  = &lib->files[fi];
            FileState *fs = scan->files + fi;
            r.wanted[fi] = kindwanted(flt, lib, f) && langwanted(flt, fallback, f);
            if (!r.wanted[fi]) continue;
            u8 c = basecat(f, fs);
            Arena scratch = *perm;
            if (ignored(mk, scratch, lib, fi)) {
                c = CAT_IGNORED;
            } else if (c==CAT_GALAXY && mk && fs->partid.ok && marked(&mk->owned, idstr(&scratch, fs->partid))) {
                c = CAT_PARTIAL;
            } else if (c==CAT_OK && mk && mk->verified && f->md5.len) {
                Str rel = filerel(&scratch, lib, scan, fi);
                Verified *vf = upsert(&mk->verified, verifykey(&scratch, scan->root, rel, fs->size, fs->mtime), 0);
                c = !vf || equalfold(vf->md5, f->md5) ? c
                  : fs->elsewhere ? (u8)CAT_ELSEWHERE : (u8)CAT_REISSUE;
            }
            r.cat[fi] = c;
        }
    }

    // Within sets: a reissued part makes its size-matching siblings
    // unverified, and a missing installer part beside present ones, or
    // beside older installers for its OS, is a new version
    for (iz si = 0; si < lib->sets.len; si++) {
        FileSet  *s       = &lib->sets[si];
        GameScan *gs      = scan->games + s->game;
        b32       reissue = 0;
        b32       local   = 0;
        for (i32 m = 0; m < s->nmember; m++) {
            i32 fi = lib->members[s->member+m];
            reissue |= r.cat[fi] == CAT_REISSUE;
            local   |= present(scan->files + fi);
        }
        // Old installers stand for the game's own product only, so a
        // missing DLC beside them is still New
        b32 olderos = 0;
        b32 own     = s->product == lib->games[s->game].product;
        for (iz k = 0; own && k < gs->old.len; k++) {
            olderos |= osfromfilename(gs->old[k].name) == s->os;
        }
        u8 worst = CAT_NONE;
        for (i32 m = 0; m < s->nmember; m++) {
            i32 fi = lib->members[s->member+m];
            u8  c  = r.cat[fi];
            if (c==CAT_OK && reissue) {
                c = CAT_UNVERIFIED;
            } else if (c==CAT_NEW && s->kind==KIND_INSTALLER && (local || olderos)) {
                c = CAT_NEWVERSION;
            }
            r.cat[fi] = c;
            worst = catrank(c)>catrank(worst) ? c : worst;
        }
        r.setcat[si] = worst;
    }

    // Per game: counts, what the actions take, and which views list it
    for (iz si = 0; si < lib->sets.len; si++) {
        FileSet  *s  = &lib->sets[si];
        GameView *gv = r.games + s->game;
        u8        sc = r.setcat[si];
        i64       bytes = 0;
        for (i32 m = 0; m < s->nmember; m++) {
            i32 fi = lib->members[s->member+m];
            if (fetchable(r.cat[fi]) && lib->files[fi].bytes>0) {
                bytes += lib->files[fi].bytes;
            }
        }
        if (updating(sc)) {
            gv->updatesets++;
            gv->updatebytes += bytes;
        } else if (sc == CAT_NEW) {
            gv->newsets++;
            gv->newbytes += bytes;
        }
    }
    for (iz gi = 0; gi < lib->games.len; gi++) {
        Game     *g  = &lib->games[gi];
        GameView *gv = r.games + gi;
        GameScan *gs = scan->games + gi;
        if (g->hidden && !flt->hidden) continue;
        i64 yours = 0;
        for (i32 k = 0; k < g->nfile; k++) {
            i32        fi = g->file + k;
            LibFile   *f  = &lib->files[fi];
            FileState *fs = scan->files + fi;
            u8         c  = r.cat[fi];
            if (!r.wanted[fi]) continue;
            gv->nwanted++;
            gv->ncat[c]++;
            gv->haslocal |= present(fs);
            if (c==CAT_REISSUE || c==CAT_NEWVERSION) {
                if (!gv->gogversion.len) {
                    gv->gogversion = f->version;
                    gv->gogbuilt   = f->built;
                }
                if (c == CAT_REISSUE) {
                    yours = fs->mtime>yours ? fs->mtime : yours;
                } else {
                    for (iz o = 0; o < gs->old.len; o++) {
                        OldFile *of = &gs->old[o];
                        if (osfromfilename(of->name) == f->os) {
                            yours = of->mtime>yours ? of->mtime : yours;
                        }
                    }
                    FileSet *s = &lib->sets[f->set];
                    for (i32 m = 0; m < s->nmember; m++) {
                        FileState *ms = scan->files + lib->members[s->member+m];
                        if (present(ms)) {
                            yours = ms->mtime>yours ? ms->mtime : yours;
                        }
                    }
                }
            }
        }
        gv->yours = yours;
        gv->nold  = (i32)(gs->old.len + gs->archived.len);

        // Installed: listed and counted even when ignored
        b32 ign = gameignored(mk, *perm, g);
        instverdict(&r, (i32)gi, ign);
        if (gv->inst >= 0) {
            gv->views |= 1u << VIEW_INSTALLED;
            r.counts[VIEW_INSTALLED]++;
        }
        if (!flt->showignored && ign) {
            continue;
        }
        b32 update = gv->ncat[CAT_REISSUE] || gv->ncat[CAT_UNVERIFIED] ||
                     gv->ncat[CAT_NEWVERSION] || gv->ncat[CAT_GALAXY] ||
                     gv->ncat[CAT_PARTIAL];
        b32 missing = gv->ncat[CAT_NEW] > 0;
        gv->views |= 1u << VIEW_ALL;
        gv->views |= update ? 1u<<VIEW_UPDATES : 0;
        gv->views |= missing ? 1u<<VIEW_MISSING : 0;
        b32 suspect = gv->ncat[CAT_SUSPECT] > 0;
        gv->views |= gv->haslocal && !update && !missing && !suspect ? 1u<<VIEW_DOWNLOADED : 0;
        gv->views |= gv->nold ? 1u<<VIEW_OLD : 0;
        for (i32 v = 0; v < VIEW_OLD; v++) {
            r.counts[v] += v!=VIEW_INSTALLED && (gv->views>>v & 1);
        }
    }

    // Old: Superseded when an installer set for its OS is wholly
    // in place, else Only copy; Old? until every file has a name
    Slice<OldRow> sup = {}, only = {}, maybe = {}, arch = {};
    for (iz gi = 0; gi < lib->games.len; gi++) {
        Game     *g  = &lib->games[gi];
        GameScan *gs = scan->games + gi;
        if (g->hidden && !flt->hidden) continue;
        for (iz k = 0; k < gs->old.len; k++) {
            OldRow o = {};
            o.game  = (i32)gi;
            o.index = (i32)k;
            o.os    = osfromfilename(gs->old[k].name);
            o.suspect = gs->old[k].sparse;
            b32 current = 0;
            for (i32 si = r.setbeg[gi]; !current && si < r.setbeg[gi+1]; si++) {
                // A complete, wanted installer set of the game itself:
                // not a DLC, not a language left out by the filter
                FileSet *s = &lib->sets[si];
                if (s->kind!=KIND_INSTALLER || s->os!=o.os || s->product!=g->product) {
                    continue;
                }
                b32 any = 0;
                b32 all = 1;
                for (i32 m = 0; m < s->nmember; m++) {
                    i32 fi = lib->members[s->member+m];
                    any |= r.wanted[fi];
                    all &= scan->files[fi].status==FILE_OK && !scan->files[fi].sparse;
                }
                all &= any;
                current = all;
            }
            if (!r.named) {
                o.kind = OLD_MAYBE;
                maybe = push(perm, maybe, o);
            } else if (current) {
                o.kind = OLD_SUPERSEDED;
                sup = push(perm, sup, o);
            } else {
                o.kind = OLD_ONLYCOPY;
                only = push(perm, only, o);
            }
        }
    }
    for (iz gi = 0; gi < lib->games.len; gi++) {
        Game     *g  = &lib->games[gi];
        GameScan *gs = scan->games + gi;
        if (g->hidden && !flt->hidden) continue;
        for (iz k = 0; k < gs->archived.len; k++) {
            OldRow o  = {};
            o.game    = (i32)gi;
            o.index   = (i32)k;
            o.kind    = OLD_ARCHIVED;
            o.os      = osfromfilename(gs->archived[k].name);
            o.suspect = gs->archived[k].sparse;
            arch = push(perm, arch, o);
        }
    }
    for (iz i = 0; i < sup.len; i++)   r.old = push(perm, r.old, sup[i]);
    for (iz i = 0; i < arch.len; i++)  r.old = push(perm, r.old, arch[i]);
    for (iz i = 0; i < only.len; i++)  r.old = push(perm, r.old, only[i]);
    for (iz i = 0; i < maybe.len; i++) r.old = push(perm, r.old, maybe[i]);
    // Count only what the view lists: not the files of an ignored game
    for (iz i = 0; i < r.old.len; i++) {
        r.counts[VIEW_OLD] += (r.games[r.old[i].game].views>>VIEW_OLD) & 1;
    }
    return r;
}


// Listing a view

enum : i32 {
    SORT_TITLE,
    SORT_STATUS,
    SORT_FETCH,
    SORT_BUILT,
};

// Case-insensitive substring search over title and slug. Empty matches.
static b32 searchmatch(Game *g, Str q)
{
    q = trim(q);
    if (!q.len) {
        return 1;
    }
    Str hay[] = {g->title, g->slug};
    for (i32 h = 0; h < 2; h++) {
        Str s = hay[h];
        for (iz i = 0; i+q.len <= s.len; i++) {
            if (equalfold(takehead(cuthead(s, i), q.len), q)) {
                return 1;
            }
        }
    }
    return 0;
}

// What a game's status pill says comes from its most pressing category.
static u8 gamecat(GameView *gv)
{
    u8 worst = CAT_NONE;
    for (i32 c = 1; c < CAT_COUNT; c++) {
        if (gv->ncat[c] && catrank((u8)c)>catrank(worst)) {
            worst = (u8)c;
        }
    }
    return worst;
}

static i64 gamefetch(GameView *gv)
{
    return gv->updatebytes + gv->newbytes;
}

// How pressing an installed game's status is: an upgrade to install
// first, then magog's own installs, then Galaxy's.
static i32 instrank(View *v, i32 game)
{
    GameView *gv = v->games + game;
    if (gv->inst < 0) {
        return 0;
    } else if (v->inst->list[gv->inst].kind == INST_GALAXY) {
        return 1;
    }
    return gv->upgrade && gv->upready ? 3 : 2;
}

// A game as the table sorts it: by n, then s, each ascending unless
// desc, then by title ignoring case and by listing order, ascending.
struct SortItem {
    i64 n;
    Str s;
    Str title;
    i32 game;
    b32 desc;
};

static i32 cmptitle(Str a, Str b)
{
    iz n = a.len<b.len ? a.len : b.len;
    for (iz i = 0; i < n; i++) {
        i32 c = lowercase(a[i]) - lowercase(b[i]);
        if (c) return c;
    }
    return a.len<b.len ? -1 : a.len>b.len;
}

static b32 lessgame(SortItem *a, SortItem *b)
{
    i32 c = a->n<b->n ? -1 : a->n>b->n;
    c = c ? c : compare(a->s, b->s);
    if (c) {
        return a->desc ? c>0 : c<0;
    }
    c = cmptitle(a->title, b->title);
    return c ? c<0 : a->game<b->game;
}

// The games a view lists, after the search, in the given order. Its
// temporaries go in perm past the result.
static Slice<i32> viewgames(Arena *perm, View *v, i32 view, Str search,
                            i32 sortkey, b32 desc)
{
    iz n = 0;
    for (iz gi = 0; gi < v->lib->games.len; gi++) {
        GameView *gv = v->games + gi;
        n += (gv->views>>view & 1) && searchmatch(&v->lib->games[gi], search);
    }
    Slice<i32> r = {alloc<i32>(perm, n), 0, n};
    for (iz gi = 0; gi < v->lib->games.len; gi++) {
        GameView *gv = v->games + gi;
        if ((gv->views>>view & 1) && searchmatch(&v->lib->games[gi], search)) {
            r.data[r.len++] = (i32)gi;
        }
    }
    Arena     scratch = *perm;
    SortItem *items   = alloc<SortItem>(&scratch, r.len);
    for (iz i = 0; i < r.len; i++) {
        GameView *gv = v->games + r[i];
        SortItem *it = items + i;
        it->game  = r[i];
        it->title = v->lib->games[r[i]].title;
        it->desc  = desc;
        Install *in = view==VIEW_INSTALLED && gv->inst>=0 ? &v->inst->list[gv->inst] : 0;
        switch (sortkey) {
        case SORT_STATUS: it->n = in ? instrank(v, r[i]) : catrank(gamecat(gv)); break;
        case SORT_FETCH:
            if (in) {
                it->s = foldcase(&scratch, in->ver);
            } else {
                it->n = gamefetch(gv);
            }
            break;
        case SORT_BUILT:  it->s = in ? in->date : gv->gogbuilt; break;
        case SORT_TITLE:
            // Title is the primary key: compare it through s, folded
            it->s = foldcase(&scratch, it->title);
            break;
        }
    }
    sort(items, r.len, lessgame, scratch);
    for (iz i = 0; i < r.len; i++) {
        r[i] = items[i].game;
    }
    return r;
}

// Whether Upgrade can install a game's upset over it: a version other
// than the installed one, wholly in the folder, and an uninstaller to
// show the install is magog's to touch.
static b32 upgradable(View *v, i32 game)
{
    GameView *gv = v->games + game;
    return gv->inst>=0 && gv->upgrade && gv->upready &&
           v->inst->list[gv->inst].uninst.len;
}

// Whether Reinstall can install the installed version's set over it
// again, as upgradable but for the version.
static b32 reinstallable(View *v, i32 game)
{
    GameView *gv = v->games + game;
    return gv->inst>=0 && gv->upset>=0 && !gv->upgrade && gv->upready &&
           v->inst->list[gv->inst].uninst.len;
}

// What the view's primary action takes from these games: Update all
// (Reissue, Unverified and New version sets), Download all missing (New
// sets), Upgrade all (each game's upset), or for the others nothing by
// itself.
static ActionSum actionsum(View *v, Slice<i32> games, i32 view)
{
    ActionSum r   = {};
    Library  *lib = v->lib;
    if (view == VIEW_INSTALLED) {
        for (iz i = 0; i < games.len; i++) {
            if (!upgradable(v, games[i])) continue;
            FileSet *s = &lib->sets[v->games[games[i]].upset];
            r.games++;
            r.sets++;
            r.files += s->nmember;
            for (i32 m = 0; m < s->nmember; m++) {
                i64 n = lib->files[lib->members[s->member+m]].bytes;
                r.bytes += n>0 ? n : 0;
            }
        }
        return r;
    }
    for (iz i = 0; i < games.len; i++) {
        i32 gi    = games[i];
        b32 taken = 0;
        for (i32 si = v->setbeg[gi]; si < v->setbeg[gi+1]; si++) {
            FileSet *s  = &lib->sets[si];
            u8       sc = v->setcat[si];
            b32 want = view==VIEW_UPDATES ? updating(sc)
                     : view==VIEW_MISSING ? sc==CAT_NEW : 0;
            if (!want) {
                r.galaxy += sc==CAT_GALAXY && view==VIEW_UPDATES;
                continue;
            }
            taken = 1;
            r.sets++;
            b32 galaxy = 0;  // a part Galaxy is downloading: left to it
            for (i32 m = 0; m < s->nmember; m++) {
                i32 fi = lib->members[s->member+m];
                u8  c  = v->cat[fi];
                galaxy |= c == CAT_GALAXY;
                if (fetchable(c)) {
                    r.files++;
                    r.bytes += lib->files[fi].bytes>0 ? lib->files[fi].bytes : 0;
                }
            }
            r.galaxy += galaxy;
        }
        r.games += taken;
        GameView *gv = v->games + gi;
        r.unresolved += gv->ncat[CAT_UNRESOLVED];
    }
    return r;
}


// Rows of the game table

enum : u8 {
    ROW_GAME,
    ROW_SET,      // a set of several files, its parts below
    ROW_PART,
    ROW_FILE,     // a set of one file
    ROW_LISTED,   // a local installer another product lists
    ROW_OLD,
    ROW_STRAY,    // a folder matching no game
    ROW_HEAD,     // the Old view's heading of a verdict (index), or of
                  // the strays (OLD_COUNT)
};

struct Row {
    u8  kind;
    u8  last;    // the last row under its game
    i32 game;
    i32 set;     // ROW_SET, ROW_PART, ROW_FILE
    i32 file;    // ROW_PART, ROW_FILE: in the library
    i32 index;   // ROW_LISTED: in its GameScan; ROW_OLD: in the view's
                 // old; ROW_STRAY: in strays; ROW_HEAD: see above
};

// The sets of a game the table shows: those with a wanted member.
static b32 setshown(View *v, FileSet *s)
{
    for (i32 m = 0; m < s->nmember; m++) {
        if (v->wanted[v->lib->members[s->member+m]]) return 1;
    }
    return 0;
}

// The Old view's rows of the listed games, grouped by verdict, each
// group under its heading and sorted within it, then the stray folders
// under theirs. Sorting by status sorts by title.
static Slice<Row> oldrows(Arena *perm, View *v, Slice<i32> games, i32 sortkey, b32 desc)
{
    Library   *lib = v->lib;
    iz         n   = v->old.len;
    iz         cap = n + OLD_COUNT + 1 + v->scan->strays.len;
    Slice<Row> r   = {alloc<Row>(perm, cap), 0, cap};  // before scratch
    Arena  scratch = *perm;
    b32     *listed  = alloc<b32>(&scratch, lib->games.len);
    for (iz i = 0; i < games.len; i++) {
        listed[games[i]] = 1;
    }
    SortItem *items = alloc<SortItem>(&scratch, n);
    iz        len   = 0;
    for (iz i = 0; i < n; i++) {
        OldRow *o = &v->old[i];
        if (!listed[o->game]) continue;
        OldFile  *f  = oldfile(v->scan, o);
        SortItem *it = items + len++;
        it->game  = (i32)i;  // its row
        it->title = lib->games[o->game].title;
        it->desc  = desc;
        switch (sortkey) {
        case SORT_FETCH: it->n = f->size;  break;
        case SORT_BUILT: it->n = f->mtime; break;
        default:
            it->s = foldcase(&scratch, concat(&scratch, concat(&scratch, it->title, "/"), f->name));
        }
    }
    sort(items, len, lessgame, scratch);

    static u8 const order[] = {OLD_SUPERSEDED, OLD_ARCHIVED, OLD_ONLYCOPY, OLD_MAYBE};
    static_assert(countof(order) == OLD_COUNT);
    for (i32 g = 0; g < OLD_COUNT; g++) {
        i32 k    = order[g];
        b32 head = 0;
        for (iz i = 0; i < len; i++) {
            OldRow *o = &v->old[items[i].game];
            if (o->kind != k) continue;
            if (!head) {
                Row h = {};
                h.kind  = ROW_HEAD;
                h.game  = -1;
                h.index = k;
                r.data[r.len++] = h;
                head = 1;
            }
            Row row = {};
            row.kind  = ROW_OLD;
            row.game  = o->game;
            row.index = items[i].game;
            r.data[r.len++] = row;
        }
    }
    for (iz i = 0; i < v->scan->strays.len; i++) {
        if (!i) {
            Row h = {};
            h.kind  = ROW_HEAD;
            h.game  = -1;
            h.index = OLD_COUNT;
            r.data[r.len++] = h;
        }
        Row row = {};
        row.kind  = ROW_STRAY;
        row.game  = -1;
        row.index = (i32)i;
        r.data[r.len++] = row;
    }
    return r;
}

// The table's rows: each game, and under an expanded one its sets and
// their parts, then its local installers another product lists. The
// Old view lists old files instead (oldrows).
static Slice<Row> viewrows(Arena *perm, View *v, i32 view, Slice<i32> games,
                           b32 (*expanded)(void *, i32), void *ctx,
                           i32 sortkey, b32 desc)
{
    Slice<Row> r   = {};
    Library   *lib = v->lib;
    if (view == VIEW_OLD) {
        return oldrows(perm, v, games, sortkey, desc);
    }
    for (iz i = 0; i < games.len; i++) {
        i32 gi = games[i];
        Row g  = {};
        g.kind = ROW_GAME;
        g.game = gi;
        r = push(perm, r, g);
        if (!expanded(ctx, gi)) continue;
        iz first = r.len;
        for (i32 si = v->setbeg[gi]; si < v->setbeg[gi+1]; si++) {
            FileSet *s = &lib->sets[si];
            if (!setshown(v, s)) continue;
            Row row = {};
            row.game = gi;
            row.set  = si;
            if (s->nmember == 1) {
                row.kind = ROW_FILE;
                row.file = lib->members[s->member];
                r = push(perm, r, row);
                continue;
            }
            row.kind = ROW_SET;
            r = push(perm, r, row);
            for (i32 m = 0; m < s->nmember; m++) {
                Row part = row;
                part.kind = ROW_PART;
                part.file = lib->members[s->member+m];
                r = push(perm, r, part);
            }
        }
        GameScan *gs = v->scan->games + gi;
        for (iz k = 0; k < gs->elsewhere.len; k++) {
            Row row = {};
            row.kind  = ROW_LISTED;
            row.game  = gi;
            row.index = (i32)k;
            r = push(perm, r, row);
        }
        if (r.len > first) {
            r[r.len-1].last = 1;
        }
    }
    return r;
}

// A game's selection state over its fetchable sets: 0 none, 1 some, 2 all.
// selected tells whether a set is checked.
static i32 gamecheck(View *v, i32 game, b32 (*selected)(void *, i32), void *ctx)
{
    i32 n = 0, on = 0;
    for (i32 si = v->setbeg[game]; si < v->setbeg[game+1]; si++) {
        if (!fetchable(v->setcat[si])) continue;
        n++;
        on += selected(ctx, si) != 0;
    }
    return !n || !on ? 0 : on<n ? 1 : 2;
}

// Whether a set can be checked: it has something to fetch.
static b32 setcheckable(View *v, i32 set)
{
    return fetchable(v->setcat[set]);
}


// Text for the GUI and "magog status"

// The status pill of a game, and its tone (TONE_*), in a view.
struct Pill {
    Str text;
    i32 tone;
};

static Pill gamepill(Arena *a, View *v, i32 game)
{
    GameView *gv = v->games + game;
    Pill      p  = {};
    Buf       b(a, 48);
    if (gv->ncat[CAT_SUSPECT]) {
        p.text = "Suspect";
        p.tone = TONE_BAD;
    } else if (gv->updatesets) {
        print(&b, "Update \xc2\xb7 ");
        print(&b, (i64)gv->updatesets);
        print(&b, gv->updatesets==1 ? Str(" set") : Str(" sets"));
        p.text = finish(&b);
        p.tone = TONE_UPDATE;
    } else if (gv->ncat[CAT_GALAXY]) {
        p.text = "In Galaxy";
        p.tone = TONE_AMBER;
    } else if (gv->ncat[CAT_NEW] && !gv->haslocal) {
        p.text = "Not downloaded";
        p.tone = TONE_DIM;
    } else if (gv->ncat[CAT_NEW]) {
        print(&b, (i64)gv->ncat[CAT_NEW]);
        print(&b, " new");
        p.text = finish(&b);
        p.tone = TONE_UPDATE;
    } else if (gv->ncat[CAT_UNRESOLVED] && !gv->ncat[CAT_OK]) {
        p.text = "Unresolved";
        p.tone = TONE_DIM;
    } else if (gv->haslocal) {
        p.text = "Downloaded";
        p.tone = TONE_OK;
    } else if (!gv->nwanted) {
        p.text = "Nothing wanted";
        p.tone = TONE_DIM;
    } else {
        p.text = "Unresolved";
        p.tone = TONE_DIM;
    }
    return p;
}

// An installed game's status pill in the Installed view.
static Pill instpill(View *v, i32 game)
{
    GameView *gv = v->games + game;
    Pill      p  = {};
    if (gv->inst < 0) {
        return p;
    } else if (v->inst->list[gv->inst].kind == INST_GALAXY) {
        p.text = "Installed by Galaxy";
        p.tone = TONE_DIM;
    } else if (gv->upgrade && gv->upready) {
        p.text = "Upgrade available";
        p.tone = TONE_UPDATE;
    } else {
        p.text = "Installed";
        p.tone = TONE_OK;
    }
    return p;
}

// The chip beside an installed game's title in the other views, or null.
static Str instchip(View *v, i32 game)
{
    GameView *gv = v->games + game;
    if (gv->inst < 0) {
        return {};
    }
    return v->inst->list[gv->inst].kind==INST_GALAXY ? Str("Installed by Galaxy")
                                                    : Str("Installed");
}

// An installed game's second line: "installed 1.0 → GOG lists 1.1",
// else its folder, and its DLCs.
static Str instline(Arena *a, View *v, i32 game)
{
    GameView *gv = v->games + game;
    if (gv->inst < 0) {
        return {};
    }
    Install *in = &v->inst->list[gv->inst];
    Buf      b(a, 160);
    if (gv->upgrade) {
        LibFile *f = &v->lib->files[v->lib->members[v->lib->sets[gv->upset].member]];
        print(&b, "installed ");
        print(&b, in->ver.len ? in->ver : Str("(no version)"));
        print(&b, " \xe2\x86\x92 GOG lists ");
        print(&b, f->version.len ? f->version : Str("another build"));
        if (!gv->upready) {
            print(&b, " (not downloaded)");
        }
    } else {
        print(&b, shownpath(a, in->path));
    }
    if (gv->ndlc) {
        print(&b, " \xc2\xb7 ");
        print(&b, (i64)gv->ndlc);
        print(&b, gv->ndlc==1 ? Str(" DLC") : Str(" DLCs"));
    }
    return finish(&b);
}

static i32 cattone(u8 c)
{
    switch (c) {
    case CAT_OK:         return TONE_OK;
    case CAT_UNVERIFIED: return TONE_AMBER;
    case CAT_REISSUE:    return TONE_UPDATE;
    case CAT_NEWVERSION: return TONE_UPDATE;
    case CAT_NEW:        return TONE_UPDATE;
    case CAT_GALAXY:     return TONE_AMBER;
    case CAT_SUSPECT:    return TONE_BAD;
    case CAT_PARTIAL:    return TONE_UPDATE;
    case CAT_ELSEWHERE:  return TONE_AMBER;
    }
    return TONE_DIM;
}

static Str osshort(u8 os)
{
    static Str names[] = {"", "WIN", "MAC", "LNX", "OTHER"};
    return os<countof(names) ? names[os] : Str("");
}

static Str oslong(u8 os)
{
    static Str names[] = {"", "Windows", "macOS", "Linux", "other"};
    return os<countof(names) ? names[os] : Str("");
}

static void printdate(Buf *b, i64 ms)
{
    Civil c = civil(ms);
    print(b, (i64)c.year);
    putbyte(b, '-');
    printpad(b, c.month, 2);
    putbyte(b, '-');
    printpad(b, c.day, 2);
}

// An updated game's second line: "yours: file date 2018-02-13 → GOG
// lists 1.06.345 (built 2018-04-13)". It never says newer or older:
// GOG's version strings have no order.
static Str yoursline(Arena *a, View *v, i32 game, i64 utcoffset)
{
    GameView *gv = v->games + game;
    if (!gv->gogversion.len && !gv->gogbuilt.len) {
        return {};
    }
    Buf b(a, 128);
    if (gv->yours) {
        print(&b, "yours: file date ");
        printdate(&b, gv->yours + utcoffset);
        print(&b, " \xe2\x86\x92 ");
    }
    print(&b, "GOG lists ");
    print(&b, gv->gogversion.len ? gv->gogversion : Str("a new build"));
    if (gv->gogbuilt.len) {
        print(&b, " (built ");
        print(&b, takehead(gv->gogbuilt, 10));
        print(&b, ")");
    }
    return finish(&b);
}

// A set's header row: "Installer set · Windows · English · 2 files".
static Str setline(Arena *a, View *v, i32 set)
{
    FileSet *s = &v->lib->sets[set];
    LibFile *f = &v->lib->files[v->lib->members[s->member]];
    Buf      b(a, 96);
    print(&b, s->kind==KIND_PATCH ? Str("Patch set") : s->kind==KIND_EXTRA
              ? Str("Extra in parts") : Str("Installer set"));
    if (s->os != OS_NONE) {
        print(&b, " \xc2\xb7 ");
        print(&b, oslong(s->os));
    }
    if (f->lang.len) {
        print(&b, " \xc2\xb7 ");
        print(&b, langenglish(f->lang));
    }
    if (f->version.len) {
        print(&b, " \xc2\xb7 ");
        print(&b, f->version);
    }
    print(&b, " \xc2\xb7 ");
    print(&b, (i64)s->nmember);
    print(&b, " files");
    return finish(&b);
}


// Transfer speeds
//
// A speed is the bytes over the last half minute, from a sample each
// second, so it reads as an average, and the time left from it holds
// steady. Nothing shows for the first few seconds.

enum : i32 {
    RATE_N = 31,  // samples kept: a 30-step window
};

enum : i64 {
    RATE_STEP = 1000000,  // µs between samples
    RATE_MIN  = 3000000,  // µs of samples before there is a speed
};

struct Rate {
    i64 t[RATE_N];  // sample times (µs), a ring
    i64 b[RATE_N];  // bytes by then
    i32 next;
    i32 len;
    i64 nowt;       // the latest progress, between samples
    i64 nowb;
};

// Note progress: bytes so far at time now (µs). Bytes going back (a
// download started over) start the window over too.
static void rateadd(Rate *r, i64 now, i64 bytes)
{
    if (r->len && bytes<r->nowb) {
        *r = {};
    }
    r->nowt = now;
    r->nowb = bytes;
    i32 last = (r->next + RATE_N - 1) % RATE_N;
    if (r->len && now-r->t[last]<RATE_STEP) {
        return;
    }
    r->t[r->next] = now;
    r->b[r->next] = bytes;
    r->next = (r->next + 1) % RATE_N;
    r->len += r->len < RATE_N;
}

// Bytes per second over the window, or 0 until it spans RATE_MIN.
static i64 rateof(Rate *r)
{
    if (!r->len) {
        return 0;
    }
    i32 first = (r->next + RATE_N - r->len) % RATE_N;
    i64 dt    = r->nowt - r->t[first];
    if (dt < RATE_MIN) {
        return 0;
    }
    return (r->nowb - r->b[first]) * 1000000 / dt;
}
