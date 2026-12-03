// magog selftest DIR: the platform's primitives against the real file
// system, in a fresh folder inside DIR, which must be in the temporary
// folder. Each check prints a line; everything made is removed after.
// The one place outside safefs.cpp that calls the mutating primitives
// directly, since they are what it tests.
// This is free and unencumbered software released into the public domain.

struct Selftest {
    App   *app;
    Os    *os;
    Str    work;    // the fresh folder
    Arena  names;   // stpath results, apart from the scratch arenas
    i32    run;
    i32    failed;
};

static void check(Selftest *s, Str name, b32 ok)
{
    s->run++;
    s->failed += !ok;
    print(s->app->out, ok ? Str("ok    ") : Str("FAIL  "));
    print(s->app->out, name);
    putbyte(s->app->out, '\n');
    flush(s->app->out);
}

// A path in the work folder, from its own arena, so that it never overlaps
// the scratch arena passed by value beside it.
static Str stpath(Selftest *s, Str rel)
{
    return concat(&s->names, concat(&s->names, s->work, "/"), rel);
}

static Str stread(Selftest *s, Arena *a, Str rel)
{
    Str r = os_read(s->os, a, stpath(s, rel), 1<<20);
    return r.data ? r : Str{"(missing)"};
}

// Create a file with these contents. Its identity, or none on failure.
static FileId stcreate(Selftest *s, Arena a, Str rel, Str data)
{
    iz f = os_fopen(s->os, a, stpath(s, rel), FOPEN_CREATE);
    if (f == -1) {
        return {};
    }
    b32    ok = os_fwrite(s->os, f, data, 0);
    FileId id = os_ffileid(s->os, f);
    os_fclose(s->os, f);
    id.ok &= ok;
    return id;
}

struct StMail {
    Mailbox *m;
    i32     *done;  // atomic: producers finished
    i32      id;
    i32      count;
};

static void stproducer(void *arg)
{
    StMail *p    = (StMail *)arg;
    i32    *done = p->done;
    for (i32 i = 0; i < p->count; i++) {
        u8 rec[8];
        copybytes(rec, &i, 4);
        copybytes(rec+4, &p->id, 4);
        mailpost(p->m, 1, (u64)p->id, {rec, 8}, 1);
    }
    __atomic_fetch_add(done, 1, __ATOMIC_RELEASE);  // its last touch
}

static void stfiles(Selftest *s, Arena a)
{
    Os    *os   = s->os;
    FileId none = {};

    check(s, "mkdir", os_mkdir(os, a, stpath(s, "d")));
    check(s, "mkdir refuses an existing folder", !os_mkdir(os, a, stpath(s, "d")));
    check(s, "mkdir refuses it in another case", !os_mkdir(os, a, stpath(s, "D")));
    check(s, "mkdir one level only", !os_mkdir(os, a, stpath(s, "x/y")));

    FileId ida = stcreate(s, a, "a", "alpha");
    check(s, "create", ida.ok && stread(s, &a, "a")=="alpha");
    check(s, "create refuses an existing file", !stcreate(s, a, "a", "x").ok);
    check(s, "create refuses it in another case", !stcreate(s, a, "A", "x").ok);
    check(s, "create left it alone", stread(s, &a, "a") == "alpha");

    iz f = os_fopen(os, a, stpath(s, "a"), FOPEN_UPDATE);
    check(s, "update", f != -1);
    if (f != -1) {
        u8 buf[16] = {};
        check(s, "update writes at an offset", os_fwrite(os, f, "!", 5));
        check(s, "update reads at an offset", os_fread(os, f, buf, 16, 2)==4 &&
              Str{buf, 4}==Str("pha!"));
        iz g = os_fopen(os, a, stpath(s, "a"), FOPEN_UPDATE);
        check(s, "update denies a second writer", g == -1);
        os_fclose(os, g);
        check(s, "update shares with readers", os_read(os, &a, stpath(s, "a"), 99).len == 6);
        check(s, "set size", os_fsetsize(os, f, 3) && os_ffileid(os, f).size==3);
        os_fwrite(os, f, "pha", 2);
        os_fclose(os, f);
    }
    check(s, "update kept the identity", sameid(os_fileid(os, a, stpath(s, "a")), ida));
    check(s, "update result", stread(s, &a, "a") == "alpha");
    check(s, "update refuses a folder", os_fopen(os, a, stpath(s, "d"), FOPEN_UPDATE) == -1);

    FileId idb = stcreate(s, a, "b", "beta");
    Str    pa  = stpath(s, "a");
    check(s, "move refuses to replace", !os_move(os, a, pa, stpath(s, "b"), none));
    check(s, "move refuses to replace in another case", !os_move(os, a, pa, stpath(s, "B"), none));
    check(s, "move left both alone", stread(s, &a, "a")=="alpha" && stread(s, &a, "b")=="beta");
    check(s, "move refuses another file", !os_move(os, a, pa, stpath(s, "c"), idb));
    check(s, "move", os_move(os, a, pa, stpath(s, "c"), ida));
    check(s, "move kept the identity", sameid(os_fileid(os, a, stpath(s, "c")), ida));
    check(s, "move changes only case", os_move(os, a, stpath(s, "c"), stpath(s, "C"), ida));
    b32 cased = 0;
    for (Dirent *e = os_list(os, &a, s->work); e; e = e->next) {
        cased |= e->name == "C";
    }
    check(s, "move made the new case", cased);
    check(s, "move into a folder", os_move(os, a, stpath(s, "C"), stpath(s, "d/a"), ida));
    check(s, "move refuses a folder", !os_move(os, a, stpath(s, "d"), stpath(s, "e"), none));
    check(s, "move back", os_move(os, a, stpath(s, "d/a"), pa, ida));

    check(s, "hard link", os_hardlink(os, a, pa, stpath(s, "d/a")));
    FileId l1 = os_fileid(os, a, pa);
    FileId l2 = os_fileid(os, a, stpath(s, "d/a"));
    check(s, "hard link shares the file", sameid(l1, l2) && l1.links==2 && l2.links==2);
    check(s, "hard link refuses to replace", !os_hardlink(os, a, stpath(s, "b"), stpath(s, "d/a")));
    check(s, "remove refuses another file", !os_remove(os, a, stpath(s, "d/a"), idb));
    check(s, "remove", os_remove(os, a, stpath(s, "d/a"), ida));
    check(s, "remove left the other link", os_fileid(os, a, pa).links == 1);
    check(s, "remove refuses a folder", !os_remove(os, a, stpath(s, "d"), none));
    check(s, "rmdir refuses a file", !os_rmdir(os, a, pa));

    // Links: a junction is seen, and nothing goes through it
    Str j = stpath(s, "j");
    check(s, "junction", os_mkjunction(os, a, j, stpath(s, "d")));
    check(s, "junction is a link", os_haslink(os, a, concat(&s->names, j, "/x"), s->work.len) &&
          os_fileid(os, a, j).reparse);
    check(s, "plain folder is no link", !os_haslink(os, a, stpath(s, "d/x"), s->work.len));
    // With the guard on, it refuses these first: only a build without it
    // shows the primitives refusing on their own
#if MAGOG_DEVGUARD
    Str by = " (by the guard)";
#else
    Str by = " (by the primitive)";
#endif
    check(s, concat(&a, "rmdir refuses a junction", by), !os_rmdir(os, a, j));
    check(s, concat(&a, "remove refuses a junction", by), !os_remove(os, a, j, none));
    check(s, concat(&a, "move refuses a junction", by),
          !os_move(os, a, j, stpath(s, "j2"), none) && os_fileid(os, a, j).reparse);
#if MAGOG_DEVGUARD
    check(s, "guard refuses a path through a junction", !os_mkdir(os, a, concat(&s->names, j, "/x")) &&
          !os_stat(os, a, stpath(s, "d/x")).exists);
#endif
    check(s, "junction removed", os_rmjunction(os, a, j) && !os_stat(os, a, j).exists);

    // Past MAX_PATH
    Str deep = s->work;
    Slice<Str> made = {};
    while (deep.len < 300) {
        deep = concat(&a, deep, "/0123456789012345678901234567890123456789");
        if (!os_mkdir(os, a, deep)) break;
        made = push(&a, made, deep);
    }
    Str   lf  = concat(&a, deep, "/f.bin");
    iz    h   = deep.len>=300 ? os_fopen(os, a, lf, FOPEN_CREATE) : -1;
    b32   ok  = h != -1;
    FileId lid = {};
    if (ok) {
        ok &= os_fwrite(os, h, "long", 0);
        lid = os_ffileid(os, h);
        os_fclose(os, h);
    }
    check(s, "long path", ok && os_read(os, &a, lf, 9)=="long" &&
          os_stat(os, a, lf).size==4 && os_list(os, &a, deep));
    ok = os_remove(os, a, lf, lid);
    for (iz i = made.len-1; i >= 0; i--) {
        ok &= os_rmdir(os, a, made[i]);
    }
    check(s, "long path removed", ok);

    // Sparse files
    iz sp = os_fopen(os, a, stpath(s, "sparse"), FOPEN_CREATE);
    ok = sp!=-1 && os_fsparse(os, sp) && os_fsetsize(os, sp, (i64)1<<30);
    FileId sid = sp!=-1 ? os_ffileid(os, sp) : FileId{};
    os_fclose(os, sp);
    b32 listed = 0;
    for (Dirent *e = os_list(os, &a, s->work); e; e = e->next) {
        listed |= e->name=="sparse" && e->sparse && e->size==(i64)1<<30;
    }
    check(s, "sparse file", ok && sid.sparse && listed);
    check(s, "sparse file removed", os_remove(os, a, stpath(s, "sparse"), sid));

    // Unbuffered reads: aligned buffer, offset and length
    {
        Arena t   = a;
        Str   pat = {allocbytes(&t, 8192), 8192};
        for (iz i = 0; i < pat.len; i++) pat[i] = (u8)(i*7 + i/4096);
        FileId uid = stcreate(s, t, "u", pat);
        u8 *buf = allocbytes(&t, 3*4096);
        buf += -(uz)buf & 4095;
        iz  u   = os_fopen(os, t, stpath(s, "u"), FOPEN_UNBUFFERED);
        iz  got = u!=-1 ? os_fread(os, u, buf, 8192, 4096) : -1;
        check(s, "unbuffered read", got==4096 && Str{buf, 4096}==cuthead(pat, 4096));
        os_fclose(os, u);
        os_remove(os, t, stpath(s, "u"), uid);
    }

    // Logs and locks
    iz log = os_logopen(os, a, stpath(s, "log"));
    ok = log!=-1 && os_logwrite(os, log, "one\n") && os_logwrite(os, log, "two\n") &&
         os_logsync(os, log);
    os_fclose(os, log);
    log = os_logopen(os, a, stpath(s, "log"));
    ok &= log!=-1 && os_logwrite(os, log, "three\n");
    os_fclose(os, log);
    check(s, "log appends", ok && stread(s, &a, "log")=="one\ntwo\nthree\n");
    os_remove(os, a, stpath(s, "log"), none);

    iz l = os_lockfile(os, a, stpath(s, "lock"));
    check(s, "lock", l != -1);
    check(s, "lock is exclusive", os_lockfile(os, a, stpath(s, "lock")) == -1);
    os_fclose(os, l);
    l = os_lockfile(os, a, stpath(s, "lock"));
    check(s, "lock again once released", l != -1);
    os_fclose(os, l);
    os_remove(os, a, stpath(s, "lock"), none);

    os_remove(os, a, pa, ida);
    os_remove(os, a, stpath(s, "b"), idb);
    os_rmdir(os, a, stpath(s, "d"));
}

static void stsize(Out *o, Str name, i64 n)
{
    print(o, name);
    if (n < 0) {
        print(o, "unknown");
    } else {
        printsize(o, n);
    }
}

// A bin with no size limit (a Trash folder), never putting anything in
// it: os_trash refuses a file that isn't want's, and a held one, and
// leaves both where they were.
static void sttrashkeep(Selftest *s, Arena a)
{
    Os    *os    = s->os;
    Str    p     = stpath(s, "kept");
    FileId id    = stcreate(s, a, "kept", "kept");
    FileId other = id;
    other.index++;
    i32 r = id.ok ? os_trash(os, a, p, other, 0) : -1;
    check(s, "trash refuses another file", r==TRASH_NOTFILE && sameid(os_fileid(os, a, p), id));
    iz h = id.ok ? os_fopen(os, a, p, FOPEN_HOLD) : -1;
    r = h!=-1 ? os_trash(os, a, p, id, 0) : -1;
    check(s, "trash refuses a held file", h!=-1 && r!=TRASH_OK && sameid(os_fileid(os, a, p), id));
    if (h != -1) {
        os_fclose(os, h);
    }
    check(s, "kept file removed", os_remove(os, a, p, id));
}

// The Recycle Bin, never putting anything in it: a path too long for
// the shell, and a file too big for the bin, refused first by the size
// check, then reporting whether the shell's progress sink alone would
// refuse it (Windows 11's doesn't). The file is held (FOPEN_HOLD)
// meanwhile, denying deletion, so the shell can neither recycle nor
// delete it whatever the sink decides.
static void sttrash(Selftest *s, Arena a)
{
    Os  *os  = s->os;
    Out *out = s->app->out;
    static Str names[] = {
        "TRASH_OK", "TRASH_NOTFILE", "TRASH_TOOLONG", "TRASH_TOOBIG",
        "TRASH_NUKE", "TRASH_NOBIN", "TRASH_NUKED", "TRASH_FAIL",
    };

    Str    hp  = stpath(s, "held");
    FileId hid = stcreate(s, a, "held", "held");
    iz     h   = os_fopen(os, a, hp, FOPEN_HOLD);
    check(s, "hold", hid.ok && h!=-1);
    iz u = os_fopen(os, a, hp, FOPEN_UPDATE);
    check(s, "hold denies a writer", u == -1);
    os_fclose(os, u);
    check(s, "hold denies a removal", !os_remove(os, a, hp, hid));
    check(s, "hold denies a move", !os_move(os, a, hp, stpath(s, "held2"), hid) &&
          sameid(os_fileid(os, a, hp), hid));
    check(s, "hold shares with readers", stread(s, &a, "held") == "held");
    os_fclose(os, h);
    check(s, "hold released", os_remove(os, a, hp, hid));

    TrashInfo t = os_trashinfo(os, a, s->work);
    check(s, "trash info", t.ok);
    stsize(out, "info  " MAGOG_BIN ": capacity ", t.capacity);
    stsize(out, ", used ", t.used);
    print(out, " in ");
    if (t.items < 0) {
        print(out, "unknown");
    } else {
        print(out, t.items);
    }
    stsize(out, " items, volume ", t.volsize);
    print(out, t.nolimit ? Str(", no size limit") : Str(""));
    print(out, t.nuke ? Str(", deletes at once\n") : Str("\n"));
    flush(out);
    if (!t.ok || t.nuke || t.volsize<0 || (!t.nolimit && t.capacity<0)) {
        print(out, "skip  the trash checks: no " MAGOG_BIN " with a known size here\n");
        return;
    } else if (t.nolimit) {
        sttrashkeep(s, a);
        return;
    }

    // Past MAX_PATH, refused before the shell sees it
    Str        deep = s->work;
    Slice<Str> made = {};
    while (deep.len < 300) {
        deep = concat(&a, deep, "/0123456789012345678901234567890123456789");
        if (!os_mkdir(os, a, deep)) break;
        made = push(&a, made, deep);
    }
    Str    lp  = concat(&a, deep, "/f.bin");
    FileId lid = deep.len>=300 ? stcreate(s, a, cuthead(lp, s->work.len+1), "long") : FileId{};
    i32    r   = lid.ok ? os_trash(os, a, lp, lid, 0) : -1;
    check(s, "trash refuses a long path", r==TRASH_TOOLONG && sameid(os_fileid(os, a, lp), lid));
    b32 ok = os_remove(os, a, lp, lid);
    for (iz i = made.len-1; i >= 0; i--) {
        ok &= os_rmdir(os, a, made[i]);
    }
    check(s, "long path removed", ok);

    // Sparse, and larger than the volume, so larger than any bin on it
    i64    size = t.volsize + ((i64)1<<30);
    Str    bp   = stpath(s, "big");
    iz     f    = os_fopen(os, a, bp, FOPEN_CREATE);
    FileId bid  = {};
    ok = f!=-1 && os_fsparse(os, f) && os_fsetsize(os, f, size);
    if (f != -1) {
        bid = os_ffileid(os, f);
        os_fclose(os, f);
    }
    check(s, "a sparse file larger than the volume", ok && bid.size==size);
    if (ok) {
        r = os_trash(os, a, bp, bid, 0);
        check(s, "trash refuses a file too big for the bin",
              r==TRASH_TOOBIG && sameid(os_fileid(os, a, bp), bid));

        h = os_fopen(os, a, bp, FOPEN_HOLD);
        check(s, "hold the big file", h != -1);
        if (h != -1) {
            // Windows 11 doesn't flag a too-big file before deleting it,
            // so magog relies on the size check above: this only reports
            r = os_trash(os, a, bp, bid, TRASHF_SINKONLY);
            b32 intact = sameid(os_fileid(os, a, bp), bid);
            check(s, "the held file survives the shell", intact);
            print(out, r==TRASH_TOOBIG
                       ? Str("info  the shell's sink refuses a file too big for the bin\n")
                       : Str("info  the shell's sink can't tell a file too big for the bin: "
                             "only the size check stops it\n"));
            if (r!=TRASH_TOOBIG && r!=TRASH_FAIL) {
                print(out, "FAIL  !!! os_trash said ");
                print(out, r>=0 && r<countof(names) ? names[r] : Str("(no code)"));
                print(out, "\n");
                s->failed++;
            }
            flush(out);
            os_fclose(os, h);
        }
    }
    if (f != -1) {
        check(s, "big file removed", os_remove(os, a, bp, bid));
    }
}

// exe is this program, a file outside both folders that exists: were
// the guard to fail, a link to it in the work folder would be harmless,
// and Windows keeps a running program from being changed or removed.
static void stguard(Selftest *s, Arena a, Str exe)
{
#if MAGOG_DEVGUARD
    Os    *os   = s->os;
    FileId none = {};
    // Next to the temporary and data folders, so outside both, in
    // folders that exist: only the guard can refuse these
    Str outside[] = {
        concat(&a, os_tempdir(os, &a), "/../magog-guard-test"),
        concat(&a, s->app->datadir, "/../magog-guard-test"),
    };
    FileId mine = stcreate(s, a, "g", "guard");
    Str    g    = stpath(s, "g");
    for (iz i = 0; i < countof(outside); i++) {
        Str p = outside[i];
        b32 refused = !os_mkdir(os, a, p) &&
                      os_fopen(os, a, p, FOPEN_CREATE)==-1 &&
                      os_logopen(os, a, p)==-1 &&
                      os_lockfile(os, a, p)==-1 &&
                      !os_write(os, a, p, "x") &&
                      !os_mkdirs(os, a, p) &&
                      !os_move(os, a, g, p, mine) &&
                      !os_hardlink(os, a, g, p);
        check(s, concat(&a, "guard refuses ", p), refused && !os_stat(os, a, p).exists);
    }
    check(s, "guard kept the file it refused to move", sameid(os_fileid(os, a, g), mine));

    // The program stands in for a file outside, unless it isn't: then the
    // guard would rightly let these through, on the exe itself
    Str tmp = os_tempdir(os, &a);
    Str dat = s->app->datadir;
    if (!absolute(exe) || belowdir(exe, tmp) || belowdir(exe, dat)) {
        print(s->app->out, "skip  the checks on the program itself, which is inside an allowed folder, or unknown\n");
        os_remove(os, a, g, mine);
        return;
    }
    Str link = stpath(s, "exe");
    check(s, "guard refuses a link from outside",
          !os_hardlink(os, a, exe, link) && !os_stat(os, a, link).exists);
    check(s, "guard refuses changing a file outside",
          os_fopen(os, a, exe, FOPEN_UPDATE)==-1 &&
          !os_remove(os, a, exe, none) &&
          !os_move(os, a, exe, stpath(s, "moved"), none) &&
          os_stat(os, a, exe).exists);
    check(s, "guard refuses removing a folder outside",
          !os_rmdir(os, a, concat(&s->names, os_tempdir(os, &s->names), "/..")));
    os_remove(os, a, link, none);  // only if the check failed
    os_remove(os, a, g, mine);
#else
    (void)exe;
    print(s->app->out, "skip  the development guard is off in this build\n");
#endif
}

// Waits up to ms for a spawned program, polling as JOB_INSTALL does.
static b32 stwait(Os *os, Proc *p, i32 ms)
{
    for (i32 t = 0; t < ms; t += 50) {
        if (os_procpoll(os, p)) {
            return 1;
        }
        os_sleep(os, 50);
    }
    return 0;
}

// Programs in a job: exit codes, a child outliving its parent, what
// runs from a folder, and the guard on what a program may change.
static void stproc(Selftest *s, Arena a, Str exe)
{
    if (!MAGOG_INSTALLS) {
        print(s->app->out, "skip  programs in a job, which are Windows'\n");
        return;
    }
    Os  *os  = s->os;
    Str  tmp = os_tempdir(os, &a);
    Str  cmd = os_getenv(os, &a, "ComSpec");
    Proc p   = {};
    if (cmd.len) {
        p = os_spawn(os, a, cmd, "/d /c exit 0", tmp, s->work);
        check(s, "spawn runs a program", p.ok && stwait(os, &p, 10000) && !p.code);
        os_procfree(os, &p);
    }
    p = os_spawn(os, a, exe, "magog-no-such-command", tmp, s->work);
    check(s, "spawn gets its exit code", p.ok && stwait(os, &p, 10000) && p.code!=0);
    os_procfree(os, &p);

    // The shell exits at once with 3, its child two seconds later: the
    // job is done only then. Windows' ping, not one on the PATH.
    if (cmd.len) {
        Str args = "/d /c \"start \"\" /b %SystemRoot%\\System32\\PING.EXE"
                   " -n 3 127.0.0.1 >nul & exit 3\"";
        i64 t0   = os_ticks(os);
        p = os_spawn(os, a, cmd, args, tmp, s->work);
        b32 done = p.ok && stwait(os, &p, 20000);
        i64 dt   = os_ticks(os) - t0;
        check(s, "spawn waits for what the program started", done && p.code==3 && dt>=1000000);
        os_procfree(os, &p);
    } else {
        print(s->app->out, "skip  programs in a job: no ComSpec\n");
    }

    Str dir = exe;
    for (iz i = dir.len; i > 0; i--) {
        if (dir[i-1]=='/' || dir[i-1]=='\\') {
            dir = takehead(dir, i-1);
            break;
        }
    }
    ProcList pl    = os_procsunder(os, &a, dir);
    b32      found = 0;
    for (iz i = 0; i < pl.paths.len; i++) {
        found |= equalfold(pl.paths[i], slashes(clone(&a, exe)));
    }
    check(s, "procsunder finds this program", pl.ok && found);
    pl = os_procsunder(os, &a, s->work);
    check(s, "procsunder finds none in an empty folder", pl.ok && !pl.paths.len);

#if MAGOG_DEVGUARD
    // Never really started: the shell would only print its version
    Str outside[] = {
        concat(&a, tmp, "/../magog-guard-test"),
        s->app->datadir,
    };
    for (iz i = 0; i < countof(outside); i++) {
        p = os_spawn(os, a, cmd.len ? cmd : exe, "/d /c ver", tmp, outside[i]);
        check(s, concat(&a, "guard refuses a program changing ", outside[i]), !p.ok);
        os_procfree(os, &p);
    }
#endif
}

static void stmisc(Selftest *s, Arena a, Str self)
{
    Os *os = s->os;
    check(s, "disk free", os_diskfree(os, a, s->work) > 0);
    i64 t0 = os_ticks(os);
    os_sleep(os, 20);
    i64 dt = os_ticks(os) - t0;
    check(s, "ticks", dt>=15000 && dt<2000000);
    i64 off = os_utcoffset(os, os_time(os));
    check(s, "UTC offset", off>=-14*3600*1000 && off<=14*3600*1000 && off%(15*60*1000)==0);
    Str exes[] = {"magog-no-such-program" MAGOG_EXE, self};
    check(s, "running finds this program", os_running(os, a, {exes, 2, 2}) == 1);
    check(s, "running finds no other", os_running(os, a, {exes, 1, 1}) == -1);

    if (MAGOG_INSTALLS) {
        // A key every Windows has, in the 32-bit view the installers use
        RegKey cv  = os_regread(os, &a, "SOFTWARE\\Microsoft\\Windows\\CurrentVersion");
        b32    sub = 0;
        for (iz i = 0; i < cv.subs.len; i++) {
            sub |= equalfold(cv.subs[i], "Uninstall");
        }
        check(s, "registry key read", cv.ok && sub);
        check(s, "registry string read", regtext(&cv, "programfilesdir").len > 3);
        check(s, "registry missing key", !os_regread(os, &a, "SOFTWARE\\magog-no-such-key").ok);
        Arena    tmp = carve(&a, (iz)1<<22);  // apart: scratch copied from perm overlaps it
        Installs in  = readinstalls(os, &a, tmp);
        iz bad = 0;
        for (iz i = 0; i < in.list.len; i++) {
            bad += in.list[i].id <= 0;
        }
        check(s, "installed games read", !bad);
    }

    // Producers on threads, blocking for room in a small mailbox
    Mailbox *m = newmailbox(&a, 1<<10, 0, 0);
    StMail   p[4] = {};
    i32      want = 4 * 2000;
    i32      done = 0;
    i32      started = 0;
    b32      ok   = m != 0;
    for (i32 i = 0; ok && i < countof(p); i++) {
        p[i] = {m, &done, i, want/(i32)countof(p)};
        ok &= os_thread(os, stproducer, p+i);
        started += ok;
    }
    i32 next[4] = {};
    i32 got     = 0;
    for (i32 idle = 0; ok && got<want && idle<100;) {
        Mail mail = mailtake(m);
        if (!mail.len && !mailwait(m, 50)) {
            idle++;
            continue;
        }
        idle = 0;
        ok &= !mail.overflow;
        for (Record r = mailnext(&mail); r.ok; r = mailnext(&mail)) {
            i32 n = 0, id = 0;
            copybytes(&n, r.data.data, 4);
            copybytes(&id, r.data.data+4, 4);
            ok &= id>=0 && id<4 && next[id]==n;
            next[id] = n + 1;
            got++;
        }
    }
    check(s, "mailbox across threads", ok && got==want);

    // The mailbox and p are about to be reused: every producer must be
    // finished with them, so drain until they are
    for (i32 idle = 0; __atomic_load_n(&done, __ATOMIC_ACQUIRE) < started;) {
        Mail mail = mailtake(m);
        if (!mail.len && !mailwait(m, 50) && ++idle>200) {
            print(s->app->err, "magog: selftest: mailbox producers never finished\n");
            os_exit(os, 1);
        }
    }
}

struct StTask {
    Task t;
    i32 *outcomes;  // by job tag
    i32  ok;
    i32  stopped;
    i32  bad;       // outcomes for no job, or a job's second
};

static void sttaskdone(Task *t, JobDone *d)
{
    StTask *x   = (StTask *)t;
    i64     tag = d->out.n[3];
    if (tag<0 || tag>=200 || x->outcomes[tag]++) {
        x->bad++;
    }
    x->ok      += d->out.ok;
    x->stopped += d->out.stopped;
}

// The engine on real threads: 200 jobs on four workers, the first eight
// quick and the rest sleeping 10 s, then a quit once the quick ones are
// done. Stops must reach the sleepers, every queued job must be settled
// once, and every region freed.
static void stengine(Selftest *s, Arena a)
{
    App *app    = s->app;
    i32  before = app->regions;
    i32  counts[POOL_COUNT] = {};
    counts[POOL_NET]  = 4;
    counts[POOL_DISK] = 1;
    counts[POOL_AUX]  = 1;
    Engine *e = newengine(app, counts, 1);
    check(s, "engine starts", e != 0);
    if (!e) {
        return;
    }

    StTask x = {};
    x.outcomes = alloc<i32>(&a, 200);
    addtask(e, &x.t, sttaskdone);
    i32 queued = 0;
    i64 start  = os_ticks(s->os);
    while (x.ok<8 && os_ticks(s->os)-start<10*1000*1000) {
        for (; queued < 200; queued++) {
            JobSpec spec = {};
            spec.kind = JOB_WAIT;
            spec.n[0] = queued<8 ? 0 : 10*1000;
            spec.n[3] = queued;
            if (!enqueue(e, &x.t, POOL_NET, spec)) break;
        }
        enginepump(e, 20);
    }
    check(s, "engine runs jobs", x.ok >= 8);

    i64 t0 = os_ticks(s->os);
    enginequit(e);
    i64 dt = os_ticks(s->os) - t0;
    check(s, "engine quits at once", dt < 2*1000*1000);
    i32 settled = 0;
    for (i32 i = 0; i < queued; i++) {
        settled += x.outcomes[i] == 1;
    }
    check(s, "engine settles every job once", !x.bad && settled==queued && x.ok+x.stopped==queued);
    check(s, "engine frees every region", app->regions == before);
}

// HTTPS, with --net: a public GOG API response, asked for compressed and
// raw, then refused by its receiver, then cancelled from another thread
// while it arrives. Only what anyone may fetch, and nothing signed in.
struct StNet {
    Os     *os;
    Buf    *body;
    Cancel *cancel;   // cancel from another thread at the head
    Event   done;
    i32     status;
    b32     refuse;   // the head says no
};

static void stnetcancel(void *arg)
{
    StNet *n = (StNet *)arg;
    os_cancel(n->os, n->cancel);
    os_signal(&n->done);
}

static b32 stnethead(void *ctx, HttpHead h)
{
    StNet *n = (StNet *)ctx;
    n->status = h.status;
    if (n->refuse) {
        return 0;
    } else if (n->cancel) {
        return os_thread(n->os, stnetcancel, n) && os_wait(&n->done, 10000);
    }
    return 1;
}

static b32 stnetbody(void *ctx, Str data)
{
    StNet *n = (StNet *)ctx;
    print(n->body, data);
    return 1;
}

static void stnet(Selftest *s, Arena a)
{
    Os     *os  = s->os;
    HttpReq req = {};
    req.method  = "GET";
    req.url     = "https://api.gog.com/products/1207658924";

    Str got[2] = {};
    for (i32 raw = 0; raw < 2; raw++) {
        Arena    ba = carve(&a, 1<<20);  // apart from os_http's scratch
        Buf      b(&ba);
        StNet    n    = {};
        n.os   = os;
        n.body = &b;
        HttpSink sink = {stnethead, stnetbody, &n};
        req.raw = raw;
        HttpResult r = os_http(os, a, req, &sink, 0);
        got[raw] = r.err || n.status!=200 ? Str{} : finish(&b);
    }
    check(s, "https", got[0].len > 0);
    check(s, "https raw is the same", got[1].len && got[0]==got[1]);

    StNet    n    = {};
    n.os     = os;
    n.refuse = 1;
    HttpSink sink = {stnethead, stnetbody, &n};
    req.raw = 0;
    check(s, "https refused by the receiver", os_http(os, a, req, &sink, 0).err == HTTP_EABORT);

    Cancel c = {};
    os_lockinit(&c.lock);
    Arena ba = carve(&a, 1<<20);
    Buf   b(&ba);
    n = {};
    n.os     = os;
    n.body   = &b;
    n.cancel = &c;
    check(s, "https cancel", os_eventinit(&n.done) &&
          os_http(os, a, req, &sink, &c).err==HTTP_ECANCEL);
    check(s, "https cancelled first", os_http(os, a, req, &sink, &c).err == HTTP_ECANCEL);
}

static i32 cmdselftest(App *app, Arena a, Slice<Str> args)
{
    b32 net = args.len==4 && args[3]=="--net";
    if (args.len!=3 && !net) {
        print(app->err, "usage: magog selftest DIR [--net] (DIR: a folder in the temporary folder)\n");
        return 1;
    }
    Os *os  = app->os;
    Str dir = args[2];
    for (iz i = 0; i < dir.len; i++) {
        dir[i] = dir[i]=='\\' ? '/' : dir[i];
    }
    for (; dir.len>1 && dir[dir.len-1]=='/'; dir.len--) {}
    Str tmp = os_tempdir(os, &a);
    if (!belowdir(dir, tmp) && !equalfold(dir, tmp)) {
        print(app->err, "magog: selftest runs only in the temporary folder, ");
        print(app->err, tmp);
        putbyte(app->err, '\n');
        return 1;
    } else if (os_haslink(os, a, dir, tmp.len)) {
        print(app->err, "magog: a link is on the way to ");
        print(app->err, dir);
        putbyte(app->err, '\n');
        return 1;
    }

    Selftest s = {};
    s.app  = app;
    s.os   = os;
    Buf w(&a);
    print(&w, dir);
    print(&w, "/magog-selftest-");
    printhex(&w, (u64)os_time(os), 12);
    s.work = finish(&w);
    s.names = carve(&a, 1<<20);
    if (!os_mkdir(os, a, s.work)) {
        print(app->err, "magog: could not make ");
        print(app->err, s.work);
        putbyte(app->err, '\n');
        return 1;
    }

    Str exe  = endswithfold(args[0], MAGOG_EXE) ? args[0] : concat(&a, args[0], MAGOG_EXE);
    Str self = exe;
    for (iz i = self.len; i > 0; i--) {
        if (self[i-1]=='/' || self[i-1]=='\\') {
            self = cuthead(self, i);
            break;
        }
    }

    stfiles(&s, a);
    sttrash(&s, a);
    stguard(&s, a, exe);
    stmisc(&s, a, self);
    stproc(&s, a, exe);
    stengine(&s, a);
    if (net) {
        stnet(&s, a);
    } else {
        print(app->out, "skip  the HTTPS checks (--net)\n");
    }
    check(&s, "nothing left behind", !os_list(os, &a, s.work) && os_rmdir(os, a, s.work));

    print(app->out, (i64)s.run);
    print(app->out, " checks, ");
    print(app->out, (i64)s.failed);
    print(app->out, " failed\n");
    return s.failed ? 1 : 0;
}
