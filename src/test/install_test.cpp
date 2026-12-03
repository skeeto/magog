// Installing: JOB_INSTALL against the fake platform's programs.

struct IjTask {
    Task t;
    i32  n;
    i32  status;
    i64  code;
    b32  stopped;
    Str  err;
    Arena *perm;
};

static void ijdone(Task *t, JobDone *d)
{
    IjTask *y = (IjTask *)t;
    y->n++;
    y->status  = d->out.status;
    y->code    = d->out.n[0];
    y->stopped = d->out.stopped;
    y->err     = keep(y->perm, d->out.err);
}

// Stops a job, as quitting does, at the given sleep.
struct IjHook {
    Engine *e;
    u64     job;
    i32     sleeps;
    i32     stopat;
    i32     spawned;
};

static void ijhook(Os *os, i32 event, iz)
{
    IjHook *h = (IjHook *)os->hookctx;
    if (event == HOOK_SPAWN) {
        h->spawned++;
    } else if (event==HOOK_SLEEP && ++h->sleeps==h->stopat) {
        stopjob(h->e, h->job, STOP_QUIT);
    }
}

static JobSpec ijspec()
{
    JobSpec s = {};
    s.kind = JOB_INSTALL;
    s.s[0] = "F:/gog/x/setup_x.exe";
    s.s[1] = "/SILENT /DIR=\"C:\\GOG Games\\X\"";
    s.s[2] = "/tmp";
    s.s[3] = "C:/GOG Games/X";
    return s;
}

static void test_installjob(Test *t)
{
    Arena a   = t->perm;
    App  *app = newapp(&a);
    Os   *os  = app->os;
    i32   counts[POOL_COUNT] = {};
    counts[POOL_PROC] = 1;
    Engine *e = newengine(app, counts, 0);

    // Waits until the program and all it started are done, then the
    // first one's exit code, a crash's included
    os->spawncode[0]  = -1073740771;  // 0xC000041D
    os->spawnpolls[0] = 3;
    i64    then = os->now;
    JobOut o    = runone(e, &a, POOL_PROC, ijspec());
    expect(t, "installjob.exited", istr(&a, o.status==OUT_EXITED && o.ok), "1");
    expect(t, "installjob.code", istr(&a, o.n[0]), "-1073740771");
    expect(t, "installjob.waited", istr(&a, os->now-then), istr(&a, 3*INSTALL_POLL));
    expect(t, "installjob.spawned", vspawns(os),
        "F:/gog/x/setup_x.exe|/SILENT /DIR=\"C:\\GOG Games\\X\"|/tmp|C:/GOG Games/X\n");
    expect(t, "installjob.freed", istr(&a, os->procs), "0");

    // One that won't start
    os->nospawn = 1;
    o = runone(e, &a, POOL_PROC, ijspec());
    expect(t, "installjob.failed", istr(&a, o.status==OUT_FAILED && o.err.len>0), "1");
    os->nospawn = 0;

    // Quitting stops the watching, never the program
    os->spawnpolls[2] = 100;
    IjTask y = {};
    y.perm = &a;
    addtask(e, &y.t, ijdone);
    IjHook h = {};
    h.e      = e;
    h.stopat = 2;
    h.job    = enqueue(e, &y.t, POOL_PROC, ijspec());
    os->hook    = ijhook;
    os->hookctx = &h;
    while (enginepump(e, 0)) {}
    os->hook = 0;
    expect(t, "installjob.detached", istr(&a, y.n==1 && y.status==OUT_DETACHED), "1");
    expect(t, "installjob.detached ran", istr(&a, h.spawned), "1");
    expect(t, "installjob.detached freed", istr(&a, os->procs), "0");
    endtask(&y.t);

    enginequit(e);
    expect(t, "installjob.regions", istr(&a, app->regions), "0");
}
