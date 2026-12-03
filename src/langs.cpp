// GOG's language names, in their own languages as gameDetails gives
// them, and in English as magog shows them
//
// Every name seen in a library of 513 games (2026-11), including GOG's
// Ukrainian, whose first letter is a Latin y. A name not in the table
// shows as GOG gives it. Shown in English, so no CJK or Cyrillic font
// is needed.
//
// This is free and unencumbered software released into the public domain.

struct LangName {
    Str gog;
    Str english;
    Str code;     // as GOG's installers register it (lang_code)
    Str inno;     // Inno Setup's name of it, as /LANG takes it
};

static LangName const langnames[] = {
    {"English",                                   "English", "en-US", "english"},
    {"Deutsch",                                   "German", "de-DE", "german"},
    {"fran\xc3\xa7" "ais",                        "French", "fr-FR", "french"},
    {"espa\xc3\xb1ol",                            "Spanish", "es-ES", "spanish"},
    {"Espa\xc3\xb1ol (AL)",                       "Spanish (Latin America)", "es-MX", "latam"},
    {"italiano",                                  "Italian", "it-IT", "italian"},
    {"\xd1\x80\xd1\x83\xd1\x81\xd1\x81\xd0\xba\xd0\xb8\xd0\xb9", "Russian", "ru-RU", "russian"},
    {"polski",                                    "Polish", "pl-PL", "polish"},
    {"\xc4\x8d" "esk\xc3\xbd",                    "Czech", "cs-CZ", "czech"},
    {"\xe4\xb8\xad\xe6\x96\x87(\xe7\xae\x80\xe4\xbd\x93)", "Chinese (Simplified)", "zh-Hans", "chinese"},
    {"\xe4\xb8\xad\xe6\x96\x87(\xe7\xb9\x81\xe9\xab\x94)", "Chinese (Traditional)", "zh-Hant", "chinesetraditional"},
    {"\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e",      "Japanese", "ja-JP", "japanese"},
    {"\xed\x95\x9c\xea\xb5\xad\xec\x96\xb4",      "Korean", "ko-KR", "korean"},
    {"svenska",                                   "Swedish", "sv-SE", "swedish"},
    {"Portugu\xc3\xaas do Brasil",                "Portuguese (Brazil)", "pt-BR", "brazilian"},
    {"portugu\xc3\xaas",                          "Portuguese", "pt-PT", "portuguese"},
    {"magyar",                                    "Hungarian", "hu-HU", "hungarian"},
    {"Dansk",                                     "Danish", "da-DK", "danish"},
    {"nederlands",                                "Dutch", "nl-NL", "dutch"},
    {"suomi",                                     "Finnish", "fi-FI", "finnish"},
    {"T\xc3\xbcrk\xc3\xa7" "e",                   "Turkish", "tr-TR", "turkish"},
    {"norsk",                                     "Norwegian", "nb-NO", "norwegian"},
    {"y\xd0\xba\xd1\x80\xd0\xb0\xd1\x97\xd0\xbd\xd1\x81\xd1\x8c\xd0\xba\xd0\xb0", "Ukrainian", "uk-UA", "ukrainian"},
    {"\xd1\x83\xd0\xba\xd1\x80\xd0\xb0\xd1\x97\xd0\xbd\xd1\x81\xd1\x8c\xd0\xba\xd0\xb0", "Ukrainian", "uk-UA", "ukrainian"},
    {"\xd8\xa7\xd9\x84\xd8\xb9\xd8\xb1\xd8\xa8\xd9\x8a\xd8\xa9", "Arabic", "ar", "arabic"},
    {"rom\xc3\xa2n\xc4\x83",                      "Romanian", "ro-RO", "romanian"},
    {"\xe0\xb9\x84\xe0\xb8\x97\xe0\xb8\xa2",      "Thai", "th-TH", "thai"},
    {"\xce\x95\xce\xbb\xce\xbb\xce\xb7\xce\xbd\xce\xb9\xce\xba\xce\xac", "Greek", "el-GR", "greek"},
    {"\xd0\xb1\xd1\x8a\xd0\xbb\xd0\xb3\xd0\xb0\xd1\x80\xd1\x81\xd0\xba\xd0\xb8", "Bulgarian", "bg-BG", "bulgarian"},
    {"\xd7\xa2\xd7\x91\xd7\xa8\xd7\x99\xd7\xaa", "Hebrew", "he-IL", "hebrew"},
    {"Ti\xe1\xba\xbfng Vi\xe1\xbb\x87t",         "Vietnamese", "vi-VN", "vietnamese"},
    {"slovensk\xc3\xbd",                          "Slovak", "sk-SK", "slovak"},
    {"srpski",                                    "Serbian", "sr-RS", "serbian"},
    {"hrvatski",                                  "Croatian", "hr-HR", "croatian"},
    {"eesti",                                     "Estonian", "et-EE", "estonian"},
    {"latvie\xc5\xa1u",                           "Latvian", "lv-LV", "latvian"},
    {"lietuvi\xc5\xb3",                           "Lithuanian", "lt-LT", "lithuanian"},
    {"catal\xc3\xa0",                             "Catalan", "ca-ES", "catalan"},
    {"Bahasa Indonesia",                          "Indonesian", "id-ID", "indonesian"},
};

// A language as magog shows it: in English if known, else as GOG names it.
static Str langenglish(Str gog)
{
    for (i32 i = 0; i < countof(langnames); i++) {
        Str name = langnames[i].gog;
        if (name == gog) {
            return langnames[i].english;
        }
    }
    return gog;
}

// Whether an installed game's language, as its registration names it
// (Inno's name, and a code such as en-US), is GOG's language gog. The
// code decides when there is one: exactly, or by its first part when
// only one language has it ("de-AT" is German, but "es" could be either
// Spanish).
static b32 langmatch(Str gog, Str inno, Str code)
{
    LangName const *row = 0;
    for (i32 i = 0; i < countof(langnames); i++) {
        Str name = langnames[i].gog;
        if (name == gog) {
            row = langnames + i;
            break;
        }
    }
    if (!row) {
        return inno.len && equalfold(gog, inno);
    } else if (code.len) {
        if (equalfold(row->code, code)) {
            return 1;
        }
        Str want = cut(code, '-').head;
        if (!equalfold(cut(row->code, '-').head, want)) {
            return 0;
        }
        for (i32 i = 0; i < countof(langnames); i++) {
            LangName const *o = langnames + i;
            Str english = o->english;
            if (equalfold(cut(o->code, '-').head, want) && !(english == row->english)) {
                return 0;  // another language shares it
            }
        }
        return 1;
    }
    return inno.len && equalfold(row->inno, inno);
}

// Inno's name of GOG's language, for /LANG, or null if unknown.
static Str langinno(Str gog)
{
    for (i32 i = 0; i < countof(langnames); i++) {
        Str name = langnames[i].gog;
        if (name == gog) {
            return langnames[i].inno;
        }
    }
    return {};
}

// A language's English name without its variant: "Chinese
// (Simplified)" is Chinese, "Portuguese (Brazil)" Portuguese.
static Str langbase(Str english)
{
    iz i = find(english, " (");
    return i<0 ? english : takehead(english, i);
}


// Languages in extras' names
//
// GOG gives extras no language: their names say it, as "manual (PL)",
// "(HU, PL)", "(Win/DE)", "(original game, English, Linux)", "Making
// Of - ENG", "Spellbook DE", "Language Patch - Polish" or "Russian
// localization (Fargus)".

struct LangWord {
    Str word;     // compared ignoring case
    Str english;  // as langbase gives it
};

// Codes of two or three letters count outside parentheses only in
// capitals, where "IT" or "ES" can't be an ordinary word.
static LangWord const langwords[] = {
    {"english",    "English"},   {"en",  "English"},   {"eng", "English"},
    {"german",     "German"},    {"deutsch", "German"},
    {"de",         "German"},    {"ger", "German"},    {"deu", "German"},
    {"french",     "French"},    {"fr",  "French"},    {"fra", "French"},
    {"fre",        "French"},
    {"spanish",    "Spanish"},   {"es",  "Spanish"},   {"spa", "Spanish"},
    {"esp",        "Spanish"},
    {"italian",    "Italian"},   {"it",  "Italian"},   {"ita", "Italian"},
    {"russian",    "Russian"},   {"ru",  "Russian"},   {"rus", "Russian"},
    {"polish",     "Polish"},    {"polski", "Polish"},
    {"pl",         "Polish"},    {"pol", "Polish"},
    {"czech",      "Czech"},     {"cz",  "Czech"},     {"cs",  "Czech"},
    {"cze",        "Czech"},
    {"hungarian",  "Hungarian"}, {"hu",  "Hungarian"}, {"hun", "Hungarian"},
    {"chinese",    "Chinese"},   {"zh",  "Chinese"},   {"zhs", "Chinese"},
    {"zht",        "Chinese"},   {"cn",  "Chinese"},
    {"japanese",   "Japanese"},  {"jp",  "Japanese"},  {"jpn", "Japanese"},
    {"korean",     "Korean"},    {"kr",  "Korean"},    {"kor", "Korean"},
    {"portuguese", "Portuguese"},{"pt",  "Portuguese"},{"brazilian", "Portuguese"},
    {"turkish",    "Turkish"},   {"tr",  "Turkish"},
    {"ukrainian",  "Ukrainian"}, {"ua",  "Ukrainian"}, {"ukr", "Ukrainian"},
    {"dutch",      "Dutch"},     {"swedish", "Swedish"},
    {"danish",     "Danish"},    {"finnish", "Finnish"},
    {"norwegian",  "Norwegian"}, {"greek",   "Greek"},
    {"romanian",   "Romanian"},  {"arabic",  "Arabic"},
};

// Words that may stand beside languages in a parenthesized list.
static Str const langquals[] = {
    "and", "win", "windows", "linux", "mac", "osx", "macos", "original",
    "game", "optional", "legacy", "version", "simplified", "traditional",
    "only", "edition", "language", "languages",
};

// Words after a full language name that make it the extra's language.
static Str const langnouns[] = {
    "localization", "localisation", "language", "translation", "patch",
    "version", "manual", "voices", "subtitles",
};

static Str langword(Str w)
{
    for (i32 i = 0; i < countof(langwords); i++) {
        if (equalfold(w, langwords[i].word)) {
            return langwords[i].english;
        }
    }
    return {};
}

static b32 oneof(Str w, Str const *set, i32 n)
{
    for (i32 i = 0; i < n; i++) {
        if (equalfold(w, set[i])) return 1;
    }
    return 0;
}

static b32 capitals(Str w)
{
    for (iz i = 0; i < w.len; i++) {
        if (w[i]<'A' || w[i]>'Z') return 0;
    }
    return 1;
}

enum { EXTRALANGS_MAX = 8 };

struct ExtraLangs {
    Str lang[EXTRALANGS_MAX];  // English, as langbase gives it
    i32 len;
};

static void addlang(ExtraLangs *r, Str lang)
{
    for (i32 i = 0; i < r->len; i++) {
        if (r->lang[i] == lang) return;
    }
    if (r->len < EXTRALANGS_MAX) {
        r->lang[r->len++] = lang;
    }
}

static b32 wordbyte(u8 c)
{
    return alnum(c) || c>=0x80;
}

// The next word at or after i, and where it ends; an empty word at the
// end, and whether a '-' came before it.
struct Word {
    Str w;
    iz  end;
    b32 dash;
};

static Word nextword(Str s, iz i)
{
    Word r = {};
    for (; i<s.len && !wordbyte(s[i]); i++) {
        r.dash |= s[i] == '-';
    }
    iz beg = i;
    for (; i<s.len && wordbyte(s[i]); i++) {}
    r.w   = span(s.data+beg, s.data+i);
    r.end = i;
    return r;
}

// The languages an extra's name gives, if any. A parenthesized group
// counts when every word in it is a language or a word such as
// "Windows" or "original game"; after "AKA" the rest is a title.
static ExtraLangs extralangs(Str name)
{
    ExtraLangs r = {};
    if (!name.len) {
        return r;
    }

    // Parenthesized lists
    for (iz i = 0; i < name.len; i++) {
        if (name[i] != '(') continue;
        iz end = i + 1;
        for (; end<name.len && name[end]!=')'; end++) {}
        Str        group = span(name.data+i+1, name.data+end);
        ExtraLangs found = {};
        b32        ok    = 1;
        for (Word w = nextword(group, 0); w.w.len; w = nextword(group, w.end)) {
            Str lang = langword(w.w);
            if (lang.len) {
                addlang(&found, lang);
            } else if (equalfold(w.w, "aka")) {
                break;
            } else if (!oneof(w.w, langquals, countof(langquals))) {
                ok = 0;
                break;
            }
        }
        for (i32 k = 0; ok && k < found.len; k++) {
            addlang(&r, found.lang[k]);
        }
        i = end;
    }

    // Words anywhere: a capitalized code ("Spellbook DE"), a full name
    // before a noun ("Russian localization") or last after a dash
    // ("Language Patch - Polish")
    for (Word w = nextword(name, 0); w.w.len;) {
        Word next = nextword(name, w.end);
        Str  lang = langword(w.w);
        if (lang.len) {
            b32 code = w.w.len <= 3;
            if (code ? capitals(w.w)
                     : oneof(next.w, langnouns, countof(langnouns)) ||
                       (w.dash && !next.w.len)) {
                addlang(&r, lang);
            }
        }
        w = next;
    }
    return r;
}

// Audio formats an extra's name or file name gives, as AUDIO_* bits.
enum {
    AUDIO_MP3  = 1<<0,
    AUDIO_FLAC = 1<<1,
    AUDIO_WAV  = 1<<2,
    AUDIO_OGG  = 1<<3,
};

static i32 audioformats(Str s)
{
    i32 r = 0;
    // Underscores separate words too, as file names join them
    for (Word w = nextword(s, 0); w.w.len; w = nextword(s, w.end)) {
        r |= equalfold(w.w, "mp3")  ? AUDIO_MP3  : 0;
        r |= equalfold(w.w, "flac") ? AUDIO_FLAC : 0;
        r |= equalfold(w.w, "wav")  ? AUDIO_WAV  : 0;
        r |= equalfold(w.w, "ogg")  ? AUDIO_OGG  : 0;
    }
    return r;
}
