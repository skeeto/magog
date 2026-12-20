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
// The library folder changes only through the engine's tasks (downloads,
// recycling). The UI's own writes go to the data folder: config.json,
// gui.ini, the cache. Installers write where they install, once Windows
// has asked for consent.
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

// A verify waiting for room in BULK's queue
struct PendingVerify {
    Str path;
    Str md5;
    Str title;
};

// What confirming a download would do, worked out once as it opens
struct ConfirmPlan {
    Slice<Str> lines;   // one per file: game, file, what happens
    AddSum     sum;     // the sets it skips, and why
    i32        items;
    i32        files;   // to fetch
    i64        bytes;
    i32        checks;  // present parts checked first
    i32        moving;  // your files moving into old/<date>/
    i64        moved;
    i64        owed;    // what queued downloads will still allocate
};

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

// A finished download's line, kept a moment in the Active group as it
// fades and folds away
struct Leaving {
    i64 item;
    i64 start;      // ticks (µs)
    i64 bytes;
    i32 len;
    u8  name[256];
};

// A download's speed, kept by job while it runs
struct JobRate {
    u64  job;   // 0: free
    b32  seen;  // at this tick
    i64  done;  // bytes, at the last tick
    Rate r;
};

// The table's games for one view, tab, search and order, kept from
// frame to frame: filtering and sorting them takes a pass over the
// library. On the Old tab it holds the rows too.
struct Listing {
    i64        viewgen;  // 0 if none
    i64        gen;      // counts listings
    i32        tab;
    i32        sortkey;
    b32        sortdesc;
    char       search[256];
    Slice<i32> games;
    Slice<Row> old;
    i32       *shown;    // this frame's copy of games
};

enum : i32 {
    PICK_LIBRARY,  // the folder picker chooses the library folder
    PICK_INSTALL,  //   or where games install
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
    b32        cliplater;  // a clipboard change arrived inside a frame
    i32        qremoved;   // the queue's removed count, last scanned for
    f32        xfersroom;  // the most the transfers panel may take, this frame
    f32        tabsright;  // the view tabs' right edge (screen), this frame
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
    Snapshot  *instsnap;   // the installs on screen, or null
    i64        instgen;
    i64        instat;     // sched.now when last read
    b32        instreading;
    i64        buildgen;
    i64        scangen;
    b32        building;
    b32        compacted;  // verify.log, once per run
    b32        scanning;
    i32        rescan;     // a scan owed: SCAN_NOW or SCAN_LATER
    i64        scanbegan;  // ticks: when the last scan was queued
    i64        scanend;    // ticks: when the last scan landed
    i64        scangap;    // ticks: the least before a SCAN_LATER
    Str        builderr;
    SyncTask  *sync;
    Region    *syncmem;
    Filter     syncfilter;
    SyncShown  shown;
    b32        namesasked; // the Old view started a names sync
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
    b32        pickfailed;
    b32        picking;
    i32        pickmode;   // PICK_*: what the picker open chooses
    u8         pickbuf[4096];
    iz         picklen;

    // The view
    Region    *viewmem;
    Region    *vermem;     // verify.log as read so far, kept across views
    Arena      verarena;
    VerifyLog  verlog;
    View       view;
    b32        hasview;
    i64        viewgen;    // counts views, for what's kept from one
    Arena      viewtail;   // the view's memory past it: the listing's
    Listing    listing;    // the games listed, kept (currentgames)
    i64        selgen;     // counts changes to selected
    i64        sumgen[2];  // the listing and selection sum is for
    ActionSum  sum;        // selectionsum, kept
    i64        suggen;     // the view sugs are for, 0 if none
    i32        sugstray;   // the stray folder they're for
    i32        nsugs;
    Suggestion sugs[3];    // games a stray's menu suggests
    b32        viewdirty;
    ViewFilter filter;
    b32        filtered;   // changed: name what it now shows (a sync)
    b32        filterkeep; // changed since saved for the library folder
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
    b32        filterwasopen;  // the filter popover, last frame
    b32        filterclosing;  //   and a press on its button closed it
    b32        allowdlg;
    b32        allowsure;  // the doubtful folder's extra confirmation
    b32        readonlydlg;
    b32        settings;
    Icons      icons;

    // Downloads: the root's queue, once engine.lock is held
    Fs          *fs;
    QueueTask   *q;
    Str          qerr;       // why there is no queue, or null
    i32          qchanges;   // q->changes when the view was computed
    i32          qdone;      // done items when the folder was scanned
    JobRate      jobrates[8];  // each download running, by job
    Rate         totalrate;  // over every download
    i64          xferbytes;  // bytes they received, all told
    i64          rate;       // totalrate's speed (bytes/s)
    Slice<PendingVerify> verifywait;  // BULK had no room yet
    Region      *actmem;     // the confirmation's sets
    Slice<i32>   confirmsets;
    b32          confirmany; // a file's set, outside the filter too
    QueueTask   *confirmq;   // the queue it adds to
    ConfirmPlan *plan;
    Snapshot    *confirmlib; // the library the sets index
    b32          confirmdlg;
    AllowCheck   allow;      // as the Allow dialog opened
    b32          quitdlg;
    b32          quitseen;   // the quit dialog has been on screen
    // Recycling old installers: the Old view's checks, then the task
    Map<b32>    *oldsel;     // by folded relative path
    Region      *trashmem;
    TrashTask   *trash;
    b32          trashdlg;   // the check, the plan, then the run
    b32          suredlg;    // the second confirmation: delete for good
    b32          trashonly;  // the only copies too
    i32          trashseen;  // its stage, as last drawn
    // Continuing Galaxy's partials: the look, then the answer
    b32          adoptdlg;
    Slice<i32>   adoptsets;
    Snapshot    *adoptlib;   // the library the sets index
    b32          adoptseen;  // looksdone, as last drawn
    // Choosing the game of a folder matching none
    b32          aliasdlg;
    Str          aliasfolder;
    char         aliassearch[64];
    b32          aliaswait;  // an alias changed: no queueing until the
                             //   scan that follows it lands
    i64          aliasretry; // ticks: when that scan was last started
    i64          aliasgame;  // the game picked, by id (the library may
                             //   be rebuilt meanwhile), or 0
    i32          trashran;   // files it had run, as last drawn
    // Installing a game: the check, the plan, then the installers
    Region      *setupmem;
    InstallTask *setup;
    b32          setupdlg;   // the check, the plan, then the run
    i32          setupseen;  // its stage, as last drawn
    i64          setupran;   // its step and verify progress, as last drawn
    // Upgrade all: the games, by id, one task after another
    i64          upq[4096];
    i32          upqn;
    i32          upqmore;    // upgradable, but past upq: left for next time
    i32          upqi;       // the next to start
    b32          upqdlg;     // its confirmation
    b32          upqrun;     // running: each plan goes ahead unasked
    i32          upqdone;    // upgraded so far
    i32          upqskip;    //   and skipped, refused
    u8           upqwhy[256];// the first refusal: "title: reason"
    i32          upqwhylen;
    b32          xfersopen;  // the transfers panel, unfolded
    f32          xfersrows;  // its rows, last frame (folding ones in part)
    Leaving      leaving[8]; // finished lines on their way out
    i32          nleaving;
    i64          wasactive[32];  // items in the Active group last frame
    i32          nwasactive;
    Str          notice;     // the last action's outcome, in words
    i32          noticetone; // TONE_*
    u8           noticebuf[512];
    Map<Verified> *verified; // with the view: verify.log's latest
    Map<Member *> *qfiles;   // this frame's: queued files by filemark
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

// Whether queue jobs run or wait: progress ticks while they do.
static b32 transferring(Gui *g)
{
    return g->q && g->q->t.pending>0;
}

// Whether an installer runs, or is about to: magog waits on it.
static b32 installing(Gui *g)
{
    return g->setup && g->setup->stage==IN_RUN;
}

// Whether the queue holds unfinished work, running or not.
static b32 queuebusy(QueueTask *q)
{
    if (!q) {
        return 0;
    } else if (q->t.pending) {
        return 1;
    }
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        if (!it->gone && it->state!=I_DONE) {
            return 1;
        }
    }
    return 0;
}

// Whether a queue-wide pause would stop anything: unfinished work
// that isn't paused, failed or waiting on the user.
static b32 queuepausable(QueueTask *q)
{
    if (!q) {
        return 0;
    } else if (q->paused) {
        return 1;  // offers Resume
    }
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        switch (it->state) {
        case I_DONE: case I_PAUSED: case I_FAILED: case I_BLOCKED: continue;
        }
        if (!it->gone && !it->paused) {
            return 1;
        }
    }
    return 0;  // verifies don't pause
}

// Bytes the queue's items have yet to allocate in the folder: members
// still to fetch whose partial (created at full size) doesn't exist yet.
static i64 queueowed(QueueTask *q)
{
    i64 n = 0;
    for (iz i = 0; q && i < q->items.len; i++) {
        Item *it = q->items.data + i;
        if (it->gone || it->state==I_DONE) {
            continue;
        }
        for (iz k = 0; k < it->members.len; k++) {
            Member *m = it->members.data + k;
            // A running fetch may have made its partial already
            if (m->state==M_TODO && !m->job && !m->rec.part.ok && m->rec.bytes>0) {
                n += m->rec.bytes;
            }
        }
    }
    return n;
}

static i32 donecount(QueueTask *q)
{
    i32 n = 0;
    for (iz i = 0; i < q->items.len; i++) {
        n += !q->items[i].gone && q->items[i].state==I_DONE;
    }
    return n;
}

// An approximate size: 1.2 GB, 465.8 kB, 18 B.
static void printsize(Buf *b, i64 n)
{
    static char const units[][3] = {"B", "kB", "MB", "GB", "TB"};
    f64 v = (f64)n;
    f64 m = v<0 ? -v : v;  // scaled by magnitude, negative too
    i32 u = 0;
    for (; m>=1000 && u<4; u++) {
        v /= 1000;
        m /= 1000;
    }
    if (!u) {
        print(b, n);
    } else {
        printfloat(b, v, m<10 ? 2 : 1);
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

// Text cut to the space left on the line with an ellipsis, the whole of
// it in a tooltip when cut.
static void textfit(Str s)
{
    char  *beg = (char *)s.data;
    char  *end = beg + s.len;
    ImVec2 sz  = ImGui::CalcTextSize(beg, end);
    f32    w   = ImGui::GetContentRegionAvail().x;
    if (sz.x <= w) {
        text(s);
        return;
    }
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 q = ImVec2(p.x+w, p.y+sz.y);
    ImGui::Dummy(ImVec2(w, sz.y));
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), p, q, q.x, beg, end, &sz);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::BeginTooltip();
        text(s);
        ImGui::EndTooltip();
    }
}

static Str cstr(char *s)
{
    return {(u8 *)s, (iz)__builtin_strlen(s)};
}

// A NUL-terminated copy for ImGui's labels, in the frame arena.
// A null-terminated copy, for ImGui. s may sit in a scratch copy of the
// frame arena, where this copy lands on top of it: hence no zeroing, and
// a move.
static char *z(Gui *g, Str s)
{
    char *r = (char *)allocbytes(&g->frame, s.len+1);
    if (s.len) {
        __builtin_memmove(r, s.data, (uz)s.len);
    }
    r[s.len] = 0;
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


// gui.ini: the window's place, the view, the theme and the filter, as
// lines of "key value". ImGui itself never reads or writes a file.

static void loadini(Gui *g, Arena scratch)
{
    // A saved filter replaces the default whole: "filter on WORD...",
    // "filter off WORD...", then a "filter lang NAME" per language, none
    // meaning all of them
    SavedFilter sf = {};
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
        } else if (key == "filter") {
            sf.ok = 1;
            Cut f = cut(val, ' ');
            if (f.head=="on" || f.head=="off") {
                for (Cut w = cut(f.tail, ' '); w.head.len || w.ok; w = cut(w.tail, ' ')) {
                    if (f.head == "on") {
                        sf.on  = push(&scratch, sf.on, w.head);
                    } else {
                        sf.off = push(&scratch, sf.off, w.head);
                    }
                    if (!w.ok) break;
                }
            } else if (f.head=="lang" && f.tail.len) {
                sf.langs = push(&scratch, sf.langs, f.tail);
            }
        }
    }
    if (sf.ok) {
        g->filter = restorefilter(&g->perm, sf);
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
    for (i32 on = 1; on >= 0; on--) {
        print(&b, on ? Str("\nfilter on") : Str("\nfilter off"));
        for (i32 i = 0; i < countof(filterwords); i++) {
            if (*filterword(&g->filter, i) == on) {
                putbyte(&b, ' ');
                print(&b, filterwords[i].name);
            }
        }
    }
    putbyte(&b, '\n');
    for (iz i = 0; i < g->filter.langs.len; i++) {
        print(&b, "filter lang ");
        print(&b, g->filter.langs[i]);
        putbyte(&b, '\n');
    }
    savefile(g->app, scratch, g->inipath, finish(&b));
}

// The config's entry for the library folder shown, or null.
static LibConfig *shownlib(Gui *g)
{
    for (iz i = 0; g->root.len && i < g->config.libs.len; i++) {
        if (sameroot(g->config.libs[i].root, g->root)) {
            return g->config.libs.data + i;
        }
    }
    return 0;
}

// Remember the filter for the library folder shown, if changed or none
// was saved for it: in config.json as it is now, and only for a folder
// it lists (never one given with --root alone), while this Magog holds
// the data folder; else in memory, and again later.
static void keepfilter(Gui *g)
{
    LibConfig *l = shownlib(g);
    if (!l || (!g->filterkeep && l->filter.ok)) {
        return;
    }
    l->filter     = savefilter(&g->perm, &g->filter);
    g->filterkeep = 1;
    if (g->lock<0 || g->config.err.len) {
        return;
    }
    Arena      a  = g->frame;
    Config     c  = loadconfig(g->app, &a);
    LibConfig *on = 0;
    for (iz i = 0; i < c.libs.len; i++) {
        if (sameroot(c.libs[i].root, g->root)) on = c.libs.data + i;
    }
    if (c.err.len) {
        return;
    } else if (!on) {
        g->filterkeep = 0;  // nowhere to keep it
        return;
    }
    on->filter = l->filter;
    if (saveconfig(g->app, a, c)) {
        g->filterkeep = 0;
    }
}

// The filter saved for the library folder shown, if any, in place of
// the one in use. Whether there was one.
static b32 usefilter(Gui *g)
{
    LibConfig *l = shownlib(g);
    if (!l || !l->filter.ok) {
        return 0;
    }
    g->filter     = restorefilter(&g->perm, l->filter);
    g->filterkeep = 0;
    return 1;
}


// The engine's outcomes, on the UI thread

enum : i32 {
    SCAN_LATER = 1,  // the queue placed or removed files: debounced
    SCAN_NOW   = 2,  // a new library, root or alias
};

enum : i64 {
    SCAN_GAP    = 5000000,   // us: the least between SCAN_LATER scans
    INST_GAP    = 5000000,   // us: the least between installs read on focus
    SCAN_GAPMAX = 60000000,  // us: the most
    SCAN_RETRY  = 250000,    // us: while the disk pool is full
};

// Start the owed scan of the root for the newest library, once the disk
// pool has room; until then the request stays. A SCAN_LATER waits, while
// the queue still works, for a gap scaled to the last scan, so placing
// many items costs a few whole-folder scans, not one each. Once a newer
// scan is queued, one still running is for an older library, root or
// alias, and its outcome is dropped.
static void swapin(Gui *, Snapshot *, Snapshot *);
static void pumpscan(Gui *g)
{
    if (!g->rescan || (g->scanning && g->rescan==SCAN_LATER)) {
        return;
    }
    Snapshot *lib = g->nextlib ? g->nextlib : g->libsnap;
    if (!lib || !g->root.len || g->rooterr.len) {
        g->rescan = 0;
        if (g->nextlib) {
            swapin(g, g->nextlib, 0);  // nothing to scan: kept for when there is
            g->nextlib = 0;
        }
        return;
    }
    b32 busy = g->q && g->q->t.pending;
    if (g->rescan==SCAN_LATER && busy && g->sched.now<g->scanend+g->scangap) {
        return;
    }
    JobSpec j = {};
    j.kind = JOB_SCAN;
    j.ref  = lib;
    j.s[0] = g->root;
    Arena a = g->frame;  // enqueue copies it
    j.s[3] = rootaliases(&a, &g->config, g->root);
    j.n[3] = g->scangen + 1;
    if (enqueue(g->engine, &g->task.t, POOL_DISK, j)) {
        g->scangen++;
        g->scanning  = 1;
        g->rescan    = 0;
        g->scanbegan = g->sched.now;
    }
}

// A scan for the newest library, root or alias, as soon as it can start.
static void startscan(Gui *g)
{
    g->rescan = SCAN_NOW;
    pumpscan(g);
}

static void startbuild(Gui *g)
{
    JobSpec j = {};
    j.kind = JOB_LIBRARY;
    j.n[0] = CACHE_ONLY;  // never the network
    j.n[3] = ++g->buildgen;
    if (enqueue(g->engine, &g->task.t, POOL_AUX, j)) {
        g->building = 1;
    }
}

// Read the installed games again, unless a read is under way. Under
// --fixture, the fixture's stand-in (registry.json), never the registry.
static void startinstalls(Gui *g)
{
    if (!MAGOG_INSTALLS || g->instreading) {
        return;
    }
    JobSpec j = {};
    j.kind = JOB_INSTALLS;
    j.n[3] = g->instgen + 1;
    Arena a = g->frame;  // enqueue copies it
    j.s[0] = g->fixture ? concat(&a, g->app->datadir, "/registry.json") : Str{};
    if (enqueue(g->engine, &g->task.t, POOL_AUX, j)) {
        g->instgen++;
        g->instreading = 1;
        g->instat      = g->sched.now;
    }
}

static void startsyncgui(Gui *, b32);

// Bring the Gui's VerifyLog up to date: only what verify.log gained
// since, unless it was replaced. It gets a record for every file placed
// or verified. Returns 0 if there is no memory for it.
static b32 verupdate(Gui *g)
{
    if (!g->vermem) {
        g->vermem = os_reserve(g->os, reservesize((iz)1<<30));
        if (!g->vermem) return 0;
        g->verarena = newarena(g->vermem);
    }
    if (!readverified(g->app, &g->verarena, g->frame, &g->verlog)) {
        g->verarena = newarena(g->vermem);
        g->verlog   = {};
        readverified(g->app, &g->verarena, g->frame, &g->verlog);
    }
    return 1;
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
    if (!verupdate(g)) {
        return;
    }
    Arena  a  = newarena(g->viewmem);  // the last view's memory, again
    Marks *mk = alloc<Marks>(&a);
    mk->ignored  = ignoremarks(&g->config, &a);
    mk->verified = g->verlog.map;
    mk->inst     = g->instsnap ? &g->instsnap->inst : 0;
    if (g->q) {
        mk->owned   = queuemarks(g->q, &a);
        g->qchanges = g->q->changes;
    }
    g->verified = mk->verified;
    g->view     = computeview(&a, &g->libsnap->lib, &g->scansnap->scan, &g->filter, mk);
    g->hasview  = 1;
    g->viewtail = a;
    g->viewgen++;

    // A filter that now shows files no sync has named, as macOS turned
    // on after syncs for Windows, syncs for their names
    if (g->filtered && !syncing(g)) {
        g->filtered = 0;
        Library *lib = &g->libsnap->lib;
        for (iz i = 0; i < lib->files.len; i++) {
            LibFile *f = &lib->files[i];
            if (g->view.wanted[i] && !f->resolved && !f->gone) {
                startsyncgui(g, 0);
                break;
            }
        }
    }
}


// The download queue, on the UI thread

// The root's queue, once engine.lock is held and the root can be shown.
// It picks up where the last run left off.
static void startqueue(Gui *g)
{
    if (g->q || !g->engine || g->lock<0 || !g->root.len || g->rooterr.len ||
            g->config.err.len) {
        return;
    }
    App       *app = g->app;
    LibConfig *lc  = findlib(&g->perm, &g->config, g->root);
    Fs        *fs  = libfs(app, &g->perm, lc);
    fs->err     = 0;  // no console: refusals show as notes instead
    fs->faults  = loadfaults(app, &g->perm, fs->root);
    app->faults = fs->faults;
    if (!g->compacted && verupdate(g)) {
        g->compacted = 1;
        compactverified(app, &g->verlog);  // engine.lock held, nothing appended yet
    }
    QueueTask *q = newqueue(app, g->engine, fs, &g->perm);
    if (!q) {
        g->qerr = "Could not start the download queue.";
        return;
    }
    q->xferlimit = g->config.parallel ? g->config.parallel : 3;
    Str err = queueload(q);
    if (err.data) {
        g->qerr = keep(&g->perm, err);
        endqueue(q);
        return;
    }
    g->fs        = fs;
    g->q         = q;
    g->qerr      = {};
    g->qdone     = donecount(q);
    g->qremoved  = q->removed;
    g->xfersopen = queuebusy(q);
    g->viewdirty = 1;
    queuefeed(q);
}

// Let go of the queue, for another root: refused while it has work.
static b32 stopqueue(Gui *g)
{
    if (!g->q) {
        return 1;
    } else if (queuebusy(g->q)) {
        return 0;
    }
    endqueue(g->q);
    g->q          = 0;
    g->fs         = 0;
    g->verifywait = {};
    return 1;
}

// After changes were allowed or stopped: the queue's folder anew. Jobs
// running keep the one they started with.
static void refreshfs(Gui *g)
{
    if (!g->q) {
        startqueue(g);
        return;
    }
    LibConfig *lc = findlib(&g->perm, &g->config, g->root);
    Fs        *fs = libfs(g->app, &g->perm, lc);
    fs->sh     = g->fs->sh;  // what it created, and may remove
    fs->faults = g->fs->faults;
    fs->err    = 0;
    g->fs      = fs;
    g->q->fs   = fs;
}

// Start what may start, and notice what changed: after outcomes, and at
// the top of every frame.
static void pumpqueue(Gui *g)
{
    QueueTask *q = g->q;
    if (!q || g->quit) {
        return;
    }
    // The queue's own read-backs and checks claim freed BULK slots
    // first, so a backlog of verifies can't hold them up
    queuefeed(q);
    iz n = 0;
    for (; n < g->verifywait.len; n++) {
        PendingVerify *p = g->verifywait.data + n;
        if (!queueverify(q, p->path, p->md5, p->title)) {
            break;
        }
    }
    // The rest moves to the front of what remains, and cap with it, so
    // that push sees only the room actually left.
    g->verifywait.data += n;
    g->verifywait.len  -= n;
    g->verifywait.cap  -= n;
    if (looksdone(q) != g->adoptseen) {
        g->adoptseen = looksdone(q);
        scheddirty(&g->sched);  // a look ended: the adoption dialog shows it
    }
    if (q->changes != g->qchanges) {
        g->viewdirty = 1;
        g->qchanges  = q->changes;
        i32 done = donecount(q);
        if (done>g->qdone || q->removed!=g->qremoved) {
            // Placed files, or removed partials: the folder changed
            g->qremoved = q->removed;
            g->rescan   = g->rescan ? g->rescan : SCAN_LATER;
            Arena a = g->frame;
            g->freebytes = os_diskfree(g->os, a, g->root);
        }
        g->qdone = done;
        scheddirty(&g->sched);
    }
}

// A download's speed window, by job, found or taken (from done bytes).
static JobRate *jobrate(Gui *g, u64 job, i64 done)
{
    JobRate *spare = 0;
    for (i32 j = 0; j < countof(g->jobrates); j++) {
        JobRate *jr = g->jobrates + j;
        if (jr->job == job) {
            jr->seen = 1;
            return jr;
        }
        if (!jr->job && !spare) {
            spare = jr;
        }
    }
    if (spare) {
        *spare = {};
        spare->job  = job;
        spare->seen = 1;
        spare->done = done;
    }
    return spare;
}

static void resetrates(Gui *g)
{
    for (i32 j = 0; j < countof(g->jobrates); j++) {
        g->jobrates[j] = {};
    }
    g->totalrate = {};
    g->xferbytes = g->rate = 0;
}

// The progress tick: copy the workers' progress, and the speeds. The
// total counts bytes received rather than adding up the downloads'
// speeds, so it doesn't dip as one download ends and the next begins.
static void tickqueue(Gui *g, i64 now)
{
    QueueTask *q = g->q;
    queueshown(q);
    for (i32 j = 0; j < countof(g->jobrates); j++) {
        g->jobrates[j].seen = 0;
    }
    for (iz i = 0; i < q->items.len; i++) {
        Item *it = q->items.data + i;
        for (iz k = 0; k < it->members.len; k++) {
            Member  *m  = it->members.data + k;
            JobRate *jr = m->job && m->jobkind==JOB_FETCH ? jobrate(g, m->job, m->done) : 0;
            if (!jr) {
                m->rate = 0;
                continue;
            }
            if (m->done > jr->done) {
                g->xferbytes += m->done - jr->done;
            }
            jr->done = m->done;
            rateadd(&jr->r, now, m->done);
            m->rate = rateof(&jr->r);
        }
    }
    for (i32 j = 0; j < countof(g->jobrates); j++) {
        if (!g->jobrates[j].seen) g->jobrates[j].job = 0;
    }
    rateadd(&g->totalrate, now, g->xferbytes);
    g->rate = rateof(&g->totalrate);
}

// A new library (or null, to keep the one shown) and its scan go on
// screen together. Takes their references.
static void swapin(Gui *g, Snapshot *lib, Snapshot *scan)
{
    if (lib) {
        release(g->libsnap);
        g->libsnap = lib;
        g->anchor  = -1;  // a library index, meaningless in another
        iconsfor(&g->icons, g->app, g->frame, &lib->lib);
    }
    release(g->scansnap);
    g->scansnap  = scan;
    g->aliaswait = g->aliaswait && !scan;
    viewupdate(g);
}

static void guidone(Task *t, JobDone *d)
{
    Gui    *g = ((GuiTask *)t)->g;
    JobOut *o = &d->out;
    if (g->quit) {
        // The window is gone: let go of what the outcome carries
        if (d->kind==JOB_LIBRARY || d->kind==JOB_SCAN || d->kind==JOB_INSTALLS) {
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
            swapin(g, o->snap, 0);  // nothing to scan: kept for when there is
            break;
        }
        release(g->nextlib);
        g->nextlib = o->snap;  // swapped in with its scan
        startscan(g);
        break;
    case JOB_SCAN:
        if (o->n[3]!=g->scangen || g->rescan==SCAN_NOW) {
            release(o->snap);  // superseded, or about to be
            g->scanning = o->n[3]==g->scangen ? 0 : g->scanning;
            pumpscan(g);
            break;
        }
        g->scanning = 0;
        g->scanend  = g->sched.now;
        g->scangap  = 4*(g->scanend - g->scanbegan);
        g->scangap  = g->scangap<SCAN_GAP ? SCAN_GAP : g->scangap;
        g->scangap  = g->scangap>SCAN_GAPMAX ? SCAN_GAPMAX : g->scangap;
        if (o->snap) {
            swapin(g, g->nextlib, o->snap);
            g->nextlib = 0;
        }
        break;
    case JOB_INSTALLS:
        g->instreading = 0;
        if (o->n[3]!=g->instgen || !o->snap) {
            release(o->snap);
            break;
        } else {
            Snapshot *old = g->instsnap;
            g->instsnap = o->snap;
            viewupdate(g);  // before the old one goes: the view points in
            release(old);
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
// With names (or once the config says so), every file is named too.
// The filter a sync resolves files for: the view's.
static void guisyncfilter(Gui *g, Arena *a, Filter *f)
{
    *f = {};
    Str osnames[] = {"", "windows", "mac", "linux"};
    for (i32 os = OS_WINDOWS; os <= OS_LINUX; os++) {
        if (g->filter.os[os]) f->oses = push(a, f->oses, osnames[os]);
    }
    f->nooses   = !f->oses.len;  // none checked is none, not every one
    f->langs    = g->filter.langs;
    f->noextras = !g->filter.extras;
}

static void startsyncgui(Gui *g, b32 names)
{
    if (syncing(g) || g->trash || !g->signedin || g->lock<0) {
        return;
    }
    if (!g->syncmem) {
        g->syncmem = os_reserve(g->os, (iz)1<<30);
        if (!g->syncmem) return;
    }
    Arena *a = alloc<Arena>(&g->perm);
    *a = newarena(g->syncmem);
    Filter *f = &g->syncfilter;
    guisyncfilter(g, a, f);
    g->sync     = startsync(g->engine, a, g->app->err, f, 0, names || g->config.names);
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
static void notice(Gui *, Str, i32);
static void pumptrash(Gui *);
static void pumpinstall(Gui *);
static void uicheckroot(Gui *);

// Pump the engine: deliver whatever arrived.
static void gui_wake(Gui *g)
{
    g->wakes++;
    if (!g->engine) {
        return;
    }
    while (enginepump(g->engine, 0)) {}
    pumpqueue(g);
    pumpscan(g);
    pumptrash(g);
    pumpinstall(g);
    if (g->sync && g->sync->t.finished) {
        syncended(g);
        scheddirty(&g->sched);
    }
    os_lock(&g->picklock);
    b32 picked = g->picked;
    // Only when picked: wakes come without frames while minimized, and
    // nothing else resets the frame arena. It advances the arena, since
    // uipicked's helpers take scratch copies of it.
    Str path   = picked ? clone(&g->frame, Str{g->pickbuf, g->picklen}) : Str{};
    b32 failed = g->pickfailed;
    g->picked = 0;
    os_unlock(&g->picklock);
    if (picked) {
        g->picking = 0;
        if (failed) {
            notice(g, "The folder picker could not open." MAGOG_PICKER, TONE_BAD);
        } else {
            uipicked(g, path);
        }
        scheddirty(&g->sched);
    }
}

static void mailnotified(void *ctx)
{
    os_wake(((Gui *)ctx)->os);
}

// The folder picker's answer, on its own thread: kept for the UI thread.
static void gui_picked(Gui *g, Str path, b32 failed)
{
    os_lock(&g->picklock);
    iz n = path.len<(iz)sizeof(g->pickbuf) ? path.len : 0;
    copybytes(g->pickbuf, path.data, n);
    g->picklen    = n;
    g->picked     = 1;
    g->pickfailed = failed;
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

// Closing while downloads or an installer run asks first: downloads
// pause, and continue the next time magog starts; an installer goes on.
static void gui_close(Gui *g)
{
    if (transferring(g) || installing(g)) {
        g->quitdlg = 1;
        schedforce(&g->sched);
        return;
    }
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
    // Back from elsewhere, where games may have come and gone
    if (on && g->sched.now-g->instat>=INST_GAP) {
        startinstalls(g);
    }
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
    print(&b, "Magog");
    if (MAGOG_DEVGUARD) {
        print(&b, " \xe2\x80\x94 development build");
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

enum : i64 { ALIAS_RETRY = 2000000 };  // us

// After an alias change, the scan that shows it: started again while
// it couldn't be queued or failed, until one lands (swapin).
static void pumpalias(Gui *g)
{
    if (!g->aliaswait) {
        return;
    } else if (!g->root.len || g->rooterr.len) {
        g->aliaswait = 0;  // nothing to scan, and nothing to queue into
    } else if (!g->scanning && g->sched.now-g->aliasretry>=ALIAS_RETRY) {
        g->aliasretry = g->sched.now;
        startscan(g);
    }
}

// Work on timers, at the top of every frame, and also while minimized,
// when no frame runs (gui_timer).
static void guitimers(Gui *g)
{
    Sched *s = &g->sched;
    pumpqueue(g);
    pumpscan(g);
    pumptrash(g);
    pumpinstall(g);
    pumpalias(g);
    if (g->lock<0 && s->now>=g->lockretry) {
        g->lock      = enginelock(g->app, g->frame);
        g->lockretry = s->now + LOCK_RETRY;
        if (g->lock >= 0) {
            // The Magog that held it may have changed config.json
            g->config    = loadconfig(g->app, &g->perm);
            g->viewdirty = 1;
        }
        startqueue(g);
    }
    if (g->watching && s->now>=g->watchuntil) {
        g->watching = 0;
        os_guiclipwatch(g->os, 0);
        g->signerr = "Stopped watching the clipboard after 10 minutes.";
    }
}

// What those timers wait for, asked after every frame and timed run.
static void guideadlines(Gui *g)
{
    Sched *s = &g->sched;
    if (i64 at = g->q && !g->quit ? queuewake(g->q, 1) : 0) {
        i64 ms = at - os_time(g->os);
        schedat(s, s->now + (ms>0 ? ms : 0)*1000, DUE_APP);  // held: may start
    }
    if (i64 at = g->q && !g->quit ? queuesaveat(g->q) : 0) {
        i64 ms = at - os_time(g->os);
        schedat(s, s->now + (ms>0 ? ms : 0)*1000, DUE_APP);  // queue.json
    }
    if (g->lock < 0) {
        schedat(s, g->lockretry, DUE_APP);
    }
    if (g->aliaswait && !g->scanning) {
        schedat(s, g->aliasretry + ALIAS_RETRY, DUE_APP);
    }
    if (g->rescan == SCAN_NOW) {
        schedat(s, s->now + SCAN_RETRY, DUE_APP);  // the disk pool was full
    } else if (g->rescan==SCAN_LATER && !g->scanning) {
        schedat(s, g->scanend + g->scangap, DUE_APP);
    }
    if (g->watching) {
        schedat(s, g->watchuntil, DUE_APP);
    }
}

// Minimized, a timer came due: its work runs, with nothing drawn.
static void gui_timer(Gui *g)
{
    g->frame.beg = g->framebase;  // never inside a frame
    guitimers(g);
    guideadlines(g);
}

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

    // The progress tick: what a sync or a download shows changes only here
    guitimers(g);
    i64 period = g->focused ? TICK_FOCUSED : TICK_UNFOCUSED;
    b32 ticked = syncing(g) || transferring(g) || installing(g);
    if (ticked && s->now-g->lasttick>=period) {
        if (syncing(g)) {
            g->shown.on    = 1;
            g->shown.stage = g->sync->stage;
            g->shown.done  = g->sync->nresolved + g->sync->nnamed;
            g->shown.total = g->sync->nwanted + g->sync->nnames;
        }
        if (transferring(g)) {
            tickqueue(g, s->now);
        }
        g->lasttick = s->now;
    }
    if (!transferring(g) && g->totalrate.len) {
        resetrates(g);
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
    busy |= g->nleaving ? (u32)BUSY_APP : 0;
    uideadlines(g, s);
    if (syncing(g) || transferring(g) || installing(g)) {
        schedat(s, g->lasttick + period, DUE_STREAM);
    }
    guideadlines(g);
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
    if (g->cliplater) {
        g->cliplater = 0;
        gui_clip(g);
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
        if (schedtimer(s)) {
            gui_timer(g);
        }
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
// --scale N, --root DIR (this run's folder; as in the CLI, what is
// allowed or ignored there is still saved), --fixture and --metrics.
// Returns the exit status.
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
    usefilter(g);  // else gui.ini's, the last one used
    if (g->root.len) {
        uicheckroot(g);
    }

    i32 counts[POOL_COUNT] = {};
    counts[POOL_NET]  = 8;
    counts[POOL_DISK] = 1;
    counts[POOL_AUX]  = 1;
    counts[POOL_XFER] = XFER_MAX;
    counts[POOL_BULK] = 1;
    counts[POOL_PROC] = 1;
    g->engine = newengine(app, counts, 1);
    if (!g->engine || !addtask(g->engine, &g->task.t, guidone)) {
        print(app->err, "magog: could not start the engine\n");
        return 1;
    }
    mailnotify(g->engine->mail, mailnotified, g);
    g->actmem = os_reserve(g->os, reservesize((iz)1<<30));  // 64 MiB on i686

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
    Str title = MAGOG_DEVGUARD ? Str("Magog \xe2\x80\x94 development build") : Str("Magog");
    if (!os_guiopen(g->os, g, title, g->cls)) {
        print(app->err, "magog: could not open a window\n");
        return 1;
    }
    g->sched.pace = os_guirefresh(g->os);
    settitle(g);
    startbuild(g);
    startinstalls(g);
    startqueue(g);
    // Records posted before the window could be woken are waiting, and
    // the mailbox notifies only when it goes from empty to non-empty.
    os_wake(g->os);

    gui_run(g);

    g->geom = os_guiwhere(g->os).ok ? os_guiwhere(g->os) : g->geom;
    saveini(g, g->frame);
    keepfilter(g);
    g->quit = 1;   // from here outcomes only release what they carry
    if (g->q) {
        g->q->quitting = 1;  // downloads stop, kept for the next run
    }
    os_guiclose(g->os);
    enginequit(g->engine);  // its last outcomes release snapshots
    if (g->q) {
        endqueue(g->q);
    }
    release(g->nextlib);
    release(g->instsnap);
    release(g->scansnap);
    release(g->libsnap);
    release(g->confirmlib);
    release(g->adoptlib);
    if (g->lock >= 0) {
        os_fclose(g->os, g->lock);
    }
    return 0;
}
