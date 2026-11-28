// GUI: the window's state, its loop and frames, and the engine behind it
//
// The UI thread is the coordinator. It owns the engine's tasks, the
// library and scan snapshots on screen, the view computed from them,
// the selection and the filters. Workers' outcomes arrive through the
// mailbox, whose notify wakes the loop (os_wake); a wake pumps the
// engine and asks for frames only if what is shown changed.
//
// The loop is prospero's: wait for an event or the scheduler's deadline,
// let the platform dispatch everything, then draw if a frame is due. An
// idle window waits indefinitely and draws nothing, and a frame whose
// draw lists hash the same as the screen's is not presented. While a
// sync runs, its progress is copied for display on a tick, every
// TICK_FOCUSED (or TICK_UNFOCUSED), so frames between ticks hash equal.
//
// Phase 4 is read-only: nothing here changes a library folder. Writes go
// to the data folder alone: config.json, gui.ini, the cache.
//
// This is free and unencumbered software released into the public domain.

enum : i32 {
    INPUT_MOVE,
    INPUT_BUTTON,
    INPUT_WHEEL,
    INPUT_KEY,
    INPUT_TEXT,
    INPUT_FOCUS,
    INPUT_OTHER,
};

enum : i64 {
    TICK_FOCUSED   = 100000,     // µs between progress ticks
    TICK_UNFOCUSED = 500000,
    LOCK_RETRY     = 5000000,    // µs between tries for engine.lock
    CLIP_WATCH     = 600000000,  // µs the clipboard is watched for sign-in
    CARET_STOP     = 10000000,   // µs after the last key: the caret stops
};

enum : i32 {
    SCREEN_MAIN,
    SCREEN_SIGNIN,
    SCREEN_SETUP,
};

struct Gui;

struct GuiTask {
    Task t;
    Gui *g;
};

// What a sync shows, copied from its task on each tick
struct SyncShown {
    b32 on;
    i32 stage;
    iz  done;
    iz  total;
};

struct Gui {
    Os        *os;
    App       *app;
    Sched      sched;
    WinGeom    geom;
    Arena      perm;
    Arena      frame;      // reset at every frame
    byte      *framebase;
    b32        quit;
    b32        wakelater;  // a wake arrived inside a frame
    b32        focused;
    f32        scale;
    f32        forcescale; // --scale, else 0
    i32        theme;      // THEME_*, as set
    i32        forcetheme; // --theme, else -1
    b32        sysdark;
    Palette const *pal;
    ImGuiStyle basestyle;
    Fonts      fonts;
    Str        cls;        // the window class, per data folder
    b32        metrics;    // --metrics: counters in the title bar
    b32        fixture;    // --fixture: a fixture root may be opened
    i64        frames;
    i64        presents;
    i64        wakes;
    i64        lastkey;
    i64        lastmove;
    ImGuiID    lasthover;
    Str        inipath;

    // The engine
    Engine    *engine;
    GuiTask    task;
    iz         lock;       // engine.lock, or LOCK_HELD
    i64        lockretry;
    Snapshot  *libsnap;    // on screen, with scansnap
    Snapshot  *scansnap;
    Snapshot  *nextlib;    // built, waiting for its scan
    i64        buildgen;
    i64        scangen;
    b32        building;
    b32        scanning;
    Str        builderr;
    SyncTask  *sync;
    Region    *syncmem;
    Filter     syncfilter;
    SyncShown  shown;
    i64        lasttick;
    i32        syncstatus; // the last sync's, -1 if none ran
    i64        syncedat;   // when it finished, os_time ms

    // The library folder
    Config     config;
    Str        root;       // null if none is configured
    b32        rootforced; // --root
    Str        rooterr;    // why it isn't shown, or null

    // Signing in
    b32        signedin;
    b32        watching;
    u32        clipseq;
    i64        watchuntil;
    b32        loggingin;
    Str        signerr;
    char       paste[2048];

    // The folder picker's answer, from its thread
    Lock       picklock;
    b32        picked;
    b32        picking;
    u8         pickbuf[4096];
    iz         picklen;

    // The view
    Region    *viewmem;
    View       view;
    b32        hasview;
    b32        viewdirty;
    ViewFilter filter;
    i32        tab;        // VIEW_*
    char       search[256];
    i32        sortkey;
    b32        sortdesc;
    Map<b32>  *expanded;   // by game id
    Map<b32>  *selected;   // by game id and set key
    i32        cursor;     // the keyboard's row, -1 if none
    i32        anchor;     // the last game checked, for Shift+click, or -1
    i32        scrollto;   // a row to bring into view, -1 if none
    b32        tabforce;   // select tab in the tab bar this frame
    b32        tabchosen;  // the first view's tab was picked
    b32        signscreen; // the sign-in screen, asked for
    i64        freebytes;  // free on the root's volume, -1 if unknown
    Slice<Row> rows;       // this frame's rows, in the frame arena
    f32        rowtop;     // the row being drawn: its top, on screen
    f32        rowh;       // and its height
    b32        focussearch;
    b32        allowdlg;
    b32        readonlydlg;
    b32        settings;
    Icons      icons;
};


// Small helpers

static f32 px(Gui *g, f32 v)
{
    return v * g->scale;
}

static Str hexhash(Arena *a, Str s)
{
    Buf b(a, 24);
    printhex(&b, hash(s), 16);
    return finish(&b);
}

static b32 syncing(Gui *g)
{
    return g->sync && !g->sync->t.finished;
}

// An approximate size: 1.2 GB, 465.8 kB, 18 B.
static void printsize(Buf *b, i64 n)
{
    static char const units[][3] = {"B", "kB", "MB", "GB", "TB"};
    f64 v = (f64)n;
    i32 u = 0;
    for (; v>=1000 && u<4; u++) {
        v /= 1000;
    }
    if (!u) {
        print(b, n);
    } else {
        printfloat(b, v, v<10 ? 2 : 1);
    }
    putbyte(b, ' ');
    print(b, Str{(u8 *)units[u], u ? 2 : 1});
}

static Str sizestr(Arena *a, i64 n)
{
    Buf b(a, 32);
    printsize(&b, n);
    return finish(&b);
}

// Text as ImGui takes it: a counted string, no terminator needed.
static void text(Str s)
{
    ImGui::TextUnformatted((char *)s.data, (char *)s.data+s.len);
}

static void textcolor(Str s, u32 color)
{
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    text(s);
    ImGui::PopStyleColor();
}

static Str cstr(char *s)
{
    return {(u8 *)s, (iz)__builtin_strlen(s)};
}

// A NUL-terminated copy for ImGui's labels, in the frame arena.
static char *z(Gui *g, Str s)
{
    char *r = (char *)alloc<u8>(&g->frame, s.len+1);
    copybytes(r, s.data, s.len);
    return r;
}


// Theme

static ImVec4 col(u32 c, f32 alpha = 1)
{
    ImVec4 r = ImGui::ColorConvertU32ToFloat4(c);
    r.w *= alpha;
    return r;
}

static void themestyle(ImGuiStyle *st, Palette const *p)
{
    if (p->dark) {
        ImGui::StyleColorsDark(st);
    } else {
        ImGui::StyleColorsLight(st);
    }
    ImVec4 *c = st->Colors;
    c[ImGuiCol_WindowBg]             = col(p->panel);
    c[ImGuiCol_ChildBg]              = col(p->panel, 0);
    c[ImGuiCol_PopupBg]              = col(p->panel);
    c[ImGuiCol_Text]                 = col(p->text);
    c[ImGuiCol_TextDisabled]         = col(p->dim);
    c[ImGuiCol_FrameBg]              = col(p->frame);
    c[ImGuiCol_FrameBgHovered]       = col(p->framehover);
    c[ImGuiCol_FrameBgActive]        = col(p->framehover);
    c[ImGuiCol_Border]               = col(p->border);
    c[ImGuiCol_Separator]            = col(p->border);
    c[ImGuiCol_Button]               = col(p->btn);
    c[ImGuiCol_ButtonHovered]        = col(p->btnhover);
    c[ImGuiCol_ButtonActive]         = col(p->btnpress);
    c[ImGuiCol_Header]               = col(p->selrow);
    c[ImGuiCol_HeaderHovered]        = col(p->hover);
    c[ImGuiCol_HeaderActive]         = col(p->press);
    c[ImGuiCol_CheckMark]            = col(p->accent);
    c[ImGuiCol_NavCursor]            = col(p->accent);
    c[ImGuiCol_Tab]                  = col(p->btn);
    c[ImGuiCol_TabHovered]           = col(p->hover);
    c[ImGuiCol_TabSelected]          = col(p->selrow);
    c[ImGuiCol_TabSelectedOverline]  = col(p->accent);
    c[ImGuiCol_TableHeaderBg]        = col(p->stripe);
    c[ImGuiCol_TableRowBg]           = col(p->panel);
    c[ImGuiCol_TableRowBgAlt]        = col(p->stripe);
    c[ImGuiCol_TableBorderStrong]    = col(p->border);
    c[ImGuiCol_TableBorderLight]     = col(p->border);
    c[ImGuiCol_ScrollbarBg]          = col(p->panel);
    c[ImGuiCol_ScrollbarGrab]        = col(p->scroll);
    c[ImGuiCol_ScrollbarGrabHovered] = col(p->scrollhover);
    c[ImGuiCol_ScrollbarGrabActive]  = col(p->scrollpress);
    c[ImGuiCol_TextSelectedBg]       = col(p->selrow);
    c[ImGuiCol_ModalWindowDimBg]     = col(p->dark ? 0xff000000 : 0xff202020, 0.45f);
    c[ImGuiCol_SeparatorHovered]     = col(p->accent, 0.78f);
    c[ImGuiCol_SeparatorActive]      = col(p->accent);
    c[ImGuiCol_ResizeGrip]           = col(p->accent, 0);
    c[ImGuiCol_ResizeGripHovered]    = col(p->accent, 0);
    c[ImGuiCol_ResizeGripActive]     = col(p->accent, 0);
    st->FrameRounding    = 4;
    st->PopupRounding    = 4;
    st->WindowRounding   = 6;
    st->GrabRounding     = 3;
    st->TabRounding      = 4;
    st->FramePadding     = ImVec2(8, 5);
    st->ItemSpacing      = ImVec2(8, 6);
    st->CellPadding      = ImVec2(6, 4);
    st->WindowPadding    = ImVec2(10, 10);
    st->ScrollbarSize    = 13;
    st->WindowBorderSize = 0;
    st->PopupBorderSize  = 1;
}

// Put the theme in effect: forced, set, or the system's. A change
// recolors everything in one presented frame; no change, no frame.
static void applytheme(Gui *g)
{
    i32 theme = g->forcetheme>=0 ? g->forcetheme : g->theme;
    Palette const *p = themepalette(theme, g->sysdark);
    os_guitheme(g->os, p->dark);  // the title bar, once the window exists
    if (p == g->pal) {
        return;
    }
    g->pal = p;
    themestyle(&g->basestyle, p);
    ImGuiStyle &st = ImGui::GetStyle();
    for (i32 i = 0; i < ImGuiCol_COUNT; i++) {
        st.Colors[i] = g->basestyle.Colors[i];
    }
    schedforce(&g->sched);
}

static void setscale(Gui *g, f32 scale)
{
    g->scale = scale>0 ? scale : 1;
    ImGuiStyle &st = ImGui::GetStyle();
    st = g->basestyle;
    st.ScaleAllSizes(g->scale);
    st.FontSizeBase  = FONT_BODY;
    st.FontScaleDpi  = g->scale;
    st.FontScaleMain = 1;
}


// gui.ini: the window's place, the view and the theme, as lines of
// "key value". ImGui itself never reads or writes a file.

static void loadini(Gui *g, Arena scratch)
{
    Str src = os_read(g->os, &scratch, g->inipath, 1<<16);
    Cut c = {};
    c.tail = src;
    c.ok   = src.len > 0;
    while (c.ok) {
        c = cut(c.tail, '\n');
        Str line = trim(c.head);
        Cut kv   = cut(line, ' ');
        Str key  = kv.head;
        Str val  = trim(kv.tail);
        if (key == "window") {
            i64 v[5] = {};
            Cut n    = {{}, val, 1};
            i32 got  = 0;
            for (; got<5 && n.ok; got++) {
                n = cut(n.tail, ',');
                Int x = parseint(trim(n.head));
                if (!x.ok || x.val<-100000 || x.val>100000) break;
                v[got] = x.val;
            }
            if (got==5 && v[2]>=200 && v[3]>=150) {
                g->geom.box = {(i32)v[0], (i32)v[1], (i32)v[2], (i32)v[3]};
                g->geom.max = v[4] != 0;
                g->geom.ok  = 1;
            }
        } else if (key == "view") {
            for (i32 i = 0; i < VIEW_COUNT; i++) {
                if (val == viewkeys[i]) g->tab = i;
            }
        } else if (key == "theme") {
            g->theme = parsetheme(val);
        }
    }
}

static void saveini(Gui *g, Arena scratch)
{
    Buf b(&scratch, 256);
    if (g->geom.ok) {
        WinBox x = g->geom.box;
        print(&b, "window ");
        print(&b, (i64)x.x); putbyte(&b, ',');
        print(&b, (i64)x.y); putbyte(&b, ',');
        print(&b, (i64)x.w); putbyte(&b, ',');
        print(&b, (i64)x.h); putbyte(&b, ',');
        print(&b, (i64)g->geom.max);
        putbyte(&b, '\n');
    }
    print(&b, "view ");
    print(&b, viewkeys[g->tab]);
    print(&b, "\ntheme ");
    print(&b, themenames[g->theme]);
    putbyte(&b, '\n');
    savefile(g->app, scratch, g->inipath, finish(&b));
}


// The engine's outcomes, on the UI thread

// A scan of the root for the newest library. Any scan still running is
// for an older library or root, and its outcome is dropped.
static void swapin(Gui *, Snapshot *, Snapshot *);
static void startscan(Gui *g)
{
    g->scangen++;
    g->scanning = 0;
    Snapshot *lib = g->nextlib ? g->nextlib : g->libsnap;
    if (!lib || !g->root.len || g->rooterr.len) {
        if (g->nextlib) {
            swapin(g, g->nextlib, 0);  // nothing to scan: the library alone
            g->nextlib = 0;
        }
        return;
    }
    JobSpec j = {};
    j.kind = JOB_SCAN;
    j.ref  = lib;
    j.s[0] = g->root;
    j.n[3] = g->scangen;
    if (enqueue(g->engine, &g->task.t, POOL_DISK, j)) {
        g->scanning = 1;
    }
}

static void startbuild(Gui *g)
{
    JobSpec j = {};
    j.kind = JOB_LIBRARY;
    j.n[0] = I64MAX;  // the cache only: never the network
    j.n[3] = ++g->buildgen;
    if (enqueue(g->engine, &g->task.t, POOL_AUX, j)) {
        g->building = 1;
    }
}

static void viewupdate(Gui *g)
{
    g->hasview   = 0;
    g->viewdirty = 0;
    if (!g->libsnap || !g->scansnap || !g->scansnap->scan.listed) {
        return;
    }
    if (g->scansnap->base != g->libsnap) {
        return;  // a scan of another library: wait for the right one
    }
    if (!g->viewmem) {
        g->viewmem = os_reserve(g->os, (iz)256<<20);
        if (!g->viewmem) return;
    }
    Arena a = newarena(g->viewmem);  // the last view's memory, again
    g->view    = computeview(&a, &g->libsnap->lib, &g->scansnap->scan, &g->filter);
    g->hasview = 1;
}

// A new library (or null, to keep the one shown) and its scan go on
// screen together. Takes their references.
static void swapin(Gui *g, Snapshot *lib, Snapshot *scan)
{
    if (lib) {
        release(g->libsnap);
        g->libsnap = lib;
        iconsfor(&g->icons, g->app, g->frame, &lib->lib);
    }
    release(g->scansnap);
    g->scansnap = scan;
    viewupdate(g);
}

static void guidone(Task *t, JobDone *d)
{
    Gui    *g = ((GuiTask *)t)->g;
    JobOut *o = &d->out;
    if (g->quit) {
        // The window is gone: let go of what the outcome carries
        if (d->kind==JOB_LIBRARY || d->kind==JOB_SCAN) {
            release(o->snap);
        }
        return;
    }
    switch (d->kind) {
    case JOB_LIBRARY:
        if (o->n[3] != g->buildgen) {
            release(o->snap);
            break;
        }
        g->building = 0;
        g->builderr = o->snap ? Str{} : keep(&g->perm, o->err);
        if (!o->snap) {
            break;
        } else if (!g->root.len || g->rooterr.len) {
            swapin(g, o->snap, 0);  // nothing to scan: the library alone
            break;
        }
        release(g->nextlib);
        g->nextlib = o->snap;
        startscan(g);
        if (!g->scanning) {
            swapin(g, g->nextlib, 0);
            g->nextlib = 0;
        }
        break;
    case JOB_SCAN:
        if (o->n[3] != g->scangen) {
            release(o->snap);
            break;
        }
        g->scanning = 0;
        if (o->snap) {
            swapin(g, g->nextlib, o->snap);
            g->nextlib = 0;
        }
        break;
    case JOB_ICON:
        iconready(&g->icons, o->n[0], o->data, o->ok);
        break;
    case JOB_LOGIN:
        g->loggingin = 0;
        if (o->ok) {
            Arena a = g->perm;
            g->signedin = loadtoken(g->app, &g->perm, 0);
            g->perm     = g->signedin ? g->perm : a;
            g->signerr  = {};
            g->paste[0] = 0;
            os_guiflash(g->os);
        } else {
            g->signerr = keep(&g->perm, o->err.len ? o->err : Str{"sign-in failed"});
        }
        break;
    }
    scheddirty(&g->sched);
}

// A sync, if engine.lock can be had and the session is signed in.
static void startsyncgui(Gui *g)
{
    if (syncing(g) || !g->signedin || g->lock<0) {
        return;
    }
    if (!g->syncmem) {
        g->syncmem = os_reserve(g->os, (iz)1<<30);
        if (!g->syncmem) return;
    }
    Arena *a = alloc<Arena>(&g->perm);
    *a = newarena(g->syncmem);
    Filter *f = &g->syncfilter;
    *f = {};
    Str names[] = {"", "windows", "mac", "linux"};
    for (i32 os = OS_WINDOWS; os <= OS_LINUX; os++) {
        if (g->filter.os[os]) f->oses = push(a, f->oses, names[os]);
    }
    f->langs    = g->filter.langs;
    f->noextras = !g->filter.extras;
    g->sync     = startsync(g->engine, a, g->app->err, f, 0);
    g->shown    = {};
    g->shown.on = 1;
    g->lasttick = 0;
    scheddirty(&g->sched);
}

static void syncended(Gui *g)
{
    g->syncstatus = g->sync->status;
    g->syncedat   = os_time(g->os);
    g->sync       = 0;  // its memory is reused by the next
    g->shown      = {};
    startbuild(g);
}

static void uipicked(Gui *, Str);   // ui.cpp
static void uicheckroot(Gui *);

// Pump the engine: deliver whatever arrived.
static void gui_wake(Gui *g)
{
    g->wakes++;
    if (!g->engine) {
        return;
    }
    while (enginepump(g->engine, 0)) {}
    if (g->sync && g->sync->t.finished) {
        syncended(g);
        scheddirty(&g->sched);
    }
    os_lock(&g->picklock);
    b32 picked = g->picked;
    Str path   = {g->pickbuf, g->picklen};
    path = clone(&g->frame, path);
    g->picked = 0;
    os_unlock(&g->picklock);
    if (picked) {
        g->picking = 0;
        uipicked(g, path);
        scheddirty(&g->sched);
    }
}

static void mailnotified(void *ctx)
{
    os_wake(((Gui *)ctx)->os);
}

// The folder picker's answer, on its own thread: kept for the UI thread.
static void gui_picked(Gui *g, Str path)
{
    os_lock(&g->picklock);
    iz n = path.len<(iz)sizeof(g->pickbuf) ? path.len : 0;
    copybytes(g->pickbuf, path.data, n);
    g->picklen = n;
    g->picked  = 1;
    os_unlock(&g->picklock);
    os_wake(g->os);
}


// The platform's hooks

static void gui_input(Gui *g, i32 kind)
{
    schedinput(&g->sched);
    if (kind == INPUT_KEY) {
        schedkey(&g->sched, os_ticks(g->os));
    }
    if (kind==INPUT_KEY || kind==INPUT_TEXT || kind==INPUT_BUTTON) {
        g->lastkey = os_ticks(g->os);
        ImGui::GetIO().ConfigInputTextCursorBlink = 1;
    }
}

static void gui_force(Gui *g)
{
    schedforce(&g->sched);
}

static void gui_minimized(Gui *g, b32 minimized)
{
    schedminimize(&g->sched, minimized);
}

static void gui_close(Gui *g)
{
    g->quit = 1;
}

static void gui_systheme(Gui *g, b32 dark)
{
    g->sysdark = dark;
    applytheme(g);
}

static void gui_raise(Gui *g)
{
    os_guiraise(g->os);
}

static void gui_focus(Gui *g, b32 on)
{
    g->focused = on;
    scheddirty(&g->sched);
}

static void gui_placed(Gui *g, WinGeom geom)
{
    if (geom.ok) {
        g->geom = geom;
    }
}

static void gui_scale(Gui *g, f32 scale)
{
    setscale(g, g->forcescale>0 ? g->forcescale : scale);
    schedforce(&g->sched);
}

// The clipboard changed while signing in: GOG's landing page's address,
// from the two origins it may have, starts the sign-in. The text is
// never shown nor logged.
static void gui_clip(Gui *g)
{
    if (!g->watching || g->loggingin) {
        return;
    }
    u32 seq = os_clipseq(g->os);
    if (seq == g->clipseq) {
        return;
    }
    g->clipseq = seq;
    Arena a    = g->frame;
    Str   code = logincode(&a, os_clipboard(g->os, &a));
    if (!code.len) {
        return;
    }
    JobSpec j = {};
    j.kind = JOB_LOGIN;
    j.s[0] = code;
    if (enqueue(g->engine, &g->task.t, POOL_NET, j)) {
        g->loggingin = 1;
        g->watching  = 0;
        os_guiclipwatch(g->os, 0);
    }
    scheddirty(&g->sched);
}


// Frames

// The draw data as a hash: equal hashes draw the same picture.
static u64 drawhash(ImDrawData *dd)
{
    Hash64 h = {};
    f32 hdr[] = {
        dd->DisplayPos.x, dd->DisplayPos.y, dd->DisplaySize.x, dd->DisplaySize.y,
        dd->FramebufferScale.x, dd->FramebufferScale.y,
    };
    hashbytes(&h, hdr, sizeof(hdr));
    for (i32 i = 0; i < dd->CmdLists.Size; i++) {
        ImDrawList *dl = dd->CmdLists[i];
        hashbytes(&h, dl->VtxBuffer.Data, (iz)dl->VtxBuffer.Size*(iz)sizeof(ImDrawVert));
        hashbytes(&h, dl->IdxBuffer.Data, (iz)dl->IdxBuffer.Size*(iz)sizeof(ImDrawIdx));
        for (i32 c = 0; c < dl->CmdBuffer.Size; c++) {
            ImDrawCmd *cmd = &dl->CmdBuffer[c];
            hashbytes(&h, &cmd->ClipRect, sizeof(cmd->ClipRect));
            hashword(&h, (u64)(uz)cmd->TexRef._TexData);
            hashword(&h, (u64)cmd->TexRef._TexID);
            hashword(&h, (u64)cmd->ElemCount<<32 | cmd->VtxOffset);
            hashword(&h, (u64)cmd->IdxOffset);
        }
    }
    return hashfinal(&h);
}

static b32 modifierkey(i32 k)
{
    return (k>=ImGuiKey_LeftCtrl && k<=ImGuiKey_RightSuper) ||
           (k>=ImGuiKey_ReservedForModCtrl && k<=ImGuiKey_ReservedForModSuper);
}

static b32 contentmoves(ImGuiWindow *w)
{
    if (w->Collapsed || w->Hidden) {
        return 0;
    }
    f32 x = w->ContentSizeExplicit.x!=0 ? w->ContentSizeExplicit.x
          : (f32)(i64)(w->DC.CursorMaxPos.x - w->DC.CursorStartPos.x);
    f32 y = w->ContentSizeExplicit.y!=0 ? w->ContentSizeExplicit.y
          : (f32)(i64)(w->DC.CursorMaxPos.y - w->DC.CursorStartPos.y);
    return x!=w->ContentSize.x || y!=w->ContentSize.y;
}

// Reasons the frame just rendered needs a successor (prospero's uiscan,
// without docking).
static u32 uiscan(void)
{
    ImGuiContext &c  = *GImGui;
    ImGuiIO      &io = c.IO;
    u32 busy = 0;
    for (i32 i = 0; i < 5; i++) {
        busy |= io.MouseDown[i] ? (u32)BUSY_MOUSE : 0;
    }
    for (i32 k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; k++) {
        if (k>=ImGuiKey_MouseLeft && k<=ImGuiKey_MouseWheelY) continue;
        if (!modifierkey(k) && ImGui::IsKeyDown((ImGuiKey)k)) {
            busy |= BUSY_KEY;
            break;
        }
    }
    if (c.DimBgRatio>0 && c.DimBgRatio<1) busy |= BUSY_DIM;
    if (c.NavWindowingTarget) busy |= BUSY_NAVWIN;
    if (c.NavWindowingTargetAnim && c.NavWindowingHighlightAlpha>0) busy |= BUSY_NAVWIN;
    if (c.DragDropActive) busy |= BUSY_DRAG;
    if (c.InputEventsQueue.Size) busy |= BUSY_QUEUE;
    for (i32 i = 0; i < c.Windows.Size; i++) {
        ImGuiWindow *w = c.Windows[i];
        if (!w->Active && !w->WasActive) continue;
        if (w->HiddenFramesCannotSkipItems>0 || w->HiddenFramesForRenderOnly>0) {
            busy |= BUSY_HIDDEN;
        }
        if (w->ScrollTarget.x<FLT_MAX || w->ScrollTarget.y<FLT_MAX) {
            busy |= BUSY_SCROLL;
        }
        if (w->Active && contentmoves(w)) {
            busy |= BUSY_LAYOUT;
        }
    }
    for (i32 i = 0; i < c.TabBars.GetMapSize(); i++) {
        ImGuiTabBar *tb = c.TabBars.TryGetMapData(i);
        if (tb && (tb->ScrollingAnim!=tb->ScrollingTarget || tb->ReorderRequestTabId)) {
            busy |= BUSY_TABS;
        }
    }
    return busy;
}

static i32 uikeysup(void)
{
    ImGuiIO &io = ImGui::GetIO();
    i32      n  = 0;
    for (i32 k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; k++) {
        if (k>=ImGuiKey_MouseLeft && k<=ImGuiKey_MouseWheelY) continue;
        if (!modifierkey(k) && ImGui::IsKeyDown((ImGuiKey)k)) {
            io.AddKeyEvent((ImGuiKey)k, false);
            n++;
        }
    }
    return n;
}

// Timers ImGui runs without any event: hover delays, tooltips, the
// caret. Declares a deadline for each pending one.
static void uideadlines(Gui *g, Sched *s)
{
    ImGuiContext &c  = *GImGui;
    ImGuiIO      &io = c.IO;
    ImGuiStyle   &st = c.Style;
    i64 now = s->now;
    if (io.MouseDelta.x!=0 || io.MouseDelta.y!=0 || c.HoveredId!=g->lasthover) {
        g->lastmove  = now;
        g->lasthover = c.HoveredId;
    }
    if (g->lastmove) {
        i64 slack = 20000;
        f32 delays[] = {
            0.04f,
            st.HoverStationaryDelay,
            st.HoverStationaryDelay + st.HoverDelayShort,
            st.HoverStationaryDelay + st.HoverDelayNormal,
        };
        for (iz i = 0; i < countof(delays); i++) {
            i64 t = g->lastmove + (i64)(delays[i]*1e6f) + slack;
            if (t > now) {
                schedat(s, t, i>1 ? DUE_TOOLTIP : DUE_HOVER);
            }
        }
    }
    if (c.ActiveId && c.InputTextState.ID==c.ActiveId && io.ConfigInputTextCursorBlink) {
        f32 a  = c.InputTextState.CursorAnim;
        f32 dt = 0;
        if (a < 0) {
            dt = 0.8f - a;
        } else {
            f32 r = ImFmod(a, 1.2f);
            dt = r<0.8f ? 0.8f-r : 1.2f-r;
        }
        schedat(s, now + (i64)(dt*1e6f) + 5000, DUE_CARET);
        schedat(s, g->lastkey + CARET_STOP, DUE_CARET);
    }
}

static void settitle(Gui *g)
{
    Arena a = g->frame;
    Buf   b(&a, 256);
    print(&b, "magog");
    if (!MAGOG_DEVGUARD) {
        print(&b, " \xe2\x80\x94 development guard off");
    }
    if (g->fixture) {
        print(&b, " \xe2\x80\x94 fixture");
    }
    if (g->metrics) {
        print(&b, " [frames ");
        print(&b, g->frames);
        print(&b, " presents ");
        print(&b, g->presents);
        print(&b, " wakes ");
        print(&b, g->wakes);
        print(&b, "]");
    }
    os_guititle(g->os, finish(&b));
}

static void uiframe(Gui *g);  // ui.cpp

static void gui_frame(Gui *g)
{
    Sched *s = &g->sched;
    s->now = os_ticks(g->os);
    if (!schedbegin(s)) {
        return;
    }
    g->frame.beg = g->framebase;
    ImGuiIO &io = ImGui::GetIO();
    if (s->now-g->lastkey >= CARET_STOP) {
        io.ConfigInputTextCursorBlink = 0;
    }

    // The progress tick: what a sync shows changes only here
    i64 period = g->focused ? TICK_FOCUSED : TICK_UNFOCUSED;
    if (syncing(g) && s->now-g->lasttick>=period) {
        g->shown.on    = 1;
        g->shown.stage = g->sync->stage;
        g->shown.done  = g->sync->nresolved;
        g->shown.total = g->sync->nwanted;
        g->lasttick    = s->now;
    }
    if (g->lock<0 && s->now>=g->lockretry) {
        g->lock      = enginelock(g->app, g->frame);
        g->lockretry = s->now + LOCK_RETRY;
    }
    if (g->watching && s->now>=g->watchuntil) {
        g->watching = 0;
        os_guiclipwatch(g->os, 0);
        g->signerr = "Stopped watching the clipboard after 10 minutes.";
    }
    if (g->viewdirty) {
        viewupdate(g);
    }

    os_guinewframe(g->os);
    os_guikeyrepeat(g->os, &io.KeyRepeatDelay, &io.KeyRepeatRate);
    ImGui::NewFrame();
    uiframe(g);
    ImGui::Render();
    if (g->engine && !g->quit) {
        iconsask(&g->icons, g->engine, &g->task.t);
    }

    u32 busy = uiscan();
    uideadlines(g, s);
    if (syncing(g)) {
        schedat(s, g->lasttick + period, DUE_STREAM);
    }
    if (g->lock < 0) {
        schedat(s, g->lockretry, DUE_APP);
    }
    if (g->watching) {
        schedat(s, g->watchuntil, DUE_APP);
    }
    u64   hash = drawhash(ImGui::GetDrawData());
    Frame f    = schedend(s, hash, busy);
    if (f.keyup) {
        uikeysup();
    }
    os_guipresent(g->os, f.present, g->pal->clear);
    g->frames++;
    g->presents += f.present;
    if (g->metrics) {
        settitle(g);
    }
    if (g->wakelater) {
        g->wakelater = 0;
        gui_wake(g);
    }
}

static void gui_run(Gui *g)
{
    Sched *s = &g->sched;
    while (!g->quit) {
        s->now = os_ticks(g->os);
        i64 t  = schedtimeout(s);
        if (!os_guiwait(g->os, t)) {
            break;
        }
        s->now = os_ticks(g->os);
        if (scheddue(s)) {
            gui_frame(g);
        }
    }
}


// Starting and stopping

static b32 optval(Slice<Str> args, iz *i, Str name, Str *val)
{
    if (args[*i]!=name || *i+1>=args.len) {
        return 0;
    }
    *val = args[++*i];
    return 1;
}

// The window, with no command or "gui": options --theme light|dark,
// --scale N, --root DIR (for this run, never saved), --fixture and
// --metrics. Returns the exit status.
static i32 gui_main(App *app, Arena a, Slice<Str> args)
{
    Gui *g = alloc<Gui>(&a);
    g->os         = app->os;
    g->app        = app;
    g->forcetheme = -1;
    g->tab        = VIEW_UPDATES;
    g->cursor     = -1;
    g->anchor     = -1;
    g->scrollto   = -1;
    g->freebytes  = -1;
    g->syncstatus = -1;
    g->lock       = LOCK_HELD;
    g->focused    = 1;
    g->task.g     = g;
    os_lockinit(&g->picklock);
    for (iz i = 1; i < args.len; i++) {
        Str v = {};
        if (args[i] == "gui") {
            // the default
        } else if (optval(args, &i, "--theme", &v) && (v=="light" || v=="dark")) {
            g->forcetheme = parsetheme(v);
        } else if (optval(args, &i, "--scale", &v)) {
            Float f = parsefloat(v);
            if (!f.ok || f.val<0.5 || f.val>4) {
                print(app->err, "magog: --scale must be 0.5 to 4\n");
                return 2;
            }
            g->forcescale = (f32)f.val;
        } else if (optval(args, &i, "--root", &v)) {
            g->root       = scanroot(&a, clone(&a, v));
            g->rootforced = 1;
            for (iz k = 0; k < g->root.len; k++) {
                g->root[k] = g->root[k]=='\\' ? '/' : g->root[k];
            }
        } else if (args[i] == "--fixture") {
            g->fixture = 1;
        } else if (args[i] == "--metrics") {
            g->metrics = 1;
        } else {
            print(app->err, "magog: unknown option: ");
            print(app->err, args[i]);
            putbyte(app->err, '\n');
            return 2;
        }
    }

    // One window per data folder: a second launch raises the first
    Str folded = foldcase(&a, app->datadir);
    g->cls = concat(&a, "magog-", hexhash(&a, folded));
    if (os_guiother(g->os, a, g->cls)) {
        return 0;
    }

    g->frame     = carve(&a, (iz)64<<20);
    g->framebase = g->frame.beg;
    g->perm      = a;
    g->inipath   = concat(&g->perm, app->datadir, "/gui.ini");
    g->filter    = defaultfilter(&g->perm);
    makedatadir(app, g->frame);
    loadini(g, g->frame);
    g->tabforce  = 1;  // the saved view, in the tab bar too
    g->lock      = enginelock(app, g->frame);
    g->lockretry = os_ticks(g->os) + LOCK_RETRY;
    g->signedin  = loadtoken(app, &g->perm, 0);
    g->config    = loadconfig(app, &g->perm);
    if (!g->rootforced && g->config.libs.len) {
        g->root = g->config.libs[0].root;
    }
    if (g->root.len) {
        uicheckroot(g);
    }

    i32 counts[POOL_COUNT] = {};
    counts[POOL_NET]  = 8;
    counts[POOL_DISK] = 1;
    counts[POOL_AUX]  = 1;
    g->engine = newengine(app, counts, 1);
    if (!g->engine || !addtask(g->engine, &g->task.t, guidone)) {
        print(app->err, "magog: could not start the engine\n");
        return 1;
    }
    mailnotify(g->engine->mail, mailnotified, g);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.UserData     = g;
    io.IniFilename  = 0;
    io.LogFilename  = 0;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigErrorRecoveryEnableAssert = 0;
    g->basestyle = ImGui::GetStyle();
    g->sysdark   = 0;
    applytheme(g);
    g->fonts = loadfonts();
    setscale(g, g->forcescale>0 ? g->forcescale : 1);

    g->sched = newsched(os_ticks(g->os), 16667);
    Str title = MAGOG_DEVGUARD ? Str("magog") : Str("magog \xe2\x80\x94 development guard off");
    if (!os_guiopen(g->os, g, title, g->cls)) {
        print(app->err, "magog: could not open a window\n");
        return 1;
    }
    g->sched.pace = os_guirefresh(g->os);
    settitle(g);
    startbuild(g);

    gui_run(g);

    g->geom = os_guiwhere(g->os).ok ? os_guiwhere(g->os) : g->geom;
    saveini(g, g->frame);
    g->quit = 1;   // from here outcomes only release what they carry
    os_guiclose(g->os);
    enginequit(g->engine, g->frame);  // its last outcomes release snapshots
    release(g->nextlib);
    release(g->scansnap);
    release(g->libsnap);
    if (g->lock >= 0) {
        os_fclose(g->os, g->lock);
    }
    return 0;
}
