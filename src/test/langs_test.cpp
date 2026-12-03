// Language names: GOG's own become English, others pass through, and
// the table has no duplicate GOG names.

static void test_langs(Test *t)
{
    Arena a = t->perm;
    expect(t, "langs.english", langenglish("English"), "English");

    // An installed game's language against GOG's: the code decides
    struct { Str gog, inno, code; b32 want; } lm[] = {
        {"English",                 "english", "en-US",   1},
        {"English",                 "german",  "en-US",   1},  // the code wins
        {"English",                 "english", "de-DE",   0},
        {"English",                 "english", "",        1},  // no code: Inno's
        {"Deutsch",                 "",        "de-AT",   1},  // one German
        {"espa\xc3\xb1ol",          "",        "es-ES",   1},
        {"espa\xc3\xb1ol",          "",        "es-MX",   0},  // two Spanish
        {"Espa\xc3\xb1ol (AL)",     "",        "es-MX",   1},
        {"Portugu\xc3\xaas do Brasil", "",     "pt-PT",   0},
        {"Klingon",                 "klingon", "",        1},  // unknown: by name
        {"Klingon",                 "",        "tlh",     0},
    };
    for (i32 i = 0; i < countof(lm); i++) {
        Arena s = a;
        Str   name = concat(&s, concat(&s, "langs.match: ", lm[i].gog), concat(&s, " ", lm[i].code));
        expect(t, name, istr(&s, langmatch(lm[i].gog, lm[i].inno, lm[i].code)), istr(&s, lm[i].want));
    }
    expect(t, "langs.inno", langinno("Deutsch"), "german");
    expect(t, "langs.inno.unknown", langinno("Klingon"), "");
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

    // Languages in extras' names, joined by spaces; "-" for none
    static struct { Str name; Str want; } const extras[] = {
        {"manual (PL)",                             "Polish"},
        {"manual (HU, PL)",                         "Hungarian Polish"},
        {"manual (Win/DE)",                         "German"},
        {"manual (Windows, German)",                "German"},
        {"manual (EN, FR, ITA, SPA)",               "English French Italian Spanish"},
        {"game (original game, English, Linux)",    "English"},
        {"artbook (zhs)",                           "Chinese"},
        {"manual (kr)",                             "Korean"},
        {"manual (English AKA Book of Patterns)",   "English"},
        {"Russian localization (Fargus)",           "Russian"},
        {"Linux Russian localization (Fargus)",     "Russian"},
        {"Making Of - ENG",                         "English"},
        {"Making Of - PL",                          "Polish"},
        {"Spellbook DE",                            "German"},
        {"Language Patch - Polish",                 "Polish"},
        {"IL-Sturmovik 1946 RU 4.10m Part 1 of 3",  "Russian"},
        {"Patch 2.0.119.430 (Czech language hotfix)", "Czech"},
        {"manual (37 pages)",                       "-"},
        {"soundtrack (FLAC and MP3)",               "-"},
        {"soundtrack (10 tracks, FLAC)",            "-"},
        {"Battle Chess II: Chinese Chess manual",   "-"},
        {"Matters of Conscience (Simplified)",      "-"},
        {"Tips (it is not a code)",                 "-"},
        {"Spanish Galleon Concept Art",             "-"},
        {"",                                        "-"},
    };
    for (i32 i = 0; i < countof(extras); i++) {
        Arena      s  = a;
        ExtraLangs el = extralangs(extras[i].name);
        Buf        b(&s);
        for (i32 k = 0; k < el.len; k++) {
            if (k) putbyte(&b, ' ');
            print(&b, el.lang[k]);
        }
        if (!el.len) print(&b, "-");
        Str name = concat(&s, "langs.extra: ", extras[i].name);
        expect(t, name, finish(&b), extras[i].want);
    }
    expect(t, "langs.base", langbase("Chinese (Simplified)"), "Chinese");
    expect(t, "langs.base.plain", langbase("English"), "English");

    static struct { Str s; i32 want; } const audio[] = {
        {"soundtrack (MP3)",          AUDIO_MP3},
        {"soundtrack (FLAC)",         AUDIO_FLAC},
        {"soundtrack (FLAC and MP3)", AUDIO_MP3|AUDIO_FLAC},
        {"another_world_ost_flac.zip", AUDIO_FLAC},
        {"soundtrack (WAV)",          AUDIO_WAV},
        {"soundtrack (OGG)",          AUDIO_OGG},
        {"Soundtrack (MP3, WAV)",     AUDIO_MP3|AUDIO_WAV},
        {"wave.zip",                  0},
        {"Soundtrack",                0},
        {"mp3s.zip",                  0},
    };
    for (i32 i = 0; i < countof(audio); i++) {
        Arena s = a;
        expect(t, concat(&s, "langs.audio: ", audio[i].s),
               istr(&s, audioformats(audio[i].s)), istr(&s, audio[i].want));
    }
}
