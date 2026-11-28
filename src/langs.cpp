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
};

static LangName const langnames[] = {
    {"English",                                   "English"},
    {"Deutsch",                                   "German"},
    {"fran\xc3\xa7" "ais",                        "French"},
    {"espa\xc3\xb1ol",                            "Spanish"},
    {"Espa\xc3\xb1ol (AL)",                       "Spanish (Latin America)"},
    {"italiano",                                  "Italian"},
    {"\xd1\x80\xd1\x83\xd1\x81\xd1\x81\xd0\xba\xd0\xb8\xd0\xb9", "Russian"},
    {"polski",                                    "Polish"},
    {"\xc4\x8d" "esk\xc3\xbd",                    "Czech"},
    {"\xe4\xb8\xad\xe6\x96\x87(\xe7\xae\x80\xe4\xbd\x93)", "Chinese (Simplified)"},
    {"\xe4\xb8\xad\xe6\x96\x87(\xe7\xb9\x81\xe9\xab\x94)", "Chinese (Traditional)"},
    {"\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e",      "Japanese"},
    {"\xed\x95\x9c\xea\xb5\xad\xec\x96\xb4",      "Korean"},
    {"svenska",                                   "Swedish"},
    {"Portugu\xc3\xaas do Brasil",                "Portuguese (Brazil)"},
    {"portugu\xc3\xaas",                          "Portuguese"},
    {"magyar",                                    "Hungarian"},
    {"Dansk",                                     "Danish"},
    {"nederlands",                                "Dutch"},
    {"suomi",                                     "Finnish"},
    {"T\xc3\xbcrk\xc3\xa7" "e",                   "Turkish"},
    {"norsk",                                     "Norwegian"},
    {"y\xd0\xba\xd1\x80\xd0\xb0\xd1\x97\xd0\xbd\xd1\x81\xd1\x8c\xd0\xba\xd0\xb0", "Ukrainian"},
    {"\xd1\x83\xd0\xba\xd1\x80\xd0\xb0\xd1\x97\xd0\xbd\xd1\x81\xd1\x8c\xd0\xba\xd0\xb0", "Ukrainian"},
    {"\xd8\xa7\xd9\x84\xd8\xb9\xd8\xb1\xd8\xa8\xd9\x8a\xd8\xa9", "Arabic"},
    {"rom\xc3\xa2n\xc4\x83",                      "Romanian"},
    {"\xe0\xb9\x84\xe0\xb8\x97\xe0\xb8\xa2",      "Thai"},
    {"\xce\x95\xce\xbb\xce\xbb\xce\xb7\xce\xbd\xce\xb9\xce\xba\xce\xac", "Greek"},
    {"\xd0\xb1\xd1\x8a\xd0\xbb\xd0\xb3\xd0\xb0\xd1\x80\xd1\x81\xd0\xba\xd0\xb8", "Bulgarian"},
    {"\xd7\xa2\xd7\x91\xd7\xa8\xd7\x99\xd7\xaa", "Hebrew"},
    {"Ti\xe1\xba\xbfng Vi\xe1\xbb\x87t",         "Vietnamese"},
    {"slovensk\xc3\xbd",                          "Slovak"},
    {"srpski",                                    "Serbian"},
    {"hrvatski",                                  "Croatian"},
    {"eesti",                                     "Estonian"},
    {"latvie\xc5\xa1u",                           "Latvian"},
    {"lietuvi\xc5\xb3",                           "Lithuanian"},
    {"catal\xc3\xa0",                             "Catalan"},
    {"Bahasa Indonesia",                          "Indonesian"},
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
