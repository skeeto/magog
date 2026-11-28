// Galaxy's .state files

// A .state built record by record: n records of the given 6 bytes.
static void putrecords(Buf *b, i32 n, u8 st, u8 flag)
{
    for (i32 i = 0; i < n; i++) {
        putbyte(b, st);
        putbyte(b, 1);
        putbyte(b, 0);
        putbyte(b, 0);
        putbyte(b, 0);
        putbyte(b, flag);
    }
}

static void putheader(Buf *b, u8 version, u32 n)
{
    putbyte(b, version);
    for (i32 i = 0; i < 4; i++) putbyte(b, (u8)(n >> (8*i)));
}

// Counts of each state, or "bad" if it didn't decode.
static Str rendercounts(Arena *a, ChunkStates c)
{
    if (!c.ok) {
        return "bad";
    }
    i32 counts[3] = {};
    for (i32 i = 0; i < c.n; i++) counts[c.state[i]]++;
    Buf b(a);
    print(&b, (i64)counts[CHUNK_DONE]);
    print(&b, " done ");
    print(&b, (i64)counts[CHUNK_STARTED]);
    print(&b, " started ");
    print(&b, (i64)counts[CHUNK_TODO]);
    print(&b, " todo");
    print(&b, c.plain ? Str("") : Str(" odd"));
    return finish(&b);
}

static void test_state(Test *t)
{
    Arena a = t->perm;

    // Byte for byte the shape of a real Tropico 4 partial: 410 chunks,
    // 34 done, 2 in progress, 2,465 bytes
    Buf tb(&a);
    putheader(&tb, 2, 410);
    putrecords(&tb, 34, 2, 1);
    putrecords(&tb, 2, 1, 1);
    putrecords(&tb, 374, 0, 0);
    Str tropico = finish(&tb);
    expect(t, "state tropico size", istr(&a, tropico.len), "2465");
    ChunkStates c = statedecode(&a, tropico);
    expect(t, "state tropico", rendercounts(&a, c), "34 done 2 started 374 todo");

    // Written back, in-progress chunks become not started
    Str back = stateencode(&a, c.state, c.n);
    expect(t, "state encode size", istr(&a, back.len), "2465");
    expect(t, "state reencode", rendercounts(&a, statedecode(&a, back)),
           "34 done 0 started 376 todo");
    Buf wb(&a);
    putheader(&wb, 2, 410);
    putrecords(&wb, 34, 2, 1);
    putrecords(&wb, 376, 0, 0);
    expect(t, "state encode bytes", istr(&a, back==finish(&wb)), "1");

    u8 none[] = {2, 0, 0, 0, 0};
    expect(t, "state empty", rendercounts(&a, statedecode(&a, {none, 5})), "0 done 0 started 0 todo");

    // Malformed: short, long, wrong version, count beyond the data,
    // unknown state, sub-chunk count beyond the data
    expect(t, "state null", rendercounts(&a, statedecode(&a, {})), "bad");
    expect(t, "state short", rendercounts(&a, statedecode(&a, takehead(tropico, 2464))), "bad");
    expect(t, "state header only", rendercounts(&a, statedecode(&a, takehead(tropico, 5))), "bad");
    Str longer = concat(&a, tropico, "x");
    expect(t, "state long", rendercounts(&a, statedecode(&a, longer)), "bad");
    Buf vb(&a);
    putheader(&vb, 3, 1);
    putrecords(&vb, 1, 2, 1);
    expect(t, "state version", rendercounts(&a, statedecode(&a, finish(&vb))), "bad");
    Buf hb(&a);
    putheader(&hb, 2, 0xffffffff);
    putrecords(&hb, 1, 2, 1);
    expect(t, "state huge count", rendercounts(&a, statedecode(&a, finish(&hb))), "bad");
    Buf ub(&a);
    putheader(&ub, 2, 1);
    putrecords(&ub, 1, 3, 1);
    expect(t, "state unknown", rendercounts(&a, statedecode(&a, finish(&ub))), "bad");
    u8 subs[] = {2, 1, 0, 0, 0,  2, 0xff, 0xff, 0xff, 0xff, 1};
    expect(t, "state huge subs", rendercounts(&a, statedecode(&a, {subs, countof(subs)})), "bad");

    // Well formed, but in shapes Galaxy wasn't seen writing
    u8 multi[] = {2, 2, 0, 0, 0,  2, 2, 0, 0, 0, 1, 1,  0, 1, 0, 0, 0, 0};
    expect(t, "state multi", rendercounts(&a, statedecode(&a, {multi, countof(multi)})),
           "1 done 0 started 1 todo odd");
    u8 flag[] = {2, 1, 0, 0, 0,  2, 1, 0, 0, 0, 0};
    expect(t, "state flag", rendercounts(&a, statedecode(&a, {flag, countof(flag)})),
           "1 done 0 started 0 todo odd");
}
