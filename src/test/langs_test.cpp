// Language names: GOG's own become English, others pass through, and
// the table has no duplicate GOG names.

static void test_langs(Test *t)
{
    Arena a = t->perm;
    expect(t, "langs.english", langenglish("English"), "English");
    expect(t, "langs.french", langenglish("fran\xc3\xa7" "ais"), "French");
    expect(t, "langs.russian", langenglish("\xd1\x80\xd1\x83\xd1\x81\xd1\x81\xd0\xba\xd0\xb8\xd0\xb9"), "Russian");
    expect(t, "langs.ukrainian.latin-y",
           langenglish("y\xd0\xba\xd1\x80\xd0\xb0\xd1\x97\xd0\xbd\xd1\x81\xd1\x8c\xd0\xba\xd0\xb0"),
           "Ukrainian");
    expect(t, "langs.unknown", langenglish("Klingon"), "Klingon");
    i32 dups = 0;
    for (i32 i = 0; i < countof(langnames); i++) {
        for (i32 k = i+1; k < countof(langnames); k++) {
            Str x = langnames[i].gog;
            dups += x == langnames[k].gog;
        }
    }
    expect(t, "langs.unique", istr(&a, dups), "0");
}
