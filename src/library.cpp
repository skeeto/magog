// Library: the games, products and files the account owns, built from
// the cached listing and details into one snapshot of flat arrays
// This is free and unencumbered software released into the public domain.

enum : u8 {
    OS_NONE,     // extras
    OS_WINDOWS,
    OS_MAC,
    OS_LINUX,
    OS_OTHER,
};

enum : u8 {
    KIND_INSTALLER,
    KIND_PATCH,
    KIND_EXTRA,
};

// One downloadable file: an installer part, a patch, or an extra. The
// first fields come from gameDetails, the rest from resolving it at the
// CDN, which is cached per file (resolve).
struct LibFile {
    Str url;        // manualUrl, relative to embed.gog.com
    Str name;       // as GOG names it
    Str osname;     // windows, mac, linux; empty for extras
    Str lang;       // as GOG names it, e.g. "English"; empty for extras
    Str version;
    Str size;       // as GOG states it, e.g. "1.2 GB"
    Str type;       // of an extra, e.g. "manuals"
    u8  kind;
    u8  os;
    i32 game;
    i32 product;
    i32 set;        // in Library::sets
    i32 part;       // its place in that set, from 0

    b32 resolved;
    b32 nameonly;   // resolved to a name alone: no size or MD5 yet
    b32 gone;       // GOG has no file to name (a 404): never resolved
    Str filename;
    i64 bytes;      // exact size, or -1 if unknown
    Str md5;        // of the whole file, from the checksum XML
    i32 chunks;     // in the checksum XML, of 10 MiB each
    Str err;        // why it could not be resolved
    Str built;      // when GOG built it, as its checksum XML says
                    //   ("2021-01-08 23:33:41"), or null
};

// The game itself or one of its DLCs, whose files all go in the game's
// folder.
struct Product {
    Str title;
    Str slug;       // a DLC's from its manualUrls, empty if it has none
    i32 game;
    i32 file;       // its files: files[file .. file+nfile)
    i32 nfile;
};

// The listing's "url", the path of a game's store page, which often
// isn't its slug ("/en/game/wing_commander_35th_anniversary_edition"
// for wing_commander): null unless a plain path.
static Str pagepath(Str url)
{
    if (url.len<2 || url.data[0]!='/' || url.data[1]=='/') {
        return {};
    }
    for (iz i = 0; i < url.len; i++) {
        u8 c = url.data[i];
        b32 ok = (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') ||
                 c=='_' || c=='-' || c=='.' || c=='/';
        if (!ok) return {};
    }
    return url;
}

struct Game {
    i64 id;
    Str title;
    Str slug;
    Str page;       // its store page's path on www.gog.com, or null
    Str image;      // protocol-relative base URL of its images
    i32 product;    // products[product .. product+nproduct), itself first
    i32 nproduct;
    i32 file;       // files[file .. file+nfile), in listing order
    i32 nfile;
    b32 updated;    // GOG marks it as updated
    i64 listedat;   // when GOG sent the listing page it is on
    b32 hidden;
    b32 nodetails;  // its details could not be loaded
};

// Files that go together: an installer with its parts, a multi-part
// patch or extra, or a single file.
struct FileSet {
    Str key;        // <stem>@<version>
    i32 game;
    i32 product;
    i32 member;     // its files: members[member .. member+nmember), by part
    i32 nmember;
    u8  kind;
    u8  os;
    b32 note;       // its parts don't line up: a gap, or "(Part N of M)"
                    //   names that disagree with the grouping
};

enum : iz {
    MAX_URL   = 1024,  // a file's URL, version and size, together
    MAX_PAGES = 1000,  // listing pages, of 100 products each
    GONE_MAX  = 16,    // downloads GOG won't name, yet the index is complete
};

struct Library {
    Slice<Game>      games;
    Slice<Product>   products;
    Slice<LibFile>   files;
    Slice<FileSet>   sets;
    Slice<i32>       members;
    Map<i32>        *byslug;   // game slug to games index
    Map<Slice<i32>> *byname;   // case-folded file name to files indexes
    iz               missing;  // games whose details could not be loaded
    iz               unnamed;  // files not resolved to a name, but for
    iz               gone;     //   those GOG has no file for
    b32              named;    // every file named, every game's details
                               //   loaded: the name index is complete
    Slice<Str>       errs;     // what failed while building it, as
                               //   "URL: why", in order
    b32              ok;       // the whole listing was loaded
};

struct Filter {
    Slice<Str> oses;    // empty means all, unless nooses
    Slice<Str> langs;   // empty means all
    b32        nooses;  // no platform at all: extras only
    b32        noextras;
};

static b32 member(Slice<Str> set, Str s)
{
    for (iz i = 0; i < set.len; i++) {
        if (equalfold(set[i], s)) return 1;
    }
    return 0;
}

// The language a game's files are wanted in when none of its files is
// in langs: its first, in listing order. Null if langs matches one of
// its languages, or takes them all. Sync, scan and the view share it,
// so that what the view wants is also what gets resolved.
static Str fallbacklang(Slice<Str> langs, Library *lib, Game *g)
{
    if (!langs.len) {
        return {};
    }
    Str first = {};
    for (i32 k = 0; k < g->nfile; k++) {
        LibFile *f = &lib->files[g->file+k];
        if (f->kind==KIND_EXTRA || !f->lang.len) continue;
        if (member(langs, f->lang)) {
            return {};
        }
        first = first.len ? first : f->lang;
    }
    return first;
}

// Whether the filter wants this file, given its game's fallback.
static b32 wanted(Filter *f, Str fallback, LibFile *d)
{
    if (d->kind == KIND_EXTRA) {
        return !f->noextras;
    } else if (f->nooses || (f->oses.len && !member(f->oses, d->osname))) {
        return 0;
    } else if (!f->langs.len || !d->lang.len) {
        return 1;
    }
    return fallback.len ? d->lang==fallback : member(f->langs, d->lang);
}


// Building

static u8 osfromname(Str s)
{
    if (s == "windows") return OS_WINDOWS;
    if (s == "mac")     return OS_MAC;
    if (s == "linux")   return OS_LINUX;
    return OS_OTHER;
}

// The slug in a manualUrl, /downloads/<slug>/en1installer0, or null.
static Str urlslug(Str url)
{
    Cut c = cut(url, '/');
    if (!c.ok || c.head.len) {
        return {};
    }
    c = cut(c.tail, '/');
    if (!c.ok || c.head!="downloads") {
        return {};
    }
    return cut(c.tail, '/').head;
}

static LibFile newfile(Arena *perm, Json *f, i32 game, i32 product)
{
    LibFile d = {};
    d.url     = keep(perm, jsonstr(jsonget(f, "manualUrl")));
    d.name    = keep(perm, jsonstr(jsonget(f, "name")));
    d.version = keep(perm, jsonstr(jsonget(f, "version")));
    d.size    = keep(perm, jsonstr(jsonget(f, "size")));
    d.game    = game;
    d.product = product;
    d.bytes   = -1;
    return d;
}

// Whether a file's strings fit a job's inputs, with room to spare.
// GOG's never come near; one that does can't be fetched, so isn't listed.
static b32 fileok(LibFile *f)
{
    return f->url.len + f->version.len + f->size.len <= MAX_URL;
}

// Append a product's files from its gameDetails object, then its DLCs
// as products of their own, in listing order: GOG places DLC files in
// the base game's folder.
static void addproduct(Arena *perm, Library *lib, i32 game, Json *details, Str title, Str slug)
{
    i32     index = (i32)lib->products.len;
    Product p     = {};
    p.title = title;
    p.slug  = slug;
    p.game  = game;
    p.file  = (i32)lib->files.len;
    lib->products = push(perm, lib->products, p);

    // "downloads": [["English", {"windows": [{...}, ...], ...}], ...]
    for (Json *pair = jsonget(details, "downloads")->child; pair; pair = pair->next) {
        Str lang = keep(perm, jsonstr(jsonat(pair, 0)));
        for (Json *os = jsonat(pair, 1)->child; os; os = os->next) {
            Str osname = keep(perm, os->key);
            for (Json *f = os->child; f; f = f->next) {
                LibFile d = newfile(perm, f, game, index);
                if (!fileok(&d)) {
                    continue;
                }
                d.osname  = osname;
                d.os      = osfromname(osname);
                d.lang    = lang;
                d.kind    = find(urlbasename(d.url), "patch")<0 ? KIND_INSTALLER
                                                                 : KIND_PATCH;
                lib->files = push(perm, lib->files, d);
            }
        }
    }
    for (Json *f = jsonget(details, "extras")->child; f; f = f->next) {
        LibFile d = newfile(perm, f, game, index);
        if (!fileok(&d)) {
            continue;
        }
        d.type    = keep(perm, jsonstr(jsonget(f, "type")));
        d.kind    = KIND_EXTRA;
        lib->files = push(perm, lib->files, d);
    }

    Product *self = &lib->products[index];
    self->nfile = (i32)lib->files.len - self->file;
    if (!self->slug.len && self->nfile) {
        self->slug = urlslug(lib->files[self->file].url);
    }

    for (Json *dlc = jsonget(details, "dlcs")->child; dlc; dlc = dlc->next) {
        Str t = keep(perm, trim(jsonstr(jsonget(dlc, "title"))));
        addproduct(perm, lib, game, dlc, t, {});
    }
}


// Installer sets
//
// GOG lists the parts of an installer as separate files, and the same
// for multi-part patches and extras. Their names tell which go together:
// <stem>.exe with <stem>-1.bin up to <stem>-N.bin, or <stem>_part_1.zip
// up to <stem>_part_N.zip, among the files of one product, kind, OS,
// language and version. Files without such names whose GOG names carry
// a consistent "(Part N of M)" also form a set (Witcher 2 for macOS: a
// .pkg and GameData_1_aa to _ac). Every other file is a set of its own.

enum : i32 {
    STEM_NONE,
    STEM_EXE,   // <stem>.exe is part 0, <stem>-N.bin is part N
    STEM_ZIP,   // <stem>_part_N.zip is part N-1
};

struct Stem {
    Str stem;
    i32 part;
    i32 scheme;
};

// A trailing number after a separator: "x-12" gives "x" and 12.
static Stem trailnum(Str base, Str sep, i32 scheme, i32 first)
{
    Stem r = {};
    iz   i = base.len;
    for (; i>0 && digit(base[i-1]); i--) {}
    Str head = takehead(base, i);
    Int n    = parseint(cuthead(base, i));
    if (i==base.len || !endswithfold(head, sep) || !n.ok || n.val<first || n.val>9999) {
        return r;
    }
    r.stem   = cuttail(head, sep.len);
    r.part   = (i32)n.val - first + (scheme==STEM_EXE);
    r.scheme = r.stem.len ? scheme : STEM_NONE;
    return r;
}

static Stem parsestem(Str name)
{
    Stem r = {};
    if (endswithfold(name, ".exe")) {
        r.stem   = cuttail(name, 4);
        r.scheme = r.stem.len ? STEM_EXE : STEM_NONE;
    } else if (endswithfold(name, ".bin")) {
        r = trailnum(cuttail(name, 4), "-", STEM_EXE, 1);
    } else if (endswithfold(name, ".zip")) {
        r = trailnum(cuttail(name, 4), "_part_", STEM_ZIP, 1);
    }
    return r;
}

struct PartName {
    Str base;  // the name without its part text
    i32 n;     // from 1
    i32 m;
    b32 ok;
};

// "(Part N of M)" in a GOG name, also without parentheses or in
// lowercase, as GOG sometimes writes it.
static PartName parsepartname(Str name)
{
    PartName r = {};
    for (iz i = 0; i+5 <= name.len; i++) {
        if (!equalfold(takehead(cuthead(name, i), 5), "part ")) {
            continue;
        }
        iz j = i + 5;
        iz a = j;
        for (; j<name.len && digit(name[j]); j++) {}
        Int n = parseint(span(name.data+a, name.data+j));
        if (!n.ok || !startswith(cuthead(name, j), " of ")) {
            continue;
        }
        j += 4;
        iz b = j;
        for (; j<name.len && digit(name[j]); j++) {}
        Int m = parseint(span(name.data+b, name.data+j));
        if (!m.ok || n.val<1 || n.val>m.val || m.val>9999) {
            continue;
        }
        iz beg = i;
        iz end = j;
        if (beg>0 && name[beg-1]=='(' && end<name.len && name[end]==')') {
            beg--;
            end++;
        }
        r.base = trim(span(name.data, name.data+beg));
        r.n    = (i32)n.val;
        r.m    = (i32)m.val;
        r.ok   = 1;
        return r;
    }
    return r;
}

// Product, kind, OS, language and version: what the files of one set
// share, as part of a grouping key.
static void printsetkey(Buf *b, LibFile *f)
{
    print(b, (i64)f->product);
    putbyte(b, '|');
    print(b, (i64)f->kind);
    putbyte(b, '|');
    print(b, f->osname);
    putbyte(b, '|');
    print(b, f->lang);
    putbyte(b, '|');
    print(b, f->version);
    putbyte(b, '|');
}

static b32 lesspart(i32 **a, i32 **b)
{
    return (*a)[1] < (*b)[1];
}

// Group each game's files into sets, in listing order of first parts.
static void groupsets(Arena *perm, Arena scratch, Library *lib)
{
    for (iz gi = 0; gi < lib->games.len; gi++) {
        Game  *g   = &lib->games[gi];
        Arena  tmp = scratch;
        i32    n   = g->nfile;
        i32   *grp = alloc<i32>(&tmp, n);  // group of each file, from 1
        i32   *num = alloc<i32>(&tmp, n);  // part of each file
        i32   *cnt = alloc<i32>(&tmp, n+1);
        i32    ngroups = 0;
        LibFile *files = lib->files.data + g->file;

        // By stem
        Map<i32> *bystem = 0;
        for (i32 k = 0; k < n; k++) {
            LibFile *f = files + k;
            Stem     s = f->resolved ? parsestem(f->filename) : Stem{};
            if (!s.scheme) {
                continue;
            }
            Buf key(&tmp, 128);
            printsetkey(&key, f);
            print(&key, (i64)s.scheme);
            putbyte(&key, '|');
            print(&key, foldcase(&tmp, s.stem));
            i32 *id = upsert(&bystem, finish(&key), &tmp);
            if (!*id) *id = ++ngroups;
            grp[k] = *id;
            num[k] = s.part;
            cnt[*id]++;
        }

        // Files outside stem groups of two or more, by "(Part N of M)"
        Map<i32> *byname = 0;
        i32       first  = ngroups;  // name groups come after
        for (i32 k = 0; k < n; k++) {
            if (grp[k] && cnt[grp[k]]>1) {
                continue;
            }
            PartName p = parsepartname(files[k].name);
            if (!p.ok || p.m<2) {
                continue;
            }
            Buf key(&tmp, 128);
            printsetkey(&key, files+k);
            print(&key, (i64)p.m);
            putbyte(&key, '|');
            print(&key, p.base);
            i32 *id = upsert(&byname, finish(&key), &tmp);
            if (!*id) *id = ++ngroups;
            grp[k] = *id;
            num[k] = p.n - 1;
        }
        // A name group holds exactly parts 1 to M, or it falls apart
        for (i32 id = first+1; id <= ngroups; id++) {
            i32 m    = 0;
            u64 seen = 0;  // parts seen, when M is small enough to tell
            i32 got  = 0;
            b32 bad  = 0;
            for (i32 k = 0; k < n; k++) {
                if (grp[k] != id) continue;
                m = parsepartname(files[k].name).m;
                if (num[k]>=64 || seen>>num[k]&1) {
                    bad = 1;
                } else {
                    seen |= (u64)1 << num[k];
                }
                got++;
            }
            if (bad || got!=m) {
                for (i32 k = 0; k < n; k++) {
                    if (grp[k] == id) grp[k] = 0;
                }
            }
        }

        // Emit the sets in listing order of their first files
        b32 *done = alloc<b32>(&tmp, ngroups+1);
        for (i32 k = 0; k < n; k++) {
            if (grp[k] && done[grp[k]]) {
                continue;
            }
            Slice<i32 *> parts = {};  // pairs of file and part
            i32          end   = grp[k] ? n : k+1;  // a file alone: itself
            for (i32 j = k; j < end; j++) {
                if (j==k || (grp[k] && grp[j]==grp[k])) {
                    i32 *pair = alloc<i32>(&tmp, 2);
                    pair[0] = j;
                    pair[1] = grp[k] ? num[j] : 0;
                    parts = push(&tmp, parts, pair);
                }
            }
            if (grp[k]) done[grp[k]] = 1;
            sort(parts.data, parts.len, lesspart, tmp);

            FileSet s = {};
            s.game    = (i32)gi;
            s.product = files[k].product;
            s.kind    = files[k].kind;
            s.os      = files[k].os;
            s.member  = (i32)lib->members.len;
            s.nmember = (i32)parts.len;
            i32 base  = parts[0][1];
            s.note    = base != 0;  // its first part is missing
            for (iz p = 0; p < parts.len; p++) {
                i32      j = parts[p][0];
                LibFile *f = files + j;
                f->set  = (i32)lib->sets.len;
                f->part = (i32)p;
                lib->members = push(perm, lib->members, g->file+j);
                // Parts run on without gaps, matching any part names
                PartName pn = parsepartname(f->name);
                s.note |= parts[p][1] != base+(i32)p;
                s.note |= pn.ok && parts.len>1 && (pn.m!=parts.len || pn.n!=p+1);
            }

            LibFile *head = files + parts[0][0];
            Stem     st   = head->resolved ? parsestem(head->filename) : Stem{};
            Buf      key(perm, 64);
            if (st.scheme && parts.len>1) {
                print(&key, st.stem);
            } else {
                print(&key, head->resolved ? head->filename : head->url);
            }
            putbyte(&key, '@');
            print(&key, head->version);
            s.key = finish(&key);
            lib->sets = push(perm, lib->sets, s);
        }
    }
}

// Index every resolved file by its case-folded name, across all games.
static void indexnames(Arena *perm, Arena scratch, Library *lib)
{
    for (iz i = 0; i < lib->files.len; i++) {
        LibFile *f = &lib->files[i];
        if (!f->resolved) {
            continue;
        }
        Arena       tmp  = scratch;
        Str         name = foldcase(&tmp, f->filename);
        Slice<i32> *list = upsert(&lib->byname, name, 0);
        if (!list) {
            list = upsert(&lib->byname, clone(perm, name), perm);
        }
        *list = push(perm, *list, (i32)i);
    }
}

// The files of any game named name, ignoring case.
static Slice<i32> lookupname(Library *lib, Arena scratch, Str name)
{
    Slice<i32> *list = upsert(&lib->byname, foldcase(&scratch, name), 0);
    return list ? *list : Slice<i32>{};
}

static void setresolved(Arena *perm, LibFile *f, Resolved r)
{
    f->resolved = r.ok;
    f->nameonly = r.ok && r.nameonly;
    f->gone     = r.gone;
    f->filename = keep(perm, r.filename);
    f->bytes    = r.bytes;
    f->md5      = keep(perm, r.md5);
    f->chunks   = r.chunks;
    f->built    = r.built.len>=10 ? keep(perm, r.built) : Str{};  // a date first
    f->err      = keep(perm, r.err);
}

// The first half of building a library: the games in the listing, from
// the cache when younger than maxage (only the cache with CACHE_ONLY),
// else from GOG. Temporaries go in scratch, which must not overlap perm.
// Without the whole listing, the library has no games and is not ok.
static Library listgames(App *app, Arena *perm, Arena scratch, i64 maxage)
{
    Library lib = {};
    for (i64 page = 1, pages = 1; page <= pages; page++) {
        Arena  tmp = scratch;
        Cached c   = cachedget(app, &tmp, listingurl(&tmp, page), maxage, 0);
        if (c.err.data) {
            lib.errs = push(perm, lib.errs, clone(perm, c.err));
        }
        if (!c.body.data) {
            Library none = {};
            none.errs = lib.errs;
            return none;
        }
        Str     src = c.body;
        JsonDoc doc = jsonparse(&tmp, src);
        Json   *ps  = jsonget(doc.root, "products");
        pages = jsonint(jsonget(doc.root, "totalPages"), 0);
        pages = pages>MAX_PAGES ? (i64)MAX_PAGES : pages;
        if (ps->type!=JSON_ARRAY || (pages<page && (page>1 || ps->child))) {
            // Not a page of the listing (perhaps cached by an older magog):
            // the end of it is unknown, so none of it counts
            Str why = concat(perm, listingurl(perm, page), ": not a listing");
            Library none = {};
            none.errs = push(perm, lib.errs, why);
            return none;
        }
        for (Json *p = ps->child; p; p = p->next) {
            Game g = {};
            g.id      = jsonint(jsonget(p, "id"), 0);
            g.title   = keep(perm, trim(jsonstr(jsonget(p, "title"))));
            g.slug    = keep(perm, jsonstr(jsonget(p, "slug")));
            g.page    = keep(perm, pagepath(jsonstr(jsonget(p, "url"))));
            g.image   = keep(perm, jsonstr(jsonget(p, "image")));
            g.updated = jsonint(jsonget(p, "updates"), 0) > 0;
            g.listedat = c.mtime;
            g.hidden  = jsonbool(jsonget(p, "isHidden"), 0);
            lib.games = push(perm, lib.games, g);
        }
    }
    for (iz i = 0; i < lib.games.len; i++) {
        *upsert(&lib.byslug, lib.games[i].slug, perm) = (i32)i;
    }
    lib.ok = 1;
    return lib;
}

// The second half: every game's details, likewise, then the cached
// records of resolved files, the sets, and the name index.
static void loaddetails(App *app, Arena *perm, Arena scratch, Library *lib, i64 maxage)
{
    for (iz i = 0; i < lib->games.len; i++) {
        Game *g = &lib->games[i];
        g->product = (i32)lib->products.len;
        g->file    = (i32)lib->files.len;

        Arena  tmp = scratch;
        Cached c   = cachedget(app, &tmp, detailsurl(&tmp, g->id), maxage, 0);
        Str    src = c.body;
        if (c.err.data) {
            lib->errs = push(perm, lib->errs, clone(perm, c.err));
        }
        JsonDoc doc = src.data ? jsonparse(&tmp, src) : JsonDoc{};
        if (src.data && doc.root->type!=JSON_OBJECT) {
            // Not a game's details (perhaps cached by an older magog)
            Str url = detailsurl(perm, g->id);
            lib->errs = push(perm, lib->errs, concat(perm, url, ": not a game's details"));
        }
        if (doc.root && doc.root->type==JSON_OBJECT) {
            addproduct(perm, lib, (i32)i, doc.root, g->title, g->slug);
        } else {
            g->nodetails = 1;
            lib->missing++;
            Product p = {};
            p.title = g->title;
            p.slug  = g->slug;
            p.game  = (i32)i;
            p.file  = g->file;
            lib->products = push(perm, lib->products, p);
        }
        g->nproduct = (i32)lib->products.len - g->product;
        g->nfile    = (i32)lib->files.len - g->file;
    }

    for (iz i = 0; i < lib->files.len; i++) {
        LibFile *f   = &lib->files[i];
        Arena    tmp = scratch;
        setresolved(perm, f, loadresolved(app, &tmp, f->url, f->version, f->size));
        lib->unnamed += !f->resolved && !f->gone;
        lib->gone    += f->gone;
        if (!f->built.len && ishex32(f->md5)) {
            // Not in an older record: the timestamp is in the checksum
            // XML's first element, near the start
            Str head = os_readat(app->os, &tmp, xmlpath(app, &tmp, f->md5), 0, 1024);
            Str ts   = xmlattr(&tmp, head, "timestamp");
            f->built = ts.len>=10 ? clone(perm, ts) : Str{};  // a date first
        }
    }

    groupsets(perm, scratch, lib);
    indexnames(perm, scratch, lib);
    // A few downloads GOG won't name don't hold verdicts back, but many
    // means something else went wrong: their names might be any file's
    lib->named = lib->ok && !lib->missing && !lib->unnamed && lib->gone<=GONE_MAX;
}

static Library buildlibrary(App *app, Arena *perm, Arena scratch, i64 maxage)
{
    Library lib = listgames(app, perm, scratch, maxage);
    loaddetails(app, perm, scratch, &lib, maxage);
    return lib;
}
