// Themes: the light and dark palettes, and which is in effect
//
// Colors are written 0xRRGGBB and stored as ImGui packs them (ABGR,
// opaque), by rgb(). Status pills are opaque: a status color on its
// own pill background. Text reaches 4.5:1 and indicators (the accent,
// checkbox borders, the bar's fill on its track) 3:1 against what they
// are drawn on, in both themes, as theme_test checks. After prospero's
// src/theme.cpp, with the plan's palettes (Appendix A).
//
// This is free and unencumbered software released into the public domain.

static constexpr u32 rgb(u32 c)
{
    return 0xff000000u | (c&0xff)<<16 | (c&0xff00) | (c>>16&0xff);
}

enum : i32 {
    TONE_OK,
    TONE_UPDATE,
    TONE_AMBER,
    TONE_BAD,
    TONE_OLD,
    TONE_DIM,     // neutral: drawn in dim text on the stripe
    TONE_COUNT,
};

struct Palette {
    b32 dark;
    u32 clear;       // behind everything
    u32 panel;
    u32 stripe;      // alternate rows, the toolbar
    u32 selrow;
    u32 hover;
    u32 press;
    u32 xfer;        // the transfers panel, the status bar
    u32 text;
    u32 dim;
    u32 accent;
    u32 checkborder;
    u32 frame;       // fields' backgrounds
    u32 framehover;
    u32 border;
    u32 btn;         // secondary buttons
    u32 btnhover;
    u32 btnpress;
    u32 primary;     // the primary button, with white text
    u32 primaryhover;
    u32 primarypress;
    u32 primarytext;
    u32 tone[TONE_COUNT];    // a status's text
    u32 pill[TONE_COUNT];    // its pill's background
    u32 bartrack;
    u32 barfill;
    u32 barpaused;
    u32 barlabelfill;  // a bar's label over its fill
    u32 barlabeltrack; // and over its track
    u32 scroll;
    u32 scrollhover;
    u32 scrollpress;
};

static Palette const lightpal = {
    .dark          = 0,
    .clear         = rgb(0xf0f0f0),
    .panel         = rgb(0xf0f0f0),
    .stripe        = rgb(0xe9e9ec),
    .selrow        = rgb(0xbad4f3),
    .hover         = rgb(0xcee0f6),
    .press         = rgb(0xa9c8ee),
    .xfer          = rgb(0xe6e7ea),
    .text          = rgb(0x1b1b1f),
    .dim           = rgb(0x545458),
    .accent        = rgb(0x0067c0),
    .checkborder   = rgb(0x6a6a70),
    .frame         = rgb(0xffffff),
    .framehover    = rgb(0xf6f8fb),
    .border        = rgb(0xc4c4ca),
    .btn           = rgb(0xdfdfe4),
    .btnhover      = rgb(0xd2d3d9),
    .btnpress      = rgb(0xc5c6cd),
    .primary       = rgb(0x005fb8),
    .primaryhover  = rgb(0x0054a6),
    .primarypress  = rgb(0x004891),
    .primarytext   = rgb(0xffffff),
    .tone = {
        rgb(0x10642a), rgb(0x0050b0), rgb(0x7d4e00), rgb(0xa81822),
        rgb(0x6634a0), rgb(0x545458),
    },
    .pill = {
        rgb(0xccdad0), rgb(0xcad6e6), rgb(0xded6ca), rgb(0xe4cdcf),
        rgb(0xdad2e3), rgb(0xdcdce0),
    },
    .bartrack      = rgb(0xd4d6dc),
    .barfill       = rgb(0x1c68cc),
    .barpaused     = rgb(0x6c727c),
    .barlabelfill  = rgb(0xffffff),
    .barlabeltrack = rgb(0x000000),
    .scroll        = rgb(0xb8b8be),
    .scrollhover   = rgb(0x9e9ea6),
    .scrollpress   = rgb(0x86868f),
};

static Palette const darkpal = {
    .dark          = 1,
    .clear         = rgb(0x0f0f10),
    .panel         = rgb(0x0f0f10),
    .stripe        = rgb(0x161619),
    .selrow        = rgb(0x203a59),
    .hover         = rgb(0x1c2e46),
    .press         = rgb(0x26466c),
    .xfer          = rgb(0x222428),
    .text          = rgb(0xe8e8eb),
    .dim           = rgb(0xa8a8ac),
    .accent        = rgb(0x6eaaf0),
    .checkborder   = rgb(0x8e9098),
    .frame         = rgb(0x1e1f23),
    .framehover    = rgb(0x26282d),
    .border        = rgb(0x3a3b41),
    .btn           = rgb(0x2a2b30),
    .btnhover      = rgb(0x34363c),
    .btnpress      = rgb(0x3e4047),
    .primary       = rgb(0x1862b8),
    .primaryhover  = rgb(0x1e6cc8),
    .primarypress  = rgb(0x1254a0),
    .primarytext   = rgb(0xffffff),
    .tone = {
        rgb(0x6ec878), rgb(0x6eaaf0), rgb(0xebb450), rgb(0xfa8484),
        rgb(0xbe96fa), rgb(0xa8a8ac),
    },
    .pill = {
        rgb(0x1e2d21), rgb(0x1e2834), rgb(0x32291a), rgb(0x352223),
        rgb(0x2b2535), rgb(0x232327),
    },
    .bartrack      = rgb(0x2e3036),
    .barfill       = rgb(0x64a0f2),
    .barpaused     = rgb(0x969aa2),
    .barlabelfill  = rgb(0x060a10),
    .barlabeltrack = rgb(0xebebeb),
    .scroll        = rgb(0x3e3f45),
    .scrollhover   = rgb(0x50525a),
    .scrollpress   = rgb(0x62646c),
};

// Behind an icon still loading: a tint by the game, a white letter on it
static u32 const icontints[] = {
    rgb(0x8e3b46), rgb(0x7a4f1d), rgb(0x2f6b3a), rgb(0x1f5f7a),
    rgb(0x34508c), rgb(0x5b3f8f), rgb(0x7d3c78), rgb(0x4f5b66),
};

enum : i32 {
    THEME_SYSTEM,
    THEME_LIGHT,
    THEME_DARK,
};

static Str themenames[] = {"system", "light", "dark"};

static Palette const *themepalette(i32 theme, b32 sysdark)
{
    b32 dark = theme==THEME_DARK || (theme==THEME_SYSTEM && sysdark);
    return dark ? &darkpal : &lightpal;
}

static i32 parsetheme(Str s)
{
    for (i32 i = 0; i < countof(themenames); i++) {
        if (s == themenames[i]) return i;
    }
    return THEME_SYSTEM;
}


// WCAG 2 contrast, for the tests and for picking a letter's color

static f64 srgblinear(u32 v)
{
    f64 c = (f64)v / 255;
    if (c <= 0.04045) {
        return c / 12.92;
    }
    // ((c + 0.055)/1.055)^2.4 without libm: x^2 times x^0.4, the
    // latter by Newton's method on y^5 = x^2
    f64 x  = (c + 0.055) / 1.055;
    f64 x2 = x * x;
    f64 y  = 1;  // from above, where Newton converges monotonically
    for (i32 i = 0; i < 40; i++) {
        y -= (y*y*y*y*y - x2) / (5*y*y*y*y);
    }
    return x2 * y;
}

// Relative luminance of a packed color (ImGui's ABGR)
static f64 luminance(u32 c)
{
    f64 r = srgblinear(c     & 0xff);
    f64 g = srgblinear(c>>8  & 0xff);
    f64 b = srgblinear(c>>16 & 0xff);
    return 0.2126*r + 0.7152*g + 0.0722*b;
}

static f64 contrast(u32 a, u32 b)
{
    f64 x = luminance(a) + 0.05;
    f64 y = luminance(b) + 0.05;
    return x>y ? x/y : y/x;
}
