// Transfers: one file from GOG's CDN into a partial in !Temp, read back,
// and staged, in Galaxy's layout
//
// A member of a queue item is one file. Its durable record is
// items/<item>m<k>.json in the data folder, written only by the one job
// that owns the member at that moment, and returned in that job's
// outcome. The record names every file magog made for the member by
// identity, so no moment leaves a file magog can't tell is its own:
//   1. create <file>.magog-<item>m<k> and size it (under spacelock)
//   2. record its identity, close it
//   3. rename it to <file>.download, never replacing, and reopen it
//   4. likewise <file>.magog-<item>m<k>s, written all not started,
//      becomes <file>.state
// Chunks are fetched in ascending order and checked by MD5 before they
// are written. Every 5 s the .download is flushed before the .state is
// written, so a .state never claims a chunk that isn't on the disk. On
// reopening, chunks not marked done are checked against their MD5s, so
// those written since the last .state count too.
//
// No signed CDN address leaves the job's arena: not in a record, an
// error, or a log.
//
// This is free and unencumbered software released into the public domain.

enum : i32 {
    OUT_DOWNLOADED = 1,  // every chunk done: read it back next
    OUT_STAGED,          // read back and staged as <file> in !Temp
    OUT_BADCHUNKS,       // the read-back found bad chunks, now to fetch
    OUT_REISSUED,        // GOG changed the file: the record has its new
                         //   size and MD5, and the partial is to discard
    OUT_GONE,            // GOG no longer offers it
    OUT_HELD,            // wait until the record's heldtill
    OUT_BLOCKED,         // needs the user: err says why
    OUT_SPACE,           // not enough free space
    OUT_FAILED,          // err says why
    OUT_DISCARDED,       // the member's files are gone
    OUT_GALAXY,          // Galaxy is running where this would write:
                         //   err names it, and nothing was changed
    OUT_PRESENT,         // another program finished the partial and put
                         //   it in the game folder: reconcile, nothing
                         //   was changed
};

enum : i64 {
    SPACE_MARGIN = (i64)1 << 30,  // free space kept beyond a download
    FLUSH_US     = 5000000,       // between .state writes
    MAX_TRIES    = 8,             // network failures with no chunk landing
    MAX_CHUNKFAIL= 3,             // checksum failures of one chunk
    MAX_ROUNDS   = 3,             // read-backs that find bad chunks
    MAX_HOLD     = 15*MINUTE,     // longest Retry-After honored
    MAX_FILE     = (i64)1 << 40,  // larger sizes from the CDN are refused
};

// The durable record of one member of a queue item.
struct Rec {
    i64        item;
    i32        index;
    i64        game;
    Str        file;       // its name in the game folder
    Str        url;        // its manualUrl
    i64        bytes;      // expected size
    Str        md5;        // expected MD5, or null if unknown
    FileId     part;       // .magog-…m<k>, then .download
    FileId     statefile;  // .magog-…m<k>s, then .state
    FileId     staged;     // the finished file in !Temp, then placed;
                           //   a kept member's file in its folder
    i64        mtime;      // a kept member's, when it was checked
    Slice<Str> dirs;       // directories its fetch created, outermost first
    Slice<FileId> dirids;  // and each one's identity, if known: removed
                           //   only while still that very directory
    Str        validator;  // no XML: the CDN's, at the first response
    Str        host;       //   from this CDN host
    Str        candmd5;    // a 32-hex ETag, the CDN's MD5 of the file
    Str        chunkmd5s;  // no XML: per chunk, as received, 32 hex each
    Str        gotmd5;     // the read-back's MD5 of the whole file
    i64        fetched;    // chunks fetched over the network, ever
    i64        resolves[3];// recent re-resolves (ms), for the budget
    i64        heldtill;   // OUT_HELD: until when (ms)
    i32        tries;      // network failures since a chunk last landed
    i32        rounds;     // read-backs that found bad chunks
    b32        restarted;  // no XML: restarted once on the CDN's MD5
    b32        adopted;    // Galaxy began its partial, which magog
                           //   continues: never removed, and every
                           //   chunk checked again on reopening
};

// A file's identity as text, "<volume>:<index>" in hex.
static Str idstr(Arena *a, FileId id)
{
    static u8 const digits[] = "0123456789abcdef";
    u8 *tmp = alloc<u8>(a, 33);
    for (i32 i = 0; i < 16; i++) {
        tmp[i]    = digits[(id.volume >> (60 - 4*i)) & 15];
        tmp[17+i] = digits[(id.index  >> (60 - 4*i)) & 15];
    }
    tmp[16] = ':';
    return {tmp, 33};
}

static void putid(JsonOut *w, Str key, FileId id)
{
    if (id.ok) {
        alignas(16) byte mem[64];
        Arena a = {mem, mem+countof(mem)};
        putstrkey(w, key, idstr(&a, id));
    }
}

static FileId parseid(Str s)
{
    FileId r = {};
    if (s.len!=33 || s[16]!=':') {
        return r;
    }
    for (i32 i = 0; i < 16; i++) {
        i32 a = hexval(s[i]);
        i32 b = hexval(s[17+i]);
        if (a<0 || b<0) {
            return {};
        }
        r.volume = r.volume<<4 | (u64)a;
        r.index  = r.index <<4 | (u64)b;
    }
    r.ok = 1;
    return r;
}

static void putrec(JsonOut *w, Rec *r)
{
    putobject(w);
    putintkey(w, "item", r->item);
    putintkey(w, "member", r->index);
    putintkey(w, "game", r->game);
    putstrkey(w, "file", r->file);
    putstrkey(w, "url", r->url);
    putintkey(w, "bytes", r->bytes);
    if (r->md5.len)       putstrkey(w, "md5", r->md5);
    putid(w, "part", r->part);
    putid(w, "statefile", r->statefile);
    putid(w, "staged", r->staged);
    if (r->mtime)         putintkey(w, "mtime", r->mtime);
    if (r->dirs.len) {
        putkey(w, "dirs");
        putarray(w);
        for (iz i = 0; i < r->dirs.len; i++) {
            putstr(w, r->dirs[i]);
        }
        putend(w);
        putkey(w, "dirids");
        putarray(w);
        for (iz i = 0; i < r->dirs.len; i++) {
            alignas(16) byte mem[64];
            Arena a  = {mem, mem+countof(mem)};
            FileId d = i<r->dirids.len ? r->dirids[i] : FileId{};
            putstr(w, d.ok ? idstr(&a, d) : Str{""});
        }
        putend(w);
    }
    if (r->validator.len) putstrkey(w, "validator", r->validator);
    if (r->host.len)      putstrkey(w, "host", r->host);
    if (r->candmd5.len)   putstrkey(w, "candmd5", r->candmd5);
    if (r->chunkmd5s.len) putstrkey(w, "chunkmd5s", r->chunkmd5s);
    if (r->gotmd5.len)    putstrkey(w, "gotmd5", r->gotmd5);
    if (r->fetched)       putintkey(w, "fetched", r->fetched);
    if (r->resolves[0]) {
        putkey(w, "resolves");
        putarray(w);
        for (i32 i = 0; i<3 && r->resolves[i]; i++) {
            putint(w, r->resolves[i]);
        }
        putend(w);
    }
    if (r->heldtill)      putintkey(w, "heldtill", r->heldtill);
    if (r->tries)         putintkey(w, "tries", r->tries);
    if (r->rounds)        putintkey(w, "rounds", r->rounds);
    if (r->restarted) {
        putkey(w, "restarted");
        putbool(w, 1);
    }
    if (r->adopted) {
        putkey(w, "adopted");
        putbool(w, 1);
    }
    putend(w);
}

static Str renderrec(Arena *a, Rec *r)
{
    Buf     b(a);
    JsonOut w = {&b};
    putrec(&w, r);
    return finish(&b);
}

static Rec readrec(Arena *perm, Json *j)
{
    Rec r = {};
    r.item      = jsonint(jsonget(j, "item"), 0);
    r.index     = (i32)jsonint(jsonget(j, "member"), 0);
    r.game      = jsonint(jsonget(j, "game"), 0);
    r.file      = jsonstr(jsonget(j, "file"));
    r.url       = jsonstr(jsonget(j, "url"));
    r.bytes     = jsonint(jsonget(j, "bytes"), -1);
    r.md5       = jsonstr(jsonget(j, "md5"));
    r.part      = parseid(jsonstr(jsonget(j, "part")));
    r.statefile = parseid(jsonstr(jsonget(j, "statefile")));
    r.staged    = parseid(jsonstr(jsonget(j, "staged")));
    r.mtime     = jsonint(jsonget(j, "mtime"), 0);
    Json *dirs  = jsonget(j, "dirs");
    Json *dids  = jsonget(j, "dirids");
    for (iz i = 0; i < jsonlen(dirs); i++) {
        r.dirs   = push(perm, r.dirs, jsonstr(jsonat(dirs, i)));
        r.dirids = push(perm, r.dirids, parseid(jsonstr(jsonat(dids, i))));
    }
    r.validator = jsonstr(jsonget(j, "validator"));
    r.host      = jsonstr(jsonget(j, "host"));
    r.candmd5   = jsonstr(jsonget(j, "candmd5"));
    r.chunkmd5s = jsonstr(jsonget(j, "chunkmd5s"));
    r.gotmd5    = jsonstr(jsonget(j, "gotmd5"));
    r.fetched   = jsonint(jsonget(j, "fetched"), 0);
    Json *rs    = jsonget(j, "resolves");
    for (i32 i = 0; i<3 && i<jsonlen(rs); i++) {
        r.resolves[i] = jsonint(jsonat(rs, i), 0);
    }
    r.heldtill  = jsonint(jsonget(j, "heldtill"), 0);
    r.tries     = (i32)jsonint(jsonget(j, "tries"), 0);
    r.rounds    = (i32)jsonint(jsonget(j, "rounds"), 0);
    r.restarted = jsonbool(jsonget(j, "restarted"), 0);
    r.adopted   = jsonbool(jsonget(j, "adopted"), 0);
    return r;
}

static Rec parserec(Arena *perm, Str src, b32 *ok)
{
    JsonDoc d = jsonparse(perm, src);
    *ok = d.ok && d.root->type==JSON_OBJECT;
    return *ok ? readrec(perm, d.root) : Rec{};
}

static Str recpath(App *app, Arena *a, i64 item, i32 index)
{
    Buf b(a);
    print(&b, app->datadir);
    print(&b, "/items/");
    print(&b, item);
    putbyte(&b, 'm');
    print(&b, (i64)index);
    print(&b, ".json");
    return finish(&b);
}

static b32 saverec(App *app, Arena scratch, Rec *r)
{
    // Both made before the call, since scratch is copied into it
    Str path = recpath(app, &scratch, r->item, r->index);
    Str text = renderrec(&scratch, r);
    return savefile(app, scratch, path, text);
}

// <folder>/!Temp/<slug>
static Str tempfolder(Arena *a, Str folder, Str slug)
{
    return concat(a, concat(a, folder, "/!Temp/"), slug);
}

// <file>.magog-<item>m<k>, the partial's name until it is recorded.
static Str partname(Arena *a, Rec *r)
{
    Buf b(a);
    print(&b, r->file);
    print(&b, ".magog-");
    print(&b, r->item);
    putbyte(&b, 'm');
    print(&b, (i64)r->index);
    return finish(&b);
}

static i64 chunkcount(i64 total)
{
    return (total + CHUNK_SIZE - 1) / CHUNK_SIZE;
}

static i64 chunklen(i64 total, i64 k)
{
    i64 beg = k * CHUNK_SIZE;
    return total-beg<CHUNK_SIZE ? total-beg : CHUNK_SIZE;
}


// An adopted partial whose file GOG changed: never discarded, it waits
// on the user, who may leave it to Galaxy.
#define ADOPTED_CHANGED Str("GOG changed this file since Galaxy began it: its partial is kept for Galaxy")

// Galaxy's gate
//
// While Galaxy runs, magog writes nothing in a game folder whose !Temp
// holds files magog doesn't own, and nothing at all to a partial it
// adopted from Galaxy. Each write job looks when it starts, and a
// download looks again at every .state write, so Galaxy starting midway
// stops it within FLUSH_US. The job then ends OUT_GALAXY having changed
// nothing more, and the coordinator holds the item for GALAXY_POLL.

static Str galaxyexes[] = {MAGOG_GALAXY};

enum : i64 {
    GALAXY_POLL = 10000,  // ms between looks while held
};

// The first of Galaxy's programs found running, or null.
static Str galaxyrunning(Os *os, Arena scratch)
{
    Slice<Str> exes = {galaxyexes, countof(galaxyexes), countof(galaxyexes)};
    i32        i    = os_running(os, scratch, exes);  // one look for all
    return i<0 ? Str{} : galaxyexes[i];
}

// Whether a file in !Temp is magog's: a .magog- temporary, or one of
// owned's lines: an identity in idstr form, or "n:" and the
// !Temp-relative name of a file a running job may be creating, whose
// .download and .state it owns. "*" owns nothing else.
static b32 ownedfile(Os *os, Arena scratch, Str path, Str rel, Str name, Str owned)
{
    if (owntemp(name)) {
        return 1;
    } else if (owned == "*") {
        return 0;
    }
    FileId id = os_fileid(os, scratch, path);
    if (!id.ok) {
        return 1;  // gone since it was listed
    }
    Str want = idstr(&scratch, id);
    Str base = {};
    if (endswithfold(rel, ".download")) {
        base = Str{rel.data, rel.len-9};
    } else if (endswithfold(rel, ".state")) {
        base = Str{rel.data, rel.len-6};
    }
    for (Str rest = owned; rest.len;) {
        Cut c = cut(rest, '\n');
        rest  = c.tail;
        if (equalfold(c.head, want)) {
            return 1;
        } else if (base.len && startswith(c.head, "n:") &&
                   equalfold(Str{c.head.data+2, c.head.len-2}, base)) {
            return 1;
        }
    }
    return 0;
}

// Whether <folder>/!Temp, or a folder in it, holds anything magog
// doesn't own.
static b32 foreigntemp(Os *os, Arena scratch, Str root, Str folder, Str owned)
{
    Str temp = concat(&scratch, concat(&scratch, concat(&scratch, root, "/"), folder), "/!Temp");
    for (Dirent *e = os_list(os, &scratch, temp); e; e = e->next) {
        Str path = concat(&scratch, concat(&scratch, temp, "/"), e->name);
        if (!e->isdir) {
            if (!ownedfile(os, scratch, path, e->name, e->name, owned)) return 1;
            continue;
        }
        for (Dirent *f = os_list(os, &scratch, path); f; f = f->next) {
            Str rel = concat(&scratch, concat(&scratch, e->name, "/"), f->name);
            Str sub = concat(&scratch, concat(&scratch, temp, "/"), rel);
            if (f->isdir || !ownedfile(os, scratch, sub, rel, f->name, owned)) {
                return 1;
            }
        }
    }
    return 0;
}

// Why a write into folder must wait for Galaxy, or null to go ahead.
static Str galaxygate(Os *os, Arena *a, Str root, Str folder, Str owned, b32 adopted)
{
    Str exe = galaxyrunning(os, *a);
    if (!exe.data) {
        return {};
    } else if (!adopted && !foreigntemp(os, *a, root, folder, owned)) {
        return {};
    }
    return concat(a, concat(a, "waiting for Galaxy to close (", exe), " is running)");
}

// Wait before try k (from 1): 1 s doubling to 5 min, within 25% either
// way, the jitter fixed by seed and k so tests repeat. 1 if stopped.
static b32 backoff(Worker *w, u64 seed, i32 k)
{
    i64 ms = 1000;
    for (i32 i = 1; i<k && ms<300000; i++) {
        ms *= 2;
    }
    ms = ms<300000 ? ms : 300000;
    u64 h = (seed + (u64)k) * 0x9e3779b97f4a7c15u;
    h ^= h >> 31;
    ms += ms * ((i64)(h % 501) - 250) / 1000;
    return jobsleep(w, (i32)ms);
}

// A fault plan's synthesized response at a point: a status, or -1 for a
// connection reset, or 0 for none.
static i32 faultstatus(Faults *f, Str point)
{
    Str act = faultat(f, point);
    if (act == "reset") {
        return -1;
    }
    Int n = parseint(act);
    return n.ok && n.val>=100 && n.val<=599 ? (i32)n.val : 0;
}


// JOB_FETCH

struct Xfer {
    App     *app;
    Worker  *w;
    Fs       fs;          // this job's copy: err null, why per refusal
    Faults  *faults;
    Rec      rec;
    Str      folder;
    Str      dir;         // <folder>/!Temp/<slug>
    Str      download;    // relative paths in dir
    Str      statepath;
    Str      ptemp;
    Str      stemp;
    Arena    perm;        // the record's strings
    Arena    tmp;         // copied for each use, never advanced itself
    Arena    http;        // the request in flight: its sink uses tmp
    b32      ownmd5s;     // rec.chunkmd5s is this job's, to write in place
    Arena    cdnmem;      // reset for each resolve
    Arena    cdnscratch;
    Cdn      cdn;
    b32      hasxml;
    i64      total;
    i32      n;           // chunks
    Str     *want;        // per chunk: its MD5, or null if unknown
    u8      *state;       // CHUNK_TODO or CHUNK_DONE
    u8      *fails;       // checksum failures per chunk
    i64      donebytes;   // of chunks done
    b32      opened;      // the partial was opened, so donebytes is its
    iz       fd;          // .download, or -1
    iz       sfd;         // .state, or -1
    i64      flushed;     // os_ticks at the last .state write
    i64      rate;        // fault plan: bytes per second, 0 for no limit
    Str      owned;       // what magog owns in this folder's !Temp
    Str      galaxy;      // Galaxy started: why to stop

    // The request in flight
    u8      *buf;         // one chunk
    i64      off;         // file offset of the next byte expected
    i64      beg;         // asked for, inclusive
    i64      end;
    b32      ranged;
    i32      status;
    i64      retryms;     // 429's Retry-After, or -1
    i64      rangetotal;  // 416's "bytes */N", or -1
    i32      toofail;     // a chunk failed its checksum too often, +1
    b32      netfail;     // gave up on the network: out n[1]
    b32      wrong;       // a 206 for another range
    b32      mismatch;    // a chunk failed its checksum
    b32      reset;       // no XML: the CDN's file changed, start over
    Str      bad;         // a malformed response, why
    Str      ioerr;       // writing failed, why
};

static b32 xsave(Xfer *x)
{
    return saverec(x->app, x->tmp, &x->rec);
}

static Str xjoin(Xfer *x, Str name)
{
    return concat(&x->perm, concat(&x->perm, x->dir, "/"), name);
}

static Str xabs(Arena *a, Xfer *x, Str rel)
{
    return concat(a, concat(a, x->fs.root, "/"), rel);
}

static void xslot(Xfer *x, i64 extra)
{
    __atomic_store_n(&x->w->slot.total, x->total, __ATOMIC_RELAXED);
    __atomic_store_n(&x->w->slot.done, x->donebytes+extra, __ATOMIC_RELAXED);
}

// The file this job writes into, for the coordinator to claim.
static void xslotfile(Xfer *x, FileId id)
{
    __atomic_store_n(&x->w->slot.fvolume, id.volume, __ATOMIC_RELAXED);
    __atomic_store_n(&x->w->slot.findex, id.index, __ATOMIC_RELAXED);
    __atomic_store_n(&x->w->slot.fileok, id.ok, __ATOMIC_RELEASE);
}

// Write the .state from the chunks done, after flushing the .download.
static b32 xflush(Xfer *x)
{
    Os *os = x->app->os;
    if (x->fd==-1 || x->sfd==-1) {
        return 1;
    }
    if (!os_fflush(os, x->fd)) {
        return 0;
    }
    if (!x->hasxml && !xsave(x)) {  // recorded MD5s before the .state
        return 0;
    }
    Arena t  = x->tmp;
    Str   st = stateencode(&t, x->state, x->n);
    b32   ok = os_fwrite(os, x->sfd, st, 0) && os_fsetsize(os, x->sfd, st.len) &&
               os_fflush(os, x->sfd);  // cut, should it have shrunk
    x->flushed = os_ticks(os);
    return ok;
}

// Why to wait for Galaxy before writing, or null.
static Str xgate(Xfer *x)
{
    Arena t   = x->tmp;  // looked at every FLUSH_US: nothing kept
    Str   why = galaxygate(x->app->os, &t, x->fs.root, x->folder, x->owned, x->rec.adopted);
    return why.data ? clone(&x->perm, why) : why;
}

static void xclose(Xfer *x)
{
    Os *os = x->app->os;
    if (x->fd != -1) {
        os_fclose(os, x->fd);
        x->fd = -1;
    }
    if (x->sfd != -1) {
        os_fclose(os, x->sfd);
        x->sfd = -1;
    }
}

static void xend(Xfer *x, JobOut *o, i32 status, Str err)
{
    xflush(x);
    xclose(x);
    if (status != OUT_DOWNLOADED) {
        xsave(x);  // best effort: the outcome carries it too
    }
    o->status = status;
    o->ok     = status==OUT_DOWNLOADED || status==OUT_STAGED || status==OUT_DISCARDED;
    o->err    = err.data ? err : o->ok ? Str{} : Str{"failed"};
    o->data   = renderrec(&x->perm, &x->rec);
    o->n[0]   = x->rec.fetched;
    o->n[1]   = x->netfail;
    // Kept in the partial, or -1 if this job never looked
    o->n[2]   = status==OUT_DOWNLOADED ? 0 : x->opened ? x->donebytes : -1;
}

// The chunk MD5s for a file without an XML, as recorded so far.
static void xwantrecorded(Xfer *x)
{
    for (i32 k = 0; k < x->n; k++) {
        iz at   = 32 * (iz)k;
        x->want[k] = at+32<=x->rec.chunkmd5s.len ?
                     takehead(cuthead(x->rec.chunkmd5s, at), 32) : Str{};
        if (x->want[k].len && x->want[k] == "00000000000000000000000000000000") {
            x->want[k] = {};  // a placeholder: not received yet
        }
    }
}

// Set the expected file from a resolve: total, chunks and their MD5s.
static void xshape(Xfer *x)
{
    x->hasxml = x->cdn.hasxml;
    x->total  = x->hasxml ? x->cdn.xml.size : x->cdn.total;
    x->n      = (i32)chunkcount(x->total);
    x->want   = alloc<Str>(&x->perm, x->n);
    x->state  = alloc<u8>(&x->perm, x->n);
    x->fails  = alloc<u8>(&x->perm, x->n);
    if (x->hasxml) {
        for (i32 k = 0; k < x->n; k++) {
            x->want[k] = clone(&x->perm, x->cdn.xml.chunks[k].md5);
        }
    } else {
        xwantrecorded(x);
    }
}

// Whether a re-resolve fits in the budget of 3 an hour, recording it.
static b32 xbudget(Xfer *x)
{
    i64 now = os_time(x->app->os);
    i32 recent = 0;
    for (i32 i = 0; i < 3; i++) {
        recent += x->rec.resolves[i] && now-x->rec.resolves[i]<HOUR;
    }
    if (recent == 3) {
        i64 oldest = x->rec.resolves[0];
        for (i32 i = 1; i < 3; i++) {
            oldest = x->rec.resolves[i]<oldest ? x->rec.resolves[i] : oldest;
        }
        x->rec.heldtill = oldest + HOUR;
        return 0;
    }
    x->rec.resolves[2] = x->rec.resolves[1];
    x->rec.resolves[1] = x->rec.resolves[0];
    x->rec.resolves[0] = now;
    return 1;
}

// Resolve the file at the CDN. FAIL_NONE when x->cdn is good.
static i32 xresolve(Xfer *x)
{
    Arena mem = x->cdnmem;
    x->cdn = cdnresolve(x->app, &mem, x->cdnscratch, x->rec.url, x->rec.file, &x->w->cancel);
    if (!x->cdn.ok) {
        return x->cdn.fail ? x->cdn.fail : FAIL_FATAL;
    }
    return FAIL_NONE;
}

// Whether the resolved file differs from the one expected.
static b32 xchanged(Xfer *x)
{
    Cdn *c = &x->cdn;
    if (c->hasxml) {
        return (x->rec.md5.len && !equalfold(c->xml.md5, x->rec.md5)) ||
               (x->rec.bytes>=0 && c->xml.size!=x->rec.bytes);
    }
    return x->rec.bytes>=0 && c->total!=x->rec.bytes;
}

// Take the resolved file as the one expected.
static void xadopt(Xfer *x)
{
    Cdn *c = &x->cdn;
    x->rec.bytes = c->hasxml ? c->xml.size : c->total;
    x->rec.md5   = c->hasxml ? clone(&x->perm, c->xml.md5) : x->rec.md5;
}

// Make each missing directory down to dir, recording it.
static b32 xmkdirs(Xfer *x)
{
    Os *os = x->app->os;
    Str parts[3] = {};
    parts[0] = x->folder;
    parts[1] = concat(&x->perm, x->folder, "/!Temp");
    parts[2] = x->dir;
    b32 made = 0;
    for (i32 i = 0; i < 3; i++) {
        Arena t   = x->tmp;
        Str   abs = xabs(&t, x, parts[i]);
        Stat  s   = os_stat(os, t, abs);
        if (s.exists) {
            continue;
        }
        if (!fsmkdir(&x->fs, t, parts[i])) {
            // Another download into the same folder may have made it
            // since. Recorded by both, it goes once empty, after
            // whichever finishes last.
            if (!os_stat(os, t, abs).isdir) {
                return 0;
            }
            x->fs.why = {};
        }
        x->rec.dirs   = push(&x->perm, x->rec.dirs, parts[i]);
        x->rec.dirids = push(&x->perm, x->rec.dirids, os_fileid(os, t, abs));
        made = 1;
    }
    return !made || xsave(x);
}

// Read chunk k of the open .download into the chunk buffer, and check
// it against its MD5.
static b32 xchunkok(Xfer *x, i32 k)
{
    if (!x->want[k].len) {
        return 0;
    }
    i64 len = chunklen(x->total, k);
    iz  got = os_fread(x->app->os, x->fd, x->buf, (iz)len, k*CHUNK_SIZE);
    if (got != len) {
        return 0;
    }
    Arena t = x->tmp;
    Str   h = md5hex(&t, md5(Str{x->buf, (iz)len}));
    return equalfold(h, x->want[k]);
}

// The open .state's chunks, or all not started if it can't be read or
// doesn't fit this file.
static void xreadstate(Xfer *x)
{
    for (i32 k = 0; k < x->n; k++) {
        x->state[k] = CHUNK_TODO;
    }
    Arena t   = x->tmp;
    iz    max = 5 + 6*(iz)x->n + 1;
    u8   *b   = alloc<u8>(&t, max);
    iz    got = os_fread(x->app->os, x->sfd, b, max, 0);
    if (got < 0) {
        return;
    }
    ChunkStates c = statedecode(&t, Str{b, got});
    if (!c.ok || c.n!=x->n) {
        return;
    }
    for (i32 k = 0; k < x->n; k++) {
        x->state[k] = c.state[k]==CHUNK_DONE ? CHUNK_DONE : CHUNK_TODO;
    }
}

// Where an owned file is now: at its final name, or still at its
// temporary one (renamed by step 3 or 4). Returns the path, or null.
static Str xfind(Xfer *x, FileId id, Str final, Str temp)
{
    Os   *os = x->app->os;
    Arena t  = x->tmp;
    Str   fp = xabs(&t, x, final);
    Str   tp = xabs(&t, x, temp);
    if (sameid(os_fileid(os, t, fp), id)) {
        return final;
    } else if (sameid(os_fileid(os, t, tp), id)) {
        return temp;
    }
    return {};
}

// Rename a recorded temporary to its final name and open it for
// writing. -1 and *blocked set if another file holds the name.
static iz xstageopen(Xfer *x, Str from, Str to, FileId id, b32 *blocked)
{
    Os *os = x->app->os;
    if (from != to && !fsstage(&x->fs, x->tmp, from, to, id)) {
        Arena t   = x->tmp;
        Str   abs = xabs(&t, x, to);
        *blocked = os_fileid(os, t, abs).ok;
        return -1;
    }
    return fsupdate(&x->fs, x->tmp, to, id);
}

enum : i32 {
    OPEN_OK,
    OPEN_FAILED,
    OPEN_BLOCKED,
    OPEN_SPACE,
    OPEN_PRESENT,
    OPEN_STOP,
};

// Create the partial and its .state, every file recorded before the
// next step, as the header describes.
static i32 xcreate(Xfer *x, Str *err)
{
    App *app = x->app;
    Os  *os  = app->os;
    if (!xmkdirs(x)) {
        *err = x->fs.why.data ? x->fs.why : Str{"could not record the folders it made"};
        return OPEN_FAILED;
    }

    // 1. Create and size it, against the free space, one at a time
    os_lock(&app->spacelock);
    Str  dv   = faultvalue(x->faults, "diskfree");
    Int  dn   = parseint(dv);
    i64  free = dn.ok ? dn.val : os_diskfree(os, x->tmp, x->fs.root);
    if (free>=0 && free-x->total<SPACE_MARGIN) {
        os_unlock(&app->spacelock);
        *err = "not enough free space";
        return OPEN_SPACE;
    }
    iz fd = fscreate(&x->fs, x->tmp, x->ptemp);
    if (fd == -1) {
        os_unlock(&app->spacelock);
        *err = x->fs.why.data ? x->fs.why : Str{"could not create the partial"};
        return OPEN_FAILED;
    }
    b32 sized = os_fsetsize(os, fd, x->total);
    os_unlock(&app->spacelock);

    // 2. Record it, and say so to the coordinator, which otherwise
    // learns of it only when the job ends
    x->rec.part = os_ffileid(os, fd);
    os_fclose(os, fd);
    if (!xsave(x)) {
        *err = "could not record the partial";
        return OPEN_FAILED;
    }
    xslotfile(x, x->rec.part);
    if (!sized) {
        if (fsremove(&x->fs, x->tmp, x->ptemp, x->rec.part)) {
            x->rec.part = {};  // else still recorded, as xforget keeps it
            xsave(x);
        }
        *err = "not enough free space";
        return OPEN_SPACE;
    }

    // 3. Into place as .download
    b32 blocked = 0;
    x->fd = xstageopen(x, x->ptemp, x->download, x->rec.part, &blocked);
    if (x->fd == -1) {
        *err = blocked ? concat(&x->perm, x->rec.file, ".download in !Temp belongs to another program")
                       : Str{"could not open the partial"};
        return blocked ? OPEN_BLOCKED : OPEN_FAILED;
    }

    // 4. The .state, likewise
    iz sfd = fscreate(&x->fs, x->tmp, x->stemp);
    if (sfd == -1) {
        *err = x->fs.why.data ? x->fs.why : Str{"could not create the .state"};
        return OPEN_FAILED;
    }
    for (i32 k = 0; k < x->n; k++) {
        x->state[k] = CHUNK_TODO;
    }
    Arena t  = x->tmp;
    Str   st = stateencode(&t, x->state, x->n);
    b32   ok = os_fwrite(os, sfd, st, 0) && os_fflush(os, sfd);
    x->rec.statefile = os_ffileid(os, sfd);
    os_fclose(os, sfd);
    if (!ok || !xsave(x)) {
        *err = "could not write the .state";
        return OPEN_FAILED;
    }
    x->sfd = xstageopen(x, x->stemp, x->statepath, x->rec.statefile, &blocked);
    if (x->sfd == -1) {
        *err = blocked ? concat(&x->perm, x->rec.file, ".state in !Temp belongs to another program")
                       : Str{"could not open the .state"};
        return blocked ? OPEN_BLOCKED : OPEN_FAILED;
    }
    x->flushed = os_ticks(os);
    return OPEN_OK;
}

// Forget the partial's files, removing those still there. A file that
// could not be removed stays recorded, so it is never orphaned: 0 then.
static b32 xforget(Xfer *x)
{
    b32 ok = 1;
    Str at = xfind(x, x->rec.statefile, x->statepath, x->stemp);
    if (!at.data || fsremove(&x->fs, x->tmp, at, x->rec.statefile)) {
        x->rec.statefile = {};
    } else {
        ok = 0;
    }
    at = xfind(x, x->rec.part, x->download, x->ptemp);
    if (!at.data || fsremove(&x->fs, x->tmp, at, x->rec.part)) {
        x->rec.part      = {};
        x->rec.chunkmd5s = {};
        if (!x->hasxml && x->want) {
            xwantrecorded(x);  // nothing recorded now: none expected
        }
    } else {
        ok = 0;
    }
    return ok;
}

// Is the partial, gone from !Temp, now <folder>/<file>? Galaxy finishes
// magog's partials in place and moves them there whole.
static b32 xplaced(Xfer *x)
{
    Arena  t  = x->tmp;
    Str    p  = concat(&t, concat(&t, x->folder, "/"), x->rec.file);
    Str    at = xabs(&t, x, p);
    FileId id = os_fileid(x->app->os, t, at);
    return !id.isdir && !id.reparse && sameid(id, x->rec.part);
}

// Reopen the partial magog made earlier, or create one.
static i32 xopen(Xfer *x, Str *err)
{
    Os *os = x->app->os;
    if (!x->rec.part.ok) {
        if (x->rec.statefile.ok && !xforget(x)) {
            // A .state left from before, still its own: never orphaned
            *err = x->fs.why.data ? x->fs.why : Str{"could not remove the old .state"};
            return OPEN_FAILED;
        }
        return xcreate(x, err);
    }

    Str at = xfind(x, x->rec.part, x->download, x->ptemp);
    if (!at.data && xplaced(x)) {
        *err = concat(&x->perm, x->rec.file, " was finished by another program: checking it");
        return OPEN_PRESENT;
    } else if (!at.data && x->rec.adopted) {
        *err = concat(&x->perm, x->rec.file, ".download, Galaxy's partial, is no longer in !Temp");
        return OPEN_BLOCKED;  // never made anew: it was Galaxy's
    } else if (!at.data) {
        Arena t   = x->tmp;
        Str   abs = xabs(&t, x, x->download);
        if (os_fileid(os, t, abs).ok) {
            *err = concat(&x->perm, x->rec.file, ".download in !Temp was changed by another program");
            return OPEN_BLOCKED;
        }
        if (!xforget(x)) {  // gone: start over
            *err = x->fs.why.data ? x->fs.why : Str{"could not remove the old .state"};
            return OPEN_FAILED;
        }
        return xcreate(x, err);
    }
    b32 blocked = 0;
    x->fd = xstageopen(x, at, x->download, x->rec.part, &blocked);
    if (x->fd == -1) {
        *err = blocked ? concat(&x->perm, x->rec.file, ".download in !Temp belongs to another program")
                       : Str{"could not open the partial"};
        return blocked ? OPEN_BLOCKED : OPEN_FAILED;
    }
    if (os_ffileid(os, x->fd).size!=x->total && x->rec.adopted) {
        *err = concat(&x->perm, x->rec.file, ".download, Galaxy's partial, is not this file's size");
        return OPEN_BLOCKED;
    } else if (os_ffileid(os, x->fd).size != x->total) {
        // Own, but not this size (no XML, the CDN's file changed)
        if (!os_fsetsize(os, x->fd, x->total)) {
            *err = "not enough free space";
            return OPEN_SPACE;
        }
        if (!x->hasxml) {
            x->rec.chunkmd5s = {};  // the XML's MD5s still hold
            xwantrecorded(x);
        }
    }

    at = x->rec.statefile.ok ? xfind(x, x->rec.statefile, x->statepath, x->stemp) : Str{};
    Arena  ts  = x->tmp;
    Str    sp  = xabs(&ts, x, x->statepath);
    Str    stp = xabs(&ts, x, x->stemp);
    FileId gst = os_fileid(os, ts, sp);
    if (at.data) {
        x->sfd = xstageopen(x, at, x->statepath, x->rec.statefile, &blocked);
        if (x->sfd != -1) {
            xreadstate(x);
        }
    } else if (x->rec.adopted && gst.ok && !gst.isdir && !gst.reparse) {
        // Galaxy wrote its .state anew: take it, since every chunk of an
        // adopted partial is checked again below anyway
        x->rec.statefile = gst;
        if (xsave(x)) {
            x->sfd = fsupdate(&x->fs, x->tmp, x->statepath, x->rec.statefile);
        }
        if (x->sfd != -1) {
            xreadstate(x);
        }
    } else if (gst.ok || os_fileid(os, ts, stp).ok) {
        blocked = 1;
    } else {
        // Lost before it was recorded: make it again
        iz sfd = fscreate(&x->fs, x->tmp, x->stemp);
        if (sfd != -1) {
            for (i32 k = 0; k < x->n; k++) x->state[k] = CHUNK_TODO;
            Arena t  = x->tmp;
            Str   st = stateencode(&t, x->state, x->n);
            b32 ok = os_fwrite(os, sfd, st, 0) && os_fflush(os, sfd);
            x->rec.statefile = os_ffileid(os, sfd);
            os_fclose(os, sfd);
            if (ok && xsave(x)) {
                x->sfd = xstageopen(x, x->stemp, x->statepath, x->rec.statefile, &blocked);
            }
        }
    }
    if (x->sfd == -1) {
        *err = blocked ? concat(&x->perm, x->rec.file, ".state in !Temp belongs to another program")
                       : Str{"could not open the .state"};
        return blocked ? OPEN_BLOCKED : OPEN_FAILED;
    }

    // Chunks written since the last .state count if their MD5s match.
    // An adopted partial's done chunks are checked too: Galaxy may have
    // written to it since.
    for (i32 k = 0; k < x->n; k++) {
        if (jobstopped(x->w)) {
            *err = "stopped";  // each a 10 MiB read: a stop can't wait for all
            return OPEN_STOP;
        }
        xslot(x, 0);
        if (x->rec.adopted && x->want[k].len) {
            x->state[k] = xchunkok(x, k) ? CHUNK_DONE : CHUNK_TODO;
        } else if (x->state[k]!=CHUNK_DONE && xchunkok(x, k)) {
            x->state[k] = CHUNK_DONE;
        } else if (x->state[k]==CHUNK_DONE && !x->want[k].len) {
            x->state[k] = CHUNK_TODO;  // no XML, and no MD5 recorded
        }
        x->donebytes += x->state[k]==CHUNK_DONE ? chunklen(x->total, k) : 0;
    }
    x->flushed = os_ticks(os);
    return OPEN_OK;
}

// No XML, and the CDN's file changed: every chunk is to fetch again.
static void xrestart(Xfer *x)
{
    for (i32 k = 0; k < x->n; k++) {
        x->state[k] = CHUNK_TODO;
        x->want[k]  = {};
    }
    x->donebytes     = 0;
    x->rec.chunkmd5s = {};
    x->rec.validator = {};  // the next full response's, as for a new file
    x->rec.host      = {};
    x->rec.candmd5   = {};
    xsave(x);  // the recorded MD5s go before the .state does
    xflush(x);
}

// Record the MD5 of chunk k, for a file without an XML.
static void xrecord(Xfer *x, i32 k, Str hex)
{
    iz  need = 32 * (iz)x->n;
    Str s    = x->rec.chunkmd5s;
    if (s.len!=need || !x->ownmd5s) {
        // Copied once, then written in place: never one copy per chunk
        u8 *d = alloc<u8>(&x->perm, need);
        for (iz i = 0; i < need; i++) {
            d[i] = i<s.len ? s[i] : '0';
        }
        s = {d, need};
        x->ownmd5s       = 1;
        x->rec.chunkmd5s = s;
        xwantrecorded(x);  // from what the copy holds, never the old string
    }
    copybytes(s.data + 32*(iz)k, hex.data, 32);
    x->rec.chunkmd5s = s;
    x->want[k] = takehead(cuthead(s, 32*(iz)k), 32);
}

// A whole chunk arrived in the buffer: check it, write it, mark it.
static b32 xchunk(Xfer *x, i32 k)
{
    App *app = x->app;
    Os  *os  = app->os;
    if (x->state[k] == CHUNK_DONE) {
        return 1;  // a 200 resent it
    }
    i64   len = chunklen(x->total, k);
    Arena t   = x->tmp;
    Str   hex = md5hex(&t, md5(Str{x->buf, (iz)len}));
    if (x->want[k].len && !equalfold(hex, x->want[k])) {
        x->mismatch = 1;
        if (++x->fails[k] >= MAX_CHUNKFAIL) {
            x->toofail = k + 1;
            return 0;
        }
        return 1;  // fetched again by the next run
    }
    if (!os_fwrite(os, x->fd, Str{x->buf, (iz)len}, k*CHUNK_SIZE)) {
        x->ioerr = "could not write the partial";
        return 0;
    }
    if (!x->want[k].len) {
        xrecord(x, k, hex);
    }
    x->state[k]   = CHUNK_DONE;
    x->donebytes += len;
    x->rec.fetched++;
    x->rec.tries  = 0;
    xslot(x, 0);

    if (faultat(x->faults, "chunk") == "exit") {
        os_exit(os, 3);
    }
    if (os_ticks(os)-x->flushed >= FLUSH_US) {
        x->galaxy = xgate(x);
        if (x->galaxy.data) {
            return 0;  // xend writes the .state, its handle held all along
        } else if (!xflush(x)) {
            x->ioerr = "could not write the .state";
            return 0;
        }
    }
    return 1;
}

static b32 xhead(void *ctx, HttpHead h)
{
    Xfer *x = (Xfer *)ctx;
    x->status = h.status;
    if (h.status == 429) {
        x->retryms = retryafter(header(h.headers, "Retry-After"), os_time(x->app->os));
        return 0;
    } else if (h.status == 416) {
        Str cr = trim(header(h.headers, "Content-Range"));
        Int n  = startswith(cr, "bytes */") ? parseint(cuthead(cr, 8)) : Int{};
        x->rangetotal = n.ok ? n.val : -1;
        return 0;
    } else if (h.status!=200 && h.status!=206) {
        return 0;
    }

    Str enc = trim(header(h.headers, "Content-Encoding"));
    if (enc.len && !equalfold(enc, "identity")) {
        x->bad = "the CDN compressed the file";
        return 0;
    }
    Str v    = {};
    Str host = {};
    Str e    = {};
    if (!x->hasxml) {
        v    = validator(h.headers);
        host = urlhost(x->cdn.url);
        if (!x->rec.validator.len) {
            x->rec.validator = clone(&x->perm, v);
            x->rec.host      = clone(&x->perm, host);
        } else if (v.len && v!=x->rec.validator && host==x->rec.host) {
            x->reset = 1;
        }
        e = v.len>=34 && v[0]=='"' && v[v.len-1]=='"' ? takehead(cuthead(v, 1), v.len-2) : v;
        if (ishex32(e) && !x->rec.candmd5.len) {
            x->rec.candmd5 = clone(&x->perm, e);
        }
    }

    if (h.status == 206) {
        ContentRange cr = parserange(header(h.headers, "Content-Range"));
        if (!x->ranged || !cr.ok || cr.beg!=x->beg || cr.end!=x->end || cr.total!=x->total) {
            x->wrong = 1;
            if (!x->hasxml && cr.ok && cr.total!=x->total) {
                x->reset = 1;
            }
            return 0;
        }
        if (x->reset) {
            return 0;  // start over from a full response
        }
        x->off = x->beg;
    } else {
        Int n = parseint(header(h.headers, "Content-Length"));
        if (n.ok && n.val!=x->total) {
            x->bad = "the CDN sent a file of another size";
            return 0;
        }
        if (!x->hasxml && (x->ranged || x->reset)) {
            xrestart(x);  // a full response to a ranged request
            x->reset = 0;
            x->rec.validator = clone(&x->perm, v);  // this response's
            x->rec.host      = clone(&x->perm, host);
            x->rec.candmd5   = ishex32(e) ? clone(&x->perm, e) : Str{};
        }
        x->off = 0;
        x->end = x->total - 1;
    }
    return 1;
}

static b32 xbody(void *ctx, Str d)
{
    Xfer *x = (Xfer *)ctx;
    iz    n = d.len;
    while (d.len) {
        if (x->off > x->end) {
            x->bad = "the CDN sent more than asked for";
            return 0;
        }
        i64 k    = x->off / CHUNK_SIZE;
        i64 cb   = k * CHUNK_SIZE;
        i64 clen = chunklen(x->total, k);
        i64 room = cb + clen - x->off;
        i64 take = d.len<room ? d.len : room;
        copybytes(x->buf + (x->off-cb), d.data, (iz)take);
        x->off += take;
        d       = cuthead(d, (iz)take);
        xslot(x, x->state[k]==CHUNK_DONE ? 0 : x->off-cb);
        if (x->off==cb+clen && !xchunk(x, (i32)k)) {
            return 0;
        }
    }
    if (x->rate > 0) {
        jobsleep(x->w, (i32)((i64)n*1000 / x->rate));
    }
    return 1;
}

enum : i32 {
    GET_OK,       // the run arrived
    GET_RETRY,    // back off, then again
    GET_RESOLVE,  // re-resolve, then again
    GET_GONE,
    GET_RANGE,    // 416
    GET_HOLD,
    GET_FATAL,
    GET_STOP,
    GET_TOOFAIL,  // a chunk failed its checksum too often
    GET_WRONG,    // a 206 for another range
    GET_IOERR,
    GET_RESET,    // no XML: start over (done by the next run)
    GET_GALAXY,   // Galaxy started
};

// One request for chunks beg..end, inclusive, or the whole file.
static i32 xget(Xfer *x, i64 beg, i64 end, b32 ranged, Str *err)
{
    App *app = x->app;
    x->beg        = ranged ? beg : 0;
    x->end        = ranged ? end : x->total-1;
    x->ranged     = ranged;
    x->off        = x->beg;
    x->status     = 0;
    x->retryms    = -1;
    x->rangetotal = -1;
    x->toofail    = 0;
    x->wrong      = 0;
    x->reset      = 0;
    x->mismatch   = 0;
    x->bad        = {};
    x->ioerr      = {};

    i32 fs = faultstatus(x->faults, "cdn");
    if (fs == -1) {
        *err = "connection reset";
        return GET_RETRY;
    } else if (fs) {
        HttpHead h = {};
        h.status = fs;
        xhead(x, h);
    } else {
        Arena h = x->http;  // apart from tmp, which the sink uses meanwhile
        Buf   hb(&h, 256);
        if (ranged) {
            print(&hb, "Range: bytes=");
            print(&hb, x->beg);
            putbyte(&hb, '-');
            print(&hb, x->end);
            print(&hb, "\r\n");
            if (!x->hasxml && x->rec.validator.len) {
                print(&hb, "If-Range: ");
                print(&hb, x->rec.validator);
                print(&hb, "\r\n");
            }
        }
        HttpReq req = {};
        req.method  = "GET";
        req.url     = x->cdn.url;
        req.headers = finish(&hb);
        req.raw     = 1;
        HttpSink sink = {xhead, xbody, x};
        __atomic_fetch_add(&app->requests, 1, __ATOMIC_RELAXED);
        HttpResult r = os_http(app->os, h, req, &sink, &x->w->cancel);
        if (r.err == HTTP_ECANCEL) {
            return GET_STOP;
        } else if (r.err==HTTP_OK && (x->status==200 || x->status==206)) {
            if (x->off == x->end+1) {
                return GET_OK;
            }
            *err = "the connection ended early";
            return GET_RETRY;
        } else if (r.err!=HTTP_OK && r.err!=HTTP_EABORT) {
            *err = r.msg.data ? r.msg : Str{"no connection"};
            return httpclass(0, r.err)==FAIL_FATAL ? GET_FATAL : GET_RETRY;
        }
    }

    // The sink ended it, or a status it doesn't take
    if (x->galaxy.data) {
        *err = x->galaxy;
        return GET_GALAXY;
    } else if (x->ioerr.data) {
        *err = x->ioerr;
        return GET_IOERR;
    } else if (x->toofail) {
        return GET_TOOFAIL;
    } else if (x->reset) {
        return GET_RESET;
    } else if (x->wrong) {
        return GET_WRONG;
    } else if (x->bad.data) {
        *err = x->bad;
        return GET_RETRY;
    }
    Buf b(&x->perm);
    print(&b, "the CDN answered HTTP status ");
    print(&b, (i64)x->status);
    *err = finish(&b);
    if (x->status/100 == 3) {
        return GET_RESOLVE;  // never followed blindly
    }
    switch (httpclass(x->status, HTTP_OK)) {
    case FAIL_RETRY:   return GET_RETRY;
    case FAIL_RESOLVE: return GET_RESOLVE;
    case FAIL_GONE:    return GET_GONE;
    case FAIL_RANGE:   return GET_RANGE;
    case FAIL_HOLD:    return GET_HOLD;
    }
    return GET_FATAL;
}

static Xfer *xbegin(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    App  *app = w->e->app;
    Xfer *x   = alloc<Xfer>(a);
    x->app    = app;
    x->w      = w;
    x->fd     = -1;
    x->sfd    = -1;
    x->buf    = alloc<u8>(a, CHUNK_SIZE);
    x->tmp        = carve(a, (iz)2<<20);
    x->http       = carve(a, (iz)2<<20);
    x->cdnmem     = carve(a, (iz)8<<20);
    x->cdnscratch = carve(a, (iz)10<<20);
    x->perm   = *a;

    b32 ok = 0;
    x->rec = j->ref ? parserec(&x->perm, j->ref->blob, &ok) : Rec{};
    if (!j->fs || !ok) {
        o->status = OUT_FAILED;
        o->err    = "a transfer without its record";
        return 0;
    }
    x->fs     = *j->fs;
    x->fs.err = 0;
    x->faults = x->fs.faults;
    x->folder = j->s[0];
    x->dir    = tempfolder(&x->perm, j->s[0], j->s[1]);
    Int rate  = parseint(faultvalue(x->faults, "rate"));
    x->rate   = rate.ok ? rate.val : 0;
    x->owned  = j->s[2];
    if (!safename(j->s[0]) || !safename(j->s[1]) || !safename(x->rec.file) ||
            partialname(x->rec.file)) {
        o->status = OUT_FAILED;
        o->err    = "an unsafe file or folder name";
        o->data   = renderrec(&x->perm, &x->rec);
        return 0;
    }
    x->download  = xjoin(x, concat(&x->perm, x->rec.file, ".download"));
    x->statepath = xjoin(x, concat(&x->perm, x->rec.file, ".state"));
    x->ptemp     = xjoin(x, partname(&x->perm, &x->rec));
    x->stemp     = concat(&x->perm, x->ptemp, "s");
    return x;
}

// Resolve, and see whether GOG changed the file. GET_OK to go on.
static i32 xfreshen(Xfer *x, JobOut *o, Str *err)
{
    for (;;) {
        i32 f = xresolve(x);
        if (f == FAIL_NONE) {
            break;
        }
        *err = x->cdn.err;
        switch (f) {
        case FAIL_STOP:  return GET_STOP;
        case FAIL_GONE:  return GET_GONE;
        case FAIL_HOLD:
            x->rec.heldtill = os_time(x->app->os) + MINUTE;
            return GET_HOLD;
        case FAIL_RETRY:
        case FAIL_RESOLVE:
            if (++x->rec.tries > MAX_TRIES) {
                x->netfail = 1;
                return GET_FATAL;
            }
            if (backoff(x->w, (u64)x->rec.item*31 + (u64)x->rec.index, x->rec.tries)) {
                return GET_STOP;
            }
            continue;
        }
        return GET_FATAL;
    }
    if (x->cdn.hasxml && !x->cdn.xml.offered) {
        *err = "GOG no longer offers this file";
        return GET_GONE;
    } else if (!x->cdn.hasxml && x->cdn.total<0) {
        *err = "the CDN didn't give the file's size";
        return GET_FATAL;
    }
    (void)o;
    return GET_OK;
}

static void jobfetch(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    Xfer *x = xbegin(w, a, j, o);
    if (!x) {
        return;
    }
    Str err = xgate(x);
    if (err.data) {
        return xend(x, o, OUT_GALAXY, err);
    }
    i32 g   = xfreshen(x, o, &err);
    if (g != GET_OK) {
        i32 st = g==GET_GONE ? OUT_GONE : g==GET_HOLD ? OUT_HELD : OUT_FAILED;
        return xend(x, o, g==GET_STOP ? OUT_FAILED : st, err);
    }
    if (xchanged(x) && x->rec.adopted) {
        return xend(x, o, OUT_BLOCKED, ADOPTED_CHANGED);
    } else if (xchanged(x)) {
        xadopt(x);
        if (x->rec.part.ok) {
            return xend(x, o, OUT_REISSUED, "GOG changed this file since it was queued");
        }
    } else {
        xadopt(x);
    }
    i64 total = x->cdn.hasxml ? x->cdn.xml.size : x->cdn.total;
    if (total>MAX_FILE || !fits(&x->perm, (iz)chunkcount(total)*(iz)(sizeof(Str)+2))) {
        return xend(x, o, OUT_FAILED, "the CDN gave an implausible file size");
    }
    xshape(x);
    xslot(x, 0);

    switch (xopen(x, &err)) {
    case OPEN_OK:      break;
    case OPEN_BLOCKED: return xend(x, o, OUT_BLOCKED, err);
    case OPEN_SPACE:   return xend(x, o, OUT_SPACE, err);
    case OPEN_PRESENT: return xend(x, o, OUT_PRESENT, err);
    default:           return xend(x, o, OUT_FAILED, err);
    }
    x->opened = 1;
    xslot(x, 0);

    i32 wrongs  = 0;
    i32 ranges  = 0;
    b32 whole   = 0;  // ask without Range
    u64 seed    = (u64)x->rec.item*31 + (u64)x->rec.index;
    for (;;) {
        i32 k0 = 0;
        for (; k0<x->n && x->state[k0]==CHUNK_DONE; k0++) {}
        if (k0 == x->n) {
            break;
        }
        i32 k1 = k0;
        for (; k1+1<x->n && x->state[k1+1]!=CHUNK_DONE; k1++) {}
        i64 beg = k0 * CHUNK_SIZE;
        i64 end = k1*CHUNK_SIZE + chunklen(x->total, k1) - 1;

        g = xget(x, beg, end, !whole, &err);
        switch (g) {
        case GET_OK:
            continue;
        case GET_RESET:
            xrestart(x);
            whole = 1;
            continue;
        case GET_WRONG:
            if (!x->hasxml) {
                xrestart(x);
                whole = 1;
            } else if (++wrongs >= 2) {
                whole = 1;
            }
            continue;
        case GET_RETRY:
            if (++x->rec.tries > MAX_TRIES) {
                x->netfail = 1;
                return xend(x, o, OUT_FAILED, err);
            }
            if (backoff(w, seed, x->rec.tries)) {
                return xend(x, o, OUT_FAILED, "stopped");
            }
            continue;
        case GET_RANGE:
            if (x->rangetotal>=0 && x->rangetotal!=x->total && x->rec.adopted) {
                return xend(x, o, OUT_BLOCKED, ADOPTED_CHANGED);
            } else if (x->rangetotal>=0 && x->rangetotal!=x->total) {
                x->rec.bytes = x->rangetotal;
                return xend(x, o, OUT_REISSUED, "GOG changed this file since it was queued");
            } else if (++ranges >= 2) {
                return xend(x, o, OUT_FAILED, "the CDN refuses this range");
            }
            [[fallthrough]];  // resolve again and recheck
        case GET_RESOLVE:
        case GET_TOOFAIL:
            if (!xbudget(x)) {
                return xend(x, o, OUT_HELD, "waiting before asking GOG for the file again");
            }
            g = xfreshen(x, o, &err);
            if (g != GET_OK) {
                i32 st = g==GET_GONE ? OUT_GONE : g==GET_HOLD ? OUT_HELD : OUT_FAILED;
                return xend(x, o, st, err);
            }
            if (xchanged(x) && x->rec.adopted) {
                return xend(x, o, OUT_BLOCKED, ADOPTED_CHANGED);
            } else if (xchanged(x)) {
                xadopt(x);
                return xend(x, o, OUT_REISSUED, "GOG changed this file since it was queued");
            } else if (g==GET_OK && x->toofail) {
                Buf b(&x->perm);
                print(&b, "chunk ");
                print(&b, (i64)x->toofail);
                print(&b, " failed its checksum 3 times");
                return xend(x, o, OUT_FAILED, finish(&b));
            }
            continue;
        case GET_GONE:
            return xend(x, o, OUT_GONE, err);
        case GET_HOLD: {
            i64 ms = x->retryms<0 ? MINUTE : x->retryms;
            ms = ms<MAX_HOLD ? ms : MAX_HOLD;
            x->rec.heldtill = os_time(x->app->os) + ms;
            return xend(x, o, OUT_HELD, "the CDN asked magog to wait");
        }
        case GET_IOERR:
            return xend(x, o, OUT_FAILED, err);
        case GET_GALAXY:
            return xend(x, o, OUT_GALAXY, err);
        case GET_STOP:
            return xend(x, o, OUT_FAILED, "stopped");
        default:
            return xend(x, o, OUT_FAILED, err);
        }
    }
    xend(x, o, OUT_DOWNLOADED, {});
}


// JOB_READBACK: read the finished .download back, unbuffered, check
// every chunk again, then stage it as <file> and drop its .state.

enum : iz {
    READ_PIECE = (iz)4 << 20,
};

// Read-ahead: a file read in READ_PIECE pieces by a thread of its own,
// one piece ahead of the hashing, so the disk isn't idle while a piece
// is hashed. Without a thread (or the events it needs), each piece is
// read when asked for.
struct ReadAhead {
    Os   *os;
    iz    fd;
    i64   total;
    i64   next;     // the piece readnext returns next
    u8   *buf[2];
    iz    got[2];
    Event ev[5];    // full 0 and 1, empty 0 and 1, the thread exited
    i32   nev;      // of those, made
    b32   threaded;
    b32   stop;     // atomic
};

enum : i32 {
    RA_FULL   = 0,
    RA_EMPTY  = 2,
    RA_EXITED = 4,
};

static void readerthread(void *arg)
{
    ReadAhead *r = (ReadAhead *)arg;
    for (i64 i = 0; i*READ_PIECE < r->total; i++) {
        i32 s = (i32)(i & 1);
        if (i >= 2) {
            os_wait(r->ev + RA_EMPTY + s, -1);  // readnext is done with it
        }
        if (__atomic_load_n(&r->stop, __ATOMIC_ACQUIRE)) {
            break;
        }
        r->got[s] = os_fread(r->os, r->fd, r->buf[s], READ_PIECE, i*READ_PIECE);
        os_signal(r->ev + RA_FULL + s);
        if (r->got[s] <= 0) {
            break;
        }
    }
    os_signal(r->ev + RA_EXITED);
}

static u8 *alignedpiece(Arena *a)
{
    u8 *buf = allocbytes(a, READ_PIECE + 4096);
    return buf + (4096 - (uz)buf%4096) % 4096;
}

// Start reading total bytes of fd, opened FOPEN_UNBUFFERED. Each one
// must end with readdone.
static ReadAhead *readahead(Os *os, Arena *a, iz fd, i64 total)
{
    ReadAhead *r = alloc<ReadAhead>(a);
    r->os     = os;
    r->fd     = fd;
    r->total  = total;
    r->buf[0] = alignedpiece(a);
    for (; r->nev<countof(r->ev) && os_eventinit(r->ev+r->nev); r->nev++) {}
    if (r->nev == countof(r->ev)) {
        r->buf[1]   = alignedpiece(a);
        r->threaded = os_thread(os, readerthread, r);
    }
    return r;
}

// The next piece, the last one cut to total: null data if it couldn't
// be read, or came up short before the end.
static Str readnext(ReadAhead *r)
{
    i64 i = r->next++;
    i32 s = r->threaded ? (i32)(i & 1) : 0;
    if (r->threaded) {
        if (i) {
            os_signal(r->ev + RA_EMPTY + !s);  // done with the last piece
        }
        os_wait(r->ev + RA_FULL + s, -1);
    } else {
        r->got[0] = os_fread(r->os, r->fd, r->buf[0], READ_PIECE, i*READ_PIECE);
    }
    i64 off  = i*READ_PIECE;
    i64 want = r->total-off<READ_PIECE ? r->total-off : (i64)READ_PIECE;
    Str p    = {};
    if (r->got[s] >= want) {
        p = {r->buf[s], (iz)want};
    }
    return p;
}

// Stop the thread, wait for it, and free the events.
static void readdone(ReadAhead *r)
{
    if (r->threaded) {
        __atomic_store_n(&r->stop, 1, __ATOMIC_RELEASE);
        os_signal(r->ev + RA_EMPTY);
        os_signal(r->ev + RA_EMPTY + 1);
        os_wait(r->ev + RA_EXITED, -1);
    }
    for (i32 i = 0; i < r->nev; i++) {
        os_eventfree(r->ev + i);
    }
}

static void jobreadback(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    Xfer *x = xbegin(w, a, j, o);
    if (!x) {
        return;
    }
    App *app = x->app;
    Os  *os  = app->os;
    Str  why = xgate(x);
    if (why.data) {
        return xend(x, o, OUT_GALAXY, why);
    }
    x->total = x->rec.bytes;
    x->n     = (i32)chunkcount(x->total);
    x->want  = alloc<Str>(&x->perm, x->n);
    x->state = alloc<u8>(&x->perm, x->n);
    Checksum xml = loadxml(app, &x->perm, x->rec.md5);
    x->hasxml = xml.valid && xml.size==x->total && xml.nchunks==x->n;
    if (x->hasxml) {
        for (i32 k = 0; k < x->n; k++) x->want[k] = xml.chunks[k].md5;
    } else {
        xwantrecorded(x);
    }

    Arena tf  = x->tmp;
    Str   dlp = xabs(&tf, x, x->download);
    iz    fd  = os_fopen(os, tf, dlp, FOPEN_UNBUFFERED);
    if (fd==-1 || !sameid(os_ffileid(os, fd), x->rec.part)) {
        os_fclose(os, fd);
        if (xplaced(x)) {
            return xend(x, o, OUT_PRESENT, concat(&x->perm, x->rec.file,
                        " was finished by another program: checking it"));
        }
        return xend(x, o, OUT_BLOCKED, concat(&x->perm, x->rec.file,
                    ".download in !Temp was changed by another program"));
    }
    Md5        whole = md5init();
    Md5        part  = md5init();
    i32        k     = 0;
    i32        nbad  = 0;
    u8        *bad   = alloc<u8>(&x->perm, x->n);
    i64        off   = 0;
    ReadAhead *ra    = readahead(os, &x->perm, fd, x->total);
    while (off < x->total) {
        if (jobstopped(w)) {
            readdone(ra);
            os_fclose(os, fd);
            return xend(x, o, OUT_FAILED, "stopped");
        }
        Str p = readnext(ra);
        if (!p.data) {
            readdone(ra);
            os_fclose(os, fd);
            return xend(x, o, OUT_FAILED, "could not read the partial back");
        }
        md5update(&whole, p);
        while (p.len) {
            i64 cend = k*CHUNK_SIZE + chunklen(x->total, k);
            iz  take = cend-off<p.len ? (iz)(cend-off) : p.len;
            md5update(&part, takehead(p, take));
            p    = cuthead(p, take);
            off += take;
            if (off == cend) {
                Arena th = x->tmp;
                Str   h  = md5hex(&th, md5final(&part));
                if (!x->want[k].len || !equalfold(h, x->want[k])) {
                    bad[k] = 1;
                    nbad++;
                }
                part = md5init();
                k++;
            }
        }
        x->donebytes = off;
        xslot(x, 0);
    }
    readdone(ra);
    os_fclose(os, fd);
    Str got = md5hex(&x->perm, md5final(&whole));

    b32 restart = !nbad && !x->hasxml && x->rec.candmd5.len &&
                  !equalfold(got, x->rec.candmd5);
    if (restart && x->rec.restarted) {
        return xend(x, o, OUT_FAILED, "the download doesn't match the CDN's checksum");
    } else if (restart) {
        x->rec.restarted = 1;
        x->rec.chunkmd5s = {};
        for (i32 i = 0; i < x->n; i++) bad[i] = 1;
        nbad = x->n;
    } else if (!nbad && x->hasxml && !equalfold(got, xml.md5)) {
        return xend(x, o, OUT_FAILED, "the download doesn't match its checksum");
    }

    if (nbad) {
        x->sfd = fsupdate(&x->fs, x->tmp, x->statepath, x->rec.statefile);
        if (x->sfd == -1) {
            return xend(x, o, OUT_FAILED, "could not open the .state");
        }
        xreadstate(x);
        for (i32 i = 0; i < x->n; i++) {
            x->state[i] = bad[i] ? (u8)CHUNK_TODO : x->state[i];
        }
        Arena ts = x->tmp;
        Str   st = stateencode(&ts, x->state, x->n);
        b32   ok = os_fwrite(os, x->sfd, st, 0) && os_fsetsize(os, x->sfd, st.len) &&
                   os_fflush(os, x->sfd);
        os_fclose(os, x->sfd);
        x->sfd = -1;
        x->rec.rounds++;
        if (!ok) {
            return xend(x, o, OUT_FAILED, "could not write the .state");
        } else if (x->rec.rounds > MAX_ROUNDS) {
            return xend(x, o, OUT_FAILED, "the download kept failing its read-back check");
        }
        return xend(x, o, OUT_BADCHUNKS, "chunks failed the read-back check");
    }

    x->rec.gotmd5 = got;
    Str staged = xjoin(x, x->rec.file);
    if (!fsstage(&x->fs, x->tmp, x->download, staged, x->rec.part)) {
        Arena tb  = x->tmp;
        Str   abs = xabs(&tb, x, staged);
        b32   blocked = os_fileid(os, tb, abs).ok;
        return xend(x, o, blocked ? OUT_BLOCKED : OUT_FAILED,
                    blocked ? concat(&x->perm, x->rec.file, " in !Temp belongs to another program")
                            : Str{"could not stage the download"});
    }
    x->rec.staged = x->rec.part;
    xsave(x);
    if (x->rec.statefile.ok && fsremove(&x->fs, x->tmp, x->statepath, x->rec.statefile)) {
        x->rec.statefile = {};
    }
    xend(x, o, OUT_STAGED, {});
}


// JOB_DISCARD: remove the member's own files, by identity, and the
// directories its fetch made, when empty. n[0] set: leave directories.

static void jobdiscard(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    Xfer *x = xbegin(w, a, j, o);
    if (!x) {
        return;
    }
    Os *os  = x->app->os;
    Str why = xgate(x);
    if (why.data) {
        return xend(x, o, OUT_GALAXY, why);
    } else if (x->rec.adopted) {
        return xend(x, o, OUT_FAILED, "magog never removes a partial Galaxy began");
    }
    b32 ok = xforget(x);
    if (x->rec.staged.ok) {
        Str staged = xjoin(x, x->rec.file);
        Arena tb  = x->tmp;
        Str   abs = xabs(&tb, x, staged);
        if (!sameid(os_fileid(os, tb, abs), x->rec.staged) ||
                fsdrop(&x->fs, x->tmp, staged, x->rec.staged)) {
            x->rec.staged = {};
        } else {
            ok = 0;
        }
    }
    if (!ok) {
        // What it could not remove stays recorded, for another try
        xend(x, o, OUT_FAILED, x->fs.why.data ? x->fs.why : Str{"a file could not be removed"});
        return;
    }
    if (!j->n[0]) {
        for (iz i = x->rec.dirs.len-1; i >= 0; i--) {
            Str d = x->rec.dirs[i];
            Arena td  = x->tmp;
            Str   abs = xabs(&td, x, d);
            if (os_stat(os, td, abs).exists && !os_isempty(os, td, abs)) {
                break;  // not empty: neither is anything outside it
            }
            fsrmdir(&x->fs, x->tmp, d);
        }
        x->rec.dirs = {};  // else kept, for finalize or a removal
    }
    x->rec.gotmd5    = {};
    x->rec.validator = {};
    x->rec.host      = {};
    x->rec.candmd5   = {};
    x->rec.rounds    = 0;
    x->rec.tries     = 0;
    x->rec.restarted = 0;
    xend(x, o, OUT_DISCARDED, {});
}
