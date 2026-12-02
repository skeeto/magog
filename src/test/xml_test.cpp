// Checksum XMLs

// A checksum XML of a file of the given size, chunked as GOG does, with
// made-up MD5s: chunk i's is i in hex, and the file's is all f.
static Str fixxml(Arena *a, Str name, i64 size)
{
    Buf b(a);
    i64 n = (size + CHUNK_SIZE - 1) / CHUNK_SIZE;
    print(&b, "<file name=\"");
    print(&b, name);
    print(&b, "\" available=\"1\" notavailablemsg=\"\" md5=\"ffffffffffffffffffffffffffffffff\" chunks=\"");
    print(&b, n);
    print(&b, "\" timestamp=\"2018-04-13 10:00:00\" total_size=\"");
    print(&b, size);
    print(&b, "\">\n");
    for (i64 i = 0; i < n; i++) {
        i64 from = i * CHUNK_SIZE;
        i64 to   = from+CHUNK_SIZE<size ? from+CHUNK_SIZE-1 : size-1;
        print(&b, "\t<chunk id=\"");
        print(&b, i);
        print(&b, "\" from=\"");
        print(&b, from);
        print(&b, "\" to=\"");
        print(&b, to);
        print(&b, "\" method=\"md5\">");
        print(&b, "0000000000000000");
        printhex(&b, (u64)i, 16);
        print(&b, "</chunk>\n");
    }
    print(&b, "</file>\n");
    return finish(&b);
}

static Str renderxml(Arena *a, Checksum c)
{
    Buf b(a);
    if (c.err.data) {
        print(&b, "err: ");
        print(&b, c.err);
        return finish(&b);
    }
    print(&b, c.name);
    putbyte(&b, ' ');
    print(&b, c.size);
    putbyte(&b, ' ');
    print(&b, (i64)c.nchunks);
    if (c.nchunks) {
        Chunk *last = c.chunks + c.nchunks - 1;
        print(&b, " last ");
        print(&b, last->from);
        putbyte(&b, '-');
        print(&b, last->to);
        putbyte(&b, ' ');
        print(&b, last->md5);
    }
    return finish(&b);
}

// Replace the first occurrence of old in s.
static Str swapstr(Arena *a, Str s, Str old, Str new_)
{
    iz i = find(s, old);
    if (i < 0) {
        return s;
    }
    Str r = concat(a, takehead(s, i), new_);
    return concat(a, r, cuthead(s, i+old.len));
}

static void test_xml(Test *t)
{
    Arena a = t->perm;

    // Tropico 4's shape: 3 chunks with a short last one, "to" inclusive
    Str tro = fixxml(&a, "setup_tropico_4_(19959).exe", 2*CHUNK_SIZE + 1000);
    expect(t, "xml tropico", renderxml(&a, parsexml(&a, tro)),
           "setup_tropico_4_(19959).exe 20972520 3 last 20971520-20972519 "
           "00000000000000000000000000000002");
    Checksum c = parsexml(&a, tro);
    expect(t, "xml md5", c.md5, "ffffffffffffffffffffffffffffffff");

    // A count its size allows but the document can't hold: refused
    // before anything is allocated for it
    Str big = swapstr(&a, tro, "chunks=\"3\"", "chunks=\"4294967297\"");
    big = swapstr(&a, big, "total_size=\"20972520\"", "total_size=\"45035996273704960\"");
    expect(t, "xml absurd count", parsexml(&a, big).err, "malformed checksum XML");
    expect(t, "xml timestamp", c.timestamp, "2018-04-13 10:00:00");

    Str exact = fixxml(&a, "x.bin", 2*CHUNK_SIZE);
    expect(t, "xml exact", renderxml(&a, parsexml(&a, exact)),
           "x.bin 20971520 2 last 10485760-20971519 00000000000000000000000000000001");
    Str tiny = fixxml(&a, "a&amp;b.zip", 5);
    expect(t, "xml tiny", renderxml(&a, parsexml(&a, tiny)),
           "a&b.zip 5 1 last 0-4 00000000000000000000000000000000");

    // Broken in every way GOG might be or a network might make it
    struct { Str name; Str old; Str new_; Str want; } cases[] = {
        {"gap", "from=\"10485760\"", "from=\"10485761\"",
         "err: chunks in checksum XML don't cover the file"},
        {"overlap", "from=\"10485760\"", "from=\"10485759\"",
         "err: chunks in checksum XML don't cover the file"},
        {"count", "chunks=\"3\"", "chunks=\"4\"",
         "err: chunks in checksum XML don't cover the file"},
        {"fewer", "chunks=\"3\"", "chunks=\"2\"",
         "err: more chunks than the checksum XML says"},
        {"short total", "total_size=\"20972520\"", "total_size=\"20972519\"",
         "err: chunks in checksum XML don't cover the file"},
        {"long total", "total_size=\"20972520\"", "total_size=\"20972521\"",
         "err: chunks in checksum XML don't cover the file"},
        {"bad hex", ">00000000000000000000000000000001<", ">0000000000000000000000000000000g<",
         "err: malformed chunk in checksum XML"},
        {"short hex", ">00000000000000000000000000000001<", ">0000000000000000000000000000001<",
         "err: malformed chunk in checksum XML"},
        {"file md5", "md5=\"ffffffffffffffffffffffffffffffff\"", "md5=\"\"",
         "err: malformed checksum XML"},
        {"method", "method=\"md5\"", "method=\"sha1\"",
         "err: malformed chunk in checksum XML"},
        {"id", "id=\"1\"", "id=\"2\"",
         "err: malformed chunk in checksum XML"},
        {"unavailable", "available=\"1\"", "available=\"0\"",
         "err: GOG no longer offers this file"},
        {"no size", "total_size=", "size=",
         "err: malformed checksum XML"},
        {"not file", "<file ", "<html ",
         "err: not a checksum XML"},
        {"truncated", "</file>", "",
         "err: truncated checksum XML"},
    };
    for (iz i = 0; i < countof(cases); i++) {
        Str xml = swapstr(&a, tro, cases[i].old, cases[i].new_);
        expect(t, concat(&a, "xml changed ", cases[i].name), istr(&a, xml!=tro), "1");
        Str got = renderxml(&a, parsexml(&a, xml));
        expect(t, concat(&a, "xml ", cases[i].name), got, cases[i].want);
    }

    // A middle chunk of the wrong size, though contiguous
    Str odd = swapstr(&a, tro, "to=\"10485759\"", "to=\"10485758\"");
    odd = swapstr(&a, odd, "from=\"10485760\"", "from=\"10485759\"");
    expect(t, "xml odd size", renderxml(&a, parsexml(&a, odd)),
           "err: unexpected chunk size in checksum XML");
    expect(t, "xml cut", renderxml(&a, parsexml(&a, takehead(tro, tro.len/2))),
           "err: truncated checksum XML");
    expect(t, "xml empty", renderxml(&a, parsexml(&a, "")), "err: not a checksum XML");
}
