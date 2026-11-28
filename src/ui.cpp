// Screens: sign-in, first-run setup, and the main view with its toolbar,
// view tabs, game table, status bar, settings and dialogs
//
// Everything is drawn into one window covering the viewport. The game
// table's rows differ in height, so it is clipped by hand: rows above
// and below the visible part become one spacer row each. What a row is
// comes from view.cpp; this file only draws it and takes input.
//
// Phase 4 is read-only: actions show what they would do instead.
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

static Str const gogpage = "https://www.gog.com/en/game/";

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
}

static void selectgame(Gui *g, i32 game, b32 on)
{
    View *v = &g->view;
    for (i32 si = v->setbeg[game]; si < v->setbeg[game+1]; si++) {
        selectset(g, si, on);
    }
}

// Selected sets, fetchable, over the given games.
static ActionSum selectionsum(Gui *g, Slice<i32> games)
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
    if (!os_stat(g->os, a, root).isdir) {
        Buf b(&g->perm, 64 + root.len);
        print(&b, root);
        print(&b, " is not available. Showing the library without it.");
        g->rooterr = finish(&b);
    } else if (os_stat(g->os, a, marker).exists && !g->fixture) {
        g->rooterr = "This folder is a test fixture: open it with --fixture.";
    } else if (startswith(data, froot) && (data.len==froot.len ||
               data[froot.len]=='/' || froot[froot.len-1]=='/')) {
        g->rooterr = "magog's data folder is inside this folder: choose another.";
    }
    g->freebytes = g->rooterr.len ? -1 : os_diskfree(g->os, a, root);
}

static void uipicked(Gui *g, Str path)
{
    if (!path.len) {
        return;  // cancelled
    }
    g->root = scanroot(&g->perm, clone(&g->perm, path));
    uicheckroot(g);
    if (!g->rootforced && !g->rooterr.len && !g->config.err.len) {
        LibConfig lc = {};
        lc.root = g->root;
        Config c = {};
        c.libs = push(&g->perm, c.libs, lc);
        for (iz i = 1; i < g->config.libs.len; i++) {
            c.libs = push(&g->perm, c.libs, g->config.libs[i]);
        }
        g->config = c;
        saveconfig(g->app, g->frame, c);
    }
    release(g->scansnap);
    g->scansnap = 0;
    g->hasview  = 0;
    startscan(g);
}

static void pickfolder(Gui *g)
{
    if (g->picking) {
        return;
    }
    Arena a  = g->frame;
    Str   at = g->root.len ? clone(&a, g->root) : Str{};
    g->picking = os_guipickdir(g->os, g, a, "Choose the folder with your GOG installers", at);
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
    text("magog reads your GOG library to compare it with the installers "
         "you have downloaded. GOG's sign-in page opens in your browser. "
         "Once signed in, GOG shows a blank page: copy its address from "
         "the address bar, and magog notices it on the clipboard.");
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
         "per game. magog only reads it until you allow changes.");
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
    static Str stages[] = {
        "Listing", "Listing", "Marking", "Details", "Building", "Resolving",
        "Icons", "Saving", "Done",
    };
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

// The current view's games, as the table lists them.
static Slice<i32> currentgames(Gui *g)
{
    return viewgames(&g->frame, &g->view, g->tab, cstr(g->search),
                     g->sortkey, g->sortdesc);
}

// The primary action's label for the current view, and whether it
// would do anything.
static Str actionlabel(Gui *g, Slice<i32> games, b32 *enabled)
{
    Arena *a = &g->frame;
    Buf    b(a, 128);
    *enabled = 0;
    if (g->tab == VIEW_UPDATES) {
        ActionSum s = actionsum(&g->view, games, VIEW_UPDATES);
        print(&b, ICON_DOWNLOAD "  Update all \xc2\xb7 ");
        print(&b, (i64)s.sets);
        print(&b, s.sets==1 ? Str(" set \xc2\xb7 ") : Str(" sets \xc2\xb7 "));
        printsize(&b, s.bytes);
        *enabled = s.sets > 0;
    } else if (g->tab == VIEW_MISSING) {
        ActionSum s = actionsum(&g->view, games, VIEW_MISSING);
        print(&b, ICON_DOWNLOAD "  Download all missing \xc2\xb7 ");
        print(&b, (i64)s.games);
        print(&b, s.games==1 ? Str(" game \xc2\xb7 ") : Str(" games \xc2\xb7 "));
        printsize(&b, s.bytes);
        *enabled = s.sets > 0;
    } else if (g->tab == VIEW_OLD) {
        print(&b, ICON_TRASH "  Recycle selected\xe2\x80\xa6");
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

static void uifilter(Gui *);

static void uitoolbar(Gui *g, Slice<i32> games)
{
    if (syncing(g)) {
        syncpill(g);
    } else {
        b32 can = g->signedin && g->lock>=0;
        ImGui::BeginDisabled(!can);
        if (ImGui::Button(ICON_SYNC "  Sync")) {
            startsyncgui(g);
        }
        ImGui::EndDisabled();
        tooltip(!g->signedin ? Str("Sign in to sync")
                : g->lock<0 ? Str("Another magog holds engine.lock: magog sync is running")
                : Str("Fetch the library from GOG (F5)"));
    }
    ImGui::SameLine();
    if (g->hasview) {
        b32 enabled = 0;
        Str label   = actionlabel(g, games, &enabled);
        if (primarybutton(g, z(g, label), enabled && g->tab!=VIEW_OLD)) {
            g->readonlydlg = 1;
        }
        tooltip("Read-only: shows what it would do (Ctrl+D)");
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
    if (ImGui::InputTextWithHint("##search", ICON_SEARCH "  Search title or slug",
                                 g->search, sizeof(g->search))) {
        g->cursor = -1;
    }
    if (ImGui::IsItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        g->search[0] = 0;
    }
    ImGui::SameLine();
    b32 filtered = g->filter.patches || g->filter.os[OS_MAC] || g->filter.os[OS_LINUX] ||
                   !g->filter.os[OS_WINDOWS] || !g->filter.installers || !g->filter.dlc ||
                   !g->filter.extras || !g->filter.hidden;
    if (ImGui::Button(filtered ? ICON_FILTERON "##filter" : ICON_FILTER "##filter",
                      ImVec2(bw, bw))) {
        ImGui::OpenPopup("filter");
    }
    tooltip("Filter");
    uifilter(g);
    ImGui::SameLine();
    if (ImGui::Button(ICON_GEAR "##settings", ImVec2(bw, bw))) {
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

static void uitabs(Gui *g)
{
    if (!ImGui::BeginTabBar("views", ImGuiTabBarFlags_FittingPolicyScroll)) {
        return;
    }
    if (!g->tabchosen) {
        // At start: Updates if it lists anything, else the last view
        g->tabchosen = 1;
        g->tab       = g->view.counts[VIEW_UPDATES] ? VIEW_UPDATES : g->tab;
        g->tabforce  = 1;
    }
    for (i32 v = 0; v < VIEW_COUNT; v++) {
        Arena a = g->frame;
        Buf   b(&a, 64);
        print(&b, viewnames[v]);
        print(&b, "  ");
        print(&b, (i64)g->view.counts[v]);
        print(&b, "###");
        print(&b, viewkeys[v]);
        putbyte(&b, 0);
        ImGuiTabItemFlags f = g->tab==v && g->tabforce ? ImGuiTabItemFlags_SetSelected : 0;
        if (ImGui::BeginTabItem((char *)b.data, 0, f)) {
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
    Str   s = concat(&a, ICON_LOCK "  Read-only: magog won't change ",
                     concat(&a, g->root, "."));
    text(s);
    ImGui::SameLine(w - px(g, 130));
    if (ImGui::Button("Allow changes\xe2\x80\xa6")) {
        g->allowdlg = 1;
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

static void uifilter(Gui *g)
{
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
    checkbox("Hidden on GOG", &g->filter.hidden);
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
        g->viewdirty = 1;
        g->cursor    = -1;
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

    ImGui::TableSetColumnIndex(COL_CHECK);
    i32 state = gamecheck(v, r->game, issetselected, g);
    b32 any   = 0;
    for (i32 si = v->setbeg[r->game]; si < v->setbeg[r->game+1]; si++) {
        any |= setcheckable(v, si);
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
    Str second = yoursline(&a, v, r->game, os_utcoffset(g->os, os_time(g->os)));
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
    if (second.len) {
        ImGui::SetCursorScreenPos(ImVec2(tx, ty + line1 + px(g, 4)));
        pushsmall(g);
        textcolor(second, g->pal->dim);
        popfont();
    }

    ImGui::TableSetColumnIndex(COL_STATUS);
    vcenter(g, smallline(g) + 2*px(g, 2));
    Pill p = gamepill(&a, v, r->game);
    pill(g, p.text, p.tone);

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
        if (setcheckable(v, r->set)) {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + px(g, 12));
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
            putbyte(&b, ')');
        }
    } else {
        print(&b, catnames[c]);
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
        textcolor("no matching game", g->pal->dim);
        popfont();
        return;
    }
    OldRow  *o  = &v->old[r->index];
    OldFile *of = &v->scan->games[o->game].old[o->index];
    text(lib->games[o->game].title);
    ImGui::SameLine();
    ImGui::PushFont(g->fonts.mono, smallsize(g));
    textcolor(of->name, g->pal->dim);
    ImGui::PopFont();
    ImGui::TableSetColumnIndex(COL_STATUS);
    vcenter(g, smallline(g) + 2*px(g, 2));
    i32 tone = o->kind==OLD_SUPERSEDED ? TONE_OLD : o->kind==OLD_ONLYCOPY ? TONE_AMBER : TONE_DIM;
    pill(g, oldnames[o->kind], tone);
    ImGui::TableSetColumnIndex(COL_FETCH);
    vcenter(g, ImGui::GetTextLineHeight());
    textcolor(sizestr(&a, of->size), g->pal->dim);
    ImGui::TableSetColumnIndex(COL_BUILT);
    vcenter(g, ImGui::GetTextLineHeight());
    Buf b(&a, 16);
    printdatems(&b, of->mtime + os_utcoffset(g->os, of->mtime));
    textcolor(finish(&b), g->pal->dim);
}

static void rowmenu(Gui *g, Row *r)
{
    if (r->game < 0 || !ImGui::BeginPopupContextItem("row")) {
        return;
    }
    Library *lib = g->view.lib;
    Game    *gm  = &lib->games[r->game];
    Arena    a   = g->frame;
    GameScan *gs = g->view.scan->games + r->game;
    ImGui::BeginDisabled(!gs->folder);
    if (ImGui::MenuItem(ICON_FOLDER "  Show folder")) {
        Str dir = join(&a, g->root, gm->slug);
        os_guireveal(g->os, a, dir);
    }
    ImGui::EndDisabled();
    if (ImGui::MenuItem(ICON_EXTERNAL "  GOG page")) {
        Str url = concat(&a, gogpage, gm->slug);
        os_openurl(g->os, a, url);
    }
    ImGui::Separator();
    ImGui::BeginDisabled();
    ImGui::MenuItem(ICON_DOWNLOAD "  Download");
    ImGui::MenuItem(ICON_SHIELD "  Verify");
    ImGui::MenuItem(ICON_IGNORE "  Ignore");
    ImGui::EndDisabled();
    ImGui::EndPopup();
}

static void uikeys(Gui *g, Slice<Row> rows);

static void uitable(Gui *g, Slice<i32> games)
{
    View *v = &g->view;
    Slice<Row> rows = viewrows(&g->frame, v, g->tab, games, isexpanded, g);
    g->rows = rows;
    if (g->cursor >= rows.len) {
        g->cursor = (i32)rows.len - 1;
    }
    uikeys(g, rows);

    ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable |
                            ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit |
                            (g->tab!=VIEW_OLD ? ImGuiTableFlags_Sortable : 0);
    ImVec2 avail = ImGui::GetContentRegionAvail();
    avail.y -= ImGui::GetFrameHeightWithSpacing() + px(g, 4);  // the status bar
    if (!ImGui::BeginTable("games", COL_COUNT, flags, avail)) {
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("##check", ImGuiTableColumnFlags_NoSort|ImGuiTableColumnFlags_NoResize,
                            px(g, 28));
    ImGui::TableSetupColumn(g->tab==VIEW_OLD ? "File" : "Title",
                            ImGuiTableColumnFlags_WidthStretch|ImGuiTableColumnFlags_DefaultSort,
                            0, SORT_TITLE);
    ImGui::TableSetupColumn("Status", 0, px(g, 190), SORT_STATUS);
    ImGui::TableSetupColumn(g->tab==VIEW_OLD ? "Size" : "To fetch", 0, px(g, 90), SORT_FETCH);
    ImGui::TableSetupColumn(g->tab==VIEW_OLD ? "Date" : "Built", 0, px(g, 96), SORT_BUILT);
    ImGui::TableHeadersRow();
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
               : r->kind==ROW_GAME && (i & 1) ? g->pal->stripe : 0;
        if (bg) {
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, bg);
        }
        i32 key[] = {r->kind, r->game, r->set, r->file, r->index};
        ImGui::PushID((char *)key, (char *)(key + countof(key)));
        // The whole row, behind its cells: the context menu and a click
        ImGui::TableSetColumnIndex(COL_TITLE);
        ImVec2 at = ImGui::GetCursorPos();
        ImGui::PushStyleColor(ImGuiCol_Header, 0);
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, g->pal->hover);
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, g->pal->press);
        ImGui::SetNextItemAllowOverlap();
        f32 inner = h - 2*ImGui::GetStyle().CellPadding.y;
        if (ImGui::Selectable("##row", false, ImGuiSelectableFlags_SpanAllColumns, ImVec2(0, inner))) {
            g->cursor = (i32)i;
        }
        ImGui::PopStyleColor(3);
        rowmenu(g, r);
        ImGui::SetCursorPos(at);
        switch (r->kind) {
        case ROW_GAME:   gamerow(g, r, (i32)i, h); break;
        case ROW_OLD:
        case ROW_STRAY:  oldrow(g, r);             break;
        default:         filerow(g, r);            break;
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


// Keyboard: Ctrl+F search, Ctrl+1..5 views, F5 sync, Ctrl+D the view's
// action, arrows to move, Right and Left to expand and collapse, Space
// to check.

static void uikeys(Gui *g, Slice<Row> rows)
{
    if (ImGui::GetIO().WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        return;
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_F)) {
        g->focussearch = 1;
    }
    for (i32 v = 0; v < VIEW_COUNT; v++) {
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | (ImGuiKey)(ImGuiKey_1 + v))) {
            g->tab      = v;
            g->tabforce = 1;
            g->cursor   = -1;
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F5, false) && g->signedin && g->lock>=0) {
        startsyncgui(g);
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_D) && g->tab!=VIEW_OLD) {
        g->readonlydlg = 1;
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
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
        if (r->kind == ROW_GAME) {
            selectgame(g, r->game, gamecheck(&g->view, r->game, issetselected, g) != 2);
        } else if (r->kind==ROW_SET || r->kind==ROW_FILE || r->kind==ROW_PART) {
            selectset(g, r->set, !issetselected(g, r->set));
        }
    }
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
            putbyte(&b, g->root[i]=='/' ? '\\' : g->root[i]);
        }
        if (g->freebytes >= 0 && !g->rooterr.len) {
            print(&b, " \xc2\xb7 ");
            printsize(&b, g->freebytes);
            print(&b, " free");
        }
        textcolor(finish(&b), g->pal->dim);
        ImGui::SameLine();
        if (ImGui::SmallButton(ICON_LOCK " Read-only")) {
            g->allowdlg = 1;
        }
    }
    if (g->lock < 0) {
        ImGui::SameLine();
        textcolor("\xc2\xb7 magog sync is running elsewhere", g->pal->tone[TONE_AMBER]);
    }
    if (g->scanning || g->building) {
        ImGui::SameLine();
        textcolor(g->building ? Str("\xc2\xb7 Loading the library\xe2\x80\xa6")
                              : Str("\xc2\xb7 Scanning\xe2\x80\xa6"), g->pal->dim);
    }
    popfont();
}


// Dialogs

static b32 beginmodal(Gui *g, char *name, b32 *open, f32 width)
{
    if (*open && !ImGui::IsPopupOpen(name)) {
        ImGui::OpenPopup(name);
    }
    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(px(g, width), 0), ImGuiCond_Appearing);
    bool on = *open != 0;
    b32  r  = ImGui::BeginPopupModal(name, &on, ImGuiWindowFlags_NoSavedSettings);
    *open = on;
    if (!r) {
        return 0;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        *open = 0;
        ImGui::CloseCurrentPopup();
    }
    return 1;
}

static void uiallow(Gui *g)
{
    if (!beginmodal(g, (char *)"Allow changes###allow", &g->allowdlg, 560)) {
        return;
    }
    Arena a = g->frame;
    ImGui::PushTextWrapPos(0);
    text(concat(&a, "Allowing changes to ", concat(&a, g->root,
         " would let magog:")));
    text("  \xe2\x80\xa2 create game folders, and !Temp inside them for downloads");
    text("  \xe2\x80\xa2 place finished downloads in their game's folder");
    text("  \xe2\x80\xa2 move a reissued file's old copy into old/<date>/, never deleting it");
    ImGui::Spacing();
    textcolor("This version only reads the folder: downloads come in the next "
              "one, and so does this switch.", g->pal->dim);
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::SetItemDefaultFocus();
    if (ImGui::Button("Cancel")) {
        g->allowdlg = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled();
    ImGui::Button("Allow changes");
    ImGui::EndDisabled();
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
    b32      sel = g->tab==VIEW_DOWNLOADED || g->tab==VIEW_ALL;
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
    ImGui::BeginChild("list", ImVec2(0, px(g, 300)), ImGuiChildFlags_Borders);
    for (iz i = 0; i < games.len; i++) {
        i32 gi = games[i];
        for (i32 si = v->setbeg[gi]; si < v->setbeg[gi+1]; si++) {
            u8  sc   = v->setcat[si];
            b32 want = sel ? setcheckable(v, si) && issetselected(g, si)
                     : g->tab==VIEW_UPDATES
                     ? sc==CAT_REISSUE || sc==CAT_NEWVERSION || sc==CAT_UNVERIFIED
                     : sc==CAT_NEW;
            if (!want) continue;
            FileSet *st = &lib->sets[si];
            for (i32 m = 0; m < st->nmember; m++) {
                i32 fi = lib->members[st->member+m];
                u8  c  = v->cat[fi];
                if (!fetchable(c) && c!=CAT_UNVERIFIED) continue;
                LibFile *f = &lib->files[fi];
                Buf l(&a, 256);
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
    }
    ImGui::EndChild();
    ImGui::SetItemDefaultFocus();
    if (ImGui::Button("Close")) {
        g->readonlydlg = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

static void uisettings(Gui *g)
{
    if (!beginmodal(g, (char *)"Settings###settings", &g->settings, 560)) {
        return;
    }
    Arena a = g->frame;
    ImGui::TextDisabled("Library folder");
    text(g->root.len ? g->root : Str("(none)"));
    ImGui::SameLine();
    ImGui::BeginDisabled(g->rootforced || g->picking);
    if (ImGui::Button("Change\xe2\x80\xa6")) {
        pickfolder(g);
    }
    ImGui::EndDisabled();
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
    textcolor("Parallel downloads, and verifying after each, come with "
              "downloads in the next version.", g->pal->dim);
    ImGui::Spacing();
    ImGui::TextDisabled("About");
    Buf b(&a, 256);
    print(&b, "magog " MAGOG_VERSION ", development guard ");
    print(&b, MAGOG_DEVGUARD ? Str("on") : Str("off"));
    text(finish(&b));
    ImGui::PushTextWrapPos(0);
    textcolor("Dear ImGui (MIT), Wuffs (Apache 2.0), Roboto (Apache 2.0), "
              "JetBrains Mono (OFL 1.1), Codicons (CC BY 4.0, Microsoft). "
              "magog itself is in the public domain.", g->pal->dim);
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::SetItemDefaultFocus();
    if (ImGui::Button("Close")) {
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
    ImGui::Begin("magog", 0, wf);
    ImGui::PushFont(g->fonts.body, 0);

    i32 screen = uiscreen(g);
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
            ImGui::SameLine(contentright() - px(g, 260));
            pushsmall(g);
            textcolor(filtersummary(g), g->pal->dim);
            popfont();
        }
        if (g->root.len && !g->rooterr.len) {
            uibanner(g);
        }
        if (g->hasview) {
            uitable(g, games);
            uiwould(g, games);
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
            } else if (g->building || g->scanning) {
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
