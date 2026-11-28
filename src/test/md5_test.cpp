// MD5 against RFC 1321's vectors, fed whole and in pieces

static void test_md5(Test *t)
{
    Arena a = t->perm;

    static struct { Str in; Str want; } vectors[] = {
        {"", "d41d8cd98f00b204e9800998ecf8427e"},
        {"a", "0cc175b9c0f1b6a831c399e269772661"},
        {"abc", "900150983cd24fb0d6963f7d28e17f72"},
        {"message digest", "f96b697d7cb7938d525a2f31aaf161d0"},
        {"abcdefghijklmnopqrstuvwxyz", "c3fcd3d76192e4007dfb496cca67e13b"},
        {"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789",
         "d174ab98d277d9f5a5611c2c9f419d9f"},
        {"1234567890123456789012345678901234567890"
         "1234567890123456789012345678901234567890",
         "57edf4a22be3c955ac49da2e2107b67a"},
    };
    for (iz i = 0; i < countof(vectors); i++) {
        Str in = vectors[i].in;
        expect(t, concat(&a, "md5 ", in), md5hex(&a, md5(in)), vectors[i].want);

        // Every split into two pieces, and byte by byte
        for (iz k = 0; k <= in.len; k++) {
            Md5 m = md5init();
            md5update(&m, takehead(in, k));
            md5update(&m, cuthead(in, k));
            Str got = md5hex(&a, md5final(&m));
            if (!expect(t, concat(&a, "md5 split ", in), got, vectors[i].want)) {
                break;
            }
        }
        Md5 m = md5init();
        for (iz k = 0; k < in.len; k++) {
            md5update(&m, takehead(cuthead(in, k), 1));
        }
        expect(t, concat(&a, "md5 bytes ", in), md5hex(&a, md5final(&m)), vectors[i].want);
    }

    // Lengths around the padding boundary, from md5sum
    static struct { iz len; Str want; } runs[] = {
        {55,   "ef1772b6dff9a122358552954ad0df65"},
        {56,   "3b0c8ac703f828b04c6c197006d17218"},
        {63,   "b06521f39153d618550606be297466d5"},
        {64,   "014842d480b571495a4a0363793f7367"},
        {65,   "c743a45e0d2e6a95cb859adae0248435"},
        {1000, "cabe45dcc9ae5b66ba86600cca6b8ba8"},
    };
    for (iz i = 0; i < countof(runs); i++) {
        Str s = {alloc<u8>(&a, runs[i].len), runs[i].len};
        for (iz k = 0; k < s.len; k++) s[k] = 'a';
        Str name = concat(&a, "md5 a*", istr(&a, s.len));
        expect(t, name, md5hex(&a, md5(s)), runs[i].want);

        Md5 m = md5init();
        for (iz k = 0; k < s.len; k += 7) {
            Str rest = cuthead(s, k);
            md5update(&m, takehead(rest, rest.len<7 ? rest.len : 7));
        }
        expect(t, concat(&a, name, " by 7"), md5hex(&a, md5final(&m)), runs[i].want);
    }
}
