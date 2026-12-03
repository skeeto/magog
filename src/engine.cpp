// Engine: worker pools, job records, snapshots, and tasks
//
// The coordinator (the main thread in the CLI, the UI thread later) owns
// every task's state. Workers run jobs from a fixed queue per pool and
// report each outcome as one record in the coordinator's mailbox, posted
// blocking, so none is ever lost. A job's inputs are copied into the
// queue, then into the worker's own arena, which is reset for every job,
// so nothing a job reads belongs to the coordinator.
//
// Stopping a job and claiming one both happen under the pool lock: a
// stop meant for a job that already finished can't reach the next one.
// A job stopped before any worker claimed it is settled by the
// coordinator itself, which never posts to its own mailbox.
//
// Without threads (the unit tests), workers are stepped one job at a time
// on the coordinator's thread, through the same queues and mailbox, so
// tests choose the interleaving. Engine, pools, workers and the mailbox
// live as long as the App: a worker still returning from its last post
// may touch them.
//
// This is free and unencumbered software released into the public domain.

enum : i32 {
    POOL_NET,   // GOG's API and CDN
    POOL_DISK,  // scans, and later downloads' file work
    POOL_AUX,   // snapshot builds and saves
    POOL_XFER,  // downloads, each one file from the CDN to !Temp
    POOL_BULK,  // reading whole files back: read-back checks, verify
    POOL_PROC,  // installers, one at a time: a job waits on its program
    POOL_COUNT,
};

enum : i32 {
    QUEUE_LEN  = 64,    // jobs waiting per pool
    JOB_BYTES  = 4096,  // of input strings per job
    JOB_STRS   = 4,
    JOB_NUMS   = 4,
    JOB_ERRMAX = 1024,  // bytes of error text in a record
    MAX_TASKS  = 16,
};

enum : u32 {
    MAIL_DONE    = 1,  // a job's outcome
    MAIL_STOPPED = 2,  // a worker saw quit and exited
};

enum : i32 {
    STOP_USER  = 1,  // cancel
    STOP_QUIT  = 2,
    STOP_PAUSE = 3,  // keep everything for a later resume
};

static iz reservesize(iz big)
{
    // i686 has 2 GiB of address space for everything
    return sizeof(void *)==8 ? big : big/16;
}

// Regions counted in the App, so a test or the selftest can tell that
// every one was released.
static Region *reserve(App *app, iz cap)
{
    Region *r = os_reserve(app->os, cap);
    if (r) {
        __atomic_add_fetch(&app->regions, 1, __ATOMIC_RELAXED);
    }
    return r;
}

static void unreserve(App *app, Region *r)
{
    if (r) {
        __atomic_sub_fetch(&app->regions, 1, __ATOMIC_RELAXED);
        os_release(app->os, r);
    }
}


// Snapshots
//
// An immutable result built off the coordinator's thread in a Region of
// its own, and shared by reference count. The last release frees it on
// whatever thread that happens.

enum : i32 {
    SNAP_LIBRARY = 1,
    SNAP_SCAN,
    SNAP_BLOB,
    SNAP_INSTALLS,
};

struct Snapshot {
    App      *app;
    Region   *region;
    Snapshot *base;      // retained: the Library a Scan was built from
    Arena     mem;       // the rest of the region, while being built
    i32       refs;      // atomic
    i32       kind;
    Library   lib;
    Scan      scan;
    i64      *recmtime;  // per lib file: its resolved record's mtime, or 0
    Str       pending;   // cache/pending.json as read, or null
    Str       icons;     // cache/icons.json as read, or null
    i64       iconsmtime;
    Str       owned;     // cache/owned.json as read, or null
    Str       blob;      // SNAP_BLOB: bytes to save
    Installs  inst;      // SNAP_INSTALLS
};

// A snapshot with one reference, or null without address space.
static Snapshot *newsnapshot(App *app, i32 kind, iz cap)
{
    Region *r = reserve(app, cap);
    if (!r) {
        return 0;
    }
    Arena     a = newarena(r);
    Snapshot *s = alloc<Snapshot>(&a);
    s->app    = app;
    s->region = r;
    s->refs   = 1;
    s->kind   = kind;
    s->mem    = a;
    return s;
}

static Snapshot *retain(Snapshot *s)
{
    if (s) {
        __atomic_add_fetch(&s->refs, 1, __ATOMIC_RELAXED);
    }
    return s;
}

static void release(Snapshot *s)
{
    while (s && !__atomic_sub_fetch(&s->refs, 1, __ATOMIC_ACQ_REL)) {
        // The header is inside the region: read it all before freeing
        Snapshot *base = s->base;
        App      *app  = s->app;
        unreserve(app, s->region);
        s = base;
    }
}

// A blob to hand a job, copied into a snapshot of its own.
static Snapshot *newblob(App *app, Str data)
{
    Snapshot *s = newsnapshot(app, SNAP_BLOB, data.len + (1<<20));
    if (s) {
        s->blob = clone(&s->mem, data);
    }
    return s;
}


// Jobs and records

struct JobSpec {
    u64       id;
    i32       kind;
    i32       task;
    i64       n[JOB_NUMS];
    Str       s[JOB_STRS];  // copied into the queue, then the job's arena
    Snapshot *ref;          // retained for the job, released after it
    Fs       *fs;           // the library folder it may change, which
                            //   outlives the engine; copied by the job
    b32       dead;         // stopped before any worker claimed it
};

// What a job reports, built in its arena.
struct JobOut {
    Str       err;       // null on success; short, never a signed URL
    Str       data;      // result bytes
    Snapshot *snap;      // a snapshot it built, handed to the coordinator
    i64       n[JOB_NUMS];
    i32       status;
    b32       ok;
    b32       stopped;   // ended by stopjob or quit
};

// An outcome as the coordinator receives it. err and data are valid only
// until the next mailtake, so a handler copies what it keeps.
struct JobDone {
    u64    id;
    i32    kind;
    i32    task;
    JobOut out;
};

struct DoneHead {
    i32       kind;
    i32       task;
    i32       status;
    b32       ok;
    b32       stopped;
    i32       pad;
    i64       n[JOB_NUMS];
    Snapshot *snap;
    iz        errlen;
    iz        datalen;
};

// What a worker is doing, for progress displays: atomics only.
struct Slot {
    u64 job;    // running job id, 0 when idle
    i32 kind;
    i64 done;   // units of the job (bytes, files)
    i64 total;
    u64 fvolume;  // the file it writes into, once fileok
    u64 findex;
    b32 fileok;
};

struct Engine;
struct Pool;

struct Worker {
    Engine *e;
    Pool   *pool;
    Region *region;   // the job arena, reset per job
    Event   wake;     // work was queued, or quit
    Event   stop;     // the running job was stopped
    Cancel  cancel;   // the running job's request
    Slot    slot;
    u64     running;  // under the pool lock: the claimed job, 0 if none
    u64     stopid;   // atomic: the job a stop is meant for
    i32     stopwhy;  // atomic
    i32     index;
    b32     exited;   // coordinator's: its STOPPED arrived
};

struct Pool {
    JobSpec  queue[QUEUE_LEN];  // a ring, from head
    Lock     lock;
    u8      *bytes;             // JOB_BYTES per queue entry
    i32      head;
    i32      len;
    i32      nworkers;
    i32      stopped;           // coordinator's count of STOPPED records
    b32      quit;              // under lock
    Worker  *workers;
};

struct Task {
    Engine  *e;
    i32      id;
    i32      pending;   // jobs queued or running
    void   (*done)(Task *, JobDone *);
    b32      finished;
};

struct Engine {
    App     *app;
    Mailbox *mail;
    Pool     pools[POOL_COUNT];
    Task    *tasks[MAX_TASKS];
    u64      lastid;
    b32      threads;
    b32      quitting;
};

static JobOut runjob(Worker *w, Arena *a, JobSpec *job);  // jobs.cpp

static b32 jobstopped(Worker *w)
{
    return w->running && __atomic_load_n(&w->stopid, __ATOMIC_ACQUIRE)==w->running;
}

// Sleep up to ms, or less if the job is stopped. 1 if it was.
static b32 jobsleep(Worker *w, i32 ms)
{
    if (jobstopped(w)) {
        return 1;
    }
    return os_wait(&w->stop, ms) || jobstopped(w);
}

static void postdone(Worker *w, Arena a, JobSpec *job, JobOut *o)
{
    DoneHead h = {};
    h.kind    = job->kind;
    h.task    = job->task;
    h.status  = o->status;
    h.ok      = o->ok;
    h.stopped = o->stopped;
    h.snap    = o->snap;
    for (i32 i = 0; i < JOB_NUMS; i++) {
        h.n[i] = o->n[i];
    }
    Str err   = takehead(o->err, o->err.len<JOB_ERRMAX ? o->err.len : (iz)JOB_ERRMAX);
    h.errlen  = err.data ? err.len : -1;
    h.datalen = o->data.data ? o->data.len : -1;

    // Past the outcome's own strings, which a job may have left in a
    // without advancing it, so the copy below never overlaps them
    byte *ends[2] = {(byte *)err.data + err.len, (byte *)o->data.data + o->data.len};
    byte *top     = a.region ? a.region->base + a.region->committed : a.end;
    for (i32 i = 0; i < 2; i++) {
        uz e = (uz)ends[i];
        if (e>(uz)a.beg && e<=(uz)top) {
            a.beg = ends[i];  // the job may have grown the region since
            a.end = top;
        }
    }
    Buf b(&a, (iz)sizeof(h) + err.len + o->data.len);
    print(&b, Str{(u8 *)&h, (iz)sizeof(h)});
    print(&b, err);
    print(&b, o->data);
    Str rec = finish(&b);
    assert(rec.len <= mailmax(w->e->mail));  // else an outcome is lost
    mailpost(w->e->mail, MAIL_DONE, job->id, rec, 1);
}

enum : i32 {
    STEP_IDLE,  // nothing queued
    STEP_RAN,   // ran one job and posted its outcome
    STEP_EXIT,  // saw quit, posted STOPPED: never step it again
};

// Claim and run one job, or exit on quit.
static i32 workerstep(Worker *w)
{
    Pool  *p = w->pool;
    Arena  a = newarena(w->region);
    os_lock(&p->lock);
    for (; p->len && p->queue[p->head].dead; p->len--) {
        p->head = (p->head + 1) % QUEUE_LEN;
    }
    if (p->quit) {
        os_unlock(&p->lock);
        i32 index = (i32)(p - w->e->pools);
        mailpost(w->e->mail, MAIL_STOPPED, 0, Str{(u8 *)&index, 4}, 1);
        return STEP_EXIT;  // touching nothing after the post
    } else if (!p->len) {
        os_unlock(&p->lock);
        return STEP_IDLE;
    }

    JobSpec job = p->queue[p->head];
    for (i32 i = 0; i < JOB_STRS; i++) {
        job.s[i] = keep(&a, job.s[i]);  // the queue entry is reused next
    }
    p->head = (p->head + 1) % QUEUE_LEN;
    p->len--;
    // A stop meant for an earlier job ends here, under the same lock as
    // stopjob, so it can't land on this one
    os_lock(&w->cancel.lock);
    w->cancel.stop = 0;
    os_unlock(&w->cancel.lock);
    os_wait(&w->stop, 0);
    __atomic_store_n(&w->stopid, 0, __ATOMIC_RELEASE);
    w->running = job.id;
    __atomic_store_n(&w->slot.kind, job.kind, __ATOMIC_RELAXED);
    __atomic_store_n(&w->slot.done, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&w->slot.total, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&w->slot.fileok, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&w->slot.job, job.id, __ATOMIC_RELEASE);
    os_unlock(&p->lock);

    JobOut o = runjob(w, &a, &job);
    if (!o.ok && jobstopped(w)) {
        o.stopped = 1;
        o.err     = "stopped";
    }
    release(job.ref);

    os_lock(&p->lock);
    w->running = 0;
    __atomic_store_n(&w->slot.job, 0, __ATOMIC_RELEASE);
    os_unlock(&p->lock);
    postdone(w, a, &job, &o);
    return STEP_RAN;
}

static void workermain(void *arg)
{
    Worker *w = (Worker *)arg;
    for (;;) {
        switch (workerstep(w)) {
        case STEP_EXIT: return;
        case STEP_IDLE: os_wait(&w->wake, -1); break;
        }
    }
}

enum : iz {
    ENGINE_RESERVE = (iz)4<<20,  // the engine's own memory
};

// Address space for a worker's job arena: NET jobs need the least (a
// resolve carves 16 MiB), and i686 has 2 GiB for everything.
static iz workersize(i32 pool)
{
    if (sizeof(void *) == 8) {
        return (iz)1<<30;
    }
    switch (pool) {
    case POOL_NET:  return (iz)48<<20;
    case POOL_XFER: return (iz)40<<20;  // a chunk, a resolve, scratch
    case POOL_BULK: return (iz)48<<20;  // xbegin's 32 MiB, two read-ahead pieces
    case POOL_PROC: return (iz)16<<20;  // paths and a command line
    }
    return (iz)64<<20;
}

static void enginequit(Engine *e);

// An engine with counts[pool] workers per pool, on threads unless
// threads is clear (tests step them). Null if it can't be set up. It is
// never freed, as a worker returning from its last post may still touch
// it after enginequit returns, so make one per command.
static Engine *newengine(App *app, i32 *counts, b32 threads)
{
    Region *r = os_reserve(app->os, ENGINE_RESERVE);
    if (!r) {
        return 0;
    }
    Arena   perm = newarena(r);
    Engine *e    = alloc<Engine>(&perm);
    e->app     = app;
    e->threads = threads;
    e->mail    = newmailbox(&perm, 1<<20, 0, 0);
    b32 ok = e->mail != 0;
    for (i32 pi = 0; ok && pi < POOL_COUNT; pi++) {
        Pool *p = e->pools + pi;
        os_lockinit(&p->lock);
        p->bytes    = alloc<u8>(&perm, QUEUE_LEN*JOB_BYTES);
        p->nworkers = counts[pi];
        p->workers  = alloc<Worker>(&perm, counts[pi]);
        for (i32 i = 0; ok && i < counts[pi]; i++) {
            Worker *w = p->workers + i;
            w->e      = e;
            w->pool   = p;
            w->index  = i;
            w->region = reserve(app, workersize(pi));
            os_lockinit(&w->cancel.lock);
            ok = w->region && os_eventinit(&w->wake) && os_eventinit(&w->stop);
        }
    }
    if (!ok) {
        for (i32 pi = 0; pi < POOL_COUNT; pi++) {
            Pool *p = e->pools + pi;
            for (i32 i = 0; p->workers && i < p->nworkers; i++) {
                unreserve(app, p->workers[i].region);
            }
        }
        return 0;
    }

    if (threads) {
        b32 started = 1;
        for (i32 pi = 0; pi < POOL_COUNT; pi++) {
            Pool *p = e->pools + pi;
            for (i32 i = 0; i < p->nworkers; i++) {
                if (!os_thread(app->os, workermain, p->workers+i)) {
                    p->workers[i].exited = 1;  // never started
                    p->stopped++;
                    started = 0;
                }
            }
        }
        if (!started) {
            // A pool short of workers might never run a job
            enginequit(e);
            return 0;
        }
    }
    return e;
}

static i32 addtask(Engine *e, Task *t, void (*done)(Task *, JobDone *))
{
    for (i32 i = 0; i < MAX_TASKS; i++) {
        if (!e->tasks[i]) {
            e->tasks[i] = t;
            t->e    = e;
            t->id   = i;
            t->done = done;
            return 1;
        }
    }
    return 0;
}

static void endtask(Task *t)
{
    t->finished = 1;
    if (t->e->tasks[t->id] == t) {
        t->e->tasks[t->id] = 0;
    }
}

static void deliver(Engine *e, JobDone *d)
{
    Task *t = d->task>=0 && d->task<MAX_TASKS ? e->tasks[d->task] : 0;
    if (t) {
        t->pending--;
        t->done(t, d);
    }
}

// The coordinator settles a job stopped while queued, without the
// mailbox: release its input and report it stopped.
static void settlestopped(Engine *e, JobSpec *j)
{
    release(j->ref);
    JobDone d = {};
    d.id          = j->id;
    d.kind        = j->kind;
    d.task        = j->task;
    d.out.err     = "stopped";
    d.out.stopped = 1;
    for (i32 i = 0; i < JOB_NUMS; i++) {
        d.out.n[i] = j->n[i];  // inputs, for the tags and ids they hold
    }
    deliver(e, &d);
}

// Queue a job for a task, copying its strings. Returns its id, or 0 if
// the pool's queue is full or the engine is quitting: try again after
// an outcome arrives. The ref, if any, is retained for the job.
static u64 enqueue(Engine *e, Task *t, i32 pool, JobSpec spec)
{
    Pool *p     = e->pools + pool;
    iz    total = 0;
    for (i32 i = 0; i < JOB_STRS; i++) {
        total += spec.s[i].len;
    }
    assert(total <= JOB_BYTES);  // larger inputs go in a ref
    assert(p->nworkers > 0);

    os_lock(&p->lock);
    if (e->quitting || p->quit || p->len==QUEUE_LEN) {
        os_unlock(&p->lock);
        return 0;
    }
    i32 at  = (p->head + p->len) % QUEUE_LEN;
    assert(at>=0 && at<QUEUE_LEN);
    u8 *dst = p->bytes + (iz)at*JOB_BYTES;
    for (i32 i = 0; i < JOB_STRS; i++) {
        Str s = spec.s[i];
        copybytes(dst, s.data, s.len);
        spec.s[i].data = s.data ? dst : 0;
        dst += s.len;
    }
    spec.id   = ++e->lastid;
    spec.task = t->id;
    spec.dead = 0;
    retain(spec.ref);
    p->queue[at] = spec;
    p->len++;
    os_unlock(&p->lock);

    t->pending++;
    for (i32 i = 0; i < p->nworkers; i++) {
        os_signal(&p->workers[i].wake);
    }
    return spec.id;
}

// Whether enqueue on this pool would fail now: its queue is full, or the
// engine is quitting. Only workers take from a queue, so a pool seen
// with room keeps it until its caller enqueues.
static b32 poolfull(Engine *e, i32 pool)
{
    Pool *p = e->pools + pool;
    os_lock(&p->lock);
    b32 r = p->quit || p->len==QUEUE_LEN;
    os_unlock(&p->lock);
    return r;
}

// Stop a job: one still queued never runs, and is settled at once; a
// running one has its request cancelled and its sleep cut short, and
// reports "stopped" if that ended it. Returns 0 if no such job is queued
// or running (it finished, and its outcome is on its way).
static b32 stopjob(Engine *e, u64 id, i32 why)
{
    for (i32 pi = 0; pi < POOL_COUNT; pi++) {
        Pool *p = e->pools + pi;
        os_lock(&p->lock);
        for (i32 k = 0; k < p->len; k++) {
            JobSpec *j = p->queue + (p->head+k)%QUEUE_LEN;
            if (j->id==id && !j->dead) {
                j->dead = 1;
                JobSpec copy = *j;
                os_unlock(&p->lock);
                settlestopped(e, &copy);
                return 1;
            }
        }
        for (i32 i = 0; i < p->nworkers; i++) {
            Worker *w = p->workers + i;
            if (w->running == id) {
                __atomic_store_n(&w->stopwhy, why, __ATOMIC_RELAXED);
                __atomic_store_n(&w->stopid, id, __ATOMIC_RELEASE);
                os_cancel(e->app->os, &w->cancel);
                os_signal(&w->stop);
                os_unlock(&p->lock);
                return 1;
            }
        }
        os_unlock(&p->lock);
    }
    return 0;
}

// Progress of a running job of these pools, from its worker's Slot, or
// not ok if no worker runs it now.
struct Progress {
    i64    done;
    i64    total;
    FileId file;  // the file it writes into, if file.ok
    b32    ok;
};

static Progress slotof(Engine *e, i32 pool, u64 job)
{
    Progress r = {};
    Pool    *p = e->pools + pool;
    for (i32 i = 0; job && i < p->nworkers; i++) {
        Slot *s = &p->workers[i].slot;
        if (__atomic_load_n(&s->job, __ATOMIC_ACQUIRE) != job) {
            continue;
        }
        r.done  = __atomic_load_n(&s->done, __ATOMIC_RELAXED);
        r.total = __atomic_load_n(&s->total, __ATOMIC_RELAXED);
        if (__atomic_load_n(&s->fileok, __ATOMIC_ACQUIRE)) {
            r.file.volume = __atomic_load_n(&s->fvolume, __ATOMIC_RELAXED);
            r.file.index  = __atomic_load_n(&s->findex, __ATOMIC_RELAXED);
            r.file.ok     = 1;
        }
        // Still that job's numbers only if it still runs it
        r.ok    = __atomic_load_n(&s->job, __ATOMIC_ACQUIRE) == job;
        r.file.ok &= r.ok;
        break;
    }
    return r;
}

static void handlemail(Engine *e, Mail *m)
{
    for (Record r = mailnext(m); r.ok; r = mailnext(m)) {
        if (r.type == MAIL_STOPPED) {
            i32 pi = 0;
            copybytes(&pi, r.data.data, 4);
            e->pools[pi].stopped++;
            continue;
        }
        assert(r.type == MAIL_DONE);
        DoneHead h = {};
        copybytes(&h, r.data.data, (iz)sizeof(h));
        u8     *p = r.data.data + sizeof(h);
        JobDone d = {};
        d.id         = r.id;
        d.kind       = h.kind;
        d.task       = h.task;
        d.out.status = h.status;
        d.out.ok     = h.ok;
        d.out.stopped= h.stopped;
        d.out.snap   = h.snap;
        for (i32 i = 0; i < JOB_NUMS; i++) {
            d.out.n[i] = h.n[i];
        }
        if (h.errlen >= 0) {
            d.out.err = {p, h.errlen};
            p += h.errlen;
        }
        if (h.datalen >= 0) {
            d.out.data = {p, h.datalen};
        }
        if (!e->tasks[d.task]) {
            release(d.out.snap);  // nobody left to take it
        }
        deliver(e, &d);
    }
}

// Without threads: run one queued job on some worker, or let a quitting
// worker exit. Returns 0 if no worker had anything to do.
static b32 stepany(Engine *e)
{
    for (i32 pi = 0; pi < POOL_COUNT; pi++) {
        Pool *p = e->pools + pi;
        for (i32 i = 0; i < p->nworkers; i++) {
            Worker *w = p->workers + i;
            i32 step = w->exited ? STEP_IDLE : workerstep(w);
            w->exited |= step == STEP_EXIT;
            if (step != STEP_IDLE) {
                return 1;
            }
        }
    }
    return 0;
}

// Handle whatever arrived, first waiting up to ms for it (with threads)
// or running one job (without). Returns 0 if nothing happened at all.
static b32 enginepump(Engine *e, i32 ms)
{
    b32 any = 0;
    if (!e->threads) {
        any = stepany(e);
    } else if (ms) {
        any = mailwait(e->mail, ms);
    }
    Mail m = mailtake(e->mail);
    any |= m.len > 0;
    handlemail(e, &m);
    return any;
}

// Run the engine until the task finishes.
static void runtask(Engine *e, Task *t)
{
    while (!t->finished) {
        b32 any = enginepump(e, 100);
        assert(any || e->threads);  // else it waits on nothing
    }
}

// Stop everything and wait until every worker has exited: queued jobs
// never run, running ones are stopped, and every outcome is delivered
// (snapshots in them released by their tasks). Then free the workers'
// memory. The engine can't be used again.
static void enginequit(Engine *e)
{
    // Every pool refuses before any handler runs, and the stopped jobs
    // are settled from their queue entries, which nothing reuses after
    // quit, so no handler can queue more or overwrite them
    e->quitting = 1;
    u8  settle[POOL_COUNT][QUEUE_LEN] = {};
    i32 from[POOL_COUNT] = {};
    for (i32 pi = 0; pi < POOL_COUNT; pi++) {
        Pool *p = e->pools + pi;
        os_lock(&p->lock);
        p->quit  = 1;
        from[pi] = p->head;
        for (i32 k = 0; k < p->len; k++) {
            i32      at = (p->head+k) % QUEUE_LEN;
            JobSpec *j  = p->queue + at;
            if (!j->dead) {
                j->dead = 1;
                settle[pi][at] = 1;
            }
        }
        for (i32 i = 0; i < p->nworkers; i++) {
            Worker *w = p->workers + i;
            if (w->running) {
                __atomic_store_n(&w->stopwhy, STOP_QUIT, __ATOMIC_RELAXED);
                __atomic_store_n(&w->stopid, w->running, __ATOMIC_RELEASE);
                os_cancel(e->app->os, &w->cancel);
                os_signal(&w->stop);
            }
            os_signal(&w->wake);
        }
        os_unlock(&p->lock);
    }
    for (i32 pi = 0; pi < POOL_COUNT; pi++) {
        for (i32 k = 0; k < QUEUE_LEN; k++) {
            i32 at = (from[pi] + k) % QUEUE_LEN;  // in queue order
            if (settle[pi][at]) {
                settlestopped(e, e->pools[pi].queue+at);
            }
        }
    }

    for (;;) {
        b32 done = 1;
        for (i32 pi = 0; pi < POOL_COUNT; pi++) {
            done &= e->pools[pi].stopped == e->pools[pi].nworkers;
        }
        if (done) {
            break;
        }
        if (!e->threads) {
            // Each exits on its next step
            for (i32 pi = 0; pi < POOL_COUNT; pi++) {
                Pool *p = e->pools + pi;
                for (i32 i = 0; i < p->nworkers; i++) {
                    if (!p->workers[i].exited) {
                        p->workers[i].exited = workerstep(p->workers+i) == STEP_EXIT;
                    }
                }
            }
        } else {
            mailwait(e->mail, 50);
        }
        Mail m = mailtake(e->mail);
        handlemail(e, &m);
    }

    for (i32 pi = 0; pi < POOL_COUNT; pi++) {
        Pool *p = e->pools + pi;
        for (i32 i = 0; i < p->nworkers; i++) {
            unreserve(e->app, p->workers[i].region);
            p->workers[i].region = 0;
        }
    }
}


// One job at a time, for commands that just wait for each result.

struct OneTask {
    Task   t;
    Arena *perm;
    JobOut out;
    b32    got;
};

static void onedone(Task *t, JobDone *d)
{
    OneTask *o = (OneTask *)t;
    o->out      = d->out;
    o->out.err  = keep(o->perm, d->out.err);
    o->out.data = keep(o->perm, d->out.data);
    o->got      = 1;
}

// Run one job to its end and return its outcome, any strings in perm.
static JobOut runone(Engine *e, Arena *perm, i32 pool, JobSpec spec)
{
    OneTask o = {};
    o.perm = perm;
    if (!addtask(e, &o.t, onedone)) {
        JobOut r = {};
        r.err = "too many tasks";
        return r;
    }
    while (!enqueue(e, &o.t, pool, spec)) {
        enginepump(e, 100);
    }
    while (!o.got) {
        b32 any = enginepump(e, 100);
        assert(any || e->threads);
    }
    endtask(&o.t);
    return o.out;
}
