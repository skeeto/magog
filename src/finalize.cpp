// Queue items, and the jobs that read whole files or place a finished
// set: JOB_CHECK, JOB_VERIFY, JOB_FINALIZE
//
// An item is one installer set (or one single file) of one game: its
// members are its files. The coordinator keeps items in queue.json; each
// member's durable record is its own sidecar (transfer.cpp).
//
// Finalizing places a set only when every member it needs is staged in
// !Temp. Its plan is computed once and saved before any step runs, and
// that saved plan is the commit point: after it exists, a re-run makes
// no network request and changes no decision, it only finishes the
// steps. Each step checks file identities at its source and target, so
// running it again after a crash is harmless. No step replaces a file.
//
// This is free and unencumbered software released into the public domain.

enum : i32 {
    I_QUEUED,      // waiting
    I_CHECKING,    // its present parts are being checked
    I_ACTIVE,      // downloading
    I_HELD,        // waiting until heldtill, on its own
    I_STAGED,      // every needed part staged, to finalize
    I_FINALIZING,
    I_DONE,
    I_PAUSED,      // by the user
    I_FAILED,      // retries exhausted: partials kept
    I_BLOCKED,     // needs the user: why says
    I_COUNT,
};

static Str itemstates[] = {
    "queued", "checking", "active", "held", "staged", "finalizing",
    "done", "paused", "failed", "blocked",
};

enum : i32 {
    M_TODO,        // to fetch
    M_KEEP,        // present and verified identical: not fetched
    M_DOWNLOADED,  // every chunk in the partial, to read back
    M_STAGED,      // read back, finished in !Temp
    M_PLACED,      // in its folder
    M_FAILED,
    M_COUNT,
};

static Str memberstates[] = {
    "todo", "keep", "downloaded", "staged", "placed", "failed",
};

enum : i32 {
    OUT_DONE = 32,  // finalize: the set is in place
    OUT_RECHECK,    // finalize: GOG changed members since; see "changed"
    OUT_CHECKED,    // check: members marked keep or todo
    OUT_VERIFIED,   // verify: out.data has the file's MD5s
    OUT_RECONCILED, // reconcile: out.data has the item as found
    OUT_ADOPTED,    // adopt: out.data has the item, Galaxy's files taken
};

struct Member {
    Rec  rec;
    i32  state;
    b32  check;     // present in the folder: check it before fetching
    b32  adopt;     // Galaxy's partial: take it over before fetching
    b32  changed;   // finalize's recheck found GOG changed it
    u64  job;       // the one job it has queued or running, or 0
    i32  jobkind;
    b32  discard;   // its own files are to go before it is fetched
    b32  netfail;   // the coordinator's: failed on the network
    Str  note;
    i64  kept;      // bytes of chunks in its partial, as its last fetch left it
    i64  done;      // progress, copied from the job's slot
    i64  total;
    i64  rate;      // the window's: its speed (bytes/s, averaged)
};

struct Item {
    i64            id;
    i32            state;
    Str            why;       // FAILED, BLOCKED, HELD: in words
    i64            game;
    Str            title;
    Str            folder;    // the write target, root-relative
    Str            slug;
    Str            setkey;    // "<stem>@<version>", or the file's key
    i64            heldtill;
    i64            added;     // ms
    b32            paused;    // stopped by the user, kept
    b32            planned;   // a finalize plan was saved
    b32            removing;  // to discard, then drop
    Slice<i64>     shares;    // items fetching files it left to them
    Slice<Member>  members;
    // The coordinator's, never saved
    u64            job;       // its check, reconcile or finalize job
    i32            jobkind;
    b32            reconcile; // to reconcile before anything else
    b32            gone;      // removed: dropped at the next pump
    i32            unheld;    // its state before a Galaxy hold
};

static void putitem(JsonOut *w, Item *it, b32 withrecs)
{
    putobject(w);
    putintkey(w, "id", it->id);
    putstrkey(w, "state", itemstates[it->state]);
    if (it->why.len) putstrkey(w, "why", it->why);
    putintkey(w, "game", it->game);
    putstrkey(w, "title", it->title);
    putstrkey(w, "folder", it->folder);
    putstrkey(w, "slug", it->slug);
    putstrkey(w, "set", it->setkey);
    if (it->heldtill) putintkey(w, "heldtill", it->heldtill);
    putintkey(w, "added", it->added);
    if (it->paused) {
        putkey(w, "paused");
        putbool(w, 1);
    }
    if (it->planned) {
        putkey(w, "planned");
        putbool(w, 1);
    }
    if (it->removing) {
        putkey(w, "removing");
        putbool(w, 1);
    }
    if (it->shares.len) {
        putkey(w, "shares");
        putarray(w);
        for (iz i = 0; i < it->shares.len; i++) {
            putint(w, it->shares[i]);
        }
        putend(w);
    }
    putkey(w, "members");
    putarray(w);
    for (iz i = 0; i < it->members.len; i++) {
        Member *m = it->members.data + i;
        putobject(w);
        putstrkey(w, "state", memberstates[m->state]);
        putstrkey(w, "file", m->rec.file);
        putstrkey(w, "url", m->rec.url);
        putintkey(w, "bytes", m->rec.bytes);
        if (m->rec.md5.len) putstrkey(w, "md5", m->rec.md5);
        if (m->check) {
            putkey(w, "check");
            putbool(w, 1);
        }
        if (m->adopt) {
            putkey(w, "adopt");
            putbool(w, 1);
        }
        if (m->changed) {
            putkey(w, "changed");
            putbool(w, 1);
        }
        if (m->discard) {
            putkey(w, "discard");
            putbool(w, 1);
        }
        if (m->note.len) putstrkey(w, "note", m->note);
        if (m->kept > 0) putintkey(w, "kept", m->kept);
        if (withrecs) {
            putkey(w, "rec");
            putrec(w, &m->rec);
        }
        putend(w);
    }
    putend(w);
    putend(w);
}

static Str renderitem(Arena *a, Item *it, b32 withrecs)
{
    Buf     b(a);
    JsonOut w = {&b};
    putitem(&w, it, withrecs);
    return finish(&b);
}

static i32 lookup(Str *names, i32 n, Str s)
{
    for (i32 i = 0; i < n; i++) {
        if (names[i] == s) return i;
    }
    return -1;
}

static Item readitem(Arena *perm, Json *j, b32 *ok)
{
    Item it = {};
    it.id       = jsonint(jsonget(j, "id"), 0);
    it.state    = lookup(itemstates, I_COUNT, jsonstr(jsonget(j, "state")));
    it.why      = jsonstr(jsonget(j, "why"));
    it.game     = jsonint(jsonget(j, "game"), 0);
    it.title    = jsonstr(jsonget(j, "title"));
    it.folder   = jsonstr(jsonget(j, "folder"));
    it.slug     = jsonstr(jsonget(j, "slug"));
    it.setkey   = jsonstr(jsonget(j, "set"));
    it.heldtill = jsonint(jsonget(j, "heldtill"), 0);
    it.added    = jsonint(jsonget(j, "added"), 0);
    it.paused   = jsonbool(jsonget(j, "paused"), 0);
    it.planned  = jsonbool(jsonget(j, "planned"), 0);
    it.removing = jsonbool(jsonget(j, "removing"), 0);
    for (Json *e = jsonget(j, "shares")->child; e; e = e->next) {
        i64 id = jsonint(e, 0);
        if (id > 0) it.shares = push(perm, it.shares, id);
    }
    *ok = it.id>0 && it.state>=0 && safename(it.folder) && safename(it.slug);
    Json *ms = jsonget(j, "members");
    for (iz i = 0; i < jsonlen(ms); i++) {
        Json  *mj = jsonat(ms, i);
        Member m  = {};
        m.state   = lookup(memberstates, M_COUNT, jsonstr(jsonget(mj, "state")));
        Json *rj  = jsonget(mj, "rec");
        if (rj->type == JSON_OBJECT) {
            m.rec = readrec(perm, rj);
        }
        m.rec.item  = it.id;
        m.rec.index = (i32)i;
        m.rec.game  = it.game;
        m.rec.file  = jsonstr(jsonget(mj, "file"));
        m.rec.url   = jsonstr(jsonget(mj, "url"));
        m.rec.bytes = jsonint(jsonget(mj, "bytes"), -1);
        Str md5     = jsonstr(jsonget(mj, "md5"));
        m.rec.md5   = md5.len ? md5 : m.rec.md5;
        m.check     = jsonbool(jsonget(mj, "check"), 0);
        m.adopt     = jsonbool(jsonget(mj, "adopt"), 0);
        m.changed   = jsonbool(jsonget(mj, "changed"), 0);
        m.discard   = jsonbool(jsonget(mj, "discard"), 0);
        m.note      = jsonstr(jsonget(mj, "note"));
        m.kept      = jsonint(jsonget(mj, "kept"), 0);
        *ok &= m.state>=0 && safename(m.rec.file) && !partialname(m.rec.file);
        it.members  = push(perm, it.members, m);
    }
    *ok &= it.members.len > 0;
    return it;
}

// Whether Galaxy began any of an item's partials.
static b32 itemadopted(Item *it)
{
    for (iz k = 0; k < it->members.len; k++) {
        if (it->members[k].rec.adopted || it->members[k].adopt) return 1;
    }
    return 0;
}

static Item parseitem(Arena *perm, Str src, b32 *ok)
{
    JsonDoc d = jsonparse(perm, src);
    *ok = d.ok && d.root->type==JSON_OBJECT;
    return *ok ? readitem(perm, d.root, ok) : Item{};
}


// Reading whole files

struct Hashed {
    Str    md5;      // of the whole file, unless it stopped early
    FileId id;       // as opened: identity, size, mtime
    i32    nbad;     // chunks not matching their MD5s
    i32    nchunks;
    b32    ok;       // read
    Str    err;
};

// Read a file unbuffered, hashing it whole and per chunk against xml
// when given (stopping at the first bad chunk if stopfirst). Progress
// goes in the worker's slot.
static Hashed hashfile(Worker *w, Arena *a, Str path, Checksum *xml, b32 stopfirst)
{
    Hashed r  = {};
    Os    *os = w->e->app->os;
    iz     fd = os_fopen(os, *a, path, FOPEN_UNBUFFERED);
    if (fd == -1) {
        r.err = "could not open it";
        return r;
    }
    r.id = os_ffileid(os, fd);
    i64 total = r.id.size;
    b32 match = xml && xml->size==total;
    r.nchunks = (i32)chunkcount(total);
    __atomic_store_n(&w->slot.total, total, __ATOMIC_RELAXED);

    Md5        whole = md5init();
    Md5        part  = md5init();
    i32        k     = 0;
    ReadAhead *ra    = readahead(os, a, fd, total);
    for (i64 off = 0; off < total;) {
        if (jobstopped(w)) {
            readdone(ra);
            os_fclose(os, fd);
            r.err = "stopped";
            return r;
        }
        Str p = readnext(ra);
        if (!p.data) {
            readdone(ra);
            os_fclose(os, fd);
            r.err = "could not read it";
            return r;
        }
        md5update(&whole, p);
        while (p.len) {
            i64 cend = k*CHUNK_SIZE + chunklen(total, k);
            iz  take = cend-off<p.len ? (iz)(cend-off) : p.len;
            md5update(&part, takehead(p, take));
            p    = cuthead(p, take);
            off += take;
            if (off == cend) {
                Arena t = *a;
                Str   h = md5hex(&t, md5final(&part));
                b32   bad = !match || !equalfold(h, xml->chunks[k].md5);
                r.nbad += bad;
                part = md5init();
                k++;
                if (bad && stopfirst && match) {
                    readdone(ra);
                    os_fclose(os, fd);
                    r.ok = 1;
                    return r;
                }
            }
        }
        __atomic_store_n(&w->slot.done, off, __ATOMIC_RELAXED);
    }
    readdone(ra);
    os_fclose(os, fd);
    r.md5 = md5hex(a, md5final(&whole));
    r.ok  = 1;
    if (!xml) {
        r.nbad = 0;
    }
    return r;
}

static Str rootpath(Arena *a, Fs *fs, Str rel)
{
    return concat(a, concat(a, fs->root, "/"), rel);
}

// The member's checksum XML: kept, or fetched through the CDN.
static Checksum memberxml(Worker *w, Arena *a, Rec *r)
{
    App     *app = w->e->app;
    Checksum c   = loadxml(app, a, r->md5);
    if (c.valid) {
        return c;
    }
    Arena scratch = carve(a, (iz)10<<20);
    Cdn   cdn     = cdnresolve(app, a, scratch, r->url, r->file, &w->cancel);
    if (cdn.ok && cdn.hasxml) {
        return cdn.xml;
    }
    c = {};
    c.err = cdn.ok ? Str{"no checksum XML"} : cdn.err;
    return c;
}


// JOB_CHECK: fs, ref an item. Every member with check set, present in
// the game folder, is hashed against its XML: identical means keep (its
// identity recorded), anything else means fetch it.

static void jobcheck(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    b32  ok = 0;
    Item it = j->ref ? parseitem(a, j->ref->blob, &ok) : Item{};
    if (!ok || !j->fs) {
        o->status = OUT_FAILED;
        o->err    = "a check without its item";
        return;
    }
    for (iz i = 0; i < it.members.len; i++) {
        Member *m = it.members.data + i;
        if (!m->check) {
            continue;
        }
        m->check = 0;
        m->state = M_TODO;
        Arena    t   = *a;
        Checksum xml = memberxml(w, &t, &m->rec);
        if (!xml.valid) {
            if (jobstopped(w)) {
                o->err = "stopped";  // checked again later, not refetched
                return;
            }
            continue;  // never counted as unchanged without one
        }
        Str    path = rootpath(&t, j->fs, concat(&t, concat(&t, it.folder, "/"), m->rec.file));
        Hashed h    = hashfile(w, &t, path, &xml, 1);
        if (!h.ok) {
            if (jobstopped(w)) {
                o->err = "stopped";
                return;
            }
            continue;
        }
        if (!h.nbad && h.md5.len && equalfold(h.md5, xml.md5)) {
            m->state      = M_KEEP;
            m->rec.staged = h.id;
            m->rec.mtime  = h.id.mtime;
            m->rec.gotmd5 = clone(a, h.md5);
        }
    }
    o->status = OUT_CHECKED;
    o->ok     = 1;
    o->data   = renderitem(a, &it, 1);
}


// JOB_ADOPT: fs, ref an item, n[0] set to look only. Each member with
// adopt set takes over what Galaxy left for it in !Temp/<slug>:
//   - a finished file is hashed whole, and staged if it matches GOG's
//   - a .download, with its .state if any (of a shape magog knows), is
//     recorded, and the chunks Galaxy marked done or in progress are
//     checked by MD5 to tell what will be kept
// Nothing in the folder is written: the first fetch rewrites the .state
// from the chunks it checks itself. A member with nothing of Galaxy's
// is fetched as magog's own. Each member's note says what was found.
// Refused (OUT_BLOCKED) if anything is of a shape magog doesn't know,
// and OUT_GALAXY while Galaxy runs, before and after looking.

// What adopting found for one member: n chunks, of which Galaxy marked
// done and started, and of those, matched their MD5s.
static Str adoptnote(Arena *a, i32 n, i32 done, i32 started, i32 matched, b32 hasxml)
{
    Buf b(a);
    print(&b, "Galaxy's partial: ");
    print(&b, (i64)done);
    print(&b, " of ");
    print(&b, (i64)n);
    print(&b, " chunks done");
    if (started) {
        print(&b, ", ");
        print(&b, (i64)started);
        print(&b, " in progress");
    }
    if (!hasxml) {
        print(&b, "; no checksums to check them by, so all are fetched");
    } else if (done + started) {
        print(&b, "; ");
        print(&b, (i64)matched);
        print(&b, " of ");
        print(&b, (i64)(done + started));
        print(&b, " match GOG's checksums");
    }
    print(&b, "; ");
    print(&b, (i64)(n - matched));
    print(&b, n-matched==1 ? Str{" chunk to fetch"} : Str{" chunks to fetch"});
    return finish(&b);
}

static void jobadopt(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    b32  ok = 0;
    Item it = j->ref ? parseitem(a, j->ref->blob, &ok) : Item{};
    if (!ok || !j->fs) {
        o->status = OUT_FAILED;
        o->err    = "an adoption without its item";
        return;
    }
    App *app  = w->e->app;
    Os  *os   = app->os;
    b32  look = j->n[0] != 0;
    Str  exe  = galaxyrunning(os, *a);
    if (exe.data) {
        o->status = OUT_GALAXY;
        o->err    = concat(a, concat(a, "Galaxy is running (", exe), "): close it first");
        return;
    }
    u8   *buf  = alloc<u8>(a, CHUNK_SIZE);
    Arena work = carve(a, (iz)20<<20);  // reset per member, nothing kept
    Str   why  = {};

    for (iz i = 0; i < it.members.len; i++) {
        Member *m = it.members.data + i;
        Rec    *r = &m->rec;
        if (!m->adopt) {
            continue;
        }
        m->adopt   = 0;
        r->adopted = 0;
        Arena  t   = work;
        Str    dir = concat(&t, tempfolder(&t, it.folder, it.slug), "/");
        Str    fin = concat(&t, dir, r->file);
        Str    dl  = concat(&t, fin, ".download");
        Str    st  = concat(&t, fin, ".state");
        Str    pfin  = rootpath(&t, j->fs, fin);
        Str    pdl   = rootpath(&t, j->fs, dl);
        Str    pst   = rootpath(&t, j->fs, st);
        FileId atfin = os_fileid(os, t, pfin);
        FileId atdl  = os_fileid(os, t, pdl);
        FileId atst  = os_fileid(os, t, pst);
        if (!atdl.ok && !atfin.ok) {
            m->note = "nothing of Galaxy's: fetched by magog";
            continue;
        }
        Checksum xml    = memberxml(w, &t, r);
        b32      hasxml = xml.valid && xml.size==r->bytes;
        if (jobstopped(w)) {
            o->err = "stopped";
            return;
        }

        if (!atdl.ok) {
            // Galaxy finished it, in !Temp
            Hashed h = hashfile(w, &t, rootpath(&t, j->fs, fin), hasxml ? &xml : 0, 0);
            Str    want = hasxml ? xml.md5 : r->md5;
            if (!h.ok) {
                why = concat(a, "could not read Galaxy's finished ", r->file);
                break;
            } else if (h.nbad || !want.len || !equalfold(h.md5, want) || h.id.size!=r->bytes) {
                why = concat(a, r->file, ", finished by Galaxy, doesn't match GOG's checksum");
                break;
            }
            r->staged  = h.id;
            r->part    = {};
            r->gotmd5  = clone(a, h.md5);
            r->adopted = 1;
            m->state   = M_STAGED;
            m->note    = "finished by Galaxy: matches GOG's checksum";

        } else {
            if (atdl.isdir || atdl.reparse || atst.isdir || atst.reparse) {
                why = concat(a, r->file, ": Galaxy's partial is not a plain file");
                break;
            } else if (atdl.size != r->bytes) {
                why = concat(a, r->file, ".download, Galaxy's partial, is not this file's size");
                break;
            }
            i32 n     = (i32)chunkcount(r->bytes);
            u8 *state = alloc<u8>(&t, n);
            if (!atst.ok) {
                // Galaxy writes one at once: it may be making it now
                why = concat(a, r->file, ".download, Galaxy's partial, has no .state: left to Galaxy");
                break;
            } else {
                iz  max  = 5 + 6*(iz)n + 1;
                Str text = os_read(os, &t, rootpath(&t, j->fs, st), max);
                ChunkStates c = statedecode(&t, text);
                if (!c.ok || !c.plain || c.n!=n) {
                    why = concat(a, r->file, ".state, Galaxy's, has a shape magog doesn't know");
                    break;
                }
                for (i32 k = 0; k < n; k++) state[k] = c.state[k];
            }

            i32 done = 0, started = 0, matched = 0;
            i64 kept = 0;
            iz  fd   = hasxml ? os_fopen(os, t, pdl, FOPEN_HOLD) : -1;
            if (hasxml && (fd==-1 || !sameid(os_ffileid(os, fd), atdl))) {
                os_fclose(os, fd);
                why = concat(a, "could not read ", concat(a, r->file, ".download, Galaxy's partial"));
                break;
            }
            for (i32 k = 0; k < n; k++) {
                done    += state[k] == CHUNK_DONE;
                started += state[k] == CHUNK_STARTED;
                if (fd==-1 || state[k]==CHUNK_TODO) {
                    continue;
                } else if (jobstopped(w)) {
                    os_fclose(os, fd);
                    o->err = "stopped";
                    return;
                }
                i64 len = chunklen(r->bytes, k);
                iz  got = os_fread(os, fd, buf, (iz)len, k*CHUNK_SIZE);
                Arena h  = t;
                b32   eq = got==len &&
                           equalfold(md5hex(&h, md5(Str{buf, (iz)len})), xml.chunks[k].md5);
                matched += eq;
                kept    += eq ? len : 0;
                __atomic_store_n(&w->slot.done, (k+1)*CHUNK_SIZE, __ATOMIC_RELAXED);
            }
            os_fclose(os, fd);
            r->part      = atdl;
            r->statefile = atst.ok ? atst : FileId{};
            r->staged    = {};
            r->adopted   = 1;
            m->state     = M_TODO;
            m->kept      = kept;
            m->note = adoptnote(a, n, done, started, matched, hasxml);
        }
    }
    if (why.data) {
        o->status = OUT_BLOCKED;
        o->err    = why;
        o->data   = renderitem(a, &it, 1);
        return;
    }

    // Galaxy started meanwhile: nothing is taken, not even records
    exe = galaxyrunning(os, *a);
    if (exe.data) {
        o->status = OUT_GALAXY;
        o->err    = concat(a, concat(a, "Galaxy is running (", exe), "): close it first");
        return;
    }
    for (iz i = 0; !look && i < it.members.len; i++) {
        Rec *r = &it.members[i].rec;
        if (r->adopted && !saverec(app, work, r)) {
            o->status = OUT_FAILED;
            o->err    = "could not record Galaxy's partial";
            return;
        }
    }
    o->status = OUT_ADOPTED;
    o->ok     = 1;
    o->data   = renderitem(a, &it, 1);
}


// JOB_VERIFY: fs, s[0] a root-relative path, s[1] its expected MD5 (its
// XML, when kept, gives the chunks). out.data: one verify.log record.

static Str verifyrecord(Arena *a, Fs *fs, Str rel, FileId id, Str md5, i32 nbad, i32 nchunks, i64 now)
{
    Buf     b(a);
    JsonOut w = {&b};
    putobject(&w);
    putintkey(&w, "t", now);
    putstrkey(&w, "root", fs->root);
    putstrkey(&w, "path", rel);
    putintkey(&w, "size", id.size);
    putintkey(&w, "mtime", id.mtime);
    putstrkey(&w, "md5", md5);
    if (nchunks) {
        putintkey(&w, "bad", nbad);
        putintkey(&w, "chunks", nchunks);
    }
    putend(&w);
    return finish(&b);
}

static void jobverify(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    App *app = w->e->app;
    if (!j->fs || !fssplit(a, j->s[0]).len) {
        o->status = OUT_FAILED;
        o->err    = "nothing to verify";
        return;
    }
    Checksum xml  = loadxml(app, a, j->s[1]);
    Hashed   h    = hashfile(w, a, rootpath(a, j->fs, j->s[0]), xml.valid ? &xml : 0, 0);
    if (!h.ok) {
        o->status = OUT_FAILED;
        o->err    = h.err;
        return;
    }
    o->status = OUT_VERIFIED;
    o->ok     = 1;
    o->n[0]   = h.nbad;
    o->n[1]   = xml.valid ? h.nchunks : 0;
    o->data   = verifyrecord(a, j->fs, j->s[0], h.id, h.md5, h.nbad,
                             xml.valid ? h.nchunks : 0, os_time(app->os));
}


// JOB_FINALIZE: fs, ref an item with its members' records, n[0] set if
// no other item writes to its folder (so directories may go).

enum : i64 {
    MAX_DATE = 253402300799999,  // 9999-12-31T23:59:59.999Z
};

enum : i32 {
    STEP_MKDIR, STEP_PLACE, STEP_DROP, STEP_ARCHIVE, STEP_LINK, STEP_RMDIR,
    STEP_SAME,  // from is still id, the file compared: else blocked
};

static Str stepnames[] = {"mkdir", "place", "drop", "archive", "link", "rmdir", "same"};

struct Step {
    i32    op;
    Str    from;
    Str    to;
    FileId id;
    i32    member;
    b32    done;
};

struct Plan {
    Str         olddate;
    Slice<Step> steps;
    b32         ok;
};

static Str plantext(Arena *a, i64 item, Plan *p)
{
    Buf     b(a);
    JsonOut w = {&b};
    putobject(&w);
    putintkey(&w, "item", item);
    if (p->olddate.len) putstrkey(&w, "olddate", p->olddate);
    putkey(&w, "steps");
    putarray(&w);
    for (iz i = 0; i < p->steps.len; i++) {
        Step *s = p->steps.data + i;
        putobject(&w);
        putstrkey(&w, "op", stepnames[s->op]);
        putstrkey(&w, "from", s->from);
        if (s->to.len) putstrkey(&w, "to", s->to);
        putid(&w, "id", s->id);
        putintkey(&w, "member", s->member);
        if (s->done) {
            putkey(&w, "done");
            putbool(&w, 1);
        }
        putend(&w);
    }
    putend(&w);
    putend(&w);
    return finish(&b);
}

static Plan parseplan(Arena *perm, Str src, i64 item)
{
    Plan    r = {};
    JsonDoc d = jsonparse(perm, src);
    if (!d.ok || jsonint(jsonget(d.root, "item"), 0)!=item) {
        return r;
    }
    r.olddate = jsonstr(jsonget(d.root, "olddate"));
    Json *ss = jsonget(d.root, "steps");
    for (iz i = 0; i < jsonlen(ss); i++) {
        Json *sj = jsonat(ss, i);
        Step  s  = {};
        s.op     = lookup(stepnames, countof(stepnames), jsonstr(jsonget(sj, "op")));
        s.from   = jsonstr(jsonget(sj, "from"));
        s.to     = jsonstr(jsonget(sj, "to"));
        s.id     = parseid(jsonstr(jsonget(sj, "id")));
        s.member = (i32)jsonint(jsonget(sj, "member"), -1);
        s.done   = jsonbool(jsonget(sj, "done"), 0);
        if (s.op < 0) {
            return {};
        }
        r.steps = push(perm, r.steps, s);
    }
    r.ok = 1;
    return r;
}

static Str planpath(App *app, Arena *a, i64 item)
{
    Buf b(a);
    print(&b, app->datadir);
    print(&b, "/items/");
    print(&b, item);
    print(&b, ".plan.json");
    return finish(&b);
}

static Str datestr(Arena *a, i64 ms)
{
    Buf b(a);
    Civil c = civil(ms);
    printpad(&b, c.year, 4);
    putbyte(&b, '-');
    printpad(&b, c.month, 2);
    putbyte(&b, '-');
    printpad(&b, c.day, 2);
    return finish(&b);
}

struct Finalizer {
    App    *app;
    Worker *w;
    Fs      fs;
    Item    it;
    Arena  *perm;
    Arena   tmp;
};

static FileId fzid(Finalizer *f, Str rel)
{
    Arena t = f->tmp;
    Str   p = rootpath(&t, &f->fs, rel);
    return os_fileid(f->app->os, t, p);
}

static void fzstep(Plan *p, Arena *a, i32 op, Str from, Str to, FileId id, i32 member)
{
    Step s = {};
    s.op     = op;
    s.from   = from;
    s.to     = to;
    s.id     = id;
    s.member = member;
    p->steps = push(a, p->steps, s);
}

// Decide every step from what is in the folder now. Empty err if fine.
static Plan fzplan(Finalizer *f, b32 rmdirs, Str *err)
{
    Plan   p      = {};
    Arena *a      = f->perm;
    Item  *it     = &f->it;
    Str    folder = it->folder;
    Str    temp   = tempfolder(a, folder, it->slug);
    i64    newest = 0;
    b32    archive = 0;

    // Each staged member into place
    Slice<Step> later = {};  // ARCHIVE then PLACE pairs, kept in order
    Slice<Step> same  = {};  // in place and identical: linked if archiving
    for (iz i = 0; i < it->members.len; i++) {
        Member *m = it->members.data + i;
        if (m->state != M_STAGED) {
            continue;
        }
        Str    from = concat(a, concat(a, temp, "/"), m->rec.file);
        Str    to   = concat(a, concat(a, folder, "/"), m->rec.file);
        FileId at   = fzid(f, to);
        if (!sameid(fzid(f, from), m->rec.staged)) {
            *err = concat(a, m->rec.file, " in !Temp was changed by another program");
            return {};
        }
        if (!at.ok) {
            fzstep(&p, a, STEP_PLACE, from, to, m->rec.staged, (i32)i);
            continue;
        }
        // A file of another size differs without reading it
        b32    differs = !at.isdir && !at.reparse && at.size!=m->rec.bytes;
        Arena  t = *a;
        Hashed h = {};
        if (!differs) {
            h = hashfile(f->w, &t, rootpath(&t, &f->fs, to), 0, 0);
            if (!h.ok) {
                *err = concat(a, "could not read ", m->rec.file);
                return {};
            }
        }
        if (!differs && sameid(h.id, at) && equalfold(h.md5, m->rec.gotmd5) &&
                h.id.size==m->rec.bytes) {
            if (!m->rec.adopted) {  // Galaxy's is left where it is
                // Only while the one in place is still the one compared
                fzstep(&p, a, STEP_SAME, to, {}, at, (i32)i);
                fzstep(&p, a, STEP_DROP, from, {}, m->rec.staged, (i32)i);
            }
            Step s = {};
            s.op = STEP_LINK; s.from = to; s.id = at; s.member = (i32)i;
            same = push(a, same, s);
        } else {
            archive = 1;
            newest  = at.mtime>newest ? at.mtime : newest;
            Step s  = {};
            s.op = STEP_ARCHIVE; s.from = to; s.id = at; s.member = (i32)i;
            later = push(a, later, s);
            s.op = STEP_PLACE; s.from = from; s.to = to; s.id = m->rec.staged;
            later = push(a, later, s);
        }
    }

    if (archive) {
        // One date for the old set: its newest local file date
        for (iz i = 0; i < it->members.len; i++) {
            Member *m = it->members.data + i;
            if (m->state == M_KEEP) {
                newest = m->rec.mtime>newest ? m->rec.mtime : newest;
            }
        }
        for (iz i = 0; i < same.len; i++) {
            newest = same[i].id.mtime>newest ? same[i].id.mtime : newest;
        }
        i64 local = newest + os_utcoffset(f->app->os, newest);
        local     = local<0 ? 0 : local>MAX_DATE ? MAX_DATE : local;  // four digits
        Str date  = datestr(a, local);
        Str old   = concat(a, folder, "/old");
        Str dir   = {};
        for (i32 n = 1;; n++) {
            Buf b(a);
            print(&b, date);
            if (n > 1) {
                putbyte(&b, '-');
                print(&b, (i64)n);
            }
            Str name = finish(&b);
            dir = concat(a, concat(a, old, "/"), name);
            if (!fzid(f, dir).ok) {
                p.olddate = name;
                break;
            } else if (n == 99) {
                *err = "too many old folders for one date";
                return {};
            }
        }
        if (!fzid(f, old).ok) {
            fzstep(&p, a, STEP_MKDIR, old, {}, {}, -1);
        }
        fzstep(&p, a, STEP_MKDIR, dir, {}, {}, -1);
        for (iz i = 0; i < later.len; i++) {
            Step s = later[i];
            if (s.op == STEP_ARCHIVE) {
                s.to = concat(a, concat(a, dir, "/"), cuthead(s.from, folder.len+1));
            }
            p.steps = push(a, p.steps, s);
        }
        // Parts verified identical complete the old set, as links
        for (iz i = 0; i < it->members.len; i++) {
            Member *m = it->members.data + i;
            if (m->state != M_KEEP) {
                continue;
            }
            Str    from = concat(a, concat(a, folder, "/"), m->rec.file);
            FileId now  = fzid(f, from);
            if (!sameid(now, m->rec.staged) || now.mtime!=m->rec.mtime ||
                    now.size!=m->rec.bytes) {
                *err = concat(a, m->rec.file, " changed since it was checked");
                return {};
            }
            fzstep(&p, a, STEP_LINK, from, concat(a, concat(a, dir, "/"), m->rec.file),
                   m->rec.staged, (i32)i);
        }
        // So are parts in place that a fetch proved identical
        for (iz i = 0; i < same.len; i++) {
            Step s = same[i];
            s.to = concat(a, concat(a, dir, "/"), cuthead(s.from, folder.len+1));
            p.steps = push(a, p.steps, s);
        }
    }

    if (rmdirs) {
        // Only what this item's fetches made, innermost first: a folder's
        // path is longer than its parent's
        Slice<Str>    made = {};
        Slice<FileId> ids  = {};
        for (iz i = 0; i < it->members.len; i++) {
            Rec *r = &it->members[i].rec;
            for (iz k = 0; k < r->dirs.len; k++) {
                Str d   = r->dirs[k];
                b32 dup = 0;
                for (iz q = 0; q < made.len; q++) dup |= made[q] == d;
                if (!dup && d!=folder) {
                    made = push(a, made, d);
                    ids  = push(a, ids, k<r->dirids.len ? r->dirids[k] : FileId{});
                }
            }
        }
        for (iz i = 1; i < made.len; i++) {
            for (iz k = i; k>0 && made[k].len>made[k-1].len; k--) {
                Str    s = made[k]; made[k] = made[k-1]; made[k-1] = s;
                FileId d = ids[k];  ids[k]  = ids[k-1];  ids[k-1]  = d;
            }
        }
        for (iz i = 0; i < made.len; i++) {
            fzstep(&p, a, STEP_RMDIR, made[i], {}, ids[i], -1);
        }
    }
    p.ok = 1;
    return p;
}

enum : i32 {
    RUN_OK,
    RUN_BLOCKED,
    RUN_FAILED,
};

// Run one step, or see that it already ran.
static i32 fzrun(Finalizer *f, Step *s, Str *err)
{
    Os   *os = f->app->os;
    Arena t  = f->tmp;
    Fs   *fs = &f->fs;
    switch (s->op) {
    case STEP_MKDIR:
        if (fzid(f, s->from).isdir) return RUN_OK;
        return fsmkdir(fs, t, s->from) ? RUN_OK : RUN_FAILED;
    case STEP_RMDIR: {
        FileId d = fzid(f, s->from);
        if (!d.ok || (s->id.ok && !sameid(d, s->id)) ||
                !os_isempty(os, t, rootpath(&t, fs, s->from))) {
            return RUN_OK;  // gone, someone else's anew, or in use: left alone
        }
        fsrmdir(fs, t, s->from);  // not this plan's: left alone too
        return RUN_OK;
    }
    case STEP_SAME:
        if (sameid(fzid(f, s->from), s->id)) return RUN_OK;
        break;
    case STEP_DROP: {
        FileId at = fzid(f, s->from);
        if (!at.ok) return RUN_OK;
        if (!sameid(at, s->id)) break;
        return fsdrop(fs, t, s->from, s->id) ? RUN_OK : RUN_FAILED;
    }
    case STEP_PLACE:
    case STEP_ARCHIVE:
    case STEP_LINK: {
        FileId to   = fzid(f, s->to);
        FileId from = fzid(f, s->from);
        if (sameid(to, s->id)) {
            return RUN_OK;  // already there
        } else if (to.ok) {
            *err = concat(&f->tmp, s->to, " is in the way");
            return RUN_BLOCKED;
        } else if (!sameid(from, s->id)) {
            break;
        }
        b32 ok = s->op==STEP_PLACE   ? fsplace(fs, t, s->from, s->to, s->id) :
                 s->op==STEP_ARCHIVE ? fsarchive(fs, t, s->from, s->to, s->id) :
                                       fslink(fs, t, s->from, s->to, s->id);
        return ok ? RUN_OK : RUN_FAILED;
    }
    }
    *err = concat(&f->tmp, s->from, " was changed by another program");
    return RUN_BLOCKED;
}

// Whether GOG still offers each member as recorded: changed ones are
// marked. 0 if it couldn't be asked.
static b32 fzrecheck(Finalizer *f, i32 *changed, Str *err, i32 *fail)
{
    for (iz i = 0; i < f->it.members.len; i++) {
        Member *m = f->it.members.data + i;
        if (m->state!=M_STAGED && m->state!=M_KEEP) {
            continue;
        }
        Arena t       = f->tmp;
        Arena scratch = carve(&t, (iz)10<<20);
        i32   fault   = faultstatus(f->fs.faults, "recheck");
        Cdn   c       = {};
        if (fault) {
            c = cdnfail(c, fault<0 ? 0 : fault, fault<0 ? HTTP_ECONNECT : HTTP_OK,
                        "the fault plan failed the recheck");
        } else {
            c = cdnresolve(f->app, &t, scratch, m->rec.url, m->rec.file, &f->w->cancel);
        }
        if (!c.ok) {
            *err  = clone(f->perm, c.err);
            *fail = c.fail;
            return 0;
        }
        Str md5  = m->state==M_STAGED ? m->rec.gotmd5 : m->rec.md5;
        b32 diff = c.hasxml ? !equalfold(c.xml.md5, md5) || c.xml.size!=m->rec.bytes
                            : c.total!=m->rec.bytes;
        if (diff) {
            m->changed   = 1;
            m->rec.bytes = c.hasxml ? c.xml.size : c.total;
            m->rec.md5   = c.hasxml ? clone(f->perm, c.xml.md5) : Str{};
            *changed += 1;
        }
    }
    return 1;
}

static void fzend(Finalizer *f, JobOut *o, i32 status, Str err, Str verified)
{
    Arena  *a = f->perm;
    Buf     b(a);
    JsonOut w = {&b};
    putobject(&w);
    putkey(&w, "item");
    putitem(&w, &f->it, 1);
    if (verified.len) {
        putkey(&w, "verified");
        putraw(&w, verified);
    }
    putend(&w);
    o->status = status;
    o->ok     = status == OUT_DONE;
    o->err    = err.data ? err : o->ok ? Str{} : Str{"failed"};
    o->data   = finish(&b);
}

static void jobfinalize(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    Finalizer *f  = alloc<Finalizer>(a);
    b32        ok = 0;
    f->app  = w->e->app;
    f->w    = w;
    f->tmp  = carve(a, (iz)16<<20);
    f->perm = a;
    f->it   = j->ref ? parseitem(a, j->ref->blob, &ok) : Item{};
    if (!ok || !j->fs) {
        o->status = OUT_FAILED;
        o->err    = "a finalize without its item";
        return;
    }
    f->fs     = *j->fs;
    f->fs.err = 0;
    App *app  = f->app;
    Str  path = planpath(app, a, f->it.id);
    Str  err  = {};
    b32  adopted = itemadopted(&f->it);
    Str  why  = galaxygate(app->os, a, f->fs.root, f->it.folder, j->s[2], adopted);
    if (why.data) {
        return fzend(f, o, OUT_GALAXY, why, {});
    }

    // The saved plan, if any, is the commit point
    Plan p    = {};
    Str  text = os_read(app->os, a, path, 1<<22);
    if (text.data) {
        p = parseplan(a, text, f->it.id);
    }
    if (!p.ok) {
        i32 changed = 0;
        i32 fail    = 0;
        if (!fzrecheck(f, &changed, &err, &fail)) {
            // The network, or GOG asking to wait: try again later rather
            // than leave a finished download failed until someone retries
            b32 passing = fail==FAIL_RETRY || fail==FAIL_HOLD;
            return fzend(f, o, passing ? OUT_HELD : OUT_FAILED, err, {});
        } else if (changed) {
            return fzend(f, o, OUT_RECHECK, "GOG changed files of this set since they were fetched", {});
        }
        p = fzplan(f, (b32)j->n[0], &err);
        if (!p.ok) {
            return fzend(f, o, OUT_BLOCKED, err, {});
        }
        Arena t = f->tmp;
        Str   s = plantext(&t, f->it.id, &p);
        if (!savefile(app, t, path, s)) {
            return fzend(f, o, OUT_FAILED, "could not save the plan", {});
        }
        f->it.planned = 1;
    }

    for (iz i = 0; i < p.steps.len; i++) {
        Step *s = p.steps.data + i;
        if (s->done) {
            continue;
        }
        if (faultat(f->fs.faults, "step") == "exit") {
            os_exit(app->os, 3);
        }
        Arena t = f->tmp;
        why = galaxygate(app->os, &t, f->fs.root, f->it.folder, j->s[2], adopted);
        if (why.data) {
            return fzend(f, o, OUT_GALAXY, clone(a, why), {});
        }
        i32 r = fzrun(f, s, &err);
        if (r == RUN_BLOCKED) {
            return fzend(f, o, OUT_BLOCKED, clone(a, err), {});
        } else if (r == RUN_FAILED) {
            Str why = f->fs.why.data ? f->fs.why : Str{"a step failed"};
            return fzend(f, o, OUT_FAILED, concat(a, concat(a, stepnames[s->op], ": "), why), {});
        }
        s->done = 1;
        t = f->tmp;
        Str text = plantext(&t, f->it.id, &p);
        savefile(app, t, path, text);
    }

    // Everything needed is in place now: verify records for what came
    Buf     vb(a);
    JsonOut vw = {&vb};
    putarray(&vw);
    i64 now = os_time(app->os);
    for (iz i = 0; i < f->it.members.len; i++) {
        Member *m = f->it.members.data + i;
        if (m->state != M_STAGED) {
            continue;
        }
        m->state = M_PLACED;
        Str    rel = concat(a, concat(a, f->it.folder, "/"), m->rec.file);
        FileId id  = fzid(f, rel);
        putraw(&vw, verifyrecord(a, &f->fs, rel, id, m->rec.gotmd5, 0, 0, now));
    }
    putend(&vw);
    fzend(f, o, OUT_DONE, {}, finish(&vb));
}


// The same file, or both none.
static b32 bothid(FileId a, FileId b)
{
    return a.ok==b.ok && (!a.ok || sameid(a, b));
}


// JOB_RECONCILE: fs, ref an item with its members' records. After an
// unclean exit, look for each member's files by identity everywhere its
// steps may have left them: record a partial or .state its own name
// proves is its own, take a staged file whose record was lost, and
// forget what is gone. An item with a saved plan is left to its plan.
// out.data: the item as found.

static void jobreconcile(Worker *w, Arena *a, JobSpec *j, JobOut *o)
{
    b32  ok = 0;
    Item it = j->ref ? parseitem(a, j->ref->blob, &ok) : Item{};
    if (!ok || !j->fs) {
        o->status = OUT_FAILED;
        o->err    = "a reconcile without its item";
        return;
    }
    App *app = w->e->app;
    Os  *os  = app->os;
    Fs   fs  = *j->fs;
    fs.err   = 0;
    Str  why = galaxygate(os, a, fs.root, it.folder, j->s[2], itemadopted(&it));
    if (why.data) {
        o->status = OUT_GALAXY;
        o->err    = why;
        return;
    }
    Arena mem = carve(a, (iz)20<<20);  // reading a file takes two 4 MiB pieces

    // A plan saved before the exit is the commit point, even if the
    // queue never heard of it: its staged files may already be placed
    if (!it.planned) {
        Arena t    = mem;
        Str   text = os_read(os, &t, planpath(app, &t, it.id), 1<<22);
        it.planned = text.data && parseplan(&t, text, it.id).ok;
    }

    for (iz i = 0; !it.planned && i < it.members.len; i++) {
        Member *m = it.members.data + i;
        Rec    *r = &m->rec;
        if (m->state==M_KEEP || m->state==M_PLACED) {
            continue;
        }
        Rec    was    = *r;  // the sidecar is rewritten only if this changes
        Arena  t      = mem;
        Str    dir    = concat(&t, tempfolder(&t, it.folder, it.slug), "/");
        Str    ptemp  = concat(&t, dir, partname(&t, r));
        Str    stemp  = concat(&t, ptemp, "s");
        Str    dl     = concat(&t, concat(&t, dir, r->file), ".download");
        Str    st     = concat(&t, concat(&t, dir, r->file), ".state");
        Str    staged = concat(&t, dir, r->file);
        Str    ppart  = rootpath(&t, &fs, ptemp);
        Str    pstmp  = rootpath(&t, &fs, stemp);
        Str    pdl    = rootpath(&t, &fs, dl);
        Str    pst    = rootpath(&t, &fs, st);
        Str    pfin   = rootpath(&t, &fs, staged);
        FileId atpart = os_fileid(os, t, ppart);
        FileId atstmp = os_fileid(os, t, pstmp);
        FileId atdl   = os_fileid(os, t, pdl);
        FileId atst   = os_fileid(os, t, pst);
        FileId atfin  = os_fileid(os, t, pfin);

        // Galaxy never makes a .magog- name: the name proves it
        r->part      = !r->part.ok && atpart.ok ? atpart : r->part;
        r->statefile = !r->statefile.ok && atstmp.ok ? atstmp : r->statefile;

        b32 haspart   = sameid(atpart, r->part) || sameid(atdl, r->part);
        b32 hasstate  = sameid(atstmp, r->statefile) || sameid(atst, r->statefile);
        b32 hasstaged = r->staged.ok && sameid(atfin, r->staged);
        if (!hasstaged && !haspart && r->part.ok && sameid(atfin, r->part)) {
            // Staged, but the record of it was lost: it was checked
            // before it was staged, so only its MD5 is missing
            Checksum xml = loadxml(app, &t, r->md5);
            Hashed   h   = hashfile(w, &t, rootpath(&t, &fs, staged), xml.valid ? &xml : 0, 0);
            if (!h.ok) {
                // Unknown, not wrong: keep the record and look again later
                Str why   = concat(a, r->file, ": ");
                o->status = OUT_HELD;
                o->err    = concat(a, why, h.err);
                return;
            } else if (!h.nbad && (!r->md5.len || equalfold(h.md5, r->md5))) {
                r->staged = r->part;
                r->gotmd5 = clone(a, h.md5);
                hasstaged = 1;
            } else if (!r->adopted) {
                fsdrop(&fs, t, staged, r->part);
            }
        }

        // Finished by another program and placed whole: Galaxy resumes
        // magog's partial in place and moves it into the game folder.
        // Hashed against GOG's MD5 (JOB_CHECK) before it counts.
        b32 placed = 0;
        if (!hasstaged && !haspart && (r->part.ok || r->staged.ok)) {
            Str    fin  = concat(&t, concat(&t, it.folder, "/"), r->file);
            Str    pfn  = rootpath(&t, &fs, fin);
            FileId atfn = os_fileid(os, t, pfn);
            placed = !atfn.isdir && !atfn.reparse && atfn.size==r->bytes &&
                     (sameid(atfn, r->part) || sameid(atfn, r->staged));
        }

        if (placed) {
            if (hasstate) {
                Str at = sameid(atst, r->statefile) ? st : stemp;
                fsremove(&fs, t, at, r->statefile);
            }
            r->part      = r->staged = r->statefile = {};
            r->chunkmd5s = {};
            m->state     = M_TODO;
            m->check     = 1;
            m->note      = "finished by another program: checking it";
        } else if (hasstaged) {
            if (hasstate) {
                Str at = sameid(atst, r->statefile) ? st : stemp;
                fsremove(&fs, t, at, r->statefile);
            }
            r->statefile = {};
            m->state     = M_STAGED;
        } else {
            r->staged    = {};
            r->part      = haspart ? r->part : FileId{};
            r->statefile = hasstate ? r->statefile : FileId{};
            if (m->state==M_STAGED || m->state==M_DOWNLOADED) {
                m->state = haspart ? M_DOWNLOADED : M_TODO;
            }
        }
        b32 same = bothid(was.part, r->part) && bothid(was.staged, r->staged) &&
                   bothid(was.statefile, r->statefile) && was.gotmd5==r->gotmd5 &&
                   was.chunkmd5s.len==r->chunkmd5s.len;
        if (!same || !os_stat(os, t, recpath(app, &t, r->item, r->index)).exists) {
            saverec(app, t, r);
        }
    }
    o->status = OUT_RECONCILED;
    o->ok     = 1;
    o->data   = renderitem(a, &it, 1);
}
