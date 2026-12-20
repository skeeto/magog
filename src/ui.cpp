// Screens: sign-in, first-run setup, and the main view with its toolbar,
// view tabs, game table, status bar, settings and dialogs
//
// Everything is drawn into one window covering the viewport. The game
// table's rows differ in height, so it is clipped by hand: rows above
// and below the visible part become one spacer row each. What a row is
// comes from view.cpp; this file only draws it and takes input.
//
// This is free and unencumbered software released into the public domain.

enum : i32 {
    COL_CHECK,
    COL_TITLE,
    COL_STATUS,
    COL_FETCH,
    COL_BUILT,
    COL_COUNT,
};

enum : i32 { CHECK_INDENT = 12 };  // a set's checkbox under its game's (logical px)

static Str const gogsite = "https://www.gog.com";

// Downloads, defined further down
static b32        writable(Gui *);
static void       notice(Gui *, Str, i32);
static void       openaction(Gui *, Slice<i32>);
static void       openallow(Gui *);
static Str        allowsummary(Gui *, Arena *);
static void       openconfirm(Gui *, Slice<i32>, b32);
static Slice<i32> rowsets(Gui *, Arena *, Row *);
static Slice<i32> rowgalaxy(Gui *, Arena *, Row *);
static void       openadopt(Gui *, Slice<i32>);
static void       rowverify(Gui *, Row *);
static Slice<i32> rowlocal(Gui *, Arena *, Row *);
static Str        rowignorekey(Gui *, Arena *, Row *);
static void       toggleignore(Gui *, Str);
static void       progressbar(Gui *, f32, f64, b32, b32);
static f32        xfersheight(Gui *);

static f32 smallsize(Gui *)
{
    return FONT_SMALL;
}

static f32 smallline(Gui *g)
{
    return smallsize(g) * g->scale;
}

// Put the next item, itemh tall, in the middle of the row's height.
static void vcenter(Gui *g, f32 itemh)
{
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(p.x, g->rowtop + (g->rowh - itemh)/2));
}

static void pushsmall(Gui *g)
{
    ImGui::PushFont(g->fonts.body, smallsize(g));
}

static void popfont(void)
{
    ImGui::PopFont();
}

static Str gamekey(Arena *a, i64 id)
{
    Buf b(a, 24);
    print(&b, id);
    return finish(&b);
}

static Str setselkey(Arena *a, Library *lib, i32 set)
{
    FileSet *s = &lib->sets[set];
    Buf      b(a, 64 + s->key.len);
    print(&b, lib->games[s->game].id);
    putbyte(&b, ':');
    print(&b, s->key);
    return finish(&b);
}

static b32 getflag(Map<b32> **m, Str key)
{
    b32 *v = upsert(m, key, 0);
    return v && *v;
}

static void setflag(Map<b32> **m, Arena *perm, Str key, b32 on)
{
    b32 *v = upsert(m, key, 0);
    if (!v) {
        v = upsert(m, clone(perm, key), perm);
    }
    *v = on;
}

static b32 isexpanded(void *ctx, i32 game)
{
    Gui *g = (Gui *)ctx;
    Arena a = g->frame;
    return getflag(&g->expanded, gamekey(&a, g->libsnap->lib.games[game].id));
}

static b32 issetselected(void *ctx, i32 set)
{
    Gui  *g = (Gui *)ctx;
    Arena a = g->frame;
    return getflag(&g->selected, setselkey(&a, &g->libsnap->lib, set));
}

static void toggleexpand(Gui *g, i32 game)
{
    Arena a   = g->frame;
    Str   key = gamekey(&a, g->libsnap->lib.games[game].id);
    setflag(&g->expanded, &g->perm, key, !getflag(&g->expanded, key));
}

static void selectset(Gui *g, i32 set, b32 on)
{
    if (!setcheckable(&g->view, set)) {
        return;
    }
    Arena a = g->frame;
    setflag(&g->selected, &g->perm, setselkey(&a, &g->libsnap->lib, set), on);
    g->selgen++;
}

static void selectgame(Gui *g, i32 game, b32 on)
{
    View *v = &g->view;
    for (i32 si = v->setbeg[game]; si < v->setbeg[game+1]; si++) {
        selectset(g, si, on);
    }
}

static ActionSum selectionsum_(Gui *g, Slice<i32> games);

// Selected sets, fetchable, over the given games. Over the listing it is
// kept until the listing or the selection changes.
static ActionSum selectionsum(Gui *g, Slice<i32> games)
{
    Listing *l      = &g->listing;
    b32      listed = games.data==l->shown && games.len==l->games.len;
    if (!listed) {
        return selectionsum_(g, games);
    } else if (g->sumgen[0]!=l->gen || g->sumgen[1]!=g->selgen) {
        g->sum       = selectionsum_(g, games);
        g->sumgen[0] = l->gen;
        g->sumgen[1] = g->selgen;
    }
    return g->sum;
}

static ActionSum selectionsum_(Gui *g, Slice<i32> games)
{
    View     *v   = &g->view;
    Library  *lib = v->lib;
    ActionSum r   = {};
    for (iz i = 0; i < games.len; i++) {
        i32 gi    = games[i];
        b32 taken = 0;
        for (i32 si = v->setbeg[gi]; si < v->setbeg[gi+1]; si++) {
            if (!setcheckable(v, si) || !issetselected(g, si)) continue;
            FileSet *s = &lib->sets[si];
            taken = 1;
            r.sets++;
            for (i32 m = 0; m < s->nmember; m++) {
                i32 fi = lib->members[s->member+m];
                if (fetchable(v->cat[fi])) {
                    r.files++;
                    r.bytes += lib->files[fi].bytes>0 ? lib->files[fi].bytes : 0;
                }
            }
        }
        r.games += taken;
    }
    return r;
}

// Whether the view's action takes the checked sets: always where there
// is nothing else to take, and in Updates and Missing once any is.
// Installed has no checks.
static b32 byselection(Gui *g, Slice<i32> games)
{
    if (g->tab == VIEW_INSTALLED) {
        return 0;
    }
    return g->tab==VIEW_DOWNLOADED || g->tab==VIEW_ALL ||
           (g->tab!=VIEW_OLD && selectionsum(g, games).sets>0);
}


// Drawing pieces

// A rounded pill of a tone, at the cursor, as one item.
static void pill(Gui *g, Str s, i32 tone)
{
    ImDrawList *dl  = ImGui::GetWindowDrawList();
    pushsmall(g);
    ImVec2 ts  = ImGui::CalcTextSize((char *)s.data, (char *)s.data+s.len);
    ImVec2 pad = ImVec2(px(g, 7), px(g, 2));
    ImVec2 p   = ImGui::GetCursorScreenPos();
    ImVec2 q   = ImVec2(p.x+ts.x+2*pad.x, p.y+ts.y+2*pad.y);
    dl->AddRectFilled(p, q, g->pal->pill[tone], (q.y-p.y)/2);
    dl->AddText(ImVec2(p.x+pad.x, p.y+pad.y), g->pal->tone[tone],
                (char *)s.data, (char *)s.data+s.len);
    ImGui::Dummy(ImVec2(q.x-p.x, q.y-p.y));
    popfont();
}

// A small outlined chip, such as an OS's: WIN, MAC, LNX.
static void chip(Gui *g, Str s)
{
    ImDrawList *dl  = ImGui::GetWindowDrawList();
    pushsmall(g);
    ImVec2 ts  = ImGui::CalcTextSize((char *)s.data, (char *)s.data+s.len);
    ImVec2 pad = ImVec2(px(g, 4), px(g, 1));
    ImVec2 p   = ImGui::GetCursorScreenPos();
    ImVec2 q   = ImVec2(p.x+ts.x+2*pad.x, p.y+ts.y+2*pad.y);
    dl->AddRect(p, q, g->pal->dim, px(g, 3), px(g, 1));
    dl->AddText(ImVec2(p.x+pad.x, p.y+pad.y), g->pal->dim,
                (char *)s.data, (char *)s.data+s.len);
    ImGui::Dummy(ImVec2(q.x-p.x, q.y-p.y));
    popfont();
}

// The primary button, filled with the accent, white text.
static b32 primarybutton(Gui *g, char *label, b32 enabled)
{
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, g->pal->primary);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, g->pal->primaryhover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, g->pal->primarypress);
    ImGui::PushStyleColor(ImGuiCol_Text, g->pal->primarytext);
    b32 r = ImGui::Button(label);
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();
    return r;
}

// A square button of one icon, its ink centered: a Codicon's advance
// and baseline, which a text label is placed by, don't center it.
static b32 iconbutton(char const *id, char const *glyph, f32 side)
{
    b32    r  = ImGui::Button(id, ImVec2(side, side));
    ImVec2 lo = ImGui::GetItemRectMin();
    ImVec2 hi = ImGui::GetItemRectMax();
    u32    cp = 0;
    ImTextCharFromUtf8(&cp, glyph, 0);
    ImFontGlyph *gl = ImGui::GetFontBaked()->FindGlyph((ImWchar)cp);
    if (gl) {
        f32 x = __builtin_floorf((lo.x+hi.x)/2 - (gl->X0+gl->X1)/2 + 0.5f);
        f32 y = __builtin_floorf((lo.y+hi.y)/2 - (gl->Y0+gl->Y1)/2 + 0.5f);
        ImGui::GetWindowDrawList()->AddText(ImVec2(x, y), ImGui::GetColorU32(ImGuiCol_Text), glyph);
    }
    return r;
}

static void tooltip(Str s)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::BeginTooltip();
        text(s);
        ImGui::EndTooltip();
    }
}

// The window's right edge for content, in window coordinates.
static f32 contentright(void)
{
    return ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x;
}

// A checkbox over a b32.
static b32 checkbox(char const *label, b32 *v)
{
    Gui *g  = (Gui *)ImGui::GetIO().UserData;
    bool on = *v != 0;
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, px(g, 1));
    ImGui::PushStyleColor(ImGuiCol_Border, g->pal->checkborder);
    b32 r = ImGui::Checkbox(label, &on);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    *v = on;
    return r;
}

// A checkbox of three states (0 none, 1 some, 2 all), true when clicked.
static b32 tricheck(char *id, i32 state)
{
    Gui *g  = (Gui *)ImGui::GetIO().UserData;
    bool on = state == 2;
    ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, state == 1);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, px(g, 1));
    ImGui::PushStyleColor(ImGuiCol_Border, g->pal->checkborder);
    b32 r = ImGui::Checkbox(id, &on);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::PopItemFlag();
    return r;
}

static void printdatems(Buf *b, i64 ms)
{
    Civil c = civil(ms);
    print(b, c.year);
    putbyte(b, '-');
    printpad(b, c.month, 2);
    putbyte(b, '-');
    printpad(b, c.day, 2);
}


// The library folder

// Whether root can be shown: it exists, it is no fixture opened without
// --fixture, and the data folder isn't inside it.
static void uicheckroot(Gui *g)
{
    Arena a    = g->frame;
    Str   root = g->root;
    g->rooterr = {};
    Str marker = join(&a, root, ".magog-fixture");
    Str data   = slashes(foldcase(&a, g->app->datadir));
    Str froot  = slashes(foldcase(&a, root));
    if (root.len > ROOT_BYTES) {
        g->rooterr = "This folder's path is too long for Magog: choose another.";
    } else if (!os_stat(g->os, a, root).isdir) {
        Buf b(&g->perm, 64 + root.len);
        print(&b, root);
        print(&b, " is not available: connect it, or choose another folder.");
        g->rooterr = finish(&b);
    } else if (os_stat(g->os, a, marker).exists && !g->fixture) {
        g->rooterr = "This folder is a test fixture: open it with --fixture.";
    } else if (startswith(data, froot) && (data.len==froot.len ||
               data[froot.len]=='/' || froot[froot.len-1]=='/')) {
        g->rooterr = "Magog's data folder is inside this folder: choose another.";
    }
    g->freebytes = g->rooterr.len ? -1 : os_diskfree(g->os, a, root);
}

// The install folder picked: kept if games can go there.
static void uipickedinstall(Gui *g, Str path)
{
    Arena a    = g->frame;
    Str   root = installroot(&a, path);
    Str   gal  = g->instsnap ? g->instsnap->inst.galaxy : Str{};
    Str   why  = rootwhy(root, instpath(&a, g->root), instpath(&a, g->app->datadir), gal);
    if (why.len) {
        notice(g, concat(&a, concat(&a, "Not changed: ", why), "."), TONE_AMBER);
        return;
    }
    Config c = g->config;
    c.installdir = clone(&g->perm, root);
    if (saveconfig(g->app, a, c)) {
        g->config = c;
    } else {
        notice(g, "Could not save config.json.", TONE_BAD);
    }
}

// Show the library folder at path, with the filter saved for it, if
// the downloads into the folder shown can stop.
static void openlibrary(Gui *g, Str path)
{
    if (!stopqueue(g)) {
        notice(g, "Finish or remove the downloads first: they belong to this folder.",
               TONE_AMBER);
        return;
    }
    keepfilter(g);  // for the folder left
    g->root   = scanroot(&g->perm, clone(&g->perm, path));
    g->oldsel = 0;  // its paths are this folder's
    uicheckroot(g);
    if (!g->rootforced && !g->rooterr.len && !g->config.err.len) {
        // The picked folder goes first, keeping its entry (and what it
        // allows) if it had one; the other folders stay behind it.
        LibConfig lc = {};
        lc.root = g->root;
        for (iz i = 0; i < g->config.libs.len; i++) {
            if (sameroot(g->config.libs[i].root, g->root)) {
                lc = g->config.libs[i];
            }
        }
        Config c = g->config;  // the rest of it kept
        c.libs = {};
        c.libs = push(&g->perm, c.libs, lc);
        for (iz i = 0; i < g->config.libs.len; i++) {
            if (!sameroot(g->config.libs[i].root, g->root)) {
                c.libs = push(&g->perm, c.libs, g->config.libs[i]);
            }
        }
        g->config = c;
        if (g->lock >= 0) {
            saveconfig(g->app, g->frame, c);  // else read again with the lock
        }
    }
    if (usefilter(g)) {
        g->filtered = 1;  // perhaps showing files no sync has named
        g->cursor   = -1;
    }
    release(g->scansnap);
    g->scansnap = 0;
    g->hasview  = 0;
    startscan(g);
    startqueue(g);
}

static void uipicked(Gui *g, Str path)
{
    if (!path.len) {
        return;  // cancelled
    } else if (g->pickmode == PICK_INSTALL) {
        uipickedinstall(g, path);
    } else {
        openlibrary(g, path);
    }
}

// Open the folder picker for the library folder, or where games install.
static void pickfolder(Gui *g, i32 mode = PICK_LIBRARY)
{
    if (g->picking) {
        return;
    }
    Arena a  = g->frame;
    Str   at = g->root.len ? clone(&a, g->root) : Str{};
    Str   title = "Choose the folder with your GOG installers";
    if (mode == PICK_INSTALL) {
        at    = clone(&a, g->config.installdir.len ? g->config.installdir : INSTALL_ROOT);
        title = "Choose the folder games install into";
    }
    g->pickmode = mode;
    g->picking  = os_guipickdir(g->os, g, a, title, at);
}


// Sign-in and setup

static void centered(Gui *g, f32 width)
{
    f32 avail = ImGui::GetContentRegionAvail().x;
    f32 x     = (avail - px(g, width)) / 2;
    if (x > 0) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + x);
    }
}

static void uisignin(Gui *g)
{
    ImGui::Dummy(ImVec2(0, px(g, 60)));
    f32 w = 520;
    centered(g, w);
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + px(g, w));
    ImGui::PushFont(g->fonts.body, 22);
    text("Sign in to GOG");
    ImGui::PopFont();
    ImGui::Spacing();
    text("Magog reads your GOG library to compare it with the installers "
         "you have downloaded. GOG's sign-in page opens in your browser. "
         "Once signed in, GOG shows a blank page: copy its address from "
         "the address bar, and Magog notices it on the clipboard.");
    ImGui::Spacing();
    if (primarybutton(g, (char *)ICON_SIGNIN "  Open GOG's sign-in page", !g->loggingin)) {
        g->signerr = {};
        if (!os_openurl(g->os, g->frame, AUTH_URL)) {
            g->signerr = "Could not open a browser.";
        } else {
            g->watching   = 1;
            g->clipseq    = os_clipseq(g->os);
            g->watchuntil = os_ticks(g->os) + CLIP_WATCH;
            os_guiclipwatch(g->os, 1);
        }
    }
    if (g->loggingin) {
        textcolor("Signing in\xe2\x80\xa6", g->pal->dim);
    } else if (g->watching) {
        textcolor("Watching the clipboard for GOG's address\xe2\x80\xa6", g->pal->dim);
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    text("Or paste the address here:");
    ImGui::SetNextItemWidth(px(g, w) - px(g, 90));
    b32 enter = ImGui::InputText("##paste", g->paste, sizeof(g->paste),
                                 ImGuiInputTextFlags_Password|ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    b32 go = ImGui::Button("Sign in") || enter;
    if (go && !g->loggingin) {
        Arena a    = g->frame;
        Str   code = logincode(&a, cstr(g->paste));
        if (!code.len) {
            g->signerr = "That isn't the address of GOG's page after signing in.";
        } else {
            JobSpec j = {};
            j.kind = JOB_LOGIN;
            j.s[0] = code;
            if (enqueue(g->engine, &g->task.t, POOL_NET, j)) {
                g->loggingin = 1;
                g->signerr   = {};
            }
        }
    }
    if (g->signerr.len) {
        ImGui::Spacing();
        textcolor(g->signerr, g->pal->tone[TONE_BAD]);
    }
    if (g->signscreen && g->libsnap) {
        // Asked for from the main view: back to the library, signed out
        ImGui::Spacing();
        b32 esc = !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        if (ImGui::Button("Back to the library") || esc) {
            g->signscreen = 0;
            g->signerr    = {};
            if (g->watching) {
                g->watching = 0;
                os_guiclipwatch(g->os, 0);
            }
        }
    }
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
}

static void uisetup(Gui *g)
{
    ImGui::Dummy(ImVec2(0, px(g, 60)));
    f32 w = 520;
    centered(g, w);
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + px(g, w));
    ImGui::PushFont(g->fonts.body, 22);
    text("Your download folder");
    ImGui::PopFont();
    ImGui::Spacing();
    text("Choose the folder that holds your GOG installers, one folder "
         "per game. Magog only reads it until you allow changes.");
    ImGui::Spacing();
    if (primarybutton(g, (char *)ICON_FOLDER "  Choose folder\xe2\x80\xa6", !g->picking)) {
        pickfolder(g);
    }
    if (g->rooterr.len) {
        ImGui::Spacing();
        textcolor(g->rooterr, g->pal->tone[TONE_BAD]);
    }
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
}


// The toolbar, tabs and banner

static void syncpill(Gui *g)
{
    // One per stage, in the enum's order
    static Str stages[] = {
        "Listing", "Listing", "Marking", "New DLC", "Details", "Building",
        "Resolving", "Icons", "Saving", "Done",
    };
    static_assert(countof(stages) == SYNC_DONE+1);
    Arena a = g->frame;
    Buf   b(&a, 96);
    print(&b, ICON_SYNC " Syncing: ");
    i32 st = g->shown.stage;
    print(&b, st>=0 && st<countof(stages) ? stages[st] : Str("\xe2\x80\xa6"));
    if (st==SYNC_RESOLVE && g->shown.total) {
        putbyte(&b, ' ');
        print(&b, (i64)g->shown.done);
        putbyte(&b, '/');
        print(&b, (i64)g->shown.total);
    }
    pill(g, finish(&b), TONE_UPDATE);
}

// The current view's games, as the table lists them, kept until the
// view, tab, search or order changes. The frame gets a copy, since a
// new view during it reuses the memory the listing is kept in.
static Slice<i32> currentgames(Gui *g)
{
    Listing *l    = &g->listing;
    b32      same = l->viewgen==g->viewgen && l->tab==g->tab &&
                    l->sortkey==g->sortkey && l->sortdesc==g->sortdesc &&
                    cstr(l->search)==cstr(g->search);
    if (!same) {
        Arena a = g->viewtail;  // the last listing's memory, again
        l->viewgen  = g->viewgen;
        l->gen++;
        l->tab      = g->tab;
        l->sortkey  = g->sortkey;
        l->sortdesc = g->sortdesc;
        copybytes(l->search, g->search, countof(g->search));
        l->games = viewgames(&a, &g->view, g->tab, cstr(g->search),
                             g->sortkey, g->sortdesc);
        l->old   = {};
        if (g->tab == VIEW_OLD) {
            l->old = oldrows(&a, &g->view, l->games, g->sortkey, g->sortdesc);
        }
    }
    Slice<i32> r = {alloc<i32>(&g->frame, l->games.len), l->games.len, l->games.len};
    copybytes(r.data, l->games.data, r.len*(iz)sizeof(i32));
    l->shown = r.data;
    return r;
}

// The primary action's label for the current view, and whether it
// would do anything.
static void notice(Gui *, Str, i32);

// An installed game's registration if it can be played: present, with
// a program known.
static Install *playable(Gui *g, i32 game)
{
    View     *v  = &g->view;
    GameView *gv = v->games + game;
    if (gv->inst < 0) {
        return 0;
    }
    Install *in = &v->inst->list[gv->inst];
    return in->progs.len ? in : 0;
}

static Str progname(Arena *a, Program *p)
{
    if (p->name.len) {
        return p->name;
    }
    Str s = p->path;
    iz  i = s.len;
    for (; i>0 && s[i-1]!='/'; i--) {}
    return clone(a, cuthead(s, i));
}

// Start a program of an installed game, and say so. Under --fixture,
// only say what would run.
static void play(Gui *g, Install *in, i32 prog)
{
    Program *p    = &in->progs[prog];
    Arena    a    = g->frame;
    Str      name = progname(&a, p);
    if (g->fixture) {
        Str shown = shownpath(&a, p->path);
        Buf b(&a, 256);
        print(&b, "Would run ");
        print(&b, shown);
        if (p->args.len) {
            putbyte(&b, ' ');
            print(&b, p->args);
        }
        notice(g, finish(&b), TONE_DIM);
    } else if (playprogram(g->os, a, p)) {
        notice(g, concat(&a, "Started ", name), TONE_DIM);
    } else {
        notice(g, concat(&a, "Could not start ", name), TONE_BAD);
    }
}

// Remember a program as its game's default, in config.json: its own
// copy, as the installs it came from are replaced when read again.
static void setdefault(Gui *g, Install *in, i32 prog)
{
    RunChoice rc = runchoice(in, &in->progs[prog]);
    rc.name = clone(&g->perm, rc.name);
    rc.path = clone(&g->perm, rc.path);
    rc.args = clone(&g->perm, rc.args);
    Config c = g->config;
    setrun(&g->perm, &c, rc);
    if (!saveconfig(g->app, g->frame, c)) {
        notice(g, "Could not save config.json.", TONE_BAD);
        return;
    }
    g->config = c;
    Arena a = g->frame;
    notice(g, concat(&a, "Play now runs ", progname(&a, &in->progs[prog])), TONE_DIM);
}


// Recycling and deleting old installers

// An Old row a checkbox can pick: not Old?, never a sparse file.
static b32 oldcheckable(OldRow *o)
{
    return o->kind!=OLD_MAYBE && !o->suspect;
}

static Str oldkey(Arena *a, View *v, OldRow *o)
{
    return foldcase(a, oldrel(a, v->scan, o));
}

static b32 oldselected(Gui *g, OldRow *o)
{
    Arena a  = g->frame;
    b32  *on = upsert(&g->oldsel, oldkey(&a, &g->view, o), 0);
    return on && *on && oldcheckable(o);
}

static void oldselect(Gui *g, OldRow *o, b32 on)
{
    Arena a   = g->frame;
    Str   key = oldkey(&a, &g->view, o);
    b32  *v   = upsert(&g->oldsel, key, 0);
    if (!v) {
        v = upsert(&g->oldsel, clone(&g->perm, key), &g->perm);
    }
    *v = on;
}

// The checkable Old rows of rows[beg, end): 0 none checked, 1 some,
// 2 all, or -1 if none can be.
static i32 oldcheck(Gui *g, Slice<Row> rows, iz beg, iz end)
{
    i32 n = 0, on = 0;
    for (iz i = beg; i < end; i++) {
        if (rows[i].kind != ROW_OLD) continue;
        OldRow *o = &g->view.old[rows[i].index];
        if (!oldcheckable(o)) continue;
        n++;
        on += oldselected(g, o) != 0;
    }
    return !n ? -1 : !on ? 0 : on==n ? 2 : 1;
}

static void oldselectrows(Gui *g, Slice<Row> rows, iz beg, iz end, b32 on)
{
    for (iz i = beg; i < end; i++) {
        if (rows[i].kind == ROW_OLD) {
            OldRow *o = &g->view.old[rows[i].index];
            if (oldcheckable(o)) oldselect(g, o, on);
        }
    }
}

// The end of the group whose heading is rows[head].
static iz groupend(Slice<Row> rows, iz head)
{
    iz i = head + 1;
    for (; i<rows.len && rows[i].kind!=ROW_HEAD; i++) {}
    return i;
}

// The checked Old rows among the listed games, as relative paths.
static Slice<Str> oldpicked(Gui *g, Arena *a, Slice<i32> games)
{
    View      *v      = &g->view;
    b32       *listed = alloc<b32>(a, v->lib->games.len);
    Slice<Str> r      = {};
    for (iz i = 0; i < games.len; i++) {
        listed[games[i]] = 1;
    }
    for (iz i = 0; i < v->old.len; i++) {
        OldRow *o = v->old.data + i;
        if (listed[o->game] && oldselected(g, o)) {
            r = push(a, r, oldrel(a, v->scan, o));
        }
    }
    return r;
}

static b32 cantrash(Gui *g)
{
    return g->hasview && g->signedin && g->lock>=0 && g->q && g->fs &&
           !g->trash && !syncing(g);
}

// Check these files with GOG, then show what recycling (or deleting)
// them would do.
static void opentrash(Gui *g, Slice<Str> rels, b32 del)
{
    if (!rels.len || !cantrash(g)) {
        return;
    }
    if (!g->trashmem) {
        g->trashmem = os_reserve(g->os, (iz)1<<30);
        if (!g->trashmem) return;
    }
    Arena *a = alloc<Arena>(&g->perm);
    *a = newarena(g->trashmem);  // the last check's memory, again
    Slice<Str> paths = {};
    for (iz i = 0; i < rels.len; i++) {
        paths = push(a, paths, clone(a, rels[i]));
    }
    Filter *f = alloc<Filter>(a);
    guisyncfilter(g, a, f);
    Marks *mk = alloc<Marks>(a);
    mk->ignored  = ignoremarks(&g->config, a);
    mk->verified = loadverified(g->app, a);
    mk->owned    = queuemarks(g->q, a);
    g->trash     = starttrash(g->engine, a, g->fs, g->app->err, f, &g->filter, mk,
                              &g->view, paths, del, 1,
                              rootaliases(a, &g->config, g->root));
    g->trashonly = 0;
    g->trashseen = -1;
    g->trashran  = 0;
    g->trashdlg  = 1;
    g->suredlg   = 0;
    scheddirty(&g->sched);
}

// Move the check along, and report once it's over.
static void pumptrash(Gui *g)
{
    TrashTask *t = g->trash;
    if (!t || g->quit) {
        return;
    }
    if (!g->trashdlg && t->stage<TR_READY) {
        t->cancel = 1;  // ends at the plan, or now if stuck on a full pool
    } else if (!g->trashdlg && t->stage==TR_RUN) {
        t->cancel = 1;  // closed however (Esc, its X): stops after this file
    }
    trashstep(t);
    if (t->stage==TR_READY && (!g->trashdlg || t->cancel)) {
        trashcancel(t);  // closed while checking
    }
    // Its jobs move it along inside the engine's pump, too
    i32 ran = t->nrecycled + t->ndeleted + t->nnuked + t->nfailed;
    if (t->stage==g->trashseen && ran==g->trashran) {
        return;
    }
    g->trashseen = t->stage;
    g->trashran  = ran;
    scheddirty(&g->sched);
    if (t->stage != TR_DONE) {
        return;
    }
    Arena a = g->frame;
    g->trashseen = -1;
    g->trashran  = 0;
    if (t->fail.data) {
        notice(g, concat(&a, "Nothing changed: ", t->fail), TONE_BAD);
    } else if (ran) {
        Buf b(&a, 256);
        if (t->nrecycled) {
            print(&b, "Recycled ");
            print(&b, (i64)t->nrecycled);
            print(&b, t->nrecycled==1 ? Str(" file") : Str(" files"));
        }
        if (t->ndeleted + t->nnuked) {
            print(&b, b.len ? Str(", deleted ") : Str("Deleted "));
            print(&b, (i64)(t->ndeleted + t->nnuked));
            print(&b, " for good");
        }
        if (t->nrecycled + t->ndeleted + t->nnuked) {
            print(&b, " (");
            printsize(&b, t->bytes);
            putbyte(&b, ')');
        }
        if (t->nfailed) {
            print(&b, b.len ? Str(", ") : Str(""));
            print(&b, (i64)t->nfailed);
            print(&b, " failed");
            for (iz i = 0; i < t->plan.files.len; i++) {
                TrashFile *f = t->plan.files.data + i;
                if (f->result>=0 && f->result!=TRASH_OK && f->result!=TRASH_NUKED) {
                    print(&b, ": ");
                    print(&b, f->err.len ? f->err : Str("it could not be removed"));
                    break;
                }
            }
        }
        if (t->nnuked) {
            print(&b, " \xc2\xb7 the " MAGOG_BIN " deleted some at once");
        }
        notice(g, finish(&b), t->nfailed||t->nnuked ? TONE_AMBER : TONE_OK);
        g->oldsel = 0;
    }
    g->trash    = 0;
    g->trashdlg = 0;
    g->suredlg  = 0;
    g->freebytes = os_diskfree(g->os, a, g->root);
    startbuild(g);  // the check refreshed the cache, and the folder changed
}


// Installing games

// Why Install can't start now, or null if it can.
static Str installwhy(Gui *g)
{
    if (!MAGOG_INSTALLS) {
        return "Games are installed on Windows only.";
    } else if (!g->hasview || !g->libsnap || !g->instsnap) {
        return "Wait for the library and the installed games to be read.";
    } else if (!g->q || !g->fs) {
        return "Installing needs the download queue, which didn't start.";
    } else if (g->lock < 0) {
        return "Another Magog holds engine.lock: try again once it finishes.";
    } else if (g->setup) {
        return "Another install is under way.";
    } else if (g->trash || syncing(g)) {
        return "Wait for the sync or the recycling to finish.";
    }
    return {};
}

// Where games install: the setting, else GOG's default; for the
// fixture, its own folder beside its data, never a real one.
static Str guiinstallroot(Gui *g, Arena *a)
{
    if (g->fixture) {
        Str d = g->app->datadir;
        for (; d.len && d[d.len-1]!='/' && d[d.len-1]!='\\'; d.len--) {}
        return concat(a, d, "inst/GOG Games");
    }
    return g->config.installdir.len ? g->config.installdir : INSTALL_ROOT;
}

// Check what installing a game (set < 0: with its DLC) or one set
// would do, or uninstalling a game with its DLC, then show the plan.
static void openinstall(Gui *g, i32 game, i32 set, u8 mode = PLAN_INSTALL, b32 window = 0)
{
    if (installwhy(g).len) {
        return;
    }
    if (!g->setupmem) {
        g->setupmem = os_reserve(g->os, (iz)1<<30);
        if (!g->setupmem) return;
    }
    Arena *a = alloc<Arena>(&g->perm);
    *a = newarena(g->setupmem);  // the last install's memory, again
    Marks *mk = alloc<Marks>(a);
    mk->ignored  = ignoremarks(&g->config, a);
    mk->verified = loadverified(g->app, a);
    InstallAsk ask = {};
    ask.mode    = mode;
    ask.game    = game;
    ask.set     = set;
    ask.langs   = g->filter.langs;
    ask.root    = clone(a, guiinstallroot(g, a));
    ask.datadir = g->app->datadir;
    ask.tempdir = os_tempdir(g->os, a);
    ask.keep    = keepclear(a, g->app, &g->config);
    ask.window  = window;
    i64 id   = g->libsnap->lib.games[game].id;
    b32 busy = queuegamebusy(g->q, id);
    g->setup = startinstall(g->engine, a, g->fs, rootaliases(a, &g->config, g->root),
                            &g->filter, mk, g->libsnap, ask, busy, 1);
    g->setup->canlog   = g->lock >= 0;
    g->setup->fakeinst = g->fixture ? concat(a, g->app->datadir, "/registry.json") : Str{};
    g->setupseen = -1;
    g->setupran  = -1;
    g->setupdlg  = 1;
    scheddirty(&g->sched);
}

// The notice an install's end leaves: what it installed, or why not.
// Whether a step failed or was cancelled.
// An install task's mode: its plan's, which tells an upgrade from a
// reinstall, once there's a plan; else what was asked.
static u8 taskmode(InstallTask *t)
{
    return t->plan.title.len ? t->plan.mode : t->ask.mode;
}

// A mode's word: install, uninstall, upgrade, reinstall; or its -ing,
// or -ed form; capitalized for a heading.
enum : u8 { MW_DO, MW_ING, MW_DONE };
static Str modeword(u8 mode, u8 form, b32 cap)
{
    Str w[][6] = {
        {"install",   "installing",   "installed",   "Install",   "Installing",   "Installed"},
        {"uninstall", "uninstalling", "uninstalled", "Uninstall", "Uninstalling", "Uninstalled"},
        {"upgrade",   "upgrading",    "upgraded",    "Upgrade",   "Upgrading",    "Upgraded"},
        {"reinstall", "reinstalling", "reinstalled", "Reinstall", "Reinstalling", "Reinstalled"},
    };
    mode = mode<countof(w) ? mode : (u8)PLAN_INSTALL;
    return w[mode][form + 3*!!cap];
}

static b32 installnotice(Gui *g, InstallTask *t)
{
    Arena a    = g->frame;
    u8    mode = taskmode(t);
    b32   un   = mode == PLAN_UNINSTALL;
    if (t->fail.data) {
        notice(g, concat(&a, concat(&a, concat(&a, "Nothing ", modeword(mode, MW_DONE, 0)), ": "),
                         t->fail), TONE_BAD);
        return 0;
    }
    InstallStep *bad  = 0;
    i32          done = 0;
    i32          left = 0;
    for (iz i = 0; i < t->plan.steps.len; i++) {
        InstallStep *st = t->plan.steps.data + i;
        done += st->status == IS_DONE;
        left += st->status == IS_DETACHED;
        if (!bad && (st->status==IS_FAILED || st->status==IS_CANCELLED)) {
            bad = st;
        }
    }
    if (!done && !bad && !left) {
        return 0;  // cancelled before anything ran
    }
    Buf b(&a, 512);
    InstallStep *game = 0;  // the game's step, whichever it is
    for (iz i = 0; i < t->plan.steps.len; i++) {
        game = t->plan.steps[i].kind==STEP_GAME ? t->plan.steps.data+i : game;
    }
    if (un && game && game->status==IS_DONE) {
        print(&b, "Uninstalled ");
        print(&b, t->plan.title);
        if (done > 1) {
            print(&b, " with ");
            print(&b, (i64)done-1);
            print(&b, done==2 ? Str(" DLC") : Str(" DLCs"));
        }
        if (t->plan.left.len) {
            print(&b, "; its folder stays");
        }
    } else if (un && done) {
        print(&b, "Uninstalled ");
        print(&b, (i64)done);
        print(&b, done==1 ? Str(" DLC") : Str(" DLCs"));
    } else if (done && mode!=PLAN_INSTALL && !(game && game->status==IS_DONE)) {
        print(&b, modeword(mode, MW_DONE, 1));
        print(&b, " ");
        print(&b, (i64)done);
        print(&b, done==1 ? Str(" DLC") : Str(" DLCs"));
    } else if (done) {
        print(&b, modeword(mode, MW_DONE, 1));
        print(&b, " ");
        print(&b, t->plan.title);
        if (mode==PLAN_UPGRADE && game && game->ver.len) {
            print(&b, " to ");
            print(&b, game->ver);
        }
        if (done > 1) {
            print(&b, " with ");
            print(&b, (i64)done-1);
            print(&b, done==2 ? Str(" DLC") : Str(" DLCs"));
        }
    }
    if (bad) {
        print(&b, b.len ? Str("; ") : Str(""));
        print(&b, bad->title);
        print(&b, ": ");
        print(&b, bad->note.len ? bad->note : stepword(bad->status, mode));
    }
    if (left) {
        print(&b, b.len ? Str("; ") : Str(""));
        print(&b, un ? Str("an uninstaller still runs") : Str("an installer still runs"));
    }
    notice(g, finish(&b), bad&&bad->status==IS_FAILED ? TONE_BAD : bad||left ? TONE_AMBER : TONE_OK);
    return bad != 0;
}

// The library's game of an id, or -1.
static i32 gamebyid(Gui *g, i64 id)
{
    Library *lib = &g->libsnap->lib;
    for (i32 i = 0; i < (i32)lib->games.len; i++) {
        if (lib->games[i].id == id) {
            return i;
        }
    }
    return -1;
}

// Upgrade all, so far: "N upgraded; M skipped, title: reason; K not
// tried".
static void upqtally(Buf *b, Gui *g)
{
    print(b, (i64)g->upqdone);
    print(b, " upgraded");
    if (g->upqskip) {
        print(b, "; ");
        print(b, (i64)g->upqskip);
        print(b, " skipped, ");
        print(b, Str{g->upqwhy, g->upqwhylen});
    }
    i32 left = g->upqn - g->upqi + g->upqmore;
    if (left) {
        print(b, "; ");
        print(b, (i64)left);
        print(b, " not tried");
    }
}

// Upgrade all: stop, after the notice of the one that stopped it (if
// any), with how far it got.
static void upqstop(Gui *g)
{
    g->upqrun = 0;
    Arena a    = g->frame;
    Str   lead = clone(&a, g->notice);
    i32   tone = lead.len ? g->noticetone : TONE_AMBER;
    Buf   b(&a, 1024);
    print(&b, lead);
    if (lead.len) {
        print(&b, lead[lead.len-1]=='.' ? Str(" ") : Str(". "));
    }
    print(&b, "Upgrade all stopped: ");
    upqtally(&b, g);
    notice(g, finish(&b), tone);
}

// Upgrade all: a game skipped, its reason kept if first.
static void upqskipped(Gui *g, Str title, Str why)
{
    g->upqskip++;
    if (!g->upqwhylen) {
        Arena a = g->frame;
        Str   s = concat(&a, concat(&a, title, ": "), why);
        g->upqwhylen = (i32)(s.len<countof(g->upqwhy) ? s.len : countof(g->upqwhy));
        for (i32 i = 0; i < g->upqwhylen; i++) {
            g->upqwhy[i] = s[i];
        }
    }
}

// Upgrade all: the next game's upgrade, once the last is over; at the
// end, how it went.
static void upqnext(Gui *g)
{
    if (!g->upqrun || g->setup) {
        return;
    }
    Str why = installwhy(g);
    if (why.len && !g->instsnap) {
        return;  // the installs, being read again: then the next
    } else if (why.len) {
        g->notice = {};
        notice(g, why, TONE_AMBER);
        upqstop(g);
        return;
    }
    while (g->upqi < g->upqn) {
        i64 id = g->upq[g->upqi++];
        i32 gi = gamebyid(g, id);
        if (gi >= 0) {
            openinstall(g, gi, -1, PLAN_UPGRADE);
            return;
        }
        Arena a = g->frame;
        upqskipped(g, idkey(&a, id), "it's no longer in the library");
    }
    g->upqrun = 0;
    Arena a = g->frame;
    Buf   b(&a, 1024);
    print(&b, "Upgraded ");
    print(&b, (i64)g->upqdone);
    print(&b, g->upqdone==1 ? Str(" game") : Str(" games"));
    if (g->upqskip) {
        print(&b, "; ");
        print(&b, (i64)g->upqskip);
        print(&b, " skipped, ");
        print(&b, Str{g->upqwhy, g->upqwhylen});
    }
    if (g->upqmore) {
        print(&b, "; ");
        print(&b, (i64)g->upqmore);
        print(&b, " more wait for the next Upgrade all");
    }
    notice(g, finish(&b), g->upqskip||g->upqmore ? TONE_AMBER : TONE_OK);
}

// Move the install along, and report once it's over.
static void pumpinstall(Gui *g)
{
    InstallTask *t = g->setup;
    if (g->quit) {
        return;
    } else if (!t) {
        upqnext(g);
        return;
    } else if (t->stage==IN_DONE && g->setupseen==IN_DONE) {
        if (!g->setupdlg) {
            g->setup = 0;  // its results, read
            scheddirty(&g->sched);
        }
        return;
    }
    if (!g->setupdlg && t->stage!=IN_RUN && t->stage!=IN_DONE) {
        installcancel(t);  // closed before the run: nothing changes
    } else if (!g->setupdlg && t->stage==IN_RUN && !t->cancel) {
        t->cancel = 1;  // closed however (Esc, its X): stops after this one
    }
    installstep(t);
    if (g->upqrun && t->stage==IN_READY && g->setupdlg) {
        // A Reinstall wasn't asked for: the game is already GOG's
        // version (another upgraded it since the list was made)
        if (t->plan.refuse.len || t->plan.mode!=PLAN_UPGRADE) {
            upqskipped(g, t->plan.title, t->plan.refuse.len ? t->plan.refuse
                                         : Str("it's already GOG's version"));
            installcancel(t);  // and on to the next
            g->setup    = 0;
            g->setupdlg = 0;
            scheddirty(&g->sched);
            return;
        }
        installgo(t);  // a failure ends the task, and so the chain
    }
    i64 ran = (i64)t->next<<40 | t->nextv<<20 | (t->vtotal ? t->vdone*1000/t->vtotal : 0);
    if (t->stage==g->setupseen && ran==g->setupran) {
        return;
    }
    if (t->stage==IN_RUN && (g->setupseen!=IN_RUN || ran>>40!=g->setupran>>40)) {
        startinstalls(g);  // the last installer's registration, on screen
    }
    g->setupseen = t->stage;
    g->setupran  = ran;
    scheddirty(&g->sched);
    if (t->stage != IN_DONE) {
        return;
    }
    if (g->upqrun) {
        g->notice = {};  // installnotice's, else none, to lead the chain's
    }
    b32 bad = installnotice(g, t);
    if (g->upqrun) {
        InstallStep *gs = 0;
        for (iz i = 0; i < t->plan.steps.len; i++) {
            gs = t->plan.steps[i].kind==STEP_GAME ? t->plan.steps.data+i : gs;
        }
        if (bad || t->cancel || t->fail.data || !gs || gs->status!=IS_DONE) {
            upqstop(g);  // the first that doesn't succeed stops the rest
        } else {
            g->upqdone++;
        }
    }
    if (t->next > 0) {
        os_guiflash(g->os);  // the installers took the foreground
        startinstalls(g);
    }
    if ((!bad && !t->plan.left.len) || !g->setupdlg) {
        g->setup    = 0;
        g->setupdlg = 0;
    }  // else its results stay up, with the log or the folder left
}

static Str actionlabel(Gui *g, Slice<i32> games, b32 *enabled)
{
    Arena *a = &g->frame;
    Buf    b(a, 128);
    *enabled = 0;
    if (g->tab==VIEW_UPDATES && !byselection(g, games)) {
        ActionSum s = actionsum(&g->view, games, VIEW_UPDATES);
        print(&b, ICON_DOWNLOAD "  Update all \xc2\xb7 ");
        print(&b, (i64)s.sets);
        print(&b, s.sets==1 ? Str(" set \xc2\xb7 ") : Str(" sets \xc2\xb7 "));
        printsize(&b, s.bytes);
        *enabled = s.sets > 0;
    } else if (g->tab==VIEW_MISSING && !byselection(g, games)) {
        ActionSum s = actionsum(&g->view, games, VIEW_MISSING);
        print(&b, ICON_DOWNLOAD "  Download all missing \xc2\xb7 ");
        print(&b, (i64)s.games);
        print(&b, s.games==1 ? Str(" game \xc2\xb7 ") : Str(" games \xc2\xb7 "));
        printsize(&b, s.bytes);
        *enabled = s.sets > 0;
    } else if (g->tab == VIEW_INSTALLED) {
        ActionSum s = actionsum(&g->view, games, VIEW_INSTALLED);
        print(&b, ICON_PACKAGE "  Upgrade all \xc2\xb7 ");
        print(&b, (i64)s.games);
        print(&b, s.games==1 ? Str(" game") : Str(" games"));
        *enabled = s.games>0 && !installwhy(g).len && !g->upqrun;
    } else if (g->tab == VIEW_OLD) {
        // From the frame arena itself: oldselected takes scratch copies
        // of it, which would overlap a copy's allocations
        iz n = oldpicked(g, a, games).len;
        print(&b, ICON_TRASH "  Recycle ");
        print(&b, (i64)n);
        print(&b, " selected\xe2\x80\xa6");
        *enabled = n>0 && cantrash(g);
    } else {
        ActionSum s = selectionsum(g, games);
        print(&b, ICON_DOWNLOAD "  Download ");
        print(&b, (i64)s.sets);
        print(&b, " selected");
        if (s.sets) {
            print(&b, " \xc2\xb7 ");
            printsize(&b, s.bytes);
        }
        *enabled = s.sets > 0;
    }
    return finish(&b);
}

static void uifilter(Gui *, ImVec2);

static void uitoolbar(Gui *g, Slice<i32> games)
{
    if (syncing(g)) {
        syncpill(g);
    } else {
        b32 can = g->signedin && g->lock>=0;
        ImGui::BeginDisabled(!can);
        if (ImGui::Button(ICON_SYNC "  Sync")) {
            startsyncgui(g, 0);
        }
        ImGui::EndDisabled();
        tooltip(!g->signedin ? Str("Sign in to sync")
                : g->lock<0 ? Str("Another Magog holds engine.lock: magog sync is running")
                : Str("Fetch the library from GOG (F5)"));
    }
    ImGui::SameLine();
    if (g->hasview) {
        b32 enabled = 0;
        Str label   = actionlabel(g, games, &enabled);
        if (primarybutton(g, z(g, label), enabled)) {
            openaction(g, games);
        }
        tooltip(g->tab==VIEW_OLD ? Str("Check with GOG, then confirm (" MAGOG_CTRL "D)")
                : g->tab==VIEW_INSTALLED && installwhy(g).len ? installwhy(g)
                : g->tab==VIEW_INSTALLED ? Str("Install GOG's installer over each, "
                                               "one after another (" MAGOG_CTRL "D)")
                : writable(g) ? Str("Confirm, then download (" MAGOG_CTRL "D)")
                : Str("Read-only: shows what it would do (" MAGOG_CTRL "D)"));
        if (g->tab!=VIEW_OLD && g->tab!=VIEW_INSTALLED && selectionsum(g, games).sets) {
            ImGui::SameLine();
            if (ImGui::Button("Clear")) {
                for (iz i = 0; i < games.len; i++) {
                    selectgame(g, games[i], 0);
                }
            }
            tooltip("Uncheck everything in this view");
        }
    }
    if (queuepausable(g->q)) {
        ImGui::SameLine();
        if (ImGui::Button(g->q->paused ? ICON_PLAY "  Resume" : ICON_PAUSE "  Pause")) {
            queuepause(g->q, !g->q->paused);
        }
        tooltip(g->q->paused ? Str("Resume the downloads") : Str("Pause every download"));
    }

    // Search and the icons, on the right
    f32 right = contentright();
    f32 bw    = ImGui::GetFrameHeight();
    f32 sw    = px(g, 240);
    ImGui::SameLine(right - sw - 2*bw - 2*ImGui::GetStyle().ItemSpacing.x);
    if (g->focussearch) {
        ImGui::SetKeyboardFocusHere();
        g->focussearch = 0;
    }
    ImGui::SetNextItemWidth(sw);
    ImGui::SetNextItemAllowOverlap();  // under its clear button
    if (ImGui::InputTextWithHint("##search", ICON_SEARCH "  Search title or slug",
                                 g->search, sizeof(g->search))) {
        g->cursor = -1;
    }
    b32 typing = ImGui::IsItemActive();
    if (typing && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        g->search[0] = 0;
    }
    if (g->search[0]) {
        // A clear button inside the field's right end
        ImVec2 lo = ImGui::GetItemRectMin();
        ImVec2 hi = ImGui::GetItemRectMax();
        ImGui::SameLine(0, 0);
        ImGui::SetCursorScreenPos(ImVec2(hi.x - (hi.y-lo.y), lo.y));
        ImGui::PushStyleColor(ImGuiCol_Button, 0);
        ImGui::PushStyleColor(ImGuiCol_Text, g->pal->dim);
        if (iconbutton("##clear", ICON_CLOSE, hi.y-lo.y)) {
            g->search[0] = 0;
            g->cursor    = -1;
            if (typing) ImGui::ClearActiveID();  // or the field keeps its text
        }
        ImGui::PopStyleColor(2);
        tooltip("Clear the search (Esc)");
    }
    ImGui::SameLine(right - 2*bw - ImGui::GetStyle().ItemSpacing.x);
    b32 filtered = g->filter.patches || !g->filter.installers || !g->filter.dlc ||
                   !g->filter.extras || !g->filter.mp3 || !g->filter.flac ||
                   !g->filter.wav || !g->filter.ogg ||
                   !g->filter.hidden || g->filter.showignored;
    for (i32 os = OS_WINDOWS; os <= OS_LINUX; os++) {
        filtered |= g->filter.os[os] != (os==MAGOG_HOSTOS);  // not the default
    }
    // A press that closes the open popover (as any press outside it
    // does) mustn't open it again on release: the button toggles it
    b32 pressed = iconbutton("##filter", filtered ? ICON_FILTERON : ICON_FILTER, bw);
    if (ImGui::IsItemActivated()) {
        g->filterclosing = g->filterwasopen;
    }
    if (pressed && !g->filterclosing) {
        ImGui::OpenPopup("filter");
    }
    tooltip("Filter");
    // Hung below the button, right edges aligned
    uifilter(g, ImVec2(ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y + px(g, 4)));
    b32 open = ImGui::IsPopupOpen("filter");
    if (g->filterwasopen && !open && g->filterkeep) {
        keepfilter(g);  // for this library folder, once it's closed
    }
    g->filterwasopen = open;
    ImGui::SameLine();
    if (iconbutton("##settings", ICON_GEAR, bw)) {
        g->settings = 1;
    }
    tooltip("Settings");
}

static Str filtersummary(Gui *g)
{
    Arena *a = &g->frame;
    Buf    b(a, 128);
    Str    names[] = {"", "Windows", "macOS", "Linux"};
    b32    any     = 0;
    for (i32 os = OS_WINDOWS; os <= OS_LINUX; os++) {
        if (!g->filter.os[os]) continue;
        if (any) print(&b, ", ");
        print(&b, names[os]);
        any = 1;
    }
    print(&b, " \xc2\xb7 ");
    if (!g->filter.langs.len) {
        print(&b, "All languages");
    }
    for (iz i = 0; i < g->filter.langs.len; i++) {
        if (i) print(&b, ", ");
        print(&b, langenglish(g->filter.langs[i]));
    }
    return finish(&b);
}

// Whether a view has a tab: Installed only where installs are read.
static b32 tabshown(i32 v)
{
    return v!=VIEW_INSTALLED || MAGOG_INSTALLS;
}

static void uitabs(Gui *g)
{
    g->tabsright = 0;
    if (!ImGui::BeginTabBar("views", ImGuiTabBarFlags_FittingPolicyScroll)) {
        return;
    }
    if (!g->tabchosen) {
        // At start: Updates if it lists anything, else the last view
        g->tabchosen = 1;
        g->tab       = g->view.counts[VIEW_UPDATES] ? VIEW_UPDATES : g->tab;
        g->tabforce  = 1;
    }
    if (!tabshown(g->tab)) {
        g->tab      = VIEW_ALL;  // from gui.ini, where there are no installs
        g->tabforce = 1;
    }
    for (i32 v = 0; v < VIEW_COUNT; v++) {
        if (!tabshown(v)) continue;
        Arena a = g->frame;
        Buf   b(&a, 64);
        print(&b, viewnames[v]);
        print(&b, "  ");
        print(&b, (i64)g->view.counts[v]);
        print(&b, "###");
        print(&b, viewkeys[v]);
        putbyte(&b, 0);
        ImGuiTabItemFlags f = g->tab==v && g->tabforce ? ImGuiTabItemFlags_SetSelected : 0;
        b32 on = ImGui::BeginTabItem((char *)b.data, 0, f);
        f32 r  = ImGui::GetItemRectMax().x;
        g->tabsright = r>g->tabsright ? r : g->tabsright;
        if (on) {
            if (g->tab != v && !g->tabforce) {
                g->tab    = v;
                g->cursor = -1;
            }
            ImGui::EndTabItem();
        }
    }
    g->tabforce = 0;
    ImGui::EndTabBar();
}

// Installed: how many registrations the view leaves out, Galaxy's
// leftovers and installs outside the library, and where they're listed.
static void uiinstline(Gui *g)
{
    View *v = &g->view;
    if (!v->inst) {
        return;
    }
    iz shown = 0;
    for (iz gi = 0; gi < v->lib->games.len; gi++) {
        GameView *gv = v->games + gi;
        shown += gv->inst>=0 ? 1+gv->ndlc : 0;
    }
    iz more = v->inst->list.len - shown;
    if (more <= 0) {
        return;
    }
    Buf b(&g->frame, 160);
    print(&b, (i64)more);
    print(&b, more==1 ? Str(" more registration is a Galaxy leftover or outside your library")
                      : Str(" more registrations are Galaxy leftovers or outside your library"));
    print(&b, ": magog installed --all");
    pushsmall(g);
    textcolor(finish(&b), g->pal->dim);
    popfont();
}

// Old verdicts wait for every download's name: the Old view starts a
// sync that names them (once; Try again after a failure) and says how
// it goes.
static void uioldbanner(Gui *g)
{
    Library *lib = &g->libsnap->lib;
    if (!syncing(g) && g->signedin && g->lock>=0 && !g->namesasked) {
        g->namesasked = 1;
        if (!g->config.names) {
            g->config.names = 1;
            saveconfig(g->app, g->frame, g->config);
        }
        startsyncgui(g, 1);
    }

    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    f32    w = ImGui::GetContentRegionAvail().x;
    f32    h = ImGui::GetFrameHeight() + px(g, 6);
    dl->AddRectFilled(p, ImVec2(p.x+w, p.y+h), g->pal->stripe, px(g, 4));
    ImGui::SetCursorScreenPos(ImVec2(p.x+px(g, 8), p.y+px(g, 3)));
    ImGui::AlignTextToFramePadding();
    Arena a = g->frame;
    Buf   b(&a, 160);
    print(&b, ICON_HISTORY "  ");
    if (syncing(g)) {
        print(&b, "Naming every download to judge old files");
        if (g->shown.total) {
            print(&b, " \xc2\xb7 ");
            print(&b, (i64)g->shown.done);
            print(&b, " / ");
            print(&b, (i64)g->shown.total);
        }
        text(finish(&b));
        if (g->shown.total) {
            ImGui::SameLine(w - px(g, 200));
            progressbar(g, px(g, 190), (f64)g->shown.done/(f64)g->shown.total, 0, 0);
        }
    } else if (!g->signedin) {
        print(&b, "Old? until every download has a name: sign in to finish");
        text(finish(&b));
    } else {
        iz n = lib->unnamed + lib->missing;
        if (lib->gone > GONE_MAX) {
            print(&b, "GOG won't name ");
            print(&b, (i64)lib->gone);
            print(&b, " downloads, so old files stay Old?");
        } else if (n) {
            print(&b, (i64)n);
            print(&b, n==1 ? Str(" download couldn't be named, so old files stay Old?")
                           : Str(" downloads couldn't be named, so old files stay Old?"));
        } else {
            print(&b, "The library listing is incomplete, so old files stay Old?");
        }
        text(finish(&b));
        ImGui::SameLine(w - px(g, 110));
        if (ImGui::Button("Try again")) {
            g->namesasked = 0;
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y+h+px(g, 4)));
    ImGui::Dummy(ImVec2(0, 0));
}

static void uibanner(Gui *g)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    f32    w = ImGui::GetContentRegionAvail().x;
    f32    h = ImGui::GetFrameHeight() + px(g, 6);
    dl->AddRectFilled(p, ImVec2(p.x+w, p.y+h), g->pal->stripe, px(g, 4));
    ImGui::SetCursorScreenPos(ImVec2(p.x+px(g, 8), p.y+px(g, 3)));
    ImGui::AlignTextToFramePadding();
    Arena a = g->frame;
    Str   s = concat(&a, ICON_LOCK "  Read-only: Magog won't change ",
                     concat(&a, g->root, "."));
    text(s);
    ImGui::SameLine(w - px(g, 130));
    if (ImGui::Button("Allow changes\xe2\x80\xa6")) {
        openallow(g);
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y+h+px(g, 4)));
    ImGui::Dummy(ImVec2(0, 0));
}


// The filter popover

static void setlang(Gui *g, Str lang, b32 on)
{
    Slice<Str> r = {};
    for (iz i = 0; i < g->filter.langs.len; i++) {
        if (g->filter.langs[i] != lang) r = push(&g->perm, r, g->filter.langs[i]);
    }
    if (on) {
        r = push(&g->perm, r, lang);
    }
    g->filter.langs = r;
}

static void uifilter(Gui *g, ImVec2 anchor)
{
    ImGui::SetNextWindowPos(anchor, ImGuiCond_Appearing, ImVec2(1, 0));
    if (!ImGui::BeginPopup("filter")) {
        return;
    }
    ViewFilter was = g->filter;
    ImGui::TextDisabled("Platforms");
    checkbox("Windows", &g->filter.os[OS_WINDOWS]);
    checkbox("macOS", &g->filter.os[OS_MAC]);
    checkbox("Linux", &g->filter.os[OS_LINUX]);
    ImGui::Separator();
    ImGui::TextDisabled("Content");
    checkbox("Installers", &g->filter.installers);
    checkbox("DLC", &g->filter.dlc);
    checkbox("Patches", &g->filter.patches);
    checkbox("Extras", &g->filter.extras);
    ImGui::BeginDisabled(!g->filter.extras);
    ImGui::Indent();
    checkbox("MP3 soundtracks", &g->filter.mp3);
    checkbox("FLAC soundtracks", &g->filter.flac);
    checkbox("WAV soundtracks", &g->filter.wav);
    checkbox("OGG soundtracks", &g->filter.ogg);
    ImGui::Unindent();
    ImGui::EndDisabled();
    checkbox("Hidden on GOG", &g->filter.hidden);
    checkbox("Show ignored", &g->filter.showignored);
    ImGui::Separator();
    ImGui::TextDisabled("Languages");
    b32 all = !g->filter.langs.len;
    if (checkbox("All languages", &all)) {
        g->filter.langs = all ? Slice<Str>{} : push(&g->perm, Slice<Str>{}, Str("English"));
    }
    if (g->libsnap) {
        // Each language GOG offers, with how many games have it
        Library   *lib  = &g->libsnap->lib;
        Arena      a    = g->frame;
        Map<i32>  *seen = 0;
        Slice<Str> langs = {};
        Slice<i32> games = {};
        for (iz gi = 0; gi < lib->games.len; gi++) {
            Game     *gm   = &lib->games[gi];
            Map<b32> *mine = 0;
            for (i32 k = 0; k < gm->nfile; k++) {
                Str l = lib->files[gm->file+k].lang;
                if (!l.len || upsert(&mine, l, 0)) continue;
                *upsert(&mine, l, &a) = 1;
                i32 *at = upsert(&seen, l, 0);
                if (!at) {
                    at = upsert(&seen, l, &a);
                    *at = (i32)langs.len;
                    langs = push(&a, langs, l);
                    games = push(&a, games, 0);
                }
                games[*at]++;
            }
        }
        ImGui::BeginChild("langs", ImVec2(px(g, 260), px(g, 200)));
        for (iz i = 0; i < langs.len; i++) {
            b32 on = member(g->filter.langs, langs[i]);
            Buf b(&a, 96);
            print(&b, langenglish(langs[i]));
            print(&b, " (");
            print(&b, (i64)games[i]);
            print(&b, ")##");
            print(&b, (i64)i);
            putbyte(&b, 0);
            ImGui::BeginDisabled(all);
            if (checkbox((char *)b.data, &on)) {
                setlang(g, clone(&g->perm, langs[i]), on);
            }
            ImGui::EndDisabled();
        }
        ImGui::EndChild();
    }
    ImGui::Separator();
    if (ImGui::Button("Reset")) {
        g->filter = defaultfilter(&g->perm);
    }
    if (__builtin_memcmp(&was, &g->filter, sizeof(was))) {
        g->viewdirty  = 1;
        g->filtered   = 1;
        g->filterkeep = 1;
        g->cursor     = -1;
    }
    ImGui::EndPopup();
}


// The game table

// A row's height on screen, its cell padding included, so that clipping
// and scrolling by hand agree with the table.
static f32 rowheight(Gui *g, Row *r)
{
    f32 pad = 2*ImGui::GetStyle().CellPadding.y;
    if (r->kind == ROW_GAME) {
        f32 h = px(g, 32) + 2*px(g, 6);
        return h>pad+px(g, 32) ? h : pad+px(g, 32);
    }
    return ImGui::GetFrameHeight() + pad;
}

static void gamerow(Gui *g, Row *r, i32 index, f32 h)
{
    View     *v   = &g->view;
    Library  *lib = v->lib;
    Game     *gm  = &lib->games[r->game];
    GameView *gv  = v->games + r->game;
    Arena     a   = g->frame;

    b32 inview = g->tab == VIEW_INSTALLED;
    ImGui::TableSetColumnIndex(COL_CHECK);
    i32 state = gamecheck(v, r->game, issetselected, g);
    b32 any   = 0;
    for (i32 si = v->setbeg[r->game]; !inview && si < v->setbeg[r->game+1]; si++) {
        any |= setcheckable(v, si);
    }
    Install *in = inview ? playable(g, r->game) : 0;
    if (in) {
        vcenter(g, ImGui::GetFrameHeight());
        i32 def = defaultprogram(in, findrun(&g->config, in->id));
        if (ImGui::Button(ICON_PLAY "##play")) {
            play(g, in, def);
        }
        tooltip(concat(&a, concat(&a, "Play: ", progname(&a, &in->progs[def])), " (Enter)"));
    }
    if (any) {
        vcenter(g, ImGui::GetFrameHeight());
        if (tricheck((char *)"##check", state)) {
            b32 on = state != 2;
            i32 from = index;
            for (i32 i = 0; g->anchor>=0 && i<(i32)g->rows.len; i++) {
                Row *a = &g->rows[i];
                from = a->kind==ROW_GAME && a->game==g->anchor ? i : from;
            }
            if (ImGui::GetIO().KeyShift) {
                // A range of games, from the last one checked if listed
                i32 lo = from<index ? from : index;
                i32 hi = from<index ? index : from;
                for (i32 i = lo; i <= hi; i++) {
                    if (g->rows[i].kind == ROW_GAME) selectgame(g, g->rows[i].game, on);
                }
            } else {
                selectgame(g, r->game, on);
            }
            g->anchor = r->game;
        }
    }

    ImGui::TableSetColumnIndex(COL_TITLE);
    ImVec2 cell = ImGui::GetCursorScreenPos();
    b32    open = isexpanded(g, r->game);
    ImGui::SetCursorScreenPos(cell);
    vcenter(g, ImGui::GetFrameHeight());
    ImGui::PushStyleColor(ImGuiCol_Button, 0);
    if (ImGui::Button(open ? ICON_DOWN "##exp" : ICON_RIGHT "##exp")) {
        toggleexpand(g, r->game);
    }
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImVec2 ip = ImGui::GetCursorScreenPos();
    ip.y = g->rowtop + (h - px(g, 32))/2;
    drawicon(&g->icons, ImGui::GetWindowDrawList(), ip, px(g, 32), r->game, gm->title,
             g->fonts.body);
    f32 tx = ip.x + px(g, 32) + px(g, 8);
    Str second = inview ? instline(&a, v, r->game)
                        : yoursline(&a, v, r->game, os_utcoffset(g->os, os_time(g->os)));
    f32 line1  = ImGui::GetTextLineHeight();
    f32 line2  = smallline(g);
    f32 texth  = second.len ? line1 + line2 + px(g, 4) : line1;
    f32 ty     = g->rowtop + (h - texth)/2;
    ImGui::SetCursorScreenPos(ImVec2(tx, ty));
    text(gm->title);
    if (gm->hidden) {
        ImGui::SameLine();
        chip(g, "Hidden on GOG");
    }
    Str ichip = inview ? Str{} : instchip(v, r->game);
    if (ichip.len) {
        ImGui::SameLine();
        chip(g, ichip);
    }
    if (second.len) {
        ImGui::SetCursorScreenPos(ImVec2(tx, ty + line1 + px(g, 4)));
        pushsmall(g);
        textcolor(second, g->pal->dim);
        popfont();
    }

    ImGui::TableSetColumnIndex(COL_STATUS);
    vcenter(g, smallline(g) + 2*px(g, 2));
    Pill p = inview ? instpill(v, r->game) : gamepill(&a, v, r->game);
    pill(g, p.text, p.tone);

    if (inview && gv->inst>=0) {
        Install *in = &v->inst->list[gv->inst];
        ImGui::TableSetColumnIndex(COL_FETCH);
        vcenter(g, line1);
        text(in->ver);
        ImGui::TableSetColumnIndex(COL_BUILT);
        vcenter(g, line1);
        textcolor(takehead(in->date, 10), g->pal->dim);
        return;
    }

    ImGui::TableSetColumnIndex(COL_FETCH);
    vcenter(g, line1);
    i64 fetch = gv->updatebytes + gv->newbytes;
    if (fetch > 0) {
        text(sizestr(&a, fetch));
    }

    ImGui::TableSetColumnIndex(COL_BUILT);
    vcenter(g, line1);
    if (gv->gogbuilt.len) {
        textcolor(takehead(gv->gogbuilt, 10), g->pal->dim);
    }
}

// A set's header, a part, or a single-file set.
static void filerow(Gui *g, Row *r)
{
    View    *v   = &g->view;
    Library *lib = v->lib;
    Arena    a   = g->frame;
    f32      ind = px(g, 44);

    if (r->kind==ROW_SET || r->kind==ROW_FILE) {
        ImGui::TableSetColumnIndex(COL_CHECK);
        if (g->tab!=VIEW_INSTALLED && setcheckable(v, r->set)) {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + px(g, CHECK_INDENT));
            vcenter(g, ImGui::GetFrameHeight());
            b32 on = issetselected(g, r->set);
            if (checkbox("##set", &on)) {
                selectset(g, r->set, on);
            }
        }
    }
    ImGui::TableSetColumnIndex(COL_TITLE);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ind);
    vcenter(g, r->kind==ROW_SET ? smallline(g) : ImGui::GetTextLineHeight());
    if (r->kind == ROW_SET) {
        pushsmall(g);
        textcolor(setline(&a, v, r->set), g->pal->dim);
        popfont();
        return;
    }
    if (r->kind == ROW_LISTED) {
        GameScan *gs = v->scan->games + r->game;
        OldFile  *o  = &gs->elsewhere[r->index];
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + px(g, 16));
        text(o->name);
        ImGui::TableSetColumnIndex(COL_STATUS);
        vcenter(g, smallline(g));
        Buf b(&a, 128);
        print(&b, o->samesize ? Str("listed by ") : Str("another build, listed by "));
        print(&b, lib->games[o->lister].title);
        pushsmall(g);
        textcolor(finish(&b), g->pal->dim);
        popfont();
        return;
    }

    LibFile   *f  = &lib->files[r->file];
    FileState *fs = v->scan->files + r->file;
    u8         c  = v->cat[r->file];
    if (r->kind == ROW_PART) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + px(g, 16));
    }
    if (f->os != OS_NONE) {
        chip(g, osshort(f->os));
        ImGui::SameLine();
    }
    text(f->name);
    ImGui::SameLine();
    ImGui::PushFont(g->fonts.mono, smallsize(g));
    textcolor(f->resolved ? f->filename : Str("(no name yet)"), g->pal->dim);
    ImGui::PopFont();

    ImGui::TableSetColumnIndex(COL_STATUS);
    vcenter(g, smallline(g));
    Member **qm = 0;
    if (f->resolved && g->qfiles) {
        qm = upsert(&g->qfiles, filemark(&a, lib->games[f->game].id, f->filename), 0);
    }
    if (qm) {
        Member *m = *qm;
        if (m->job && m->jobkind==JOB_FETCH && m->rec.bytes>0) {
            progressbar(g, ImGui::GetContentRegionAvail().x, (f64)m->done/(f64)m->rec.bytes, 0, 1);
        } else {
            pushsmall(g);
            textcolor(m->state==M_FAILED ? Str("failed")
                    : m->state>=M_DOWNLOADED ? Str("downloaded")
                    : m->job ? Str("checking") : Str("queued"),
                      g->pal->tone[m->state==M_FAILED ? TONE_BAD : TONE_UPDATE]);
            popfont();
        }
        ImGui::TableSetColumnIndex(COL_FETCH);
        vcenter(g, ImGui::GetTextLineHeight());
        if (f->bytes >= 0) {
            textcolor(sizestr(&a, f->bytes), g->pal->text);
        }
        return;
    }
    Buf b(&a, 160);
    Buf tip(&a, 160);
    if (!v->wanted[r->file]) {
        print(&b, "not wanted");
    } else if (c == CAT_REISSUE) {
        print(&b, "Reissue");
        print(&tip, "Reissue");
        if (f->built.len) {
            print(&b, " \xc2\xb7 rebuilt ");
            print(&b, takehead(f->built, 10));
            print(&tip, ": GOG rebuilt this on ");
            print(&tip, takehead(f->built, 10));
        }
        print(&tip, "; your copy moves to old/");
        printdatems(&tip, fs->mtime + os_utcoffset(g->os, fs->mtime));
        putbyte(&tip, '/');
    } else if (c == CAT_GALAXY) {
        print(&b, "In Galaxy");
        if (fs->partial.hasstate && fs->partial.chunks) {
            print(&b, " ");
            print(&b, (i64)(fs->partial.done*100/fs->partial.chunks));
            print(&b, "% (");
            print(&b, (i64)fs->partial.done);
            putbyte(&b, '/');
            print(&b, (i64)fs->partial.chunks);
            if (fs->partial.started) {
                print(&b, ", ");
                print(&b, (i64)fs->partial.started);
                print(&b, " in progress");
            }
            putbyte(&b, ')');
        }
    } else {
        print(&b, catnames[c]);
    }
    if (c==CAT_OK && g->verified && f->resolved) {
        Str root = g->fs ? g->fs->root : g->root;
        Str rel  = filerel(&a, lib, v->scan, r->file);
        Verified *vr = upsert(&g->verified, verifykey(&a, root, rel, fs->size, fs->mtime), 0);
        if (vr && equalfold(vr->md5, f->md5)) {
            print(&b, " \xc2\xb7 verified ");
            printdatems(&b, vr->t + os_utcoffset(g->os, vr->t));
        }
    }
    pushsmall(g);
    textcolor(finish(&b), v->wanted[r->file] ? g->pal->tone[cattone(c)] : g->pal->dim);
    popfont();
    if (c == CAT_REISSUE) {
        tooltip(finish(&tip));
    }

    ImGui::TableSetColumnIndex(COL_FETCH);
    vcenter(g, ImGui::GetTextLineHeight());
    if (f->bytes >= 0) {
        textcolor(sizestr(&a, f->bytes), fetchable(c) ? g->pal->text : g->pal->dim);
    }
    ImGui::TableSetColumnIndex(COL_BUILT);
    vcenter(g, ImGui::GetTextLineHeight());
    if (f->built.len) {
        textcolor(takehead(f->built, 10), g->pal->dim);
    }
}

// A verdict's heading in the Old view: a checkbox for the group, its
// name, how many files and their size, and what it means on hover.
static void headrow(Gui *g, Slice<Row> rows, iz index)
{
    View *v   = &g->view;
    Arena a   = g->frame;
    Row  *r   = &rows[index];
    iz    end = groupend(rows, index);
    i32   st  = oldcheck(g, rows, index+1, end);
    if (st >= 0) {
        ImGui::TableSetColumnIndex(COL_CHECK);
        vcenter(g, ImGui::GetFrameHeight());
        if (tricheck((char *)"##group", st)) {
            oldselectrows(g, rows, index+1, end, st != 2);
        }
        tooltip(st==2 ? Str("Uncheck every file in this group")
                      : Str("Check every file in this group"));
    }
    i64 bytes = 0;
    for (iz i = index+1; i < end; i++) {
        if (rows[i].kind == ROW_OLD) {
            bytes += oldfile(v->scan, &v->old[rows[i].index])->size;
        }
    }
    ImGui::TableSetColumnIndex(COL_TITLE);
    vcenter(g, ImGui::GetTextLineHeight());
    b32 strays = r->index == OLD_COUNT;
    text(strays ? Str("Unmatched folders") : oldnames[r->index]);
    tooltip(oldhelp[r->index]);
    ImGui::SameLine();
    Buf b(&a, 64);
    print(&b, "\xc2\xb7 ");
    print(&b, (i64)(end-index-1));
    print(&b, strays ? (end-index-1==1 ? Str(" folder") : Str(" folders"))
                     : (end-index-1==1 ? Str(" file") : Str(" files")));
    textcolor(finish(&b), g->pal->dim);
    if (!strays) {
        ImGui::TableSetColumnIndex(COL_FETCH);
        vcenter(g, ImGui::GetTextLineHeight());
        textcolor(sizestr(&a, bytes), g->pal->dim);
    }
}

static void oldrow(Gui *g, Row *r)
{
    View    *v   = &g->view;
    Library *lib = v->lib;
    Arena    a   = g->frame;
    ImGui::TableSetColumnIndex(COL_TITLE);
    vcenter(g, ImGui::GetTextLineHeight());
    if (r->kind == ROW_STRAY) {
        text(concat(&a, ICON_FOLDER "  ", v->scan->strays[r->index]));
        ImGui::TableSetColumnIndex(COL_STATUS);
        vcenter(g, smallline(g));
        pushsmall(g);
        Guess *gu = strayguess(v->scan, v->scan->strays[r->index]);
        if (gu) {
            Str t = concat(&a, "holds files of ", lib->games[gu->game].title);
            textcolor(t, g->pal->tone[TONE_AMBER]);
            popfont();
            tooltip("Downloads for that game wait until you answer: right-click to confirm");
        } else {
            textcolor("no matching game", g->pal->dim);
            popfont();
        }
        return;
    }
    OldRow  *o  = &v->old[r->index];
    OldFile *of = oldfile(v->scan, o);
    if (oldcheckable(o)) {
        ImGui::TableSetColumnIndex(COL_CHECK);
        vcenter(g, ImGui::GetFrameHeight());
        b32 on = oldselected(g, o);
        if (checkbox("##old", &on)) {
            oldselect(g, o, on);
        }
        ImGui::TableSetColumnIndex(COL_TITLE);
        vcenter(g, ImGui::GetTextLineHeight());
    }
    text(lib->games[o->game].title);
    ImGui::SameLine();
    ImGui::PushFont(g->fonts.mono, smallsize(g));
    Str shown = of->sub.len ? concat(&a, concat(&a, of->sub, "/"), of->name) : of->name;
    shown = of->dir.len ? concat(&a, concat(&a, of->dir, "/"), shown) : shown;
    textcolor(shown, g->pal->dim);
    ImGui::PopFont();
    ImGui::TableSetColumnIndex(COL_STATUS);
    vcenter(g, smallline(g) + 2*px(g, 2));
    i32 tone = o->kind==OLD_SUPERSEDED ? TONE_OLD
             : o->kind==OLD_ONLYCOPY   ? TONE_AMBER
             : o->kind==OLD_ARCHIVED   ? TONE_UPDATE
             : TONE_DIM;
    pill(g, oldnames[o->kind], tone);
    tooltip(oldhelp[o->kind]);
    if (o->suspect) {
        ImGui::SameLine();
        pill(g, "Suspect", TONE_BAD);
        tooltip("A sparse file, not a whole installer: Magog never offers to recycle it");
    }
    ImGui::TableSetColumnIndex(COL_FETCH);
    vcenter(g, ImGui::GetTextLineHeight());
    textcolor(sizestr(&a, of->size), g->pal->dim);
    ImGui::TableSetColumnIndex(COL_BUILT);
    vcenter(g, ImGui::GetTextLineHeight());
    Buf b(&a, 16);
    printdatems(&b, of->mtime + os_utcoffset(g->os, of->mtime));
    textcolor(finish(&b), g->pal->dim);
}

// Confirm a folder of the library as a game's, or with game 0 forget
// that, then scan again.
static void setalias(Gui *g, Str folder, i64 game)
{
    if (g->lock<0 || g->config.err.len || !g->root.len) {
        notice(g, "Another Magog holds the data folder: try again later.", TONE_AMBER);
        return;
    }
    if (game) {
        // Only a real folder, by its name on disk, and never a link
        Arena   a = g->frame;
        Dirent *e = 0;
        for (Dirent *d = os_list(g->os, &a, g->root); d; d = d->next) {
            if (d->isdir && equalfold(d->name, folder)) e = d;
        }
        if (!e || e->reparse || !safename(e->name)) {
            notice(g, "That folder is a link or an unusual name: Magog won't use it.", TONE_BAD);
            return;
        }
        folder = e->name;
    }
    // An unfinished download into the folder keeps writing there: an
    // alias it was planned by stays until it's done or removed
    for (iz i = 0; g->q && i < g->q->items.len; i++) {
        Item *it = g->q->items.data + i;
        if (!it->gone && it->state!=I_DONE && equalfold(it->folder, folder)) {
            notice(g, "Downloads are queued into that folder: finish or remove them first.",
                   TONE_AMBER);
            return;
        }
    }
    Config c     = g->config;
    b32    found = 0;
    c.libs = {};
    for (iz i = 0; i <= g->config.libs.len; i++) {
        LibConfig l = {};
        if (i < g->config.libs.len) {
            l = g->config.libs[i];
        } else if (found) {
            break;
        } else {
            l.root = g->root;  // not in the config yet: a read-only entry
        }
        if (sameroot(l.root, g->root)) {
            found = 1;
            Slice<Alias> as = {};
            for (iz k = 0; k < l.aliases.len; k++) {
                if (!equalfold(l.aliases[k].folder, folder)) {
                    as = push(&g->perm, as, l.aliases[k]);
                }
            }
            if (game && !aliasroom(as, folder)) {
                notice(g, "Too many folder aliases: remove some in Settings.", TONE_BAD);
                return;
            } else if (game) {
                Alias al = {};
                al.folder = clone(&g->perm, folder);
                al.game   = game;
                as = push(&g->perm, as, al);
            }
            l.aliases = as;
        }
        c.libs = push(&g->perm, c.libs, l);
    }
    if (!saveconfig(g->app, g->frame, c)) {
        notice(g, "Could not save config.json.", TONE_BAD);
        return;
    }
    g->config = c;
    notice(g, game ? Str("Saved: the folder is the game's from now on.")
                   : Str("Removed: the folder matches no game again."), TONE_DIM);
    g->aliaswait  = 1;  // until a scan of the new config lands
    g->aliasretry = g->sched.now;
    startscan(g);
}

static void openalias(Gui *g, Str folder)
{
    g->aliasfolder    = clone(&g->perm, folder);
    g->aliassearch[0] = 0;
    g->aliasgame      = 0;
    g->aliasdlg       = 1;
}

// A stray folder's menu: the guess or the likeliest games, or a picker.
static void straymenu(Gui *g, Row *r)
{
    if (!ImGui::BeginPopupContextItem("row")) {
        return;
    }
    View    *v      = &g->view;
    Library *lib    = v->lib;
    Arena   *a      = &g->frame;  // its allocations stay put
    Str      folder = v->scan->strays[r->index];
    Guess   *gu     = strayguess(v->scan, folder);
    ImGui::BeginDisabled(g->lock < 0);
    Slice<Suggestion> ss = {};
    if (gu) {
        Suggestion s = {};
        s.game = gu->game;
        ss = push(a, ss, s);
    } else {
        // Once per menu and view: it compares the folder with every game
        if (ImGui::IsWindowAppearing() || g->suggen!=g->viewgen ||
                g->sugstray!=r->index) {
            Slice<Suggestion> s = suggestgames(a, lib, v->scan, folder, countof(g->sugs));
            g->suggen   = g->viewgen;
            g->sugstray = r->index;
            g->nsugs    = (i32)s.len;
            for (iz i = 0; i < s.len; i++) {
                g->sugs[i] = s[i];
            }
        }
        ss = {g->sugs, g->nsugs, g->nsugs};
    }
    for (iz i = 0; i < ss.len; i++) {
        Game *gm = &lib->games[ss[i].game];
        Str   l  = concat(a, concat(a, ICON_FOLDER "  It's ", gm->title), "'s folder");
        if (ImGui::MenuItem(z(g, l))) {
            setalias(g, folder, gm->id);
        }
    }
    if (ImGui::MenuItem(ICON_SEARCH "  Choose its game\xe2\x80\xa6")) {
        openalias(g, folder);
    }
    ImGui::EndDisabled();
    ImGui::Separator();
    if (ImGui::MenuItem(ICON_FOLDER "  Show folder")) {
        Str at = join(a, g->root, folder);
        os_guireveal(g->os, *a, at);
    }
    ImGui::EndPopup();
}

static void rowmenu(Gui *g, Row *r)
{
    if (r->kind == ROW_STRAY) {
        straymenu(g, r);
        return;
    } else if (r->game < 0 || !ImGui::BeginPopupContextItem("row")) {
        return;
    }
    Library *lib = g->view.lib;
    Game    *gm  = &lib->games[r->game];
    // Its allocations stay put: helpers take scratch copies of the
    // frame arena, which would overlap a copy held here.
    Arena   *a   = &g->frame;
    GameScan *gs = g->view.scan->games + r->game;
    GameView *gv  = g->view.games + r->game;
    Install  *reg = r->kind==ROW_GAME && gv->inst>=0 ? &g->view.inst->list[gv->inst] : 0;
    reg = reg && reg->present ? reg : 0;
    Install  *in  = reg && reg->progs.len ? reg : 0;  // playable
    if (in) {
        i32 def = defaultprogram(in, findrun(&g->config, in->id));
        if (ImGui::MenuItem(ICON_PLAY "  Play")) {
            play(g, in, def);
        }
        if (in->progs.len>1 && ImGui::BeginMenu(ICON_PLAY "  Play program")) {
            for (iz i = 0; i < in->progs.len; i++) {
                ImGui::PushID((i32)i);
                if (ImGui::MenuItem(z(g, progname(a, &in->progs[i])))) {
                    play(g, in, (i32)i);
                }
                ImGui::PopID();
            }
            ImGui::EndMenu();
        }
        if (in->progs.len>1 && ImGui::BeginMenu(ICON_GEAR "  Default program")) {
            for (iz i = 0; i < in->progs.len; i++) {
                ImGui::PushID((i32)i);
                b32 can = g->lock>=0 && !g->config.err.len;
                if (ImGui::MenuItem(z(g, progname(a, &in->progs[i])), 0, i==def, can) && i!=def) {
                    setdefault(g, in, (i32)i);
                }
                ImGui::PopID();
            }
            ImGui::EndMenu();
        }
    }
    if (reg) {  // a broken install, with nothing to play, still goes
        if (ImGui::MenuItem(ICON_FOLDER "  Show install folder")) {
            os_guireveal(g->os, *a, reg->path);
        }
        if (reg->kind == INST_OFFLINE) {  // Galaxy's keep only Play
            Str why  = installwhy(g);
            Str cant = why.len ? why
                     : !reg->uninst.len ? Str("Its registration and Inno Setup's don't agree "
                                              "on an uninstaller, so it may not be an install "
                                              "of GOG's installer.")
                     : gv->upset<0 ? Str("GOG lists no one Windows installer of it in its "
                                         "installed language, or it's ignored.")
                     : !gv->upready ? Str("GOG's installer of it isn't downloaded.")
                     : Str{};
            ImGui::BeginDisabled(cant.len > 0);
            if (ImGui::MenuItem(gv->upgrade ? ICON_PACKAGE "  Upgrade\xe2\x80\xa6"
                                            : ICON_PACKAGE "  Reinstall\xe2\x80\xa6")) {
                openinstall(g, r->game, -1, PLAN_UPGRADE);
            }
            ImGui::EndDisabled();
            if (cant.len) {
                tooltip(cant);
            }
            ImGui::BeginDisabled(why.len > 0);
            if (ImGui::MenuItem(ICON_TRASH "  Uninstall\xe2\x80\xa6")) {
                openinstall(g, r->game, -1, PLAN_UNINSTALL);
            }
            ImGui::EndDisabled();
            if (why.len) {
                tooltip(why);
            }
        }
        ImGui::Separator();
    }
    ImGui::BeginDisabled(!gs->folder);
    if (ImGui::MenuItem(ICON_FOLDER "  Show folder")) {
        Str dir = join(a, g->root, gs->dirname);
        os_guireveal(g->os, *a, dir);
    }
    ImGui::EndDisabled();
    if (ImGui::MenuItem(ICON_EXTERNAL "  GOG page")) {
        Str page = gm->page.data ? gm->page : concat(a, "/en/game/", gm->slug);
        Str url  = concat(a, gogsite, page);
        os_openurl(g->os, *a, url);
    }
    ImGui::Separator();
    if (r->kind == ROW_OLD) {
        OldRow    *o   = &g->view.old[r->index];
        Slice<Str> one = {};
        one = push(a, one, oldrel(a, g->view.scan, o));
        ImGui::BeginDisabled(!oldcheckable(o) || !cantrash(g));
        if (ImGui::MenuItem(ICON_TRASH "  Recycle\xe2\x80\xa6")) {
            opentrash(g, one, 0);
        }
        if (ImGui::MenuItem(ICON_WARNING "  Delete for good\xe2\x80\xa6")) {
            opentrash(g, one, 1);
        }
        ImGui::EndDisabled();
        ImGui::EndPopup();
        return;
    }
    Slice<i32> sets = rowsets(g, a, r);
    ImGui::BeginDisabled(!writable(g) || !sets.len);
    if (ImGui::MenuItem(ICON_DOWNLOAD "  Download\xe2\x80\xa6")) {
        openconfirm(g, sets, 0);
    }
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!g->q || g->lock<0 || !rowlocal(g, a, r).len);
    if (ImGui::MenuItem(ICON_SHIELD "  Verify")) {
        rowverify(g, r);
    }
    ImGui::EndDisabled();
    if (MAGOG_INSTALLS) {
        // A game not yet installed, or a set that is a Windows installer
        // or an extra that may be one
        i32 set = -1;
        b32 can = r->kind==ROW_GAME && g->view.games[r->game].inst<0;
        if (r->kind==ROW_SET || r->kind==ROW_PART || r->kind==ROW_FILE) {
            FileSet *s = &lib->sets[r->set];
            LibFile *f = &lib->files[lib->members[s->member]];
            set = r->set;
            can = (s->kind==KIND_INSTALLER && s->os==OS_WINDOWS) ||
                  (s->kind==KIND_EXTRA && endswithfold(f->filename, ".exe"));
        }
        if (can) {
            Str why = installwhy(g);
            ImGui::BeginDisabled(why.len > 0);
            if (ImGui::MenuItem(ICON_PACKAGE "  Install\xe2\x80\xa6")) {
                openinstall(g, r->game, set);
            }
            ImGui::EndDisabled();
            if (why.len) {
                tooltip(why);
            }
        }
    }
    Slice<i32> galaxy = rowgalaxy(g, a, r);
    if (galaxy.len) {
        ImGui::BeginDisabled(!g->q || g->lock<0 || g->adoptdlg);
        if (ImGui::MenuItem(ICON_GALAXY "  Continue in Magog\xe2\x80\xa6")) {
            openadopt(g, galaxy);
        }
        ImGui::EndDisabled();
    }
    Str key = rowignorekey(g, a, r);
    b32 ign = member(g->config.ignore, key);
    ImGui::BeginDisabled(!key.len);
    if (ImGui::MenuItem(ign ? ICON_IGNORE "  Stop ignoring" : ICON_IGNORE "  Ignore")) {
        toggleignore(g, key);
    }
    ImGui::EndDisabled();
    ImGui::EndPopup();
}

static void uikeys(Gui *g, Slice<Row> rows, Slice<i32> games);

static void uitable(Gui *g, Slice<i32> games)
{
    View *v = &g->view;
    Listing   *l    = &g->listing;
    Slice<Row> rows = {};
    if (g->tab==VIEW_OLD && games.data==l->shown && l->viewgen==g->viewgen) {
        rows = {alloc<Row>(&g->frame, l->old.len), l->old.len, l->old.len};
        copybytes(rows.data, l->old.data, rows.len*(iz)sizeof(Row));
    } else {
        rows = viewrows(&g->frame, v, g->tab, games, isexpanded, g, g->sortkey, g->sortdesc);
    }
    g->rows = rows;
    if (g->cursor >= rows.len) {
        g->cursor = (i32)rows.len - 1;
    }
    uikeys(g, rows, games);
    g->qfiles = 0;
    for (iz i = 0; g->q && i < g->q->items.len; i++) {
        Item *it = g->q->items.data + i;
        if (it->gone || it->state==I_DONE) continue;
        for (iz k = 0; k < it->members.len; k++) {
            Member *m = it->members.data + k;
            if (m->state==M_KEEP || m->state==M_PLACED) continue;
            *upsert(&g->qfiles, filemark(&g->frame, it->game, m->rec.file), &g->frame) = m;
        }
    }

    ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable |
                            ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit |
                            ImGuiTableFlags_PadOuterX |
                            (g->tab!=VIEW_OLD ? ImGuiTableFlags_Sortable : 0);
    // The window doesn't scroll: the status bar, then the transfers
    // panel, then the table share the height, and the panel gives way
    // to keep a few of the table's rows
    ImVec2 avail = ImGui::GetContentRegionAvail();
    f32 rowh   = ImGui::GetFrameHeight() + 2*ImGui::GetStyle().CellPadding.y;
    f32 mintab = 4*rowh;
    avail.y -= ImGui::GetFrameHeightWithSpacing() + px(g, 4);  // the status bar
    g->xfersroom = avail.y - mintab - px(g, 4);
    f32 xh = xfersheight(g);
    avail.y -= xh + (xh>0 ? px(g, 4) : 0);
    avail.y  = avail.y<rowh ? rowh : avail.y;
    // Out to the window's right edge, past its padding, so that the
    // scrollbar sits against the edge: maximized, against the display's,
    // where the mouse can't overshoot it
    avail.x += ImGui::GetStyle().WindowPadding.x;
    if (!ImGui::BeginTable("games", COL_COUNT, flags, avail)) {
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    // Room for a set's checkbox, indented under its game's
    ImGui::TableSetupColumn("##check", ImGuiTableColumnFlags_NoSort|ImGuiTableColumnFlags_NoResize,
                            ImGui::GetFrameHeight() + px(g, CHECK_INDENT+2));
    ImGui::TableSetupColumn(g->tab==VIEW_OLD ? "File" : "Title",
                            ImGuiTableColumnFlags_WidthStretch|ImGuiTableColumnFlags_DefaultSort,
                            0, SORT_TITLE);
    ImGui::TableSetupColumn("Status", 0, px(g, 190), SORT_STATUS);
    b32 inview = g->tab == VIEW_INSTALLED;
    ImGui::TableSetupColumn(g->tab==VIEW_OLD ? "Size" : inview ? "Version" : "To fetch",
                            0, px(g, 90), SORT_FETCH);
    ImGui::TableSetupColumn(g->tab==VIEW_OLD ? "Date" : inview ? "Installed" : "Built",
                            0, px(g, 96), SORT_BUILT);
    // The headers, the first a checkbox for every game listed: checked
    // when all are, so a click checks all or clears them all
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    for (i32 c = 0; c < COL_COUNT; c++) {
        if (!ImGui::TableSetColumnIndex(c)) continue;
        if (c != COL_CHECK) {
            ImGui::TableHeader(ImGui::TableGetColumnName(c));
            continue;
        }
        if (g->tab == VIEW_OLD) {
            i32 st = oldcheck(g, rows, 0, rows.len);
            if (st < 0) continue;
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                                ImVec2(ImGui::GetStyle().FramePadding.x, px(g, 2)));
            if (tricheck((char *)"##all", st)) {
                oldselectrows(g, rows, 0, rows.len, st != 2);
            }
            ImGui::PopStyleVar();
            tooltip(st==2 ? Str("Uncheck every file listed") : Str("Check every file listed"));
            continue;
        } else if (inview) {
            continue;  // nothing to check
        }
        i32 all = 0, none = 0, any = 0;
        for (iz i = 0; i < games.len; i++) {
            i32 st = gamecheck(&g->view, games[i], issetselected, g);
            b32 can = 0;
            for (i32 si = g->view.setbeg[games[i]]; si < g->view.setbeg[games[i]+1]; si++) {
                can |= setcheckable(&g->view, si);
            }
            if (!can) continue;
            any++;
            all  += st == 2;
            none += st == 0;
        }
        if (!any) continue;
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                            ImVec2(ImGui::GetStyle().FramePadding.x, px(g, 2)));
        if (tricheck((char *)"##all", all==any ? 2 : none==any ? 0 : 1)) {
            for (iz i = 0; i < games.len; i++) {
                selectgame(g, games[i], all != any);
            }
        }
        ImGui::PopStyleVar();
        tooltip(all==any ? Str("Uncheck every game listed") : Str("Check every game listed"));
    }
    if (ImGuiTableSortSpecs *ss = ImGui::TableGetSortSpecs()) {
        if (ss->SpecsDirty && ss->SpecsCount) {
            g->sortkey  = (i32)ss->Specs[0].ColumnUserID;
            g->sortdesc = ss->Specs[0].SortDirection == ImGuiSortDirection_Descending;
            ss->SpecsDirty = 0;
        }
    }

    f32 scroll = ImGui::GetScrollY();
    f32 viewh  = ImGui::GetWindowHeight();
    f32 total  = 0;
    for (iz i = 0; i < rows.len; i++) {
        total += rowheight(g, &rows[i]);
    }
    if (g->scrollto >= 0 && g->scrollto < rows.len) {
        f32 y = 0;
        for (i32 i = 0; i < g->scrollto; i++) y += rowheight(g, &rows[i]);
        f32 h    = rowheight(g, &rows[g->scrollto]);
        f32 head = ImGui::GetFrameHeight();
        if (y < scroll) {
            ImGui::SetScrollY(y);
        } else if (y+h > scroll+viewh-head) {
            ImGui::SetScrollY(y + h - (viewh - head));
        }
    }
    g->scrollto = -1;

    f32 y = 0, skip = 0;
    iz  i = 0;
    for (; i<rows.len && y+rowheight(g, &rows[i])<scroll; i++) {
        f32 h = rowheight(g, &rows[i]);
        y    += h;
        skip += h;
    }
    if (skip > 0) {
        ImGui::TableNextRow(0, skip);
    }
    for (; i<rows.len && y<scroll+viewh; i++) {
        Row *r = &rows[i];
        f32  h = rowheight(g, r);
        ImGui::TableNextRow(0, h);
        ImGui::TableSetColumnIndex(0);
        g->rowtop = ImGui::GetCursorScreenPos().y - ImGui::GetStyle().CellPadding.y;
        g->rowh   = h;
        u32 bg = i==g->cursor ? g->pal->selrow
               : r->kind==ROW_HEAD ? g->pal->stripe
               : r->kind==ROW_GAME && (i & 1) ? g->pal->stripe : 0;
        if (bg) {
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, bg);
        }
        i32 key[] = {r->kind, r->game, r->set, r->file, r->index};
        ImGui::PushID((char *)key, (char *)(key + countof(key)));
        // A row is also known by what it shows, so an open menu closes,
        // not moves to another, when a scan or a new library reorders:
        // a folder or old file by its name, a set by its key, a game by
        // its id, a file by its URL
        Library *lib  = g->view.lib;
        b32      sets = r->kind==ROW_SET || r->kind==ROW_PART || r->kind==ROW_FILE;
        Str name = r->kind==ROW_STRAY ? g->view.scan->strays[r->index]
                 : r->kind==ROW_OLD   ? oldrel(&g->frame, g->view.scan, &g->view.old[r->index])
                 : sets               ? setselkey(&g->frame, lib, r->set)
                 : r->kind==ROW_GAME  ? idkey(&g->frame, lib->games[r->game].id)
                 :                      Str{};
        if (r->kind==ROW_PART || r->kind==ROW_FILE) {
            name = concat(&g->frame, concat(&g->frame, name, " "), lib->files[r->file].url);
        }
        if (name.len) {
            ImGui::PushID((char *)name.data, (char *)name.data+name.len);
        }
        // The whole row, behind its cells: the context menu and a click.
        // Its hover is the row's background, under the table's lines.
        ImGui::TableSetColumnIndex(COL_TITLE);
        ImVec2 at = ImGui::GetCursorPos();
        ImGui::PushStyleColor(ImGuiCol_Header, 0);
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, 0);
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, 0);
        ImGui::SetNextItemAllowOverlap();
        f32 inner = h - 2*ImGui::GetStyle().CellPadding.y;
        if (ImGui::Selectable("##row", false, ImGuiSelectableFlags_SpanAllColumns, ImVec2(0, inner))) {
            g->cursor = (i32)i;
        }
        Install *in = r->kind==ROW_GAME && g->tab==VIEW_INSTALLED ? playable(g, r->game) : 0;
        if (in && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            play(g, in, defaultprogram(in, findrun(&g->config, in->id)));
        }
        ImGui::PopStyleColor(3);
        if (ImGui::IsItemActive()) {
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, g->pal->press);
        } else if (ImGui::IsItemHovered()) {
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, g->pal->hover);
        }
        rowmenu(g, r);
        ImGui::SetCursorPos(at);
        switch (r->kind) {
        case ROW_GAME:   gamerow(g, r, (i32)i, h); break;
        case ROW_HEAD:   headrow(g, rows, i);      break;
        case ROW_OLD:
        case ROW_STRAY:  oldrow(g, r);             break;
        default:         filerow(g, r);            break;
        }
        if (name.len) {
            ImGui::PopID();
        }
        ImGui::PopID();
        y += h;
    }
    if (total-y > 0) {
        ImGui::TableNextRow(0, total-y);
    }
    if (!rows.len) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(COL_TITLE);
        textcolor(cstr(g->search).len ? Str("No games match the search.")
                                      : Str("Nothing here."), g->pal->dim);
    }
    ImGui::EndTable();
}


// Keyboard: Ctrl+F search, Ctrl+1..6 the views with tabs, F5 sync and
// installs, Ctrl+D the view's action, arrows to move, Right and Left to
// expand and collapse, Space to check, Enter to play (Installed).

static void uikeys(Gui *g, Slice<Row> rows, Slice<i32> games)
{
    if (ImGui::GetIO().WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        return;
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_F)) {
        g->focussearch = 1;
    }
    for (i32 v = 0, n = 0; v < VIEW_COUNT; v++) {
        if (!tabshown(v)) continue;
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | (ImGuiKey)(ImGuiKey_1 + n++))) {
            g->tab      = v;
            g->tabforce = 1;
            g->cursor   = -1;
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F5, false)) {
        startinstalls(g);
        if (g->signedin && g->lock>=0) {
            startsyncgui(g, 0);
        }
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_D)) {
        openaction(g, games);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && g->search[0]) {
        g->search[0] = 0;
    }
    if (!rows.len) {
        return;
    }
    i32 n = (i32)rows.len;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
        g->cursor   = g->cursor+1<n ? g->cursor+1 : n-1;
        g->scrollto = g->cursor;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
        g->cursor   = g->cursor>0 ? g->cursor-1 : 0;
        g->scrollto = g->cursor;
    }
    if (g->cursor < 0) {
        return;
    }
    Row *r = &rows[g->cursor];
    Install *in = r->kind==ROW_GAME && g->tab==VIEW_INSTALLED ? playable(g, r->game) : 0;
    if (in && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
               ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) {
        play(g, in, defaultprogram(in, findrun(&g->config, in->id)));
    }
    if (r->kind==ROW_GAME && (ImGui::IsKeyPressed(ImGuiKey_RightArrow, false) ||
                              ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false))) {
        b32 want = ImGui::IsKeyPressed(ImGuiKey_RightArrow, false);
        if (isexpanded(g, r->game) != want) toggleexpand(g, r->game);
    } else if (r->kind!=ROW_GAME && ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false)) {
        for (i32 i = g->cursor; i >= 0; i--) {
            if (rows[i].kind == ROW_GAME) {
                g->cursor   = i;
                g->scrollto = i;
                break;
            }
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false) && g->tab!=VIEW_INSTALLED) {
        if (r->kind == ROW_GAME) {
            selectgame(g, r->game, gamecheck(&g->view, r->game, issetselected, g) != 2);
        } else if (r->kind==ROW_SET || r->kind==ROW_FILE || r->kind==ROW_PART) {
            selectset(g, r->set, !issetselected(g, r->set));
        } else if (r->kind==ROW_OLD && oldcheckable(&g->view.old[r->index])) {
            OldRow *o = &g->view.old[r->index];
            oldselect(g, o, !oldselected(g, o));
        } else if (r->kind == ROW_HEAD) {
            iz  end = groupend(rows, g->cursor);
            i32 st  = oldcheck(g, rows, g->cursor+1, end);
            if (st >= 0) oldselectrows(g, rows, g->cursor+1, end, st != 2);
        }
    }
}


// Downloads

// Whether the queue may change the folder: changes allowed, lock held.
static b32 writable(Gui *g)
{
    return g->q && g->fs->writable && g->lock>=0;
}

static void notice(Gui *g, Str s, i32 tone)
{
    iz n = s.len<countof(g->noticebuf) ? s.len : countof(g->noticebuf);
    copybytes(g->noticebuf, s.data, n);
    g->notice     = {g->noticebuf, n};
    g->noticetone = tone;
}

// The sets the current view's action takes, over its games.
static Slice<i32> actionsets(Gui *g, Arena *a, Slice<i32> games)
{
    View      *v   = &g->view;
    b32        sel = byselection(g, games);
    Slice<i32> r   = {};
    for (iz i = 0; i < games.len; i++) {
        i32 gi = games[i];
        for (i32 si = v->setbeg[gi]; si < v->setbeg[gi+1]; si++) {
            u8  sc   = v->setcat[si];
            b32 want = sel ? setcheckable(v, si) && issetselected(g, si)
                     : g->tab==VIEW_UPDATES ? updating(sc) : sc==CAT_NEW;
            if (want) {
                r = push(a, r, si);
            }
        }
    }
    return r;
}

// What dropqueued reads of a planned item, in a: its state and folder,
// and each member's name, size and MD5. The rest stays in scratch.
static Item plannedcopy(Arena *a, Item *it)
{
    Item r   = {};
    r.state  = it->state;
    r.folder = clone(a, it->folder);
    iz n     = it->members.len;
    r.members = {alloc<Member>(a, n), n, n};
    for (iz k = 0; k < n; k++) {
        Rec *from = &it->members[k].rec;
        Rec *to   = &r.members[k].rec;
        to->file  = clone(a, from->file);
        to->bytes = from->bytes;
        to->md5   = clone(a, from->md5);
    }
    return r;
}

// What queueing these sets would do, as the confirmation lists it. Each
// set is planned in scratch, and only what the plan keeps goes into a,
// so a large confirmation costs about a kilobyte per set.
static ConfirmPlan *planconfirm(Gui *g, Arena *a, Arena scratch, Slice<i32> sets, b32 anyfile)
{
    ConfirmPlan *p      = alloc<ConfirmPlan>(a);
    View        *v      = &g->view;
    Library     *lib    = v->lib;
    iz           budget = pathbudget(g->fs->faults);
    i64          now    = os_time(g->os);
    i32          added  = 0;  // new items: queueadd numbers only these
    Slice<Item>  planned = {};  // queueadd sees each before the next
    QueueIndex   x       = newqindex(g->q);
    for (iz i = 0; i < sets.len; i++) {
        Arena t     = scratch;
        u8   *prior = p->sum.longest.data;
        Item  it    = planitem(&t, g->fs, v, sets[i], anyfile, 0, now, &p->sum, g->q->next+added, budget);
        if (p->sum.longest.data != prior) {
            p->sum.longest = clone(a, p->sum.longest);
        }
        FileSet *s = &lib->sets[sets[i]];
        i64      id = lib->games[s->game].id;
        Item    *have = finditem(g->q, &x, id, s->key, 0);
        Item    *done = finditem(g->q, &x, id, s->key, 1);
        if (!it.members.len) {
            continue;
        } else if (have && have->paused && !have->removing) {
            p->items++;       // queueadd resumes it; what it still needs
            p->sum.resumed++; //   counts in owed already
            p->lines = push(a, p->lines, concat(a, it.title, concat(a,
                            " \xe2\x80\xba ", concat(a, it.setkey, "  resume"))));
            continue;
        } else if (have || (done && sameasdone(g->fs, t, done, &it)) ||
                   !dropqueued(g->q, &x, &t, &it, planned)) {
            p->sum.queued++;  // queueadd skips it
            continue;
        }
        p->items++;
        added++;
        planned = push(a, planned, plannedcopy(a, &it));
        indexitem(&x, &planned[planned.len-1], planned.len-1, 1);
        if (it.state == I_BLOCKED) {
            // Queued, but waiting on the user: nothing fetched for now
            p->sum.blocked++;
            p->lines = push(a, p->lines, concat(a, it.title, concat(a,
                            " \xe2\x80\xba ", concat(a, it.setkey, concat(a, "  blocked: ", it.why)))));
            continue;
        }
        for (iz k = 0; k < it.members.len; k++) {
            Member    *m  = it.members.data + k;
            FileState *fs = 0;
            for (i32 j = 0; j < s->nmember; j++) {
                i32 fi = lib->members[s->member+j];
                if (lib->files[fi].resolved && equalfold(lib->files[fi].filename, m->rec.file)) {
                    fs = v->scan->files + fi;
                }
            }
            b32 moves = !m->check && fs && (fs->status==FILE_OK || fs->status==FILE_SIZE);
            Buf l(&t, 256);
            print(&l, it.title);
            print(&l, " \xe2\x80\xba ");
            print(&l, m->rec.file);
            print(&l, m->check ? Str("  check: kept if identical, else replaced")
                    : moves    ? Str("  replace: yours moves to old/")
                    : Str("  fetch"));
            if (!m->check) {
                print(&l, " \xc2\xb7 ");
                printsize(&l, m->rec.bytes);
                p->files++;
                p->bytes += m->rec.bytes;
            } else {
                p->checks++;
            }
            if (moves) {
                p->moving++;
                p->moved += fs->size;
            }
            p->lines = push(a, p->lines, clone(a, finish(&l)));
        }
    }
    endqindex(g->q, &x);
    return p;
}

// Ask to queue these sets: the confirmation, worked out once.
static void openconfirm(Gui *g, Slice<i32> sets, b32 anyfile)
{
    if (!writable(g) || !g->actmem) {
        return;
    }
    // Callers pass sets in a copy of the frame arena, so nothing else
    // may be allocated there before they are copied.
    Arena a = newarena(g->actmem);
    Slice<i32> r = {};
    for (iz i = 0; i < sets.len; i++) {
        r = push(&a, r, sets[i]);
    }
    g->confirmsets = r;
    g->confirmany  = anyfile;
    release(g->confirmlib);  // held, so its address can't be reused
    g->confirmlib  = retain(g->libsnap);
    g->confirmq    = g->q;
    g->plan        = planconfirm(g, &a, g->frame, r, anyfile);  // sets copied
    Arena t = g->frame;
    g->freebytes   = g->rooterr.len ? -1 : os_diskfree(g->os, t, g->root);
    g->plan->owed  = queueowed(g->q);
    g->confirmdlg  = 1;
}

// The view's action: confirm and download if changes are allowed, else
// show what it would do.
static void openaction(Gui *g, Slice<i32> games)
{
    if (!g->hasview) {
        return;
    } else if (g->tab == VIEW_INSTALLED) {
        if (installwhy(g).len || g->upqrun) {
            return;
        }
        g->upqn    = 0;
        g->upqmore = 0;
        for (iz i = 0; i < games.len; i++) {
            b32 up = upgradable(&g->view, games[i]);
            if (up && g->upqn<countof(g->upq)) {
                g->upq[g->upqn++] = g->view.lib->games[games[i]].id;
            } else {
                g->upqmore += up;
            }
        }
        g->upqdlg = g->upqn > 0;
        return;
    } else if (g->tab == VIEW_OLD) {
        opentrash(g, oldpicked(g, &g->frame, games), 0);
        return;
    } else if (!writable(g)) {
        g->readonlydlg = 1;
        return;
    }
    // In the frame arena itself: issetselected takes scratch copies
    openconfirm(g, actionsets(g, &g->frame, games), 0);
}

static void openallow(Gui *g)
{
    if (!g->root.len || g->rooterr.len) {
        return;
    }
    Arena      a  = g->frame;
    LibConfig *lc = findlib(&g->perm, &g->config, g->root);
    g->allow     = allowcheck(g->app, a, lc, g->libsnap ? &g->libsnap->lib : 0);
    g->allowsure = 0;
    g->allowdlg  = 1;
}

// A row's sets to download: a game's that need fetching, or the row's.
static Slice<i32> rowsets(Gui *g, Arena *a, Row *r)
{
    View      *v  = &g->view;
    Slice<i32> sets = {};
    if (r->kind == ROW_GAME) {
        for (i32 si = v->setbeg[r->game]; si < v->setbeg[r->game+1]; si++) {
            if (updating(v->setcat[si]) || v->setcat[si]==CAT_NEW) {
                sets = push(a, sets, si);
            }
        }
    } else if (r->kind==ROW_SET || r->kind==ROW_FILE || r->kind==ROW_PART) {
        u8  c = v->setcat[r->set];
        if (updating(c) || c==CAT_NEW) {
            sets = push(a, sets, r->set);
        }
    }
    return sets;
}

// The files of a row that are in the folder, so can be verified.
static Slice<i32> rowlocal(Gui *g, Arena *a, Row *r)
{
    View    *v   = &g->view;
    Library *lib = v->lib;
    Slice<i32> files = {};
    if (r->kind == ROW_GAME) {
        Game *gm = &lib->games[r->game];
        for (i32 k = 0; k < gm->nfile; k++) files = push(a, files, gm->file+k);
    } else if (r->kind == ROW_SET) {
        FileSet *s = &lib->sets[r->set];
        for (i32 k = 0; k < s->nmember; k++) files = push(a, files, lib->members[s->member+k]);
    } else if (r->kind==ROW_FILE || r->kind==ROW_PART) {
        files = push(a, files, r->file);
    }
    Slice<i32> r2 = {};
    for (iz i = 0; i < files.len; i++) {
        FileState *fs = v->scan->files + files[i];
        if (fs->status==FILE_OK || fs->status==FILE_SIZE) {
            r2 = push(a, r2, files[i]);
        }
    }
    return r2;
}

static void rowverify(Gui *g, Row *r)
{
    View    *v   = &g->view;
    Library *lib = v->lib;
    Arena    a   = g->frame;
    Slice<i32> files = rowlocal(g, &a, r);
    i32 n     = 0;
    i64 bytes = 0;
    for (iz i = 0; i < files.len; i++) {
        LibFile   *f  = &lib->files[files[i]];
        FileState *fs = v->scan->files + files[i];
        Game *gm = &lib->games[f->game];
        PendingVerify p = {};
        p.path  = filerel(&g->perm, lib, v->scan, files[i]);
        p.md5   = clone(&g->perm, f->md5);
        p.title = clone(&g->perm, gm->title);
        g->verifywait = push(&g->perm, g->verifywait, p);
        n++;
        bytes += fs->size;
    }
    Buf b(&a);
    if (n) {
        print(&b, "Verifying ");
        print(&b, (i64)n);
        print(&b, n==1 ? Str(" file, ") : Str(" files, "));
        printsize(&b, bytes);
        g->xfersopen = 1;
    } else {
        print(&b, "Nothing to verify: none of those files is in the folder.");
    }
    notice(g, finish(&b), TONE_DIM);
    scheddirty(&g->sched);  // the next frame pumps; g->qfiles stays put now
}

// The ignore key of a row: a game, a set, or a file.
static Str rowignorekey(Gui *g, Arena *a, Row *r)
{
    Library *lib = g->view.lib;
    Buf      b(a);
    if (r->kind == ROW_GAME) {
        print(&b, "g:");
        print(&b, lib->games[r->game].id);
        return finish(&b);
    } else if (r->kind == ROW_SET) {
        FileSet *s = &lib->sets[r->set];
        print(&b, lib->games[s->game].id);
        putbyte(&b, ':');
        print(&b, s->key);
        return finish(&b);
    } else if ((r->kind==ROW_FILE || r->kind==ROW_PART) && lib->files[r->file].resolved) {
        LibFile *f = &lib->files[r->file];
        return filemark(a, lib->games[f->game].id, f->filename);
    }
    return {};
}

static void toggleignore(Gui *g, Str key)
{
    Config     c   = g->config;
    Slice<Str> ks  = {};
    b32        had = 0;
    for (iz i = 0; i < c.ignore.len; i++) {
        if (c.ignore[i] == key) {
            had = 1;
        } else {
            ks = push(&g->perm, ks, c.ignore[i]);
        }
    }
    if (!had) {
        ks = push(&g->perm, ks, clone(&g->perm, key));
    }
    c.ignore = ks;
    if (!saveconfig(g->app, g->frame, c)) {
        notice(g, "Could not save config.json.", TONE_BAD);
        return;
    }
    g->config    = c;
    g->viewdirty = 1;
    notice(g, had ? Str("No longer ignored.") : Str("Ignored: left out of updates and counts."),
           TONE_DIM);
}

// A progress bar drawn by hand, as an item: a rounded track and fill,
// and the percentage over both in their own colors.
// Sizes that change as they're watched, drawn in slots of fixed width:
// the whole part right-aligned against where the point goes, then the
// fraction and the unit, each in room for the widest, so that a value
// going 10.9, 10, 11.1 stays put and its unit doesn't move.
static f32 sizeslotwidth(Str suffix)
{
    f32 digits = ImGui::CalcTextSize("000").x;
    f32 frac   = ImGui::CalcTextSize(".0").x;
    f32 unit   = 0;
    static char const *units[] = {" B", " kB", " MB", " GB", " TB"};
    for (i32 i = 0; i < countof(units); i++) {
        f32 w = ImGui::CalcTextSize(units[i]).x;
        unit = w>unit ? w : unit;
    }
    if (suffix.len) {
        unit += ImGui::CalcTextSize((char *)suffix.data, (char *)suffix.data+suffix.len).x;
    }
    return digits + frac + unit;
}

// Draw n in its slot at the cursor; with more, stay on the line at the
// slot's end.
static void sizeslot(Gui *g, i64 n, Str suffix, u32 color, b32 more)
{
    Arena a  = g->frame;
    f32   x0 = ImGui::GetCursorPosX();
    // As printsize, but one decimal at most, so there's less to reserve
    static Str const units[] = {"B", "kB", "MB", "GB", "TB"};
    f64 v = (f64)n;
    i32 u = 0;
    for (; v>=999.95 && u<4; u++) {
        v /= 1000;
    }
    Buf b(&a, 32);
    printfloat(&b, u ? v : (f64)n, u ? 1 : 0);
    Cut part  = cut(finish(&b), '.');
    Str whole = part.head;
    Str frac  = part.ok ? concat(&a, ".", part.tail) : Str{};
    f32 digits = ImGui::CalcTextSize("000").x;
    f32 fracw  = ImGui::CalcTextSize(".0").x;
    f32 ww     = ImGui::CalcTextSize((char *)whole.data, (char *)whole.data+whole.len).x;
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::SetCursorPosX(x0 + digits - ww);
    text(whole);
    if (frac.len) {
        ImGui::SameLine(0, 0);
        text(frac);
    }
    ImGui::SameLine(0, 0);
    ImGui::SetCursorPosX(x0 + digits + fracw);
    text(concat(&a, concat(&a, " ", units[u]), suffix));
    ImGui::PopStyleColor();
    if (more) {
        ImGui::SameLine(0, 0);
        ImGui::SetCursorPosX(x0 + sizeslotwidth(suffix));
    }
}

static void progressbar(Gui *g, f32 w, f64 frac, b32 paused, b32 label)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    f32    h  = label ? smallline(g) + px(g, 2) : px(g, 6);
    ImVec2 p  = ImGui::GetCursorScreenPos();
    ImVec2 q  = ImVec2(p.x+w, p.y+h);
    f32    rr = h/2;
    frac = frac<0 ? 0 : frac>1 ? 1 : frac;
    f32    fx = p.x + (f32)(w*frac);
    dl->AddRectFilled(p, q, g->pal->bartrack, rr);
    if (frac > 0) {
        // The track's shape, cut off at the fraction
        dl->PushClipRect(p, ImVec2(fx, q.y), true);
        dl->AddRectFilled(p, q, paused ? g->pal->barpaused : g->pal->barfill, rr);
        dl->PopClipRect();
    }
    if (label) {
        Arena a = g->frame;
        Buf   b(&a, 8);
        print(&b, (i64)(frac*100));
        putbyte(&b, '%');
        Str s = finish(&b);
        pushsmall(g);
        ImVec2 ts = ImGui::CalcTextSize((char *)s.data, (char *)s.data+s.len);
        ImVec2 tp = ImVec2(p.x+(w-ts.x)/2, p.y+(h-ts.y)/2);
        dl->PushClipRect(ImVec2(fx, p.y), q, true);
        dl->AddText(tp, g->pal->barlabeltrack, (char *)s.data, (char *)s.data+s.len);
        dl->PopClipRect();
        dl->PushClipRect(p, ImVec2(fx, q.y), true);
        dl->AddText(tp, g->pal->barlabelfill, (char *)s.data, (char *)s.data+s.len);
        dl->PopClipRect();
        popfont();
    }
    ImGui::Dummy(ImVec2(w, h));
}

// A spinner, turning a step on each progress tick.
static void spinner(Gui *g)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    f32    s = ImGui::GetTextLineHeight();
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 c = ImVec2(p.x+s/2, p.y+s/2);
    f32    a = (f32)((g->lasttick/100000) % 12) * (6.2831853f/12);
    dl->PathArcTo(c, s*0.36f, a, a+4.4f, 16);
    dl->PathStroke(g->pal->accent, px(g, 2));
    ImGui::Dummy(ImVec2(s, s));
}

static void printspan(Buf *b, i64 s)
{
    if (s >= 3600) {
        print(b, s/3600);
        putbyte(b, 'h');
        printpad(b, s/60%60, 2);
        putbyte(b, 'm');
    } else if (s >= 60) {
        print(b, s/60);
        putbyte(b, 'm');
        printpad(b, s%60, 2);
        putbyte(b, 's');
    } else {
        print(b, s);
        putbyte(b, 's');
    }
}

enum : i32 {
    G_NEEDS,
    G_HELD,
    G_ACTIVE,
    G_STAGED,
    G_PAUSED,
    G_QUEUED,
    G_FAILED,
    G_DONE,
    G_COUNT,
};

static char const *const groupnames[G_COUNT] = {
    "Needs you", "Held", "Active", "Waiting for other parts", "Paused",
    "Queued", "Failed", "Done",
};

static i32 xgroup(Item *it)
{
    if (it->removing) {
        return G_ACTIVE;
    }
    switch (it->state) {
    case I_BLOCKED: return G_NEEDS;
    case I_HELD:    return G_HELD;
    case I_STAGED:  return it->job ? G_ACTIVE : G_STAGED;
    case I_PAUSED:  return G_PAUSED;
    case I_QUEUED:  return it->paused ? G_PAUSED : G_QUEUED;
    case I_FAILED:  return G_FAILED;
    case I_DONE:    return G_DONE;
    }
    return G_ACTIVE;  // checking, downloading, finalizing
}

// What a member is doing, in a word.
static Str memberword(Item *it, Member *m)
{
    if (it->removing)                           return "removing";
    if (m->job && m->jobkind==JOB_FETCH)        return "downloading";
    if (m->job && m->jobkind==JOB_READBACK)     return "checking";
    if (m->job && m->jobkind==JOB_DISCARD)      return "discarding";
    if (it->job && it->jobkind==JOB_FINALIZE)   return "placing";
    if (it->job && it->jobkind==JOB_CHECK)      return "checking yours";
    if (it->job && it->jobkind==JOB_RECONCILE)  return "looking";
    switch (m->state) {
    case M_KEEP:       return "unchanged";
    case M_DOWNLOADED: return "downloaded";
    case M_STAGED:     return "staged";
    case M_PLACED:     return "placed";
    case M_FAILED:     return "failed";
    }
    return "waiting";
}

// An item's buttons, at the line's end.
// Keyed on the item, not the line: a Cancel menu left open stays with
// its item when lines above it go away.
static void itembuttons(Gui *g, Item *it, i32 group)
{
    QueueTask *q = g->q;
    Arena      a = g->frame;
    ImGui::PushID((char *)&it->id, (char *)(&it->id + 1));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(g, 4), px(g, 1)));
    if (group==G_ACTIVE || group==G_QUEUED || group==G_HELD || group==G_STAGED) {
        if (!it->removing && ImGui::SmallButton(ICON_PAUSE "##pause")) {
            queueitempause(q, it->id, 1);
        }
        tooltip("Pause");
    } else if (group == G_PAUSED) {
        if (ImGui::SmallButton(ICON_PLAY "##resume")) {
            queueitempause(q, it->id, 0);
            queuepause(q, 0);
        }
        tooltip("Resume");
    }
    if (group==G_NEEDS || group==G_FAILED || group==G_HELD) {
        ImGui::SameLine();
        if (ImGui::SmallButton(ICON_RETRY "##retry")) {
            queueretry(q, it->id);
        }
        tooltip("Retry");
    }
    if (group==G_DONE || group==G_NEEDS) {
        ImGui::SameLine();
        if (ImGui::SmallButton(ICON_FOLDER "##show")) {
            Str dir = join(&a, g->fs->root, it->folder);
            os_guireveal(g->os, a, dir);
        }
        tooltip("Show folder");
    }
    // As queueremove allows: a planned set only once it stopped
    b32 stopped = it->state==I_BLOCKED || it->state==I_FAILED;
    if (group!=G_DONE && !it->removing && (!it->planned || stopped)) {
        ImGui::SameLine();
        if (ImGui::SmallButton(ICON_STOP "##cancel")) {
            ImGui::OpenPopup("cancel");
        }
        tooltip("Cancel");
        if (ImGui::BeginPopup("cancel")) {
            if (ImGui::MenuItem("Keep partial: pause it")) {
                queueitempause(q, it->id, 1);
            }
            if (ImGui::MenuItem("Delete partial and remove")) {
                Str err = queueremove(q, it->id);
                if (err.data) {
                    notice(g, concat(&a, "Can't remove it: ", err), TONE_BAD);
                }
            }
            ImGui::EndPopup();
        }
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
}

enum : i32 {
    XC_ICON,
    XC_NAME,
    XC_STATE,
    XC_BYTES,
    XC_BAR,
    XC_SPEED,
    XC_ETA,
    XC_ACTIONS,
    XC_COUNT,
};

// A line's name: the game, then the file, or the set (m null).
static Str xname(Arena *a, Item *it, Member *m)
{
    Buf b(a, 256);
    print(&b, it->title);
    print(&b, " \xe2\x80\xba ");
    if (m) {
        print(&b, m->rec.file);
    } else if (it->members.len == 1) {
        print(&b, it->members[0].rec.file);
    } else {
        print(&b, it->setkey);
        print(&b, " (");
        print(&b, (i64)it->members.len);
        print(&b, " files)");
    }
    return finish(&b);
}

static i64 itembytes(Item *it)
{
    i64 bytes = 0;
    for (iz k = 0; k < it->members.len; k++) {
        bytes += it->members[k].state==M_KEEP ? 0 : it->members[k].rec.bytes;
    }
    return bytes;
}

// A finished line shows "done" a moment, fades, then folds shut, so it
// doesn't vanish from under the eye.
enum : i64 {
    LEAVE_HOLD = 350000,  // µs
    LEAVE_FADE = 250000,
    LEAVE_FOLD = 200000,
    LEAVE_ALL  = LEAVE_HOLD + LEAVE_FADE + LEAVE_FOLD,
};

// Drop the lines that are gone, and start one for each item that was
// in the Active group last frame and is done now.
static void noteleaving(Gui *g)
{
    QueueTask *q   = g->q;
    i64        now = g->sched.now;
    i32        n   = 0;
    for (i32 i = 0; i < g->nleaving; i++) {
        if (now-g->leaving[i].start < LEAVE_ALL) {
            g->leaving[n++] = g->leaving[i];
        }
    }
    g->nleaving = n;

    for (i32 j = 0; j < g->nwasactive; j++) {
        Item *it = itembyid(q, g->wasactive[j]);
        if (!it || it->state!=I_DONE || it->removing) {
            continue;
        }
        if (g->nleaving == countof(g->leaving)) {
            for (i32 i = 1; i < g->nleaving; i++) {
                g->leaving[i-1] = g->leaving[i];
            }
            g->nleaving--;
        }
        Leaving *l = g->leaving + g->nleaving++;
        Arena    a = g->frame;
        Str      s = xname(&a, it, 0);
        *l = {};
        l->item  = it->id;
        l->start = now;
        l->bytes = itembytes(it);
        l->len   = (i32)(s.len<countof(l->name) ? s.len : countof(l->name));
        copybytes(l->name, s.data, l->len);
    }

    g->nwasactive = 0;
    for (iz i = 0; i < q->items.len && g->nwasactive<countof(g->wasactive); i++) {
        Item *it = q->items.data + i;
        if (!it->gone && xgroup(it)==G_ACTIVE) {
            g->wasactive[g->nwasactive++] = it->id;
        }
    }
}

static f32 smoothstep(f32 t)
{
    t = t<0 ? 0 : t>1 ? 1 : t;
    return t*t*(3 - 2*t);
}

// A leaving line, returning how much of a row it takes.
static f32 leavingline(Gui *g, Leaving *l, i32 id)
{
    i64 t    = g->sched.now - l->start;
    f32 fade = 1 - smoothstep((f32)(t-LEAVE_HOLD)/(f32)LEAVE_FADE);
    f32 fold = 1 - smoothstep((f32)(t-LEAVE_HOLD-LEAVE_FADE)/(f32)LEAVE_FOLD);
    if (fade <= 0) {
        f32 rowh = ImGui::GetFrameHeight() + 2*ImGui::GetStyle().CellPadding.y;
        ImGui::TableNextRow(0, rowh*fold);
        return fold;
    }
    ImGui::TableNextRow();
    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha*fade);
    ImGui::TableSetColumnIndex(XC_ICON);
    textcolor(ICON_DONE, g->pal->tone[TONE_OK]);
    ImGui::TableSetColumnIndex(XC_NAME);
    textfit(Str{l->name, l->len});
    ImGui::TableSetColumnIndex(XC_STATE);
    pushsmall(g);
    textcolor("done", g->pal->tone[TONE_OK]);
    popfont();
    ImGui::TableSetColumnIndex(XC_BYTES);
    pushsmall(g);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + sizeslotwidth({}) + ImGui::CalcTextSize(" / ").x);
    sizeslot(g, l->bytes, {}, g->pal->dim, 0);
    popfont();
    ImGui::PopStyleVar();
    ImGui::PopID();
    return 1;
}

struct XLine {
    Item   *item;
    Member *member;
    b32     buttons;
};

// A line of the transfers panel; buttons on the first line of its item.
static void xline(Gui *g, Item *it, Member *m, i32 group, i32 id, b32 buttons)
{
    Arena a = g->frame;
    ImGui::TableNextRow();
    ImGui::PushID(id);
    ImGui::TableSetColumnIndex(XC_ICON);
    if (group == G_ACTIVE) {
        spinner(g);
    } else if (group==G_NEEDS || group==G_HELD) {
        textcolor(ICON_WARNING, g->pal->tone[TONE_AMBER]);
    } else if (group == G_FAILED) {
        textcolor(ICON_ERROR, g->pal->tone[TONE_BAD]);
    } else if (group == G_DONE) {
        textcolor(ICON_DONE, g->pal->tone[TONE_OK]);
    } else {
        textcolor(group==G_PAUSED ? Str(ICON_PAUSE) : Str("\xc2\xb7"), g->pal->dim);
    }

    ImGui::TableSetColumnIndex(XC_NAME);
    textfit(xname(&a, it, m));

    ImGui::TableSetColumnIndex(XC_STATE);
    Str word = m ? memberword(it, m) : Str(itemstates[it->state]);
    if (!m && it->paused && it->state!=I_DONE) word = "paused";
    if (group==G_NEEDS || group==G_HELD || group==G_FAILED) {
        word = it->why.len ? it->why : word;
        if (m && m->note.len) word = m->note;
    }
    pushsmall(g);
    textcolor(word, group==G_NEEDS || group==G_FAILED ? g->pal->tone[TONE_BAD]
                  : group==G_HELD ? g->pal->tone[TONE_AMBER] : g->pal->dim);
    popfont();
    if (word.len > 28) {
        tooltip(word);
    }

    i64 total = 0, done = 0;
    if (m) {
        total = m->rec.bytes;
        done  = m->state>=M_DOWNLOADED && m->state!=M_FAILED ? total
              : m->job && m->jobkind==JOB_FETCH ? m->done : m->kept;
    } else {
        for (iz k = 0; k < it->members.len; k++) {
            Member *x = it->members.data + k;
            if (x->state == M_KEEP) continue;
            total += x->rec.bytes;
            done  += x->state>=M_DOWNLOADED && x->state!=M_FAILED ? x->rec.bytes
                   : x->job && x->jobkind==JOB_FETCH ? x->done : x->kept;
        }
    }
    ImGui::TableSetColumnIndex(XC_BYTES);
    pushsmall(g);
    // done / total, the totals in one column whether done shows or not
    f32 x0 = ImGui::GetCursorPosX();
    if (group==G_ACTIVE || group==G_PAUSED || group==G_FAILED || group==G_NEEDS) {
        sizeslot(g, done, {}, g->pal->dim, 1);
        textcolor(" / ", g->pal->dim);
        ImGui::SameLine(0, 0);
    } else {
        ImGui::SetCursorPosX(x0 + sizeslotwidth({}) + ImGui::CalcTextSize(" / ").x);
    }
    sizeslot(g, total, {}, g->pal->dim, 0);
    popfont();

    ImGui::TableSetColumnIndex(XC_BAR);
    if (group!=G_DONE && group!=G_QUEUED && total>0) {
        progressbar(g, ImGui::GetContentRegionAvail().x, (f64)done/(f64)total,
                    group!=G_ACTIVE, 1);
    }

    i64 rate = m ? m->rate : 0;
    if (!m) {
        for (iz k = 0; k < it->members.len; k++) rate += it->members[k].rate;
    }
    if (group==G_ACTIVE && rate>0) {
        ImGui::TableSetColumnIndex(XC_SPEED);
        pushsmall(g);
        sizeslot(g, rate, "/s", g->pal->dim, 0);
        popfont();
        ImGui::TableSetColumnIndex(XC_ETA);
        Buf eb(&a, 32);
        printspan(&eb, (total-done)/rate);
        pushsmall(g);
        textcolor(finish(&eb), g->pal->dim);
        popfont();
    }

    ImGui::TableSetColumnIndex(XC_ACTIONS);
    ImGui::PopID();  // the buttons are keyed on the item instead
    if (buttons) {
        itembuttons(g, it, group);
    }
}

// A verify's line, running or finished.
static void vline(Gui *g, Verify *vf, i32 id)
{
    Arena a = g->frame;
    ImGui::TableNextRow();
    ImGui::PushID(id);
    ImGui::TableSetColumnIndex(XC_ICON);
    b32 ok = vf->state==V_DONE && vf->match;
    b32 un = vf->state==V_DONE && vf->unknown;
    if (vf->state < V_DONE) {
        spinner(g);
    } else {
        textcolor(ok || un ? Str(ICON_SHIELD) : Str(ICON_WARNING),
                  ok ? g->pal->tone[TONE_OK] : un ? g->pal->dim : g->pal->tone[TONE_AMBER]);
    }
    ImGui::TableSetColumnIndex(XC_NAME);
    Str base = vf->path;
    for (Cut c = cut(base, '/'); c.ok; c = cut(c.tail, '/')) {
        base = c.tail;
    }
    textfit(concat(&a, concat(&a, vf->title, " \xe2\x80\xba "), base));
    ImGui::TableSetColumnIndex(XC_STATE);
    pushsmall(g);
    textcolor(vf->state<V_DONE ? Str("verifying") : vf->note,
              vf->state<V_DONE || ok || un ? g->pal->dim : g->pal->tone[TONE_AMBER]);
    if (vf->state==V_DONE && vf->note.len>24) {
        tooltip(vf->note);
    }
    popfont();
    if (vf->state < V_DONE && vf->total > 0) {
        ImGui::TableSetColumnIndex(XC_BAR);
        progressbar(g, ImGui::GetContentRegionAvail().x, (f64)vf->done/(f64)vf->total, 0, 1);
    }
    ImGui::PopID();
}

// An install step as one line: what it installs, its language, version
// and size.
static Str stepline(Arena *a, InstallStep *st)
{
    Buf b(a, 256);
    print(&b, st->title);
    if (st->lang.len) {
        print(&b, " \xc2\xb7 ");
        print(&b, langenglish(st->lang));
    }
    if (st->ver.len) {
        print(&b, " \xc2\xb7 ");
        print(&b, st->ver);
    }
    if (st->set >= 0) {
        print(&b, " \xc2\xb7 ");
        printsize(&b, st->bytes);
    } else if (st->bytes >= 0) {
        print(&b, " \xc2\xb7 about ");  // an uninstall, as Inno estimated it
        printsize(&b, st->bytes);
    }
    return finish(&b);
}

// A step's state, as an icon in its tone.
static void stepicon(Gui *g, InstallTask *t, iz i)
{
    InstallStep *st = t->plan.steps.data + i;
    switch (st->status) {
    case IS_READY:
        if (t->stage==IN_RUN && i==t->next) {
            spinner(g);
        } else {
            textcolor("\xc2\xb7", g->pal->dim);
        }
        break;
    case IS_DONE:      textcolor(ICON_DONE, g->pal->tone[TONE_OK]);       break;
    case IS_FAILED:    textcolor(ICON_ERROR, g->pal->tone[TONE_BAD]);     break;
    case IS_CANCELLED:
    case IS_DETACHED:  textcolor(ICON_WARNING, g->pal->tone[TONE_AMBER]); break;
    default:           textcolor("\xc2\xb7", g->pal->dim);
    }
}

// The Transfers panel's lines of an install: verifying, then each
// installer as it runs and ends.
static i32 ilines(Gui *g, InstallTask *t, i32 id)
{
    Arena a = g->frame;
    i32   n = 0;
    if (t->stage == IN_VERIFY) {
        ImGui::TableNextRow();
        ImGui::PushID(id + n++);
        ImGui::TableSetColumnIndex(XC_ICON);
        spinner(g);
        ImGui::TableSetColumnIndex(XC_NAME);
        textfit(concat(&a, t->plan.title, " \xe2\x80\xba installers"));
        ImGui::TableSetColumnIndex(XC_STATE);
        pushsmall(g);
        textcolor("verifying", g->pal->dim);
        popfont();
        if (t->vtotal > 0) {
            ImGui::TableSetColumnIndex(XC_BAR);
            progressbar(g, ImGui::GetContentRegionAvail().x, (f64)t->vdone/(f64)t->vtotal, 0, 1);
        }
        ImGui::PopID();
        return n;
    } else if (t->stage < IN_RUN) {
        return 0;
    }
    for (iz i = 0; i < t->plan.steps.len; i++) {
        InstallStep *st = t->plan.steps.data + i;
        if (st->status == IS_OFF) {
            continue;
        }
        ImGui::TableNextRow();
        ImGui::PushID(id + n++);
        ImGui::TableSetColumnIndex(XC_ICON);
        stepicon(g, t, i);
        ImGui::TableSetColumnIndex(XC_NAME);
        Str exe = st->exe;
        for (Cut c = cut(exe, '/'); c.ok; c = cut(c.tail, '/')) {
            exe = c.tail;
        }
        textfit(concat(&a, concat(&a, st->title, " \xe2\x80\xba "), exe));
        ImGui::TableSetColumnIndex(XC_STATE);
        pushsmall(g);
        b32 now = st->status==IS_READY && t->stage==IN_RUN && i==t->next;
        Str ing = modeword(taskmode(t), MW_ING, 0);
        textcolor(now ? ing : stepword(st->status, taskmode(t)),
                  st->status==IS_FAILED ? g->pal->tone[TONE_BAD] : g->pal->dim);
        popfont();
        ImGui::PopID();
    }
    return n;
}

// The panel's height: its header, and its lines when unfolded.
static f32 xfersheight(Gui *g)
{
    b32 inst = g->setup && (g->setup->stage==IN_VERIFY || g->setup->stage>=IN_RUN);
    if (!g->q || (!g->q->items.len && !g->q->verifies.len && !g->verifywait.len && !inst)) {
        return 0;
    }
    // Unfolded, it fits the rows drawn last frame, up to a cap
    f32 head = ImGui::GetFrameHeightWithSpacing() + px(g, 6);
    if (!g->xfersopen) {
        return head;
    }
    f32 rowh = ImGui::GetFrameHeight() + 2*ImGui::GetStyle().CellPadding.y;
    f32 body = (g->xfersrows>1 ? g->xfersrows : 1)*rowh + px(g, 8);
    f32 cap  = ImGui::GetMainViewport()->Size.y * 0.4f;
    cap  = cap<px(g, 160) ? px(g, 160) : cap;
    f32 h    = head + (body<cap ? body : cap);
    f32 room = g->xfersroom>head ? g->xfersroom : head;  // a short window
    return h<room ? h : room;
}

static void uixfers(Gui *g)
{
    if (g->q) {
        noteleaving(g);
    }
    f32 height = xfersheight(g);
    if (height <= 0) {
        return;
    }
    QueueTask *q = g->q;
    Arena      a = g->frame;

    // Counts for the header
    i32 count[G_COUNT] = {};
    i64 left = bytesleft(q->items);
    i32 fetching = 0;
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        if (it->gone) continue;
        count[xgroup(it)]++;
        for (iz k = 0; k < it->members.len; k++) {
            Member *m = it->members.data + k;
            fetching += m->job && m->jobkind==JOB_FETCH;
        }
    }
    i32 verifying = 0;
    for (iz i = 0; i < q->verifies.len; i++) {
        verifying += q->verifies[i].state < V_DONE;
    }
    verifying += (i32)g->verifywait.len;

    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    f32    w = ImGui::GetContentRegionAvail().x;
    dl->AddRectFilled(p, ImVec2(p.x+w, p.y+height), g->pal->xfer, px(g, 4));
    ImGui::SetCursorScreenPos(ImVec2(p.x+px(g, 4), p.y+px(g, 3)));
    ImGui::BeginGroup();
    ImGui::PushStyleColor(ImGuiCol_Button, 0);
    if (ImGui::Button(g->xfersopen ? ICON_DOWN "##xf" : ICON_RIGHT "##xf")) {
        g->xfersopen = !g->xfersopen;
    }
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    text("Transfers");
    ImGui::SameLine();
    Buf hb(&a, 256);
    if (q->paused) {
        print(&hb, "paused \xc2\xb7 ");
    }
    print(&hb, (i64)fetching);
    print(&hb, " active");
    if (count[G_NEEDS]) {
        print(&hb, " \xc2\xb7 ");
        print(&hb, (i64)count[G_NEEDS]);
        print(&hb, " need you");
    }
    if (count[G_QUEUED]) {
        print(&hb, " \xc2\xb7 ");
        print(&hb, (i64)count[G_QUEUED]);
        print(&hb, " queued");
    }
    if (verifying) {
        print(&hb, " \xc2\xb7 ");
        print(&hb, (i64)verifying);
        print(&hb, " verifying");
    }
    if (installing(g)) {
        print(&hb, " \xc2\xb7 ");
        print(&hb, modeword(taskmode(g->setup), MW_ING, 0));
        if (g->upqrun) {
            print(&hb, " ");
            print(&hb, (i64)g->upqi);
            print(&hb, " of ");
            print(&hb, (i64)g->upqn);
        }
    }
    if (fetching && g->rate>0) {
        print(&hb, " \xc2\xb7 ");
        printsize(&hb, g->rate);
        print(&hb, "/s \xc2\xb7 about ");
        printspan(&hb, left/g->rate);
        print(&hb, " left");
    }
    textcolor(finish(&hb), g->pal->dim);
    ImGui::SameLine(w - px(g, 230));
    if (queuepausable(q)) {
        if (ImGui::SmallButton(q->paused ? ICON_PLAY " Resume all" : ICON_PAUSE " Pause all")) {
            queuepause(q, !q->paused);
        }
        ImGui::SameLine();
    }
    b32 anydone = count[G_DONE] > 0;
    for (iz i = 0; i < q->verifies.len; i++) {
        anydone |= q->verifies[i].state >= V_DONE;
    }
    ImGui::BeginDisabled(!anydone);
    if (ImGui::SmallButton("Clear done")) {
        queuecleardone(q);
        Slice<Verify> keep = {};
        for (iz i = 0; i < q->verifies.len; i++) {
            if (q->verifies[i].state < V_DONE) keep = push(&q->mem, keep, q->verifies[i]);
        }
        q->verifies = keep;
        q->changes++;
    }
    ImGui::EndDisabled();
    ImGui::EndGroup();

    if (g->xfersopen) {
        ImGui::SetCursorScreenPos(ImVec2(p.x+px(g, 4), ImGui::GetCursorScreenPos().y));
        ImGuiTableFlags tf = ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
        ImVec2 size = ImVec2(w - px(g, 8), p.y + height - px(g, 4) - ImGui::GetCursorScreenPos().y);
        ImGui::PushStyleColor(ImGuiCol_TableRowBg, 0);
        ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, 0);
        if (ImGui::BeginTable("xfers", XC_COUNT, tf, size)) {
            // The fixed columns shrink in a narrow window, so the name
            // keeps a third of it
            f32 fixed = px(g, 170+150+140+80+56+92);
            f32 k     = size.x*2/3 / fixed;
            k = k<1 ? k : 1;
            ImGui::TableSetupColumn("##i", 0, ImGui::GetTextLineHeight());
            ImGui::TableSetupColumn("##n", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("##s", 0, k*px(g, 170));
            ImGui::TableSetupColumn("##b", 0, k*px(g, 150));
            ImGui::TableSetupColumn("##p", 0, k*px(g, 140));
            ImGui::TableSetupColumn("##v", 0, k*px(g, 80));
            ImGui::TableSetupColumn("##e", 0, k*px(g, 56));
            ImGui::TableSetupColumn("##a", 0, px(g, 92));
            i32 id      = 0;
            i32 heads   = 0;
            i32 inst    = 0;  // the install's lines
            f32 folding = 0;  // leaving lines' rows
            for (i32 grp = 0; grp < G_COUNT; grp++) {
                if (grp==G_ACTIVE && g->setup) {
                    inst = ilines(g, g->setup, 2<<20);
                }
                if (grp == G_ACTIVE) {
                    for (iz i = 0; i < q->verifies.len; i++) {
                        if (q->verifies[i].state < V_DONE) vline(g, q->verifies.data+i, id++);
                    }
                }
                if (!count[grp] && !(grp==G_ACTIVE && g->nleaving)) {
                    continue;
                }
                if (grp==G_QUEUED || grp==G_DONE) {
                    // Collapsed to a count
                    i64 bytes = 0;
                    for (iz i = 0; i < q->items.len; i++) {
                        Item *it = q->items.data + i;
                        if (it->gone || xgroup(it)!=grp) continue;
                        bytes += itembytes(it);
                    }
                    ImGui::TableNextRow();
                    heads++;
                    ImGui::TableSetColumnIndex(XC_ICON);
                    textcolor(grp==G_DONE ? Str(ICON_DONE) : Str("\xe2\x8b\xaf"),
                              grp==G_DONE ? g->pal->tone[TONE_OK] : g->pal->dim);
                    ImGui::TableSetColumnIndex(XC_NAME);
                    Buf cb(&a, 64);
                    print(&cb, (i64)count[grp]);
                    print(&cb, grp==G_DONE ? Str(" done") : Str(" queued"));
                    textcolor(finish(&cb), g->pal->dim);
                    ImGui::TableSetColumnIndex(XC_BYTES);
                    pushsmall(g);
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + sizeslotwidth({}) +
                                         ImGui::CalcTextSize(" / ").x);
                    sizeslot(g, bytes, {}, g->pal->dim, 0);
                    popfont();
                    continue;
                }
                ImGui::TableNextRow();
                heads++;
                ImGui::TableSetColumnIndex(XC_NAME);
                pushsmall(g);
                textcolor(cstr((char *)groupnames[grp]), g->pal->dim);
                popfont();
                // The group's lines, then only those in sight: a paused
                // queue may hold thousands
                Slice<XLine> lines = {};
                for (iz i = 0; i < q->items.len; i++) {
                    Item *it = q->items.data + i;
                    if (it->gone || xgroup(it)!=grp) {
                        continue;
                    }
                    XLine l = {};
                    l.item    = it;
                    l.buttons = 1;
                    if (grp==G_ACTIVE && it->members.len>1) {
                        // Kept members have no line: the buttons go on
                        // the first line drawn, whichever member it is
                        for (iz k = 0; k < it->members.len; k++) {
                            if (it->members[k].state == M_KEEP) continue;
                            l.member  = it->members.data + k;
                            lines     = push(&g->frame, lines, l);  // past what xline uses
                            l.buttons = 0;
                        }
                    } else {
                        l.member = grp==G_ACTIVE ? it->members.data : 0;
                        lines    = push(&g->frame, lines, l);
                    }
                }
                ImGuiListClipper clip;
                clip.Begin((i32)lines.len);
                while (clip.Step()) {
                    for (i32 i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
                        XLine *l = lines.data + i;
                        xline(g, l->item, l->member, grp, id+i, l->buttons);
                    }
                }
                id += (i32)lines.len;
                for (i32 j = 0; grp==G_ACTIVE && j < g->nleaving; j++) {
                    folding += leavingline(g, g->leaving+j, 1<<20 | j);
                }
            }
            for (iz i = 0; i < q->verifies.len; i++) {
                if (q->verifies[i].state >= V_DONE) vline(g, q->verifies.data+i, id++);
            }
            g->xfersrows = (f32)(heads + id + inst) + folding;
            ImGui::EndTable();
        }
        ImGui::PopStyleColor(2);
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y+height+px(g, 4)));
    ImGui::Dummy(ImVec2(0, 0));
}


// The status bar

static void uistatus(Gui *g)
{
    Arena a = g->frame;
    ImGui::Separator();
    ImGui::AlignTextToFramePadding();
    pushsmall(g);
    if (g->signedin) {
        textcolor(ICON_ACCOUNT "  Signed in", g->pal->dim);
    } else {
        textcolor(ICON_ACCOUNT "  Signed out", g->pal->dim);
        ImGui::SameLine();
        if (ImGui::SmallButton("Sign in")) {
            g->signscreen = 1;
        }
    }
    ImGui::SameLine();
    textcolor("\xc2\xb7", g->pal->dim);
    ImGui::SameLine();
    Library *lib = g->libsnap ? &g->libsnap->lib : 0;
    if (lib && lib->games.len && lib->games[0].listedat) {
        Buf b(&a, 64);
        print(&b, "Synced ");
        i64 t = lib->games[0].listedat;
        printdatems(&b, t + os_utcoffset(g->os, t));
        textcolor(finish(&b), g->pal->dim);
    } else {
        textcolor("Never synced", g->pal->dim);
    }
    if (g->syncstatus > 0) {
        ImGui::SameLine();
        textcolor("(the last sync had errors)", g->pal->tone[TONE_BAD]);
    }
    if (g->root.len) {
        ImGui::SameLine();
        textcolor("\xc2\xb7", g->pal->dim);
        ImGui::SameLine();
        Buf b(&a, 96);
        print(&b, ICON_FOLDER "  ");
        for (iz i = 0; i < g->root.len; i++) {
            putbyte(&b, g->root[i]=='/' ? MAGOG_SEP : g->root[i]);
        }
        if (g->freebytes >= 0 && !g->rooterr.len) {
            print(&b, " \xc2\xb7 ");
            printsize(&b, g->freebytes);
            print(&b, " free");
        }
        textcolor(finish(&b), g->pal->dim);
        ImGui::SameLine();
        if (ImGui::SmallButton(writable(g) ? "Changes allowed" : ICON_LOCK " Read-only")) {
            openallow(g);
        }
    }
    if (g->qerr.len) {
        ImGui::SameLine();
        textcolor(concat(&a, "\xc2\xb7 ", g->qerr), g->pal->tone[TONE_BAD]);
    }
    if (g->notice.len) {
        ImGui::SameLine();
        textcolor(concat(&a, "\xc2\xb7 ", g->notice),
                  g->noticetone==TONE_DIM ? g->pal->dim : g->pal->tone[g->noticetone]);
    }
    if (g->lock < 0) {
        ImGui::SameLine();
        textcolor("\xc2\xb7 magog sync is running elsewhere", g->pal->tone[TONE_AMBER]);
    }
    if (g->scanning || g->rescan==SCAN_NOW || g->building) {
        ImGui::SameLine();
        textcolor(g->building ? Str("\xc2\xb7 Loading the library\xe2\x80\xa6")
                              : Str("\xc2\xb7 Scanning\xe2\x80\xa6"), g->pal->dim);
    }
    popfont();
}


// Dialogs

// With fit, it fits its contents again every frame, as they change.
// One asked for while another popup holds this level (the quit dialog,
// from the window's close button, over Settings) waits for it to close:
// opening it would evict the other, whose BeginPopupModal would then
// clear its flag and evict this one in turn, every frame, neither shown.
static b32 beginmodal(Gui *g, char *name, b32 *open, f32 width, b32 fit = 0)
{
    if (*open && !ImGui::IsPopupOpen(name)) {
        if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
            return 0;  // *open stays: it opens once the other closes
        }
        ImGui::OpenPopup(name);
    }
    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(px(g, width), 0), fit ? ImGuiCond_Always : ImGuiCond_Appearing);
    bool on = *open != 0;
    b32  r  = ImGui::BeginPopupModal(name, &on, ImGuiWindowFlags_NoSavedSettings);
    *open = on;
    if (!r) {
        return 0;
    }
    // Esc cancels, and so does Enter unless keyboard navigation put
    // the focus on another button. A modal opened over this one takes
    // its keys.
    ImGuiIO &io = ImGui::GetIO();
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows |
                                ImGuiFocusedFlags_NoPopupHierarchy)) {
        return 1;
    }
    b32 enter = !io.WantTextInput && !io.NavVisible &&
                (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                 ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
    if (enter || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        *open = 0;
        ImGui::CloseCurrentPopup();
    }
    return 1;
}

// Where a planned file is, inside its game folder.
static Str trashwhere(TrashFile *f)
{
    iz n = f->folder.len + 1;
    return f->folder.len && f->rel.len>n ? cuthead(f->rel, n) : f->rel;
}

static void trashlist(Gui *g, TrashPlan *p, b32 deletes)
{
    Arena a = g->frame;
    f32   h = ImGui::GetTextLineHeightWithSpacing();
    iz    n = 0;
    for (iz i = 0; i < p->files.len; i++) {
        n += !deletes || indelete(p->files.data+i, 0);
    }
    f32 most = px(g, 300);
    f32 want = (f32)(2*n + 2) * h;
    ImGui::BeginChild("files", ImVec2(0, want<most ? want : most), ImGuiChildFlags_Borders);
    i64 last = -1;
    for (iz i = 0; i < p->files.len; i++) {
        TrashFile *f = p->files.data + i;
        if (deletes && !indelete(f, 0)) {
            continue;
        }
        if (f->title.len && f->gameid!=last) {
            last = f->gameid;
            text(f->title);
        } else if (!f->title.len) {
            last = -1;
        }
        ImGui::Indent(px(g, 16));
        i32 tone = f->status==TF_RECYCLE ? TONE_OK
                 : f->status==TF_DELETE || tfdeletable(f->status) ? TONE_AMBER
                 : f->status==TF_CONSENT ? TONE_AMBER
                 : TONE_BAD;
        if (deletes) {
            tone = TONE_BAD;
        }
        Str word = f->status==TF_RECYCLE ? Str(ICON_TRASH) : Str(ICON_WARNING);
        textcolor(word, g->pal->tone[tone]);
        ImGui::SameLine();
        ImGui::PushFont(g->fonts.mono, smallsize(g));
        text(trashwhere(f));
        ImGui::PopFont();
        Buf b(&a, 128);
        if (f->id.ok) {
            printsize(&b, f->id.size);
            print(&b, " \xc2\xb7 ");
            printdatems(&b, f->id.mtime + os_utcoffset(g->os, f->id.mtime));
        }
        if (f->title.len) {
            print(&b, b.len ? Str(" \xc2\xb7 ") : Str(""));
            print(&b, f->kind==OLD_SUPERSEDED ? Str("a current installer is present")
                    : f->kind==OLD_ONLYCOPY   ? Str("the only installer present")
                    : f->kind==OLD_ARCHIVED   ? Str("an archived old set")
                    : Str("Old?"));
        }
        if (f->id.links > 1) {
            print(&b, " \xc2\xb7 hard-linked elsewhere");
        }
        if (f->status == TF_CONSENT) {
            print(&b, ": only if checked below");
        } else if (!deletes && f->status!=TF_RECYCLE && f->status!=TF_DELETE) {
            print(&b, " \xc2\xb7 ");
            print(&b, tfwhy(f->status));
            if (f->note.len) {
                print(&b, ": ");
                print(&b, f->note);
            }
        }
        pushsmall(g);
        textcolor(finish(&b), f->status==TF_RECYCLE||f->status==TF_DELETE
                              ? g->pal->dim : g->pal->tone[tone]);
        popfont();
        ImGui::Unindent(px(g, 16));
    }
    ImGui::EndChild();
}

// Galaxy's partials of a row: its sets Galaxy started.
static Slice<i32> rowgalaxy(Gui *g, Arena *a, Row *r)
{
    View      *v = &g->view;
    Slice<i32> sets = {};
    if (r->kind == ROW_GAME) {
        for (i32 si = v->setbeg[r->game]; si < v->setbeg[r->game+1]; si++) {
            if (v->setcat[si] == CAT_GALAXY) sets = push(a, sets, si);
        }
    } else if ((r->kind==ROW_SET || r->kind==ROW_PART || r->kind==ROW_FILE) &&
               v->setcat[r->set]==CAT_GALAXY) {
        sets = push(a, sets, r->set);
    }
    return sets;
}

// Check Galaxy's partials of these sets against GOG's checksums, reading
// only, then ask whether magog continues them.
static void openadopt(Gui *g, Slice<i32> sets)
{
    if (!sets.len || !g->q || g->lock<0 || g->adoptdlg) {
        return;
    }
    g->adoptsets = {};
    for (iz i = 0; i < sets.len; i++) {
        g->adoptsets = push(&g->perm, g->adoptsets, sets[i]);
    }
    release(g->adoptlib);
    g->adoptlib = retain(g->libsnap);
    if (!queueadoptlook(g->q, &g->view, g->adoptsets)) {
        release(g->adoptlib);
        g->adoptlib = 0;
        notice(g, "Nothing of Galaxy's to continue there.", TONE_DIM);
        return;
    }
    g->adoptdlg = 1;
}

static void endadopt(Gui *g)
{
    if (g->q) {
        queueadoptlook(g->q, &g->view, {});  // stops any look still running
    }
    release(g->adoptlib);
    g->adoptlib = 0;
    g->adoptdlg = 0;
}

// Which game a folder matching none is for: a searchable list.
static void uialias(Gui *g)
{
    if (!g->hasview) {
        g->aliasdlg = 0;
    }
    if (!beginmodal(g, (char *)"Choose the game###alias", &g->aliasdlg, 520)) {
        return;
    }
    Arena    a   = g->frame;
    View    *v   = &g->view;
    Library *lib = v->lib;
    ImGui::PushTextWrapPos(0);
    text(concat(&a, concat(&a, "Which game is the folder ", g->aliasfolder), " for?"));
    textcolor("Magog then counts its files as the game's. If the game has no "
              "folder of its own, downloads go there; otherwise it is only "
              "scanned.", g->pal->dim);
    ImGui::PopTextWrapPos();
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::IsWindowAppearing()) {
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::InputTextWithHint("##q", "Search titles", g->aliassearch, sizeof(g->aliassearch));
    Str q = cstr(g->aliassearch);
    Slice<i32> found = {};
    for (i32 gi = 0; gi < (i32)lib->games.len; gi++) {
        if (searchmatch(&lib->games[gi], q)) found = push(&g->frame, found, gi);
    }
    ImGui::BeginChild("games", ImVec2(0, px(g, 260)), ImGuiChildFlags_Borders);
    ImGuiListClipper clip;  // only those in sight
    clip.Begin((i32)found.len);
    while (clip.Step()) {
        for (i32 i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
            i32   gi = found[i];
            Game *gm = &lib->games[gi];
            Arena t  = g->frame;  // past found, as is what z makes
            Str   l  = gm->title;
            if (v->scan->games[gi].folder) {
                l = concat(&t, l, "  (has a folder)");
            }
            l = concat(&t, concat(&t, l, "##"), gm->slug);
            if (ImGui::Selectable(z(g, l), g->aliasgame==gm->id)) {
                g->aliasgame = gm->id;
            }
        }
    }
    ImGui::EndChild();
    b32 ok = 0;
    for (iz gi = 0; g->aliasgame && gi < lib->games.len; gi++) {
        ok |= lib->games[gi].id == g->aliasgame;
    }
    ok &= g->lock >= 0;
    if (primarybutton(g, (char *)"Use this game", ok)) {
        setalias(g, g->aliasfolder, g->aliasgame);
        g->aliasdlg = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    b32 cancel = ImGui::Button("Cancel");
    ImGui::SetItemDefaultFocus();
    if (cancel) {
        g->aliasdlg = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

static void uiadopt(Gui *g)
{
    if (g->adoptdlg && (!g->q || g->adoptlib!=g->libsnap)) {
        endadopt(g);  // the folder or the library changed under it
    }
    b32 open = g->adoptdlg;
    if (!beginmodal(g, (char *)"Continue in Magog###adopt", &open, 680, 1)) {
        if (g->adoptdlg && !open) {
            endadopt(g);  // closed by its title bar
        }
        return;
    }
    if (!open) {
        endadopt(g);
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    QueueTask *q    = g->q;
    Arena      a    = g->frame;
    b32        done = looksdone(q);
    i32        can  = 0;
    ImGui::PushTextWrapPos(0);
    text("Galaxy started these downloads. Magog can continue them, keeping every chunk "
         "that matches GOG's checksums, while Galaxy stays closed. Until then nothing "
         "changes, and Galaxy can still finish them itself.");
    if (!done) {
        textcolor("Checking Galaxy's chunks against GOG's checksums\xe2\x80\xa6", g->pal->dim);
    }
    ImGui::PopTextWrapPos();
    ImGui::BeginChild("looks", ImVec2(0, done ? 0 : px(g, 60)),
                      ImGuiChildFlags_Borders | (done ? ImGuiChildFlags_AutoResizeY : 0));
    for (iz i = 0; i < q->looks.len; i++) {
        AdoptLook *l = q->looks.data + i;
        text(l->it.title);
        ImGui::Indent(px(g, 16));
        for (iz k = 0; k < l->it.members.len; k++) {
            Member *m = l->it.members.data + k;
            if (!m->note.len) continue;
            ImGui::PushFont(g->fonts.mono, smallsize(g));
            text(m->rec.file);
            ImGui::PopFont();
            pushsmall(g);
            ImGui::PushTextWrapPos(0);
            textcolor(m->note, g->pal->dim);
            ImGui::PopTextWrapPos();
            popfont();
        }
        if (l->done && l->status==OUT_ADOPTED) {
            can++;
        } else if (l->done) {
            pushsmall(g);
            ImGui::PushTextWrapPos(0);
            textcolor(concat(&a, "Can't continue it: ",
                             l->err.len ? l->err : Str("it could not be checked")),
                      g->pal->tone[TONE_AMBER]);
            ImGui::PopTextWrapPos();
            popfont();
        }
        ImGui::Unindent(px(g, 16));
    }
    ImGui::EndChild();
    if (done && !writable(g)) {
        textcolor(concat(&a, "Read-only: allow changes to ", concat(&a, g->root, " first.")),
                  g->pal->tone[TONE_AMBER]);
    }
    ImGui::Spacing();
    b32 leave = ImGui::Button(ICON_GALAXY "  Leave to Galaxy");
    ImGui::SetItemDefaultFocus();
    if (leave) {
        endadopt(g);
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    ImGui::SameLine();
    Buf b(&a, 64);
    print(&b, "Continue ");
    print(&b, (i64)can);
    print(&b, " in Magog");
    if (primarybutton(g, z(g, finish(&b)), done && can>0 && writable(g))) {
        Slice<i32> sets = {};
        for (iz i = 0; i < q->looks.len; i++) {
            AdoptLook *l = q->looks.data + i;
            if (l->status == OUT_ADOPTED) sets = push(&a, sets, l->set);
        }
        AddSum sum = {};
        if (g->aliaswait) {
            notice(g, "The folder is being scanned after an alias change: try again.", TONE_AMBER);
        } else {
            sum = queueadopt(q, &g->view, sets);
            Buf c(&a, 96);
            print(&c, "Continuing ");
            print(&c, (i64)sum.adopted);
            print(&c, sum.adopted==1 ? Str(" download from Galaxy") : Str(" downloads from Galaxy"));
            if (sum.outside) {
                print(&c, "; ");
                print(&c, (i64)sum.outside);
                print(&c, " skipped: not on the allowlist (Settings)");
            }
            notice(g, finish(&c), sum.adopted&&!sum.outside ? TONE_OK : TONE_AMBER);
        }
        release(g->adoptlib);
        g->adoptlib = 0;
        g->adoptdlg = 0;
        g->viewdirty = 1;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// The second confirmation: deleting for good.
static void uisure(Gui *g, TrashTask *t)
{
    if (!beginmodal(g, (char *)"Delete for good###sure", &g->suredlg, 600, 1)) {
        return;
    }
    TrashPlan *p = &t->plan;
    Arena      a = g->frame;
    ImGui::PushTextWrapPos(0);
    Buf b(&a, 256);
    print(&b, "Delete ");
    print(&b, (i64)p->ndelete);
    print(&b, p->ndelete==1 ? Str(" file for good?") : Str(" files for good?"));
    textcolor(finish(&b), g->pal->tone[TONE_BAD]);
    text(p->ndelete==1 ? Str("It doesn't go into the " MAGOG_BIN ", and this can't be undone.")
                       : Str("They don't go into the " MAGOG_BIN ", and this can't be undone."));
    ImGui::PopTextWrapPos();
    trashlist(g, p, 1);
    Buf c(&a, 64);
    print(&c, "Frees ");
    printsize(&c, p->delfreed);
    print(&c, " on disk.");
    textcolor(finish(&c), g->pal->dim);
    ImGui::Spacing();
    b32 cancel = ImGui::Button("Cancel");
    ImGui::SetItemDefaultFocus();
    if (cancel) {
        g->suredlg = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    Buf d(&a, 64);
    print(&d, "Delete ");
    print(&d, (i64)p->ndelete);
    print(&d, " for good");
    if (primarybutton(g, z(g, finish(&d)), writable(g) && p->ndelete>0)) {
        trashgo(t, 1);
        g->suredlg = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

static void uitrash(Gui *g)
{
    TrashTask *t    = g->trash;
    b32        open = g->trashdlg && t;
    if (!beginmodal(g, (char *)"Old installers###trash", &open, 720, 1)) {
        g->trashdlg = open;
        return;
    }
    if (!open) {
        g->trashdlg = 0;  // Esc, or closed: pumptrash stops a run
        ImGui::EndPopup();
        return;
    }
    Arena a = g->frame;
    ImGui::PushTextWrapPos(0);
    if (t->stage < TR_READY) {
        text(t->del ? Str("Before deleting anything, Magog checks these files' games with GOG "
                          "again and scans the folder, so each verdict still holds.")
                    : Str("Before recycling anything, Magog checks these files' games with GOG "
                          "again and scans the folder, so each verdict still holds."));
        textcolor(t->stage==TR_SYNC ? Str("Checking with GOG\xe2\x80\xa6")
                                    : Str("Scanning the folder\xe2\x80\xa6"), g->pal->dim);
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::Button("Cancel")) {
            g->trashdlg = 0;
            t->cancel   = 1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SetItemDefaultFocus();
        ImGui::EndPopup();
        return;
    }
    if (t->stage == TR_RUN) {
        Buf b(&a, 64);
        print(&b, t->del ? Str("Deleting\xe2\x80\xa6 ") : Str("Recycling\xe2\x80\xa6 "));
        print(&b, (i64)(t->nrecycled + t->ndeleted + t->nnuked + t->nfailed));
        print(&b, " of ");
        print(&b, (i64)(t->plan.nrecycle + (t->deleterest||t->del ? t->plan.ndelete : 0)));
        text(finish(&b));
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::Button(t->cancel ? "Stopping\xe2\x80\xa6" : "Stop")) {
            t->cancel = 1;
        }
        ImGui::EndPopup();
        return;
    }
    if (t->stage != TR_READY) {
        ImGui::PopTextWrapPos();
        ImGui::EndPopup();
        return;
    }

    trashconsent(t, g->trashonly);
    TrashPlan *p = &t->plan;
    Buf b(&a, 256);
    if (t->del) {
        print(&b, "Delete ");
        print(&b, (i64)p->ndelete);
        print(&b, p->ndelete==1 ? Str(" file for good \xc2\xb7 ") : Str(" files for good \xc2\xb7 "));
        printsize(&b, p->delbytes);
    } else {
        print(&b, "Recycle ");
        print(&b, (i64)p->nrecycle);
        print(&b, p->nrecycle==1 ? Str(" file \xc2\xb7 ") : Str(" files \xc2\xb7 "));
        printsize(&b, p->binbytes);
    }
    text(finish(&b));
    if (!writable(g)) {
        textcolor(concat(&a, "Read-only: allow changes to ", concat(&a, g->root, " first.")),
                  g->pal->tone[TONE_AMBER]);
    }
    if (!t->del && (p->binwhy.data || !p->bin.nolimit)) {
        Buf c(&a, 128);
        if (p->binwhy.data) {
            print(&c, p->binwhy);
            print(&c, ".");
        } else {
            print(&c, MAGOG_BIN " on this drive: ");
            printsize(&c, p->bin.used);
            print(&c, " of ");
            printsize(&c, p->bin.capacity);
            print(&c, " used. Magog recycles only what fits, so Windows never erases "
                      "older items to make room.");
        }
        textcolor(finish(&c), p->binwhy.data ? g->pal->tone[TONE_AMBER] : g->pal->dim);
    }
    ImGui::PopTextWrapPos();
    trashlist(g, p, 0);

    iz nonly = 0;
    for (iz i = 0; i < p->files.len; i++) {
        TrashFile *f = p->files.data + i;
        nonly += f->kind==OLD_ONLYCOPY && f->preset==TF_RECYCLE && !f->sparse && !f->id.sparse;
    }
    ImGui::PushTextWrapPos(0);
    if (nonly) {
        Buf c(&a, 128);
        print(&c, t->del ? Str("Also delete ") : Str("Also recycle "));
        print(&c, nonly==1 ? Str("the only installer") : Str("the only installers"));
        print(&c, " present for ");
        print(&c, nonly==1 ? Str("its OS and language") : Str("their OS and language"));
        print(&c, ": GOG lists a newer one, not downloaded");
        checkbox(z(g, finish(&c)), &g->trashonly);
    }
    if (!t->del && p->nrecycle) {
        Buf c(&a, 128);
        print(&c, "Puts ");
        printsize(&c, p->binbytes);
        print(&c, " in the " MAGOG_BIN " and frees ");
        printsize(&c, p->binfreed);
        print(&c, " on disk");
        print(&c, p->binfreed<p->binbytes ? Str(" (hard links elsewhere keep the rest).") : Str("."));
        textcolor(finish(&c), g->pal->dim);
    }
    if (!t->del && p->ndelete) {
        Buf c(&a, 128);
        print(&c, (i64)p->ndelete);
        print(&c, p->ndelete==1 ? Str(" file can't go into the " MAGOG_BIN "; it can be deleted for good instead.")
                                : Str(" files can't go into the " MAGOG_BIN "; they can be deleted for good instead."));
        textcolor(finish(&c), g->pal->tone[TONE_AMBER]);
    }
    if (t->del && p->ndelete) {
        textcolor("Deleting for good can't be undone.", g->pal->tone[TONE_AMBER]);
    }
    ImGui::PopTextWrapPos();

    ImGui::Spacing();
    b32 cancel = ImGui::Button("Cancel");
    ImGui::SetItemDefaultFocus();
    if (cancel) {
        g->trashdlg = 0;
        trashcancel(t);
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    b32 can = writable(g);
    if (!t->del) {
        ImGui::SameLine();
        Buf c(&a, 64);
        print(&c, "Recycle ");
        print(&c, (i64)p->nrecycle);
        if (primarybutton(g, z(g, finish(&c)), can && p->nrecycle>0)) {
            trashgo(t, 0);
        }
    }
    if (p->ndelete) {
        ImGui::SameLine();
        Buf c(&a, 64);
        if (!t->del && p->nrecycle) {
            print(&c, "Recycle ");
            print(&c, (i64)p->nrecycle);
            print(&c, ", delete ");
        } else {
            print(&c, "Delete ");
        }
        print(&c, (i64)p->ndelete);
        print(&c, " for good\xe2\x80\xa6");
        ImGui::BeginDisabled(!can);
        if (ImGui::Button(z(g, finish(&c)))) {
            g->suredlg = 1;
        }
        ImGui::EndDisabled();
    }
    if (g->suredlg) {
        uisure(g, t);
    }
    ImGui::EndPopup();
}

static void uiallow(Gui *g)
{
    if (!beginmodal(g, (char *)"Allow changes###allow", &g->allowdlg, 560)) {
        return;
    }
    Arena       a  = g->frame;
    AllowCheck *ac = &g->allow;
    b32         on = writable(g);
    ImGui::PushTextWrapPos(0);
    text(concat(&a, on ? Str("Magog may change ") : Str("Allowing changes to "),
                concat(&a, g->root, on ? Str(". It may:") : Str(" lets Magog:"))));
    text("  \xe2\x80\xa2 create game folders, and !Temp inside them for downloads");
    text("  \xe2\x80\xa2 place finished downloads in their game's folder");
    text("  \xe2\x80\xa2 move a file a download replaces into old/<date>/ in its game folder");
    text("It never replaces your files. It recycles or deletes old installers only "
         "when you ask, after a confirmation that lists them.");
    Str only = on ? allowsummary(g, &a) : Str{};
    if (only.len) {
        ImGui::Spacing();
        textcolor(only, g->pal->tone[TONE_AMBER]);
    }
    if (!on) {
        ImGui::Spacing();
        Buf b(&a, 128);
        print(&b, (i64)ac->games);
        print(&b, " of its ");
        print(&b, (i64)ac->dirs);
        print(&b, ac->dirs==1 ? Str(" folder is a game") : Str(" folders are games"));
        print(&b, " in your library.");
        textcolor(finish(&b), g->pal->dim);
        if (ac->why.len) {
            textcolor(concat(&a, "Magog can't change this folder, since ", concat(&a, ac->why, ".")),
                      g->pal->tone[TONE_BAD]);
        } else if (ac->doubtful) {
            textcolor(ac->driveroot ? Str("That is a whole drive: is it the right folder?")
                                    : Str("Few of its folders are games: is it the right folder?"),
                      g->pal->tone[TONE_AMBER]);
            checkbox("Yes, this is the folder with my GOG installers", &g->allowsure);
        }
        if (g->lock < 0) {
            textcolor("Another Magog is running: try again once it finishes.",
                      g->pal->tone[TONE_AMBER]);
        }
    }
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    b32 dflt = ImGui::Button(on ? "Close" : "Cancel");
    ImGui::SetItemDefaultFocus();
    if (dflt) {
        g->allowdlg = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    LibConfig *lc = findlib(&g->perm, &g->config, g->root);
    if (on) {
        b32 busy = g->q && queuebusy(g->q);
        ImGui::BeginDisabled(busy);
        b32 stop = ImGui::Button("Stop allowing changes");
        ImGui::EndDisabled();
        if (busy && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip|
                                         ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::BeginTooltip();
            text("Finish or remove the downloads first: they write here.");
            ImGui::EndTooltip();
        }
        if (only.len) {
            ImGui::SameLine();
            ImGui::BeginDisabled(busy);
            if (ImGui::Button("Allow every game folder")) {
                Slice<Str> was     = lc->allow;
                b32        waslim  = lc->limited;
                lc->allow   = {};
                lc->limited = 0;
                if (!saveconfig(g->app, a, g->config)) {
                    lc->allow   = was;  // as config.json still has it
                    lc->limited = waslim;
                    notice(g, "Could not save config.json.", TONE_BAD);
                } else {
                    notice(g, concat(&a, "Magog may now change any game folder in ", g->root), TONE_OK);
                }
                refreshfs(g);
                g->allowdlg = 0;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
        }
        if (stop) {
            lc->writable = 0;
            if (!saveconfig(g->app, a, g->config)) {
                notice(g, "Could not save config.json.", TONE_BAD);
            }
            refreshfs(g);
            g->allowdlg = 0;
            ImGui::CloseCurrentPopup();
        }
    } else {
        b32 can = !ac->why.len && (!ac->doubtful || g->allowsure) && g->lock>=0;
        if (primarybutton(g, (char *)"Allow changes", can)) {
            lc->rootid   = ac->rootid;
            lc->writable = 1;
            if (!saveconfig(g->app, a, g->config)) {
                lc->writable = 0;
                notice(g, "Could not save config.json.", TONE_BAD);
            } else {
                notice(g, concat(&a, "Magog may now change ", g->root), TONE_OK);
            }
            refreshfs(g);
            g->allowdlg = 0;
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndPopup();
}

// Confirm a download: what it fetches, what moves into old/, the space.
static void uiconfirm(Gui *g)
{
    if (g->confirmdlg && g->q!=g->confirmq) {
        g->confirmdlg = 0;  // the folder changed: its plan is for another
    }
    if (!beginmodal(g, (char *)"Download###confirm", &g->confirmdlg, 700)) {
        return;
    }
    ConfirmPlan *p = g->plan;
    Arena        a = g->frame;
    // What queued downloads will still allocate is as good as used
    b32       known = g->freebytes >= 0;
    i64       freeb = known ? g->freebytes - p->owed : 0;  // may be < 0
    b32       room  = !known || !p->bytes || p->bytes<=freeb-SPACE_MARGIN;
    ImGui::PushTextWrapPos(0);
    Buf b(&a, 256);
    if (!p->items) {
        print(&b, "Nothing to fetch.");
    } else if (!p->files && !p->sum.resumed) {
        print(&b, "Nothing to fetch now.");
    } else if (!p->files) {
        print(&b, "Resume ");
        print(&b, (i64)p->sum.resumed);
        print(&b, p->sum.resumed==1 ? Str(" paused download.") : Str(" paused downloads."));
    } else {
        print(&b, "Fetch ");
        print(&b, (i64)p->files);
        print(&b, p->files==1 ? Str(" file, ") : Str(" files, "));
        printsize(&b, p->bytes);
        print(&b, ", into ");
        print(&b, g->root);
        if (p->sum.resumed) {
            print(&b, ", and resume ");
            print(&b, (i64)p->sum.resumed);
            print(&b, p->sum.resumed==1 ? Str(" paused download") : Str(" paused downloads"));
        }
        print(&b, ".");
    }
    text(finish(&b));
    if (p->moving) {
        Buf c(&a, 256);
        print(&c, (i64)p->moving);
        print(&c, p->moving==1 ? Str(" of your files (") : Str(" of your files ("));
        printsize(&c, p->moved);
        print(&c, p->moving==1 ? Str(") moves") : Str(") move"));
        print(&c, " into old/<date>/ in its game folder, kept as it is.");
        text(finish(&c));
    }
    if (p->checks) {
        Buf c(&a, 128);
        print(&c, (i64)p->checks);
        print(&c, p->checks==1 ? Str(" part you have is checked first, and kept if identical.")
                               : Str(" parts you have are checked first, and kept if identical."));
        textcolor(finish(&c), g->pal->dim);
    }
    if (known) {
        Buf c(&a, 128);
        i64 after = freeb - p->bytes;
        printsize(&c, freeb>0 ? freeb : 0);
        print(&c, p->owed ? Str(" free once queued downloads are in, ") : Str(" free now, "));
        printsize(&c, after>=0 ? after : -after);
        print(&c, after>=0 ? Str(" after.") : Str(" short."));
        textcolor(finish(&c), g->pal->dim);
    }
    if (!room) {
        textcolor("Not enough free space: Magog keeps 1 GB free beyond its downloads.",
                  g->pal->tone[TONE_BAD]);
    }
    if (p->sum.galaxy) {
        Buf c(&a, 128);
        print(&c, (i64)p->sum.galaxy);
        print(&c, p->sum.galaxy==1 ? Str(" set Galaxy is downloading is left to it.")
                                   : Str(" sets Galaxy is downloading are left to it."));
        textcolor(finish(&c), g->pal->tone[TONE_AMBER]);
    }
    if (p->sum.unresolved) {
        Buf c(&a, 128);
        print(&c, (i64)p->sum.unresolved);
        print(&c, p->sum.unresolved==1 ? Str(" set with a file of unknown size is skipped (sync first).")
                                       : Str(" sets with a file of unknown size are skipped (sync first)."));
        textcolor(finish(&c), g->pal->dim);
    }
    if (p->sum.guessed) {
        Buf c(&a, 160);
        print(&c, (i64)p->sum.guessed);
        print(&c, p->sum.guessed==1 ? Str(" set is skipped: a folder that matches no game may be its game's. Confirm it in the Old view.")
                                    : Str(" sets are skipped: folders that match no game may be their games'. Confirm them in the Old view."));
        textcolor(finish(&c), g->pal->tone[TONE_AMBER]);
    }
    if (p->sum.outside) {
        Buf c(&a, 160);
        print(&c, (i64)p->sum.outside);
        print(&c, p->sum.outside==1 ? Str(" set is skipped: its game folder isn't on the allowlist. ")
                                    : Str(" sets are skipped: their game folders aren't on the allowlist. "));
        print(&c, allowsummary(g, &a));
        print(&c, " Widen it with Allow changes, in Settings.");
        textcolor(finish(&c), g->pal->tone[TONE_AMBER]);
    }
    if (p->sum.blocked) {
        Buf c(&a, 128);
        print(&c, (i64)p->sum.blocked);
        print(&c, p->sum.blocked==1 ? Str(" set is queued but waits on you: a file of the same name is queued at another size.")
                                    : Str(" sets are queued but wait on you: a file of the same name is queued at another size."));
        textcolor(finish(&c), g->pal->tone[TONE_AMBER]);
    }
    if (p->sum.toolong) {
        Buf c(&a, 256);
        print(&c, (i64)p->sum.toolong);
        print(&c, p->sum.toolong==1 ? Str(" set is refused: a path would pass ")
                                    : Str(" sets are refused: a path would pass "));
        print(&c, (i64)p->sum.limit);
        print(&c, " characters, such as ");
        print(&c, p->sum.longest);
        textcolor(finish(&c), g->pal->tone[TONE_BAD]);
    }
    ImGui::PopTextWrapPos();
    if (p->lines.len) {
        f32 h = (f32)p->lines.len*ImGui::GetTextLineHeightWithSpacing()
              + 2*ImGui::GetStyle().WindowPadding.y;
        ImGui::BeginChild("list", ImVec2(0, h<px(g, 260) ? h : px(g, 260)),
                          ImGuiChildFlags_Borders);
        ImGuiListClipper clip;
        clip.Begin((i32)p->lines.len);
        while (clip.Step()) {
            for (i32 i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
                text(p->lines[i]);
            }
        }
        ImGui::EndChild();
    }
    ImGui::Spacing();
    b32 dflt = ImGui::Button("Cancel");
    ImGui::SetItemDefaultFocus();
    if (dflt) {
        g->confirmdlg = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    b32 can = p->items && room && writable(g);
    if (primarybutton(g, (char *)ICON_DOWNLOAD "  Download", can)) {
        if (g->confirmlib != g->libsnap) {
            notice(g, "The library changed meanwhile: nothing was queued, try again.", TONE_AMBER);
        } else if (g->aliaswait) {
            notice(g, "The folder is being scanned after an alias change: nothing was queued, try again.",
                   TONE_AMBER);
        } else {
            AddSum r = queueadd(g->q, &g->view, g->confirmsets, g->confirmany);
            Buf    c(&a, 256);
            if (r.items) {
                print(&c, "Queued ");
                print(&c, (i64)r.files);
                print(&c, r.files==1 ? Str(" file, ") : Str(" files, "));
                printsize(&c, r.bytes);
                if (r.resumed) {
                    print(&c, ", resumed ");
                    print(&c, (i64)r.resumed);
                }
            } else if (r.resumed) {
                print(&c, "Resumed ");
                print(&c, (i64)r.resumed);
                print(&c, r.resumed==1 ? Str(" download") : Str(" downloads"));
            } else {
                print(&c, "Nothing new to queue");
            }
            if (r.queued) {
                print(&c, " (");
                print(&c, (i64)r.queued);
                print(&c, " already queued)");
            }
            if (r.blocked) {
                print(&c, "; ");
                print(&c, (i64)r.blocked);
                print(&c, r.blocked==1 ? Str(" waits on you") : Str(" wait on you"));
            }
            if (r.outside) {
                print(&c, "; ");
                print(&c, (i64)r.outside);
                print(&c, " skipped: not on the allowlist (Settings)");
            }
            if (r.toolong) {
                print(&c, "; some were refused");
            }
            notice(g, finish(&c), r.toolong||r.blocked||r.outside ? TONE_AMBER : TONE_DIM);
            g->xfersopen = 1;
            g->viewdirty = 1;
            scheddirty(&g->sched);  // the next frame pumps the queue
        }
        g->confirmdlg = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// Closing while downloads run.
static void uiquit(Gui *g);

// Installing: the check, the plan with its DLC to pick, the installers
// one at a time, and when one fails, what happened. Uninstalling
// likewise, with what GOG's uninstaller will ask, and the folder it
// leaves.
static void uiinstall(Gui *g)
{
    InstallTask *t    = g->setup;
    b32          open = g->setupdlg && t;
    u8           mode = t ? taskmode(t) : (u8)PLAN_INSTALL;
    b32          un   = mode == PLAN_UNINSTALL;
    b32          up   = mode==PLAN_UPGRADE || mode==PLAN_REINSTALL;
    Arena        fa   = g->frame;
    if (!beginmodal(g, z(g, concat(&fa, modeword(mode, MW_DO, 1), "###install")),
                    &open, 680, 1)) {
        g->setupdlg = open;
        return;
    }
    if (!open) {
        g->setupdlg = 0;  // Esc or its X: pumpinstall stops it
        ImGui::EndPopup();
        return;
    }
    uiquit(g);  // over this dialog, which would hold it back otherwise
    Arena        a = g->frame;
    InstallPlan *p = &t->plan;
    ImGui::PushTextWrapPos(0);

    if (t->stage < IN_READY) {
        if (t->stage == IN_VERIFY) {
            Buf b(&a, 128);
            print(&b, "Verifying the installers against GOG's checksums: part ");
            print(&b, (i64)t->nextv+1);
            print(&b, " of ");
            print(&b, (i64)t->verify.len);
            text(finish(&b));
            f64 frac = t->vtotal>0 ? (f64)t->vdone/(f64)t->vtotal : 0;
            progressbar(g, ImGui::GetContentRegionAvail().x, frac, 0, 1);
        } else {
            textcolor("Reading the folder and the installed games\xe2\x80\xa6", g->pal->dim);
        }
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::Button("Cancel")) {
            g->setupdlg = 0;
            installcancel(t);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SetItemDefaultFocus();
        if (t->stage == IN_VERIFY) {
            ImGui::SameLine();
            ImGui::BeginDisabled(t->vskip);
            if (ImGui::Button("Skip verifying")) {
                installskipverify(t);
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("Go on to the plan without comparing the rest "
                                  "with GOG's checksums");
            }
        }
        ImGui::EndPopup();
        return;
    }

    if (t->stage==IN_READY && p->refuse.len) {
        textcolor(concat(&a, concat(&a, concat(&a, "Can't ", modeword(mode, MW_DO, 0)), " "),
                         p->title), g->pal->tone[TONE_AMBER]);
        ImGui::Spacing();
        text(concat(&a, concat(&a, "Because ", p->refuse), "."));
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::Button("Close")) {
            g->setupdlg = 0;
            installcancel(t);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SetItemDefaultFocus();
        ImGui::EndPopup();
        return;
    }

    // The plan, the run, or the results
    Str head = t->stage==IN_READY ? concat(&a, concat(&a, modeword(mode, MW_DO, 1), " "), p->title)
             : t->stage==IN_RUN   ? concat(&a, concat(&a, concat(&a, modeword(mode, MW_ING, 1),
                                                              " "), p->title), "\xe2\x80\xa6")
             :                      p->title;
    if (g->upqrun) {
        Buf c(&a, 32);
        print(&c, " \xc2\xb7 ");
        print(&c, (i64)g->upqi);
        print(&c, " of ");
        print(&c, (i64)g->upqn);
        head = concat(&a, head, finish(&c));
    }
    text(head);
    textcolor(concat(&a, un ? Str("From ") : up ? Str("In ") : Str("Into "),
                     shownpath(&a, p->target)), g->pal->dim);
    ImGui::Spacing();
    i32 n = 0;
    for (iz i = 0; i < p->steps.len; i++) {
        InstallStep *st = p->steps.data + i;
        ImGui::PushID((i32)i);
        if (t->stage==IN_READY && st->kind==STEP_DLC && !un) {
            b32 on = st->status == IS_READY;
            if (checkbox(z(g, concat(&a, "DLC: ", stepline(&a, st))), &on)) {
                installpick(t, i, on);
            }
        } else if (t->stage == IN_READY) {
            Str dlc = st->kind==STEP_DLC ? Str("DLC: ") : Str("");
            text(concat(&a, concat(&a, un ? Str(ICON_TRASH "  ") : Str(ICON_PACKAGE "  "), dlc),
                        stepline(&a, st)));
        } else if (st->status != IS_OFF) {
            stepicon(g, t, i);
            ImGui::SameLine();
            text(stepline(&a, st));
            Str now  = un ? Str("uninstalling: Windows may be asking for consent, "
                                "then GOG's uninstaller about saved games")
                     : up ? Str("installing over it: Windows may be asking for consent")
                          : Str("installing: Windows may be asking for consent");
            if (st->window) {
                now = "in its window: accept GOG's license there, keep the folder "
                      "it shows, and click Install";
            }
            Str what = st->status==IS_READY && t->stage==IN_RUN && i==t->next
                     ? now
                     : st->note.len ? st->note : stepword(st->status, mode);
            ImGui::Indent(px(g, 24));
            pushsmall(g);
            textcolor(what, st->status==IS_FAILED ? g->pal->tone[TONE_BAD] : g->pal->dim);
            popfont();
            if (st->status==IS_FAILED && st->log.len) {
                if (ImGui::SmallButton(ICON_FOLDER " Show its log")) {
                    os_guireveal(g->os, a, st->log);
                }
            }
            ImGui::Unindent(px(g, 24));
        }
        n += st->status == IS_READY;
        ImGui::PopID();
    }

    if (t->stage==IN_READY && un) {
        ImGui::Spacing();
        textcolor("  \xe2\x80\xa2 Windows asks for your consent once for each uninstaller.", g->pal->dim);
        for (iz i = 0; i < p->notes.len; i++) {
            textcolor(concat(&a, "  \xe2\x80\xa2 ", p->notes[i]), g->pal->dim);
        }
        textcolor("  \xe2\x80\xa2 Its shortcuts go, and GOG's uninstallers tell Galaxy, "
                  "if it's installed.", g->pal->dim);
        if (p->warn.len) {
            textcolor(p->warn, g->pal->tone[TONE_AMBER]);
        }
        if (g->fixture) {
            textcolor("Fixture: the uninstallers are only played, and nothing runs: "
                      "the registrations go, and the folders stay.",
                      g->pal->tone[TONE_AMBER]);
        }
    } else if (t->stage == IN_READY) {
        for (iz i = 0; i < p->notes.len; i++) {
            textcolor(p->notes[i], g->pal->dim);
        }
        ImGui::Spacing();
        textcolor("  \xe2\x80\xa2 Windows asks for your consent once for each installer.", g->pal->dim);
        textcolor(t->ask.window
                  ? Str("  \xe2\x80\xa2 Each makes its shortcuts as it would by default: "
                        "on the desktop and in the Start menu.")
                  : Str("  \xe2\x80\xa2 Each shows only its progress window, but GOG's older "
                        "ones show theirs, for their license. Each makes its shortcuts "
                        "as it would by default: on the desktop and in the Start menu."),
                  g->pal->dim);
        textcolor("  \xe2\x80\xa2 GOG's installers tell Galaxy, if it's installed, about the game.",
                  g->pal->dim);
        if (g->fixture) {
            textcolor("Fixture: the installers are only played, and nothing runs. "
                      "Their checksums aren't compared: the parts are blanks.",
                      g->pal->tone[TONE_AMBER]);
        }
    }
    if (t->stage == IN_READY) {
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        b32 cancel = ImGui::Button("Cancel");
        ImGui::SetItemDefaultFocus();
        if (cancel) {
            g->setupdlg = 0;
            installcancel(t);
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        ImGui::SameLine();
        Buf c(&a, 64);
        print(&c, un ? Str(ICON_TRASH "  ") : Str(ICON_PACKAGE "  "));
        print(&c, modeword(mode, MW_DO, 1));
        if (n > 1) {
            print(&c, " \xc2\xb7 ");
            print(&c, (i64)n);
            print(&c, un ? Str(" uninstallers") : Str(" installers"));
        }
        if (primarybutton(g, z(g, finish(&c)), n>0)) {
            if (!installgo(t)) {
                g->setupdlg = 0;  // its failure, in the notice
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
        return;
    }

    if (p->left.len) {
        ImGui::Spacing();
        textcolor(concat(&a, "Its folder stays: ", shownpath(&a, p->left)), g->pal->dim);
        if (ImGui::SmallButton(ICON_FOLDER " Show folder")) {
            os_guireveal(g->os, a, p->left);
        }
    }
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (t->stage == IN_RUN) {
        textcolor(un ? Str("An uninstaller can't be stopped from here: only the rest can be skipped.")
                     : Str("An installer can't be stopped from here: only the rest can be skipped."),
                  g->pal->dim);
        ImGui::BeginDisabled(t->cancel);
        if (ImGui::Button(t->cancel ? "Stopping after this one\xe2\x80\xa6" : "Skip the rest")) {
            t->cancel = 1;
        }
        ImGui::EndDisabled();
    } else if (ImGui::Button("Close")) {
        g->setupdlg = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// Upgrade all: the games and what each would become, then each upgrade
// in its turn, going ahead unasked, until one doesn't succeed.
static void uiupgradeall(Gui *g)
{
    if (!beginmodal(g, (char *)"Upgrade all###upgradeall", &g->upqdlg, 680, 1)) {
        return;
    }
    Arena a = g->frame;
    ImGui::PushTextWrapPos(0);
    Buf h(&a, 64);
    print(&h, "Upgrade ");
    print(&h, (i64)g->upqn);
    print(&h, g->upqn==1 ? Str(" game") : Str(" games"));
    print(&h, ", one after another");
    if (g->upqmore) {
        print(&h, "; ");
        print(&h, (i64)g->upqmore);
        print(&h, " more wait for the next Upgrade all");
    }
    text(finish(&h));
    ImGui::Spacing();
    f32 row  = ImGui::GetTextLineHeightWithSpacing();
    i32 rows = g->upqn<8 ? g->upqn : 8;
    ImGui::BeginChild("games", ImVec2(0, row*(f32)rows + px(g, 4)));
    for (i32 i = 0; i < g->upqn; i++) {
        i32 gi = gamebyid(g, g->upq[i]);
        if (gi < 0) {
            continue;
        }
        Str title = g->view.lib->games[gi].title;
        text(concat(&a, concat(&a, concat(&a, ICON_PACKAGE "  ", title), " \xc2\xb7 "),
                    instline(&a, &g->view, gi)));
    }
    ImGui::EndChild();
    ImGui::Spacing();
    textcolor("  \xe2\x80\xa2 Each installs GOG's installer over its install, in its "
              "folder, with its installed DLC: saved games and settings stay.", g->pal->dim);
    textcolor("  \xe2\x80\xa2 Windows asks for your consent once for each installer.", g->pal->dim);
    textcolor("  \xe2\x80\xa2 Each plan goes ahead without asking; one that can't is "
              "skipped. The first that doesn't succeed stops the rest.", g->pal->dim);
    if (g->fixture) {
        textcolor("Fixture: the installers are only played, and nothing runs.",
                  g->pal->tone[TONE_AMBER]);
    }
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    b32 cancel = ImGui::Button("Cancel");
    ImGui::SetItemDefaultFocus();
    if (cancel) {
        g->upqdlg = 0;
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    ImGui::SameLine();
    Buf c(&a, 64);
    print(&c, ICON_PACKAGE "  Upgrade \xc2\xb7 ");
    print(&c, (i64)g->upqn);
    print(&c, g->upqn==1 ? Str(" game") : Str(" games"));
    if (primarybutton(g, z(g, finish(&c)), g->upqn>0 && !installwhy(g).len)) {
        g->upqdlg    = 0;
        g->upqi      = 0;
        g->upqdone   = 0;
        g->upqskip   = 0;
        g->upqwhylen = 0;
        g->upqrun    = 1;
        ImGui::CloseCurrentPopup();
        upqnext(g);
    }
    ImGui::EndPopup();
}

static void uiquit(Gui *g)
{
    b32 xfer = transferring(g);
    b32 inst = installing(g);
    g->quitseen &= g->quitdlg;
    if (g->quitdlg && !xfer && !inst && !g->quitseen) {
        g->quitdlg = 0;  // held back, and what it would ask about ended
        g->quit    = 1;
        return;
    }
    if (!beginmodal(g, (char *)"Quit Magog?###quit", &g->quitdlg, 480)) {
        return;
    }
    g->quitseen = 1;  // once asked, it waits for an answer
    ImGui::PushTextWrapPos(0);
    if (xfer) {
        text("Downloads are running. Quitting pauses them, keeping what has "
             "arrived; they continue the next time Magog starts.");
    }
    if (inst && g->setup->ask.mode==PLAN_UNINSTALL) {
        text("An uninstaller is running. It keeps running after Magog quits, "
             "and any uninstallers after it don't run.");
    } else if (inst) {
        text("An installer is running. It keeps running after Magog quits, "
             "and any installers after it don't run.");
    }
    if (!xfer && !inst) {
        text("Nothing runs now.");
    }
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    b32 dflt = ImGui::Button("Cancel");
    ImGui::SetItemDefaultFocus();
    if (dflt) {
        g->quitdlg = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(xfer ? "Pause and quit" : "Quit")) {
        g->quitdlg = 0;
        g->quit    = 1;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// What the view's action would do, game by game.
static void uiwould(Gui *g, Slice<i32> games)
{
    if (!beginmodal(g, (char *)"What it would do###would", &g->readonlydlg, 640)) {
        return;
    }
    View    *v   = &g->view;
    Library *lib = v->lib;
    Arena    a   = g->frame;
    b32      sel = byselection(g, games);
    ActionSum s  = sel ? selectionsum(g, games) : actionsum(v, games, g->tab);
    ImGui::PushTextWrapPos(0);
    Buf b(&a, 256);
    print(&b, ICON_LOCK "  Read-only: nothing will change. It would fetch ");
    print(&b, (i64)s.files);
    print(&b, s.files==1 ? Str(" file in ") : Str(" files in "));
    print(&b, (i64)s.sets);
    print(&b, s.sets==1 ? Str(" set, ") : Str(" sets, "));
    printsize(&b, s.bytes);
    print(&b, ", for ");
    print(&b, (i64)s.games);
    print(&b, s.games==1 ? Str(" game.") : Str(" games."));
    text(finish(&b));
    if (s.galaxy) {
        Buf c(&a, 128);
        print(&c, (i64)s.galaxy);
        print(&c, s.galaxy==1 ? Str(" set Galaxy is downloading is left to it.")
                              : Str(" sets Galaxy is downloading are left to it."));
        textcolor(finish(&c), g->pal->tone[TONE_AMBER]);
    }
    if (s.unresolved) {
        Buf c(&a, 128);
        print(&c, (i64)s.unresolved);
        print(&c, s.unresolved==1 ? Str(" file of unknown size is skipped.")
                                  : Str(" files of unknown size are skipped."));
        textcolor(finish(&c), g->pal->dim);
    }
    ImGui::PopTextWrapPos();
    // The files, then only those in sight formatted and drawn
    Slice<i32> files = {};  // pairs of game and file
    for (iz i = 0; i < games.len; i++) {
        i32 gi = games[i];
        for (i32 si = v->setbeg[gi]; si < v->setbeg[gi+1]; si++) {
            u8  sc   = v->setcat[si];
            b32 want = sel ? setcheckable(v, si) && issetselected(g, si)
                     : g->tab==VIEW_UPDATES
                     ? updating(sc)
                     : sc==CAT_NEW;
            if (!want) continue;
            FileSet *st = &lib->sets[si];
            for (i32 m = 0; m < st->nmember; m++) {
                i32 fi = lib->members[st->member+m];
                u8  c  = v->cat[fi];
                if (!fetchable(c) && c!=CAT_UNVERIFIED) continue;
                files = push(&g->frame, files, gi);  // past the lookups' copies
                files = push(&g->frame, files, fi);
            }
        }
    }
    ImGui::BeginChild("list", ImVec2(0, px(g, 300)), ImGuiChildFlags_Borders);
    ImGuiListClipper clip;
    clip.Begin((i32)(files.len/2));
    while (clip.Step()) {
        for (i32 i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
            i32      gi = files[2*i];
            i32      fi = files[2*i+1];
            u8       c  = v->cat[fi];
            LibFile *f  = &lib->files[fi];
            Arena    t  = g->frame;
            Buf      l(&t, 256);
            print(&l, lib->games[gi].title);
            print(&l, " \xe2\x80\xba ");
            print(&l, f->resolved ? f->filename : f->url);
            print(&l, "  ");
            print(&l, c==CAT_UNVERIFIED ? Str("check first")
                    : c==CAT_REISSUE ? Str("replace; the old copy moves to old/")
                    : Str("fetch"));
            if (f->bytes > 0 && c!=CAT_UNVERIFIED) {
                print(&l, " \xc2\xb7 ");
                printsize(&l, f->bytes);
            }
            text(finish(&l));
        }
    }
    ImGui::EndChild();
    b32 dflt = ImGui::Button("Close");
    ImGui::SetItemDefaultFocus();
    if (dflt) {
        g->readonlydlg = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// The library folder's aliases, each with Remove.
// Which game folders an allowlist limits changes to, or null for all.
static Str allowsummary(Gui *g, Arena *a)
{
    LibConfig *lc = 0;
    for (iz i = 0; i < g->config.libs.len; i++) {
        if (sameroot(g->config.libs[i].root, g->root)) {
            lc = g->config.libs.data + i;
        }
    }
    if (!lc || (!lc->limited && !lc->allow.len)) {
        return {};
    } else if (!lc->allow.len) {
        return "No game folder may change: the allowlist is empty.";
    }
    Buf b(a, 256);
    print(&b, "Only ");
    print(&b, lc->allow.len==1 ? Str("this game folder") : Str("these game folders"));
    print(&b, " may change: ");
    for (iz i = 0; i < lc->allow.len; i++) {
        if (i == 8) {
            print(&b, ", and ");
            print(&b, (i64)(lc->allow.len - i));
            print(&b, " more");
            break;
        }
        if (i) print(&b, ", ");
        print(&b, lc->allow[i]);
    }
    print(&b, ".");
    return finish(&b);
}

static void uisettingsaliases(Gui *g, Arena a)
{
    Slice<Alias> as = {};
    for (iz i = 0; i < g->config.libs.len; i++) {
        if (sameroot(g->config.libs[i].root, g->root)) {
            as = g->config.libs[i].aliases;
        }
    }
    if (!as.len) {
        return;
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Folder aliases");
    Library *lib = g->libsnap ? &g->libsnap->lib : 0;
    for (iz i = 0; i < as.len; i++) {
        Arena t = a;
        Str   title = {};
        for (iz gi = 0; lib && gi < lib->games.len; gi++) {
            if (lib->games[gi].id == as[i].game) title = lib->games[gi].title;
        }
        Str l = concat(&t, concat(&t, as[i].folder, "  is  "),
                       title.len ? title : Str("a game no longer in the library"));
        ImGui::PushID((i32)i);
        ImGui::BeginDisabled(g->lock < 0);
        b32 remove = ImGui::SmallButton("Remove");
        ImGui::EndDisabled();
        ImGui::SameLine();
        text(l);
        ImGui::PopID();
        if (remove) {
            setalias(g, as[i].folder, 0);
            break;  // as is stale now
        }
    }
}

// The other library folders in the config, each to open or forget.
static void uiotherlibs(Gui *g, Arena a)
{
    b32 any = 0;
    for (iz i = 0; i < g->config.libs.len; i++) {
        LibConfig *l = &g->config.libs[i];
        if (sameroot(l->root, g->root)) {
            continue;
        }
        if (!any) {
            ImGui::Spacing();
            ImGui::TextDisabled("Other library folders");
            any = 1;
        }
        ImGui::PushID((i32)i);
        ImGui::BeginDisabled(g->rootforced || g->picking);
        b32 open = ImGui::SmallButton("Open");
        ImGui::EndDisabled();
        tooltip("Show this folder, with its own filter");
        ImGui::SameLine();
        ImGui::BeginDisabled(g->lock<0 || g->config.err.len);
        b32 forget = ImGui::SmallButton("Forget");
        ImGui::EndDisabled();
        tooltip("Forget what Magog keeps for this folder: whether changes are "
                "allowed, its aliases and its filter. Its files stay.");
        ImGui::SameLine();
        text(shownpath(&a, l->root));
        ImGui::PopID();
        if (open) {
            openlibrary(g, l->root);
            return;  // the list changed
        } else if (forget) {
            Config c = g->config;
            c.libs = {};
            for (iz k = 0; k < g->config.libs.len; k++) {
                if (k != i) c.libs = push(&g->perm, c.libs, g->config.libs[k]);
            }
            if (saveconfig(g->app, a, c)) {
                g->config = c;
            } else {
                notice(g, "Could not save config.json.", TONE_BAD);
            }
            return;
        }
    }
}

static void uisettings(Gui *g)
{
    if (!beginmodal(g, (char *)"Settings###settings", &g->settings, 560)) {
        return;
    }
    Arena a = g->frame;
    ImGui::PushTextWrapPos(0);  // follows the window as it's resized
    ImGui::TextDisabled("Library folder");
    text(g->root.len ? g->root : Str("(none)"));
    ImGui::SameLine();
    ImGui::BeginDisabled(g->rootforced || g->picking);
    if (ImGui::Button("Change\xe2\x80\xa6")) {
        pickfolder(g);
    }
    ImGui::EndDisabled();
    textcolor("Each library folder keeps its own filter.", g->pal->dim);
    uiotherlibs(g, a);
    ImGui::Spacing();
    ImGui::TextDisabled("Theme");
    i32 was = g->theme;
    for (i32 t = THEME_SYSTEM; t <= THEME_DARK; t++) {
        static char const *names[] = {"System", "Light", "Dark"};
        if (t) ImGui::SameLine();
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, px(g, 1));
        ImGui::PushStyleColor(ImGuiCol_Border, g->pal->checkborder);
        ImGui::RadioButton(names[t], &g->theme, t);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }
    if (was != g->theme) {
        applytheme(g);
        saveini(g, a);
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Downloads");
    ImGui::BeginDisabled(g->lock < 0);
    i32 par = g->config.parallel ? g->config.parallel : 3;
    text("Parallel downloads");
    f32 sw = ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemWidth(sw<px(g, 240) ? sw : px(g, 240));
    if (ImGui::SliderInt("##parallel", &par, 1, XFER_MAX, "%d", ImGuiSliderFlags_AlwaysClamp)) {
        g->config.parallel = par;
        if (g->q) g->q->xferlimit = par;
    }
    if (ImGui::IsItemDeactivatedAfterEdit() && !saveconfig(g->app, a, g->config)) {
        notice(g, "Could not save config.json.", TONE_BAD);
    }
    ImGui::EndDisabled();
    textcolor("Every download is checked against GOG's checksums before it "
              "is placed.", g->pal->dim);
    if (MAGOG_INSTALLS) {
        ImGui::Spacing();
        ImGui::TextDisabled("Install folder");
        Str root = guiinstallroot(g, &a);
        text(shownpath(&a, root));
        ImGui::SameLine();
        ImGui::BeginDisabled(g->lock<0 || g->picking || g->config.err.len || g->fixture);
        if (ImGui::Button("Change\xe2\x80\xa6##install")) {
            pickfolder(g, PICK_INSTALL);
        }
        ImGui::EndDisabled();
        if (g->config.installdir.len) {
            ImGui::SameLine();
            ImGui::BeginDisabled(g->lock<0 || g->config.err.len);
            if (ImGui::Button("Default##install")) {
                Config c = g->config;
                c.installdir = {};
                if (saveconfig(g->app, a, c)) {
                    g->config = c;
                } else {
                    notice(g, "Could not save config.json.", TONE_BAD);
                }
            }
            ImGui::EndDisabled();
        }
        textcolor("Each game installs into a folder of its own here.", g->pal->dim);
        if (MAGOG_DEVGUARD) {
            textcolor("This is a development build: it installs only under %TEMP%.",
                      g->pal->tone[TONE_AMBER]);
        }
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Changes");
    text(writable(g) ? Str("Changes to the folder are allowed.")
                     : Str("The folder is read-only to Magog."));
    Str only = allowsummary(g, &a);
    if (writable(g) && only.len) {
        textcolor(only, g->pal->tone[TONE_AMBER]);
    }
    if (MAGOG_DEVGUARD && writable(g)) {
        textcolor("This is a development build: it refuses every change outside "
                  "%TEMP% and its data folder, so downloads here fail.",
                  g->pal->tone[TONE_AMBER]);
    }
    ImGui::BeginDisabled(!g->root.len || g->rooterr.len);
    if (ImGui::SmallButton(writable(g) ? "Change\xe2\x80\xa6##allow" : "Allow changes\xe2\x80\xa6")) {
        g->settings = 0;
        ImGui::CloseCurrentPopup();
        openallow(g);
    }
    ImGui::EndDisabled();
    uisettingsaliases(g, a);
    ImGui::Spacing();
    ImGui::TextDisabled("About");
    Buf b(&a, 256);
    print(&b, "Magog " MAGOG_VERSION);
    if (MAGOG_DEVGUARD) {
        print(&b, ", a development build");
    }
    text(finish(&b));
    textcolor("Dear ImGui (MIT), Wuffs (Apache 2.0 or MIT), " MAGOG_CREDITS
              "Roboto (Apache 2.0), JetBrains Mono (OFL 1.1), Codicons "
              "(CC BY 4.0, Microsoft), each license in LICENSES.txt. "
              "Magog itself is in the public domain.", g->pal->dim);
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    b32 dflt = ImGui::Button("Close");
    ImGui::SetItemDefaultFocus();
    if (dflt) {
        g->settings = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}


// The frame's UI

static i32 uiscreen(Gui *g)
{
    b32 cached = g->libsnap && g->libsnap->lib.games.len;
    if (g->signscreen || (!g->signedin && !cached && !g->building)) {
        if (g->signedin) g->signscreen = 0;
        return g->signscreen || !g->signedin ? SCREEN_SIGNIN : SCREEN_MAIN;
    } else if (!g->root.len) {
        return SCREEN_SETUP;
    }
    return SCREEN_MAIN;
}

static void uiframe(Gui *g)
{
    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                          ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoBringToFrontOnFocus;
    i32 screen = uiscreen(g);
    if (screen == SCREEN_MAIN) {
        // Laid out to fit: only the table and panels inside it scroll
        wf |= ImGuiWindowFlags_NoScrollWithMouse;
        ImGui::SetNextWindowScroll(ImVec2(0, 0));
    }
    ImGui::Begin("magog", 0, wf);
    ImGui::PushFont(g->fonts.body, 0);

    switch (screen) {
    case SCREEN_SIGNIN:
        uisignin(g);
        break;
    case SCREEN_SETUP:
        uisetup(g);
        break;
    case SCREEN_MAIN: {
        Slice<i32> games = g->hasview ? currentgames(g) : Slice<i32>{};
        uitoolbar(g, games);
        if (g->hasview) {
            uitabs(g);
            // The filters, right-aligned, when they fit beside the tabs
            pushsmall(g);
            Str fs = filtersummary(g);
            f32 fw = ImGui::CalcTextSize((char *)fs.data, (char *)fs.data+fs.len).x;
            f32 fx = contentright() - fw;
            if (ImGui::GetWindowPos().x+fx > g->tabsright+px(g, 16)) {
                ImGui::SameLine(fx);
                textcolor(fs, g->pal->dim);
            }
            popfont();
        }
        if (g->root.len && !g->rooterr.len && !writable(g)) {
            uibanner(g);
        }
        if (g->hasview && g->tab==VIEW_OLD && g->libsnap && !g->libsnap->lib.named) {
            uioldbanner(g);
        }
        if (g->hasview && g->tab==VIEW_INSTALLED) {
            uiinstline(g);
        }
        if (g->hasview) {
            uitable(g, games);
            uixfers(g);
            uiwould(g, games);
            uiconfirm(g);
            uitrash(g);
            uiinstall(g);
            uiupgradeall(g);
            uiadopt(g);
            uialias(g);
        } else {
            ImGui::Dummy(ImVec2(0, px(g, 40)));
            centered(g, 480);
            ImGui::BeginGroup();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + px(g, 480));
            if (g->rooterr.len) {
                textcolor(g->rooterr, g->pal->tone[TONE_AMBER]);
            } else if (g->builderr.len) {
                textcolor(concat(&g->frame, "Could not load the library: ", g->builderr),
                          g->pal->tone[TONE_BAD]);
            } else if (g->building || g->scanning || g->rescan==SCAN_NOW) {
                textcolor(g->building ? Str("Loading the library\xe2\x80\xa6")
                                      : Str("Scanning the folder\xe2\x80\xa6"), g->pal->dim);
            } else if (g->scansnap && !g->scansnap->scan.listed) {
                textcolor(concat(&g->frame, g->root, " could not be listed."),
                          g->pal->tone[TONE_AMBER]);
            } else if (!g->libsnap || !g->libsnap->lib.games.len) {
                textcolor("The library is empty: sync to fetch it from GOG.", g->pal->dim);
            }
            ImGui::PopTextWrapPos();
            ImGui::EndGroup();
            ImGui::SetCursorPosY(ImGui::GetWindowHeight() - ImGui::GetFrameHeightWithSpacing()
                                 - px(g, 8));
        }
        uistatus(g);
        uiallow(g);
        uisettings(g);
    } break;
    }
    uiquit(g);

    ImGui::PopFont();
    ImGui::End();

    // Keyboard navigation serves the dialogs and the first screens. Over
    // the table, arrows and Space are its own (uikeys), so that a key
    // doesn't act twice.
    ImGuiIO *io  = &ImGui::GetIO();
    b32      nav = screen!=SCREEN_MAIN || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    io->ConfigFlags = nav ? io->ConfigFlags |  ImGuiConfigFlags_NavEnableKeyboard
                          : io->ConfigFlags & ~ImGuiConfigFlags_NavEnableKeyboard;
}
