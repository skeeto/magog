// Fonts: Roboto Medium for text, JetBrains Mono for file names and the
// transfers, both with Codicons merged in for icons, embedded in the exe
// and rasterized by ImGui's stb_truetype loader as glyphs are first drawn
//
// Text is 15 px and secondary text 13 px, at a scale of 1. Language
// names are shown in English (langs.cpp), so neither CJK nor Cyrillic
// is needed. Sources and licenses: assets/FONTS.
//
// This is free and unencumbered software released into the public domain.

// clang calls #embed an extension before C++26
#ifdef __clang__
#  pragma clang diagnostic push
#  pragma clang diagnostic ignored "-Wc23-extensions"
#endif
static u8 const robotottf[] = {
    #embed "../assets/Roboto-Medium.ttf"
};
static u8 const monottf[] = {
    #embed "../assets/JetBrainsMono-Regular.ttf"
};
static u8 const codiconttf[] = {
    #embed "../assets/codicon.ttf"
};
#ifdef __clang__
#  pragma clang diagnostic pop
#endif

enum : i32 {
    FONT_BODY  = 15,  // px at a scale of 1
    FONT_SMALL = 13,
};

// Codicon glyphs (Appendix C of the plan), as UTF-8
#define ICON_SYNC      "\xee\xa9\xb7"  // U+EA77, sync
#define ICON_DOWNLOAD  "\xee\xab\x82"  // U+EAC2, cloud-download
#define ICON_PAUSE     "\xee\xab\x91"  // U+EAD1, debug-pause
#define ICON_PLAY      "\xee\xac\xac"  // U+EB2C, play
#define ICON_STOP      "\xee\xab\x97"  // U+EAD7, debug-stop
#define ICON_RETRY     "\xee\xab\x92"  // U+EAD2, debug-restart
#define ICON_SEARCH    "\xee\xa9\xad"  // U+EA6D, search
#define ICON_FILTER    "\xee\xab\xb1"  // U+EAF1, filter
#define ICON_FILTERON  "\xee\xaf\x8e"  // U+EBCE, filter-filled
#define ICON_GEAR      "\xee\xad\x91"  // U+EB51, settings-gear
#define ICON_FOLDER    "\xee\xab\xb7"  // U+EAF7, folder-opened
#define ICON_RIGHT     "\xee\xaa\xb6"  // U+EAB6, chevron-right
#define ICON_DOWN      "\xee\xaa\xb4"  // U+EAB4, chevron-down
#define ICON_DONE      "\xee\xae\xb3"  // U+EBB3, pass-filled
#define ICON_ERROR     "\xee\xaa\x87"  // U+EA87, error
#define ICON_WARNING   "\xee\xa9\xac"  // U+EA6C, warning
#define ICON_HISTORY   "\xee\xaa\x82"  // U+EA82, history
#define ICON_ARCHIVE   "\xee\xaa\x98"  // U+EA98, archive
#define ICON_TRASH     "\xee\xaa\x81"  // U+EA81, trash
#define ICON_EXTERNAL  "\xee\xac\x94"  // U+EB14, link-external
#define ICON_ACCOUNT   "\xee\xae\x99"  // U+EB99, account
#define ICON_SIGNIN    "\xee\xa9\xaf"  // U+EA6F, sign-in
#define ICON_SIGNOUT   "\xee\xa9\xae"  // U+EA6E, sign-out
#define ICON_LOCK      "\xee\xa9\xb5"  // U+EA75, lock
#define ICON_GALAXY    "\xee\xac\x8b"  // U+EB0B, issue-reopened
#define ICON_SHIELD    "\xee\xad\x93"  // U+EB53, shield
#define ICON_IGNORE    "\xee\xab\xa7"  // U+EAE7, eye-closed
#define ICON_BOOK      "\xee\xaa\xa4"  // U+EAA4, book
#define ICON_MUSIC     "\xee\xb0\x9b"  // U+EC1B, music
#define ICON_MEDIA     "\xee\xab\xaa"  // U+EAEA, file-media
#define ICON_ZIP       "\xee\xab\xaf"  // U+EAEF, file-zip
#define ICON_PACKAGE   "\xee\xac\xa9"  // U+EB29, package
#define ICON_CLOSE     "\xee\xa9\xb6"  // U+EA76, close

struct Fonts {
    ImFont *body;  // Roboto, with Codicons, then JetBrains Mono
    ImFont *mono;  // JetBrains Mono, with Codicons
};

static ImFont *addfont(u8 const *data, iz len, f32 size, b32 merge)
{
    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = 0;
    cfg.MergeMode            = merge != 0;
    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF((void *)data, (i32)len, size, &cfg);
}

// Codicons over their own range alone. Its glyphs stand on the baseline
// as tall as the em: smaller and lower, an icon's ink sits centered on
// the text's line, as in prospero.
static void addicons(void)
{
    static ImWchar const range[] = {0xea60, 0xf102, 0};
    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = 0;
    cfg.MergeMode            = 1;
    cfg.GlyphRanges          = range;
    cfg.GlyphOffset          = ImVec2(0, 2);
    ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
        (void *)codiconttf, (i32)countof(codiconttf), 13, &cfg
    );
}

static Fonts loadfonts(void)
{
    Fonts f = {};
    f.body = addfont(robotottf, countof(robotottf), FONT_BODY, 0);
    addicons();
    // A fallback for what Roboto lacks, arrows among them
    addfont(monottf, countof(monottf), FONT_BODY, 1);
    f.mono = addfont(monottf, countof(monottf), FONT_BODY, 0);
    addicons();
    return f;
}
