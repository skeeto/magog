// The fake's Recycle Bin (os_trash, os_trashinfo), FOPEN_HOLD, and its
// list of running processes

static Str trashname(i32 r)
{
    static Str names[] = {
        "OK", "NOTFILE", "TOOLONG", "TOOBIG", "NUKE", "NOBIN", "NUKED", "FAIL",
    };
    return r>=0 && r<countof(names) ? names[r] : Str("?");
}

// Whether path is still the file id names, with its contents.
static b32 vintact(Os *os, Str path, FileId id, Str data)
{
    VFile *f = vfind(os, path, 0);
    return f && f->node && sameid(nodeid(f->node), id) && vdata(f->node)==data;
}

static void test_ostrash(Test *t)
{
    Arena  a  = t->perm;
    Os    *os = newos(&a, (iz)1<<20);
    Str    p  = "/tmp/lib/game/setup.exe";
    FileId id = nodeid(vput(os, p, "0123456789")->node);

    // Refusals, each leaving the file where it was
    expect(t, "trash.nobin", trashname(os_trash(os, a, p, id, 0)), "NOBIN");
    expect(t, "trash.nobin.intact", istr(&a, vintact(os, p, id, "0123456789")), "1");

    TrashInfo ti = os_trashinfo(os, a, p);
    expect(t, "trash.info.unknown", istr(&a, ti.ok && ti.capacity==-1), "1");

    os->bincap  = 100;
    os->binused = 95;
    os->binitems = 3;
    ti = os_trashinfo(os, a, p);
    expect(t, "trash.info", istr(&a, ti.capacity==100 && ti.used==95 && ti.items==3 &&
                                     ti.volsize==os->volsize && !ti.nuke), "1");
    expect(t, "trash.toobig", trashname(os_trash(os, a, p, id, 0)), "TOOBIG");
    expect(t, "trash.toobig.sink", trashname(os_trash(os, a, p, id, TRASHF_SINKONLY)), "TOOBIG");
    expect(t, "trash.toobig.intact", istr(&a, vintact(os, p, id, "0123456789")), "1");

    os->binused = 0;
    os->binnuke = 1;
    expect(t, "trash.nuke", trashname(os_trash(os, a, p, id, 0)), "NUKE");
    expect(t, "trash.nuke.sink", trashname(os_trash(os, a, p, id, TRASHF_SINKONLY)), "TOOBIG");
    expect(t, "trash.nuke.intact", istr(&a, vintact(os, p, id, "0123456789")), "1");
    os->binnuke = 0;

    FileId other = nodeid(vput(os, "/tmp/lib/game/other.bin", "x")->node);
    expect(t, "trash.notfile.other", trashname(os_trash(os, a, p, other, 0)), "NOTFILE");
    expect(t, "trash.notfile.noid", trashname(os_trash(os, a, p, FileId{}, 0)), "NOTFILE");
    expect(t, "trash.notfile.missing",
           trashname(os_trash(os, a, "/tmp/lib/game/none", id, 0)), "NOTFILE");
    expect(t, "trash.notfile.dir", trashname(os_trash(os, a, "/tmp/lib/game", id, 0)), "NOTFILE");
    VFile *ln = vput(os, "/tmp/lib/game/link.exe", "l");
    ln->reparse = 1;
    expect(t, "trash.notfile.link",
           trashname(os_trash(os, a, ln->path, nodeid(ln->node), 0)), "NOTFILE");

    Str    longp = concat(&a, "/tmp/", Str{allocbytes(&a, 255), 255});
    for (iz i = 5; i < longp.len; i++) longp[i] = 'x';
    FileId lid   = nodeid(vput(os, longp, "long")->node);
    expect(t, "trash.toolong", istr(&a, longp.len), "260");
    expect(t, "trash.toolong.code", trashname(os_trash(os, a, longp, lid, 0)), "TOOLONG");
    expect(t, "trash.toolong.intact", istr(&a, vintact(os, longp, lid, "long")), "1");

    os->failat = os->mutations + 1;
    expect(t, "trash.failat", trashname(os_trash(os, a, p, id, 0)), "FAIL");
    os->failat = 0;

    iz h = os_fopen(os, a, p, FOPEN_HOLD);
    expect(t, "trash.held", trashname(os_trash(os, a, p, id, 0)), "FAIL");
    os_fclose(os, h);
    expect(t, "trash.refusals.intact", istr(&a, vintact(os, p, id, "0123456789") &&
                                               os->recycled==0 && os->binitems==3), "1");

    // Recycled: out of its folder, into the bin's count
    expect(t, "trash.ok", trashname(os_trash(os, a, p, id, 0)), "OK");
    expect(t, "trash.ok.gone", istr(&a, vexists(os, p)), "0");
    expect(t, "trash.ok.bin", istr(&a, os->binused==10 && os->binitems==4 && os->recycled==1), "1");
    expect(t, "trash.ok.again", trashname(os_trash(os, a, p, id, 0)), "NOTFILE");

    // A sink that fails: the shell deletes the too-big file for good
    Str    bp  = "/tmp/lib/game/big.bin";
    FileId bid = nodeid(vput(os, bp, Str{allocbytes(&a, 200), 200})->node);
    os->binsink = 1;
    expect(t, "trash.nuked.precheck", trashname(os_trash(os, a, bp, bid, 0)), "TOOBIG");
    expect(t, "trash.nuked", trashname(os_trash(os, a, bp, bid, TRASHF_SINKONLY)), "NUKED");
    expect(t, "trash.nuked.gone", istr(&a, vexists(os, bp)), "0");
    expect(t, "trash.nuked.bin", istr(&a, os->binused==10 && os->recycled==1), "1");

    // A fitting file with the sink alone is recycled
    FileId oid = nodeid(vfind(os, "/tmp/lib/game/other.bin", 0)->node);
    expect(t, "trash.sinkonly.ok",
           trashname(os_trash(os, a, "/tmp/lib/game/other.bin", oid, TRASHF_SINKONLY)), "OK");
}

static void test_fopenhold(Test *t)
{
    Arena  a  = t->perm;
    Os    *os = newos(&a, (iz)1<<20);
    Str    p  = "/tmp/lib/a.bin";
    FileId id = nodeid(vput(os, p, "alpha")->node);

    i32 before = os->mutations;
    iz  h = os_fopen(os, a, p, FOPEN_HOLD);
    expect(t, "hold.open", istr(&a, h >= 0), "1");
    expect(t, "hold.nomutation", istr(&a, os->mutations-before), "0");
    expect(t, "hold.update", istr(&a, os_fopen(os, a, p, FOPEN_UPDATE)), "-1");
    expect(t, "hold.remove", istr(&a, os_remove(os, a, p, id)), "0");
    expect(t, "hold.move", istr(&a, os_move(os, a, p, "/tmp/lib/b.bin", id)), "0");
    iz r = os_fopen(os, a, p, FOPEN_READ);
    expect(t, "hold.read", istr(&a, r >= 0), "1");
    os_fclose(os, r);
    iz h2 = os_fopen(os, a, p, FOPEN_HOLD);
    expect(t, "hold.twice", istr(&a, h2 >= 0), "1");
    os_fclose(os, h2);
    u8 buf[8] = {};
    expect(t, "hold.fread", istr(&a, os_fread(os, h, buf, 8, 0)), "5");
    expect(t, "hold.fwrite", istr(&a, os_fwrite(os, h, "x", 0)), "0");
    os_fclose(os, h);

    iz u = os_fopen(os, a, p, FOPEN_UPDATE);
    expect(t, "hold.afterclose", istr(&a, u >= 0), "1");
    expect(t, "hold.writer", istr(&a, os_fopen(os, a, p, FOPEN_HOLD)), "-1");
    os_fclose(os, u);

    expect(t, "hold.missing", istr(&a, os_fopen(os, a, "/tmp/lib/none", FOPEN_HOLD)), "-1");
    expect(t, "hold.dir", istr(&a, os_fopen(os, a, "/tmp/lib", FOPEN_HOLD)), "-1");
    vfind(os, p, 0)->reparse = 1;
    expect(t, "hold.link", istr(&a, os_fopen(os, a, p, FOPEN_HOLD)), "-1");
    vfind(os, p, 0)->reparse = 0;
    expect(t, "hold.remove.after", istr(&a, os_remove(os, a, p, id)), "1");
}

static i32 running1(Os *os, Arena a, Str exe)
{
    return os_running(os, a, {&exe, 1, 1});
}

static void test_osrunning(Test *t)
{
    Arena a  = t->perm;
    Os   *os = newos(&a, (iz)1<<16);
    expect(t, "running.none", istr(&a, running1(os, a, "magog.exe")), "-1");
    os->running = "magog.exe";
    expect(t, "running.one", istr(&a, running1(os, a, "MAGOG.EXE")), "0");
    os->running = "GalaxyClient.exe, magog.exe,explorer.exe";
    expect(t, "running.first", istr(&a, running1(os, a, "galaxyclient.exe")), "0");
    expect(t, "running.middle", istr(&a, running1(os, a, "Magog.exe")), "0");
    expect(t, "running.last", istr(&a, running1(os, a, "explorer.exe")), "0");
    expect(t, "running.other", istr(&a, running1(os, a, "magog")), "-1");
    expect(t, "running.empty", istr(&a, running1(os, a, "")), "-1");
    Str many[] = {"nothing.exe", "explorer.exe", "MAGOG.exe"};
    expect(t, "running.many", istr(&a, os_running(os, a, {many, 3, 3})), "2");
    expect(t, "running.manynone", istr(&a, os_running(os, a, {many, 1, 1})), "-1");
}
