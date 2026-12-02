// GUI platform for macOS and Linux: SDL3 and OpenGL 3
// Included by main_posix.cpp after the core when MAGOG_GUI is set, so
// it implements the GUI's os_* functions directly. Trimmed from
// prospero's src/gui_sdl.cpp.
//
// Wakes from other threads are coalesced with an atomic flag: a producer
// pushes a wake event only when the flag was clear, and the loop clears
// it before draining, so every record posted after a drain began gets a
// wake of its own.
//
// macOS resizes a window in a modal loop that SDL_WaitEvent does not
// return from. SDL reports it through an event watch with expose events
// (data1 1) at 60 Hz, and the watch draws frames from there, so the
// window follows the drag. GL functions are looked up through SDL rather
// than linked, so that one Linux binary still starts without display
// libraries.
//
// SIGINT and SIGTERM (Ctrl+C in a terminal, a logout) ask to close the
// window, as quitting from the Dock does. guiposix blocks them before
// any thread starts, and one thread takes them with sigwait and pushes a
// quit event, which wakes the loop. Once the window is gone, or at the
// third, a signal does what it would have done unhandled. Threads push
// events only under the window's lock, while it is open, so none races
// SDL_Quit. Programs started from here get no blocked signals: they go
// through launch(), never SDL's own spawning.
//
// The window opens where it was last, its client area's place and size
// fitted to the displays as they are (place.cpp), the title bar counted
// above it where SDL knows its height; under Wayland, where a window
// never knows its place, only its size. On macOS a window can fill its
// display without being zoomed (Fill, tiling), which counts as
// maximized.
//
// One window per data folder: the first takes a lock file named after
// the window class, in the user's runtime folder (if that is private),
// and listens on a Unix socket beside it. A second launch, finding the lock taken, connects,
// which raises the first window, and exits. (Wayland lets a window take
// the focus only with a token SDL can't be given, so there it may only
// ask for attention.)
//
// The clipboard, watched while signing in: macOS has no notice of its
// changes, so the pasteboard's change count is polled (os_clipseq), four
// times a second while watching; Linux counts SDL's clipboard updates,
// which Wayland sends as the window takes the focus.
//
// This is free and unencumbered software released into the public domain.

#include <sys/socket.h>
#include <sys/un.h>
#ifdef __linux__
#  include <locale.h>  // setlocale, for X11's titles
#endif

#ifdef __APPLE__
extern "C" void *NSAppearanceNameAqua;      // NSString *
extern "C" void *NSAppearanceNameDarkAqua;

// No window restoration, which the window's own saved place makes moot:
// after a crash AppKit would otherwise hold the launch at a modal "reopen
// its windows?" alert, before any window shows. Registered defaults, so
// the user's own settings are untouched. Before SDL_Init, which finishes
// the launch.
static void nopersist()
{
    void *pool   = objc_autoreleasePoolPush();
    void *num    = objc_getClass("NSNumber");
    void *yes    = objcsend(num, "numberWithBool:", (signed char)1);
    void *no     = objcsend(num, "numberWithBool:", (signed char)0);
    void *keys[] = {nsstring("ApplePersistenceIgnoreState"),
                    nsstring("NSQuitAlwaysKeepsWindows")};
    void *vals[] = {yes, no};
    void *arr    = objc_getClass("NSArray");
    void *ka     = objcsend(arr, "arrayWithObjects:count:", (void **)keys, (uz)2);
    void *va     = objcsend(arr, "arrayWithObjects:count:", (void **)vals, (uz)2);
    void *dict   = objcsend(objc_getClass("NSDictionary"),
                            "dictionaryWithObjects:forKeys:", va, ka);
    void *defs   = objcsend(objc_getClass("NSUserDefaults"), "standardUserDefaults");
    if (yes && no && keys[0] && keys[1] && dict && defs) {
        objcsend<void>(defs, "registerDefaults:", dict);
    }
    objc_autoreleasePoolPop(pool);
}
#endif

using GlViewport   = void (*)(i32, i32, i32, i32);
using GlClearColor = void (*)(f32, f32, f32, f32);
using GlClear      = void (*)(u32);

enum : i32 {
    FILL_SLACK = 16,  // points between a filling window's edge and its display's
    CLIP_POLL  = 250000,  // µs between looks at the pasteboard (macOS)
};

enum : u32 {
    EV_WAKE,   // os_wake
    EV_RAISE,  // another launch asked for the window
    EV_COUNT,
};

struct GuiSdl {
    Gui          *gui;
    SDL_Window   *window;
    SDL_GLContext gl;
    b32           gles;        // gl is OpenGL ES 3.0, not 3.2 core
    f32           repdelay;    // the OS's key repeat (keyrepeat): seconds
    f32           repgap;      // to the first repeat, and between repeats
    i32           repsc;       // Linux: the key last pressed, by scancode,
    i32           repn;        // its repeats so far, and its latest
    u64           replast;     // event's timestamp (ns)
    u32           events;      // the first of EV_COUNT registered events
    i32           wakeflag;    // atomic: a wake event is queued
    b32           inwatch;     // drawing from the event watch
    i32           framedark;   // the frame's theme: -1 unset, 0 light, 1 dark
    WinBox        normal;      // the window when last neither maximized,
                               // minimized nor full screen
    b32           max;         // maximized when last not full screen
    b32           clipwatch;   // os_guiclipwatch
    u32           clipseq;     // Linux: clipboard updates seen
    Lock          lock;        // guards closed, and pushing events from
    b32           closed;      //   other threads: none after os_guiclose
    GlViewport    glviewport;
    GlClearColor  glclearcolor;
    GlClear       glclear;
};

// The listening socket of the first window for this data folder, and
// its address (os_guiother), before the window, and so before GuiSdl,
// exists.
static i32                othersock = -1;
static struct sockaddr_un otheraddr;

static GuiSdl *guisdl(Os *os)
{
    return (GuiSdl *)__atomic_load_n(&os->gui, __ATOMIC_ACQUIRE);
}

// Push an event of type from another thread, unless the window closed.
static b32 pushevent(GuiSdl *p, u32 type)
{
    os_lock(&p->lock);
    b32 open = !p->closed;
    if (open) {
        SDL_Event e = {};
        e.type = type;
        SDL_PushEvent(&e);
    }
    os_unlock(&p->lock);
    return open;
}

static void os_wake(Os *os)
{
    GuiSdl *p = guisdl(os);
    if (p && !__atomic_exchange_n(&p->wakeflag, 1, __ATOMIC_ACQ_REL)) {
        pushevent(p, p->events + EV_WAKE);
    }
}

static void sigthread(void *arg)
{
    GuiSdl  *p = (GuiSdl *)arg;
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGTERM);
    for (i32 n = 1;; n++) {
        int sig = 0;
        if (!sigwait(&set, &sig) && (n>=3 || !pushevent(p, SDL_EVENT_QUIT))) {
            signal(sig, SIG_DFL);
            sigset_t one;
            sigemptyset(&one);
            sigaddset(&one, sig);
            pthread_sigmask(SIG_UNBLOCK, &one, 0);
            raise(sig);
        }
    }
}

// Each connection to the socket is another launch, which wants the
// window raised.
static void otherthread(void *arg)
{
    GuiSdl *p = (GuiSdl *)arg;
    for (;;) {
        #ifdef __linux__
        i32 c = accept4(othersock, 0, 0, SOCK_CLOEXEC);
        #else
        i32 c = accept(othersock, 0, 0);  // closed at once, no exec between
        #endif
        if (c < 0) {
            if (errno==EINTR || errno==ECONNABORTED) continue;
            return;
        }
        close(c);
        if (!pushevent(p, p->events + EV_RAISE)) {
            return;
        }
    }
}

// Whether the system prefers dark. Linux without a desktop portal says
// nothing, which is taken as light, the usual default.
static b32 sysdark()
{
    return SDL_GetSystemTheme() == SDL_SYSTEM_THEME_DARK;
}

static f32 contentscale(SDL_Window *w)
{
    f32 s = SDL_GetDisplayContentScale(SDL_GetDisplayForWindow(w));
    return s>0 ? s : 1;
}

// A wake or a clipboard change that arrives inside a frame (a frame's
// own SDL call may pump events) waits for the frame's end.
static void takewake(GuiSdl *p)
{
    if (__atomic_exchange_n(&p->wakeflag, 0, __ATOMIC_ACQ_REL)) {
        Gui *g = p->gui;
        if (g->sched.inframe) {
            g->wakelater = 1;
            scheddirty(&g->sched);
        } else {
            gui_wake(g);
        }
    }
}

static void takeclip(GuiSdl *p)
{
    Gui *g = p->gui;
    if (g->sched.inframe) {
        g->cliplater = 1;
        scheddirty(&g->sched);
    } else {
        gui_clip(g);
    }
}

// Runs on whatever thread pushed an event: only exposes, which SDL
// sends from the main thread, are handled here.
static bool SDLCALL sdlwatch(void *ud, SDL_Event *e)
{
    GuiSdl *p = (GuiSdl *)ud;
    if (e->type==SDL_EVENT_WINDOW_EXPOSED && e->window.data1==1 && !p->inwatch) {
        Gui *g = p->gui;
        p->inwatch = 1;
        takewake(p);
        g->sched.now = os_ticks(g->os);
        gui_force(g);
        gui_frame(g);
        p->inwatch = 0;
    }
    return 1;
}

// Whether windows are Wayland's, whose compositor places them, so that
// a window knows neither where it is nor how to move.
static b32 wayland()
{
    char const *d = SDL_GetCurrentVideoDriver();
    return d && !__builtin_strcmp(d, "wayland");
}

static i32 os_guidisplays(Os *, WinBox *out, i32 max)
{
    i32            n       = 0;
    i32            count   = 0;
    SDL_DisplayID  primary = SDL_GetPrimaryDisplay();
    SDL_DisplayID *ids     = SDL_GetDisplays(&count);
    for (i32 pass = 0; pass < 2; pass++) {
        for (i32 i = 0; ids && i<count && n<max; i++) {
            SDL_Rect r = {};
            if ((ids[i]==primary) == (pass==0) && SDL_GetDisplayUsableBounds(ids[i], &r)) {
                out[n++] = {r.x, r.y, r.w, r.h};
            }
        }
    }
    SDL_free(ids);
    return n;
}

// A geometry fitted to the displays as they are now (place.cpp), the
// title bar above the client area title high. Under Wayland only the
// size counts, fitted to the primary display.
static WinGeom fitgeom(Os *os, WinGeom geom, i32 title)
{
    WinBox disp[16];
    i32    n     = os_guidisplays(os, disp, countof(disp));
    WinBox frame = geom.box;
    frame.y -= title;
    frame.h += title;
    if (wayland() && n) {
        frame.x = disp[0].x;
        frame.y = disp[0].y;
        n = 1;
    }
    frame    = placewindow(frame, disp, n);
    geom.box = {frame.x, frame.y + title, frame.w, frame.h - title};
    return geom;
}

// The title bar's height, from the window's borders where SDL knows
// them (macOS; an X11 window manager's only once the window shows),
// else none, the client area's top standing for it.
static i32 titleheight(SDL_Window *w)
{
    i32 top = 0;
    return SDL_GetWindowBordersSize(w, &top, 0, 0, 0) && top>0 ? top : 0;
}

// Whether a client box, the title bar title high above it (roughly, if
// not yet known), fills one of the displays, near enough each edge: as
// macOS's Fill (tiling, or a title bar's double-click) leaves a window,
// never flagged maximized, and as zooming does. Never under Wayland,
// where boxes have no place.
static b32 filling(Os *os, WinBox box, i32 title)
{
    WinBox disp[16];
    i32    n = wayland() ? 0 : os_guidisplays(os, disp, countof(disp));
    title = title>0 ? title : PLACE_TITLE;
    box.y -= title;
    box.h += title;
    for (i32 i = 0; i < n; i++) {
        WinBox d       = disp[i];
        i32    edges[] = {box.x - d.x, box.y - d.y, d.x+d.w - (box.x+box.w),
                          d.y+d.h - (box.y+box.h)};
        b32    near    = 1;
        for (i32 e = 0; e < countof(edges); e++) {
            near &= edges[e]>=-FILL_SLACK && edges[e]<=FILL_SLACK;
        }
        if (near) {
            return 1;
        }
    }
    return 0;
}

// Put the window at a geometry, fitted to the displays. Maximizing on
// macOS toggles (NSWindow zoom:), and a box that fills its display
// already counts as zoomed, so it would go smaller instead: such a box,
// to be maximized, first shrinks by a quarter about its center.
static void sdlplace(Os *os, GuiSdl *p, WinGeom geom)
{
    i32 title = titleheight(p->window);
    geom = fitgeom(os, geom, title);
    if (geom.max && filling(os, geom.box, title)) {
        geom.box.x += geom.box.w/8;
        geom.box.y += geom.box.h/8;
        geom.box.w -= geom.box.w/4;
        geom.box.h -= geom.box.h/4;
    }
    p->normal = geom.box;
    SDL_SetWindowSize(p->window, geom.box.w, geom.box.h);
    if (!wayland()) {
        SDL_SetWindowPosition(p->window, geom.box.x, geom.box.y);
    }
}

// Where the window is: its normal box, kept while it is maximized,
// minimized or full screen, and whether it is maximized. Filling its
// display unflagged counts as maximized, the normal box the one before.
static WinGeom sdlwhere(Os *os, GuiSdl *p)
{
    SDL_WindowFlags f = SDL_GetWindowFlags(p->window);
    if (!(f & (SDL_WINDOW_MINIMIZED|SDL_WINDOW_HIDDEN|SDL_WINDOW_FULLSCREEN))) {
        WinBox b = {};
        SDL_GetWindowPosition(p->window, &b.x, &b.y);
        SDL_GetWindowSize(p->window, &b.w, &b.h);
        p->max = (f & SDL_WINDOW_MAXIMIZED) || filling(os, b, titleheight(p->window));
        if (!p->max) {
            p->normal = b;
        }
    }
    WinGeom r = {};
    r.box = p->normal;
    r.max = p->max;
    r.ok  = 1;
    return r;
}

static WinGeom os_guiwhere(Os *os)
{
    GuiSdl *p = guisdl(os);
    return p && p->window ? sdlwhere(os, p) : WinGeom{};
}

static void os_guiplace(Os *os, WinGeom geom)
{
    GuiSdl *p = guisdl(os);
    if (!p || !p->window || !geom.ok) {
        return;
    }
    if (SDL_GetWindowFlags(p->window) & SDL_WINDOW_MAXIMIZED) {
        SDL_RestoreWindow(p->window);
    }
    sdlplace(os, p, geom);
    if (geom.max) {
        SDL_MaximizeWindow(p->window);
    }
}

// The runtime folder for the instance lock and socket: private to the
// user on both (XDG_RUNTIME_DIR, or macOS's per-user TMPDIR).
static Str otherdir(Os *os, Arena *a)
{
    #ifdef __linux__
    char *r = getenv("XDG_RUNTIME_DIR");
    if (r && r[0]=='/') {
        return stripslashes(clone(a, fromcstr(r)));
    }
    #endif
    return os_tempdir(os, a);
}

// A Unix stream socket, close-on-exec.
static i32 unixsocket()
{
    #ifdef __linux__
    return socket(AF_UNIX, SOCK_STREAM|SOCK_CLOEXEC, 0);
    #else
    i32 s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s >= 0) {
        fcntl(s, F_SETFD, FD_CLOEXEC);
    }
    return s;
    #endif
}

static b32 os_guiother(Os *os, Arena scratch, Str cls)
{
    Str         dir = otherdir(os, &scratch);
    struct stat st;
    if (stat(cstr(&scratch, dir), &st) || !S_ISDIR(st.st_mode) ||
            (st.st_mode & 077) || st.st_uid!=getuid()) {
        return 0;  // shared, as /tmp is: no lock another user could hold
    }
    Str lck = concat(&scratch, concat(&scratch, dir, "/"), concat(&scratch, cls, ".lock"));
    Str skt = concat(&scratch, takehead(lck, lck.len-5), ".sock");
    struct sockaddr_un sa = {};
    if (skt.len >= (iz)sizeof(sa.sun_path)) {
        return 0;  // no way to find another: open a window of its own
    }
    sa.sun_family = AF_UNIX;
    copybytes(sa.sun_path, skt.data, skt.len);

    i32 lock = open(cstr(&scratch, lck), O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC, 0600);
    if (lock < 0) {
        return 0;
    }
    if (!flock(lock, LOCK_EX|LOCK_NB)) {
        // The first: the lock is held until exit, the socket left for
        // the next to find
        unlink(sa.sun_path);
        i32 s = unixsocket();
        if (s >= 0) {
            if (!bind(s, (struct sockaddr *)&sa, sizeof(sa)) && !listen(s, 4)) {
                othersock = s;
                otheraddr = sa;
            } else {
                close(s);
            }
        }
        return 0;
    }
    close(lock);

    // Another holds it, and listens once it has bound the socket
    for (i32 i = 0; i < 20; i++) {
        i32 s = unixsocket();
        if (s < 0) {
            return 0;
        }
        b32 ok = !connect(s, (struct sockaddr *)&sa, sizeof(sa));
        close(s);
        if (ok) {
            return 1;
        }
        os_sleep(os, 100);
    }
    return 0;
}

#ifdef __clang__
#  pragma clang diagnostic push
#  pragma clang diagnostic ignored "-Wc23-extensions"
#endif
static u8 const iconpng[] = {
    #embed "../assets/magog.png"
};
#ifdef __clang__
#  pragma clang diagnostic pop
#endif

// SDL's last error, kept: the next call may replace it.
static Str sdlerror(Arena *a)
{
    return clone(a, fromcstr(SDL_GetError()));
}

// Why the window could not open, as SDL says, before the caller's
// "could not open a window": which step failed, and its reason.
static b32 sdlfailed(Os *os, Arena t, Str what, Str why = {})
{
    why   = why.len ? why : sdlerror(&t);
    Str s = concat(&t, "magog: ", what);
    if (why.len) {
        s = concat(&t, concat(&t, s, ": "), why);
    }
    os_print(os, 2, concat(&t, s, "\n"));
    return 0;
}

// The context a window is made for: OpenGL 3.2 core, which every GPU of
// the last fifteen years has, or OpenGL ES 3.0, which some virtual GPUs
// give alone (UTM's accelerated one: desktop OpenGL only to 2.1).
static void glattrs(b32 es)
{
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, es ? 0 : SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                        es ? SDL_GL_CONTEXT_PROFILE_ES : SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, es ? 0 : 2);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
}

static void keyrepeat(GuiSdl *, SDL_KeyboardEvent *);

// The window, its GL context, and ImGui's backends for them.
static b32 sdlwindow(Os *os, Gui *g, GuiSdl *p, Arena t, Str title)
{
    SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
                            SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN;
    // Where it was last, if anywhere, fitted to the displays once it
    // exists and its borders are known, before it shows. Else its first
    // size, at the primary display's scale: X11's windows are in pixels,
    // whose scale is the desktop's, while macOS's points and Wayland's
    // logical units are at scale 1 already.
    WinGeom geom = g->geom;
    if (!geom.ok) {
        WinBox d = {};
        os_guidisplays(os, &d, 1);
        if (wayland()) {
            // Usable bounds are the whole display there: leave room for
            // the shell's panels, as the other systems' bounds do
            d.w -= d.w/16;
            d.h -= d.h/16;
        }
        geom = firstgeom(d, SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay()));
    }
    flags |= geom.max ? SDL_WINDOW_MAXIMIZED : 0;
    char *ctitle = cstr(&t, title);
    glattrs(0);
    p->gles   = 0;
    p->window = SDL_CreateWindow(ctitle, geom.box.w, geom.box.h, flags);
    if (!p->window) {
        return sdlfailed(os, t, "no OpenGL window");
    }
    p->gl = SDL_GL_CreateContext(p->window);
    if (!p->gl) {
        Str core = sdlerror(&t);
        SDL_DestroyWindow(p->window);
        p->window = 0;
        #ifndef __APPLE__
        // Made again for ES: the window's framebuffer is chosen for the
        // kind of context it will have
        glattrs(1);
        p->window = SDL_CreateWindow(ctitle, geom.box.w, geom.box.h, flags);
        p->gl     = p->window ? SDL_GL_CreateContext(p->window) : 0;
        if (p->gl) {
            p->gles = 1;
        } else {
            Str es = sdlerror(&t);
            if (p->window) {
                SDL_DestroyWindow(p->window);
                p->window = 0;
            }
            sdlfailed(os, t, "no OpenGL 3.2 core context", core);
            return sdlfailed(os, t, "nor OpenGL ES 3.0", es);
        }
        #else
        return sdlfailed(os, t, "no OpenGL 3.2 core context", core);
        #endif
    }
    #ifndef __APPLE__
    // On macOS the window's icon would replace the Dock's, which is the
    // bundle's (assets/magog.icns)
    Image im = decodepng(&t, {(u8 *)iconpng, countof(iconpng)});
    SDL_Surface *icon = im.rgba ? SDL_CreateSurfaceFrom(im.width, im.height,
                                                        SDL_PIXELFORMAT_RGBA32,
                                                        im.rgba, 4*im.width) : 0;
    if (icon) {
        SDL_SetWindowIcon(p->window, icon);
        SDL_DestroySurface(icon);
    }
    #endif
    if (g->geom.ok) {
        sdlplace(os, p, geom);
    } else {
        // The system's place, the normal box should it be maximized
        // before it ever moves
        WinBox *b = &p->normal;
        SDL_GetWindowPosition(p->window, &b->x, &b->y);
        SDL_GetWindowSize(p->window, &b->w, &b->h);
    }
    p->max = geom.max;
    SDL_GL_MakeCurrent(p->window, p->gl);
    // The scheduler paces frames to the display. SDL's own vsync on macOS
    // waits in each swap for a display link tick, which never comes while
    // the display is off (a locked screen): the GUI would hang there.
    SDL_GL_SetSwapInterval(0);
    p->glviewport   = (GlViewport)SDL_GL_GetProcAddress("glViewport");
    p->glclearcolor = (GlClearColor)SDL_GL_GetProcAddress("glClearColor");
    p->glclear      = (GlClear)SDL_GL_GetProcAddress("glClear");
    if (!p->glviewport || !p->glclearcolor || !p->glclear) {
        SDL_ClearError();
        sdlfailed(os, t, "OpenGL lacks glViewport, glClearColor or glClear");
        SDL_GL_DestroyContext(p->gl);
        SDL_DestroyWindow(p->window);
        p->window = 0;
        return 0;
    }

    ImGui_ImplSDL3_InitForOpenGL(p->window, p->gl);
    ImGui_ImplOpenGL3_Init(p->gles ? "#version 300 es" : "#version 150");
    gui_scale(g, contentscale(p->window));

    __atomic_store_n(&os->gui, (void *)p, __ATOMIC_RELEASE);  // wakes may come
    gui_systheme(g, sysdark());  // the frame takes it before it shows
    SDL_AddEventWatch(sdlwatch, p);
    SDL_ShowWindow(p->window);
    return 1;
}

static b32 os_guiopen(Os *os, Gui *g, Str title, Str)
{
    GuiSdl *p = alloc<GuiSdl>(&g->perm);
    p->gui       = g;
    p->framedark = -1;
    os_lockinit(&p->lock);
    keyrepeat(p, 0);
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");  // sigthread's job
    // A click that activates the window also reaches what it lands on,
    // as on Windows, rather than being swallowed by the activation.
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    // Closing asks the core, which may decline (transfers running): no
    // quit of SDL's own as the window closes
    SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
    // The display may sleep and the screen saver start: SDL otherwise
    // holds them off for as long as it runs, as a game would want
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
    // A trackpad's flick goes on scrolling after the fingers lift, as
    // elsewhere on macOS
    SDL_SetHint(SDL_HINT_MAC_SCROLL_MOMENTUM, "1");
    // The Wayland app ID and X11 class, as magog.desktop names them
    SDL_SetAppMetadata("Magog", MAGOG_VERSION, "magog");
    #ifdef __APPLE__
    nopersist();
    #endif
    Arena t = g->frame;
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        return sdlfailed(os, t, "no display (Wayland or X11)");
    }
    p->events = SDL_RegisterEvents(EV_COUNT);
    if (!sdlwindow(os, g, p, t, title)) {
        return 0;
    }
    os_thread(os, sigthread, p);
    if (othersock >= 0) {
        os_thread(os, otherthread, p);
    }
    return 1;
}

static i32 inputkind(SDL_Event *e)
{
    switch (e->type) {
    case SDL_EVENT_MOUSE_MOTION:      return INPUT_MOVE;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:   return INPUT_BUTTON;
    case SDL_EVENT_MOUSE_WHEEL:       return INPUT_WHEEL;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:            return INPUT_KEY;
    case SDL_EVENT_TEXT_INPUT:
    case SDL_EVENT_TEXT_EDITING:      return INPUT_TEXT;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WINDOW_MOUSE_ENTER:
    case SDL_EVENT_WINDOW_MOUSE_LEAVE: return INPUT_FOCUS;
    }
    return INPUT_OTHER;
}

// The OS's key repeat, which ImGui's own repeat follows (os_guikeyrepeat).
// macOS says what System Settings has, asked again at each press so a
// change counts at once. Linux, through SDL, has no way to ask (Wayland
// sends it to SDL alone, X11 would need Xlib), so it is learned from the
// repeats SDL delivers, by their timestamps: the first after a press is
// the delay, each one after it the interval. Until a key has repeated it
// is GNOME's default.
static void keyrepeat(GuiSdl *p, SDL_KeyboardEvent *k)
{
    if (!k) {
        p->repdelay = 0.5f;
        p->repgap   = 0.03f;
    }
    #ifdef __APPLE__
    if (!k || !k->repeat) {
        void *ev = objc_getClass("NSEvent");
        f64   d  = objcsend<f64>(ev, "keyRepeatDelay");
        f64   r  = objcsend<f64>(ev, "keyRepeatInterval");
        p->repdelay = d>0 ? (f32)d : p->repdelay;
        p->repgap   = r>0 ? (f32)r : p->repgap;
    }
    #else
    if (!k) {
        return;
    }
    if (!k->repeat || (i32)k->scancode!=p->repsc) {
        p->repsc   = (i32)k->scancode;
        p->replast = k->timestamp;
        p->repn    = 0;
        return;
    }
    f32 dt = (f32)(i64)(k->timestamp - p->replast) / 1e9f;
    p->replast = k->timestamp;
    if (!p->repn++) {
        p->repdelay = dt>=0.05f && dt<=5 ? dt : p->repdelay;
    } else {
        p->repgap   = dt>=0.005f && dt<=2 ? dt : p->repgap;
    }
    #endif
}

static void os_guikeyrepeat(Os *os, f32 *delay, f32 *interval)
{
    GuiSdl *p = guisdl(os);
    *delay    = p->repdelay;
    *interval = p->repgap;
}

static void dispatch(Os *os, GuiSdl *p, SDL_Event *e)
{
    Gui *g = p->gui;
    if (e->type == p->events+EV_WAKE) {
        takewake(p);
        return;
    } else if (e->type == p->events+EV_RAISE) {
        gui_raise(g);
        return;
    }
    switch (e->type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        gui_close(g);
        return;
    case SDL_EVENT_SYSTEM_THEME_CHANGED:
        gui_systheme(g, sysdark());
        return;
    case SDL_EVENT_CLIPBOARD_UPDATE:
        p->clipseq++;
        #ifndef __APPLE__
        if (p->clipwatch) {
            takeclip(p);
        }
        #endif
        return;
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_EXPOSED:
    case SDL_EVENT_WINDOW_SHOWN:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_MAXIMIZED:
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        gui_minimized(g, 0);
        gui_force(g);
        break;
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        gui_scale(g, contentscale(p->window));
        break;
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_HIDDEN:
    case SDL_EVENT_WINDOW_OCCLUDED:
        gui_minimized(g, 1);
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        gui_focus(g, 1);
        if (p->clipwatch) {
            takeclip(p);  // copied in the browser just now, likely
        }
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        gui_focus(g, 0);
        break;
    }
    if (e->type==SDL_EVENT_WINDOW_MOVED || e->type==SDL_EVENT_WINDOW_RESIZED ||
            e->type==SDL_EVENT_WINDOW_MAXIMIZED || e->type==SDL_EVENT_WINDOW_RESTORED ||
            e->type==SDL_EVENT_WINDOW_ENTER_FULLSCREEN ||
            e->type==SDL_EVENT_WINDOW_LEAVE_FULLSCREEN) {
        SDL_WindowFlags f = SDL_GetWindowFlags(p->window);
        if (!(f & (SDL_WINDOW_MINIMIZED|SDL_WINDOW_HIDDEN))) {
            gui_placed(g, sdlwhere(os, p));
        }
    }
    if (e->type == SDL_EVENT_KEY_DOWN) {
        keyrepeat(p, &e->key);
    }
    if (ImGui_ImplSDL3_ProcessEvent(e)) {
        gui_input(g, inputkind(e));
    }
}

static b32 os_guiwait(Os *os, i64 us)
{
    GuiSdl *p = guisdl(os);
    #ifdef __APPLE__
    if (p->clipwatch) {
        us = us<0 || us>CLIP_POLL ? CLIP_POLL : us;
    }
    #endif
    SDL_Event e;
    i32 ms = us<0 ? -1 : (i32)((us + 999)/1000 < 0x7fffffff ? (us + 999)/1000 : 0x7fffffff);
    if (SDL_WaitEventTimeout(&e, ms)) {
        do {
            dispatch(os, p, &e);
        } while (SDL_PollEvent(&e));
    }
    #ifdef __APPLE__
    if (p->clipwatch) {
        takeclip(p);  // gui_clip compares the change count
    }
    #endif
    return 1;
}

static void os_guinewframe(Os *)
{
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
}

static void os_guipresent(Os *os, b32 present, u32 clear)
{
    GuiSdl     *p  = guisdl(os);
    ImDrawData *dd = ImGui::GetDrawData();
    if (present) {
        i32 w = 0, h = 0;
        SDL_GetWindowSizeInPixels(p->window, &w, &h);
        p->glviewport(0, 0, w, h);
        p->glclearcolor((f32)(clear&255)/255, (f32)(clear>>8&255)/255,
                        (f32)(clear>>16&255)/255, 1);
        p->glclear(0x4000);  // GL_COLOR_BUFFER_BIT
        ImGui_ImplOpenGL3_RenderDrawData(dd);
        SDL_GL_SwapWindow(p->window);
    } else if (dd->Textures) {
        // Glyphs may have been added to the atlas even though the
        // picture is unchanged, and must be uploaded all the same.
        for (i32 i = 0; i < dd->Textures->Size; i++) {
            ImTextureData *tex = (*dd->Textures)[i];
            if (tex->Status != ImTextureStatus_OK) {
                ImGui_ImplOpenGL3_UpdateTexture(tex);
            }
        }
    }
}

static i64 os_guirefresh(Os *os)
{
    GuiSdl *p = guisdl(os);
    SDL_DisplayMode const *m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(p->window));
    f32 hz = m && m->refresh_rate>1 ? m->refresh_rate : 60;
    return (i64)(1e6f / hz);
}

static void os_guiraise(Os *os)
{
    GuiSdl *p = guisdl(os);
    if (!p || !p->window) {
        return;
    }
    SDL_WindowFlags f = SDL_GetWindowFlags(p->window);
    if (f & SDL_WINDOW_HIDDEN) {
        SDL_ShowWindow(p->window);
    }
    if (f & SDL_WINDOW_MINIMIZED) {
        SDL_RestoreWindow(p->window);
    }
    SDL_RaiseWindow(p->window);
}

static void os_guiflash(Os *os)
{
    GuiSdl *p = guisdl(os);
    if (p && p->window) {
        SDL_FlashWindow(p->window, SDL_FLASH_UNTIL_FOCUSED);
    }
}

static b32 os_guifocused(Os *os)
{
    GuiSdl *p = guisdl(os);
    if (!p || !p->window) {
        return 0;
    }
    SDL_WindowFlags f = SDL_GetWindowFlags(p->window);
    return (f & SDL_WINDOW_INPUT_FOCUS) && !(f & SDL_WINDOW_MINIMIZED);
}

static b32 os_guitheme(Os *os, b32 dark)
{
    GuiSdl *p = guisdl(os);
    if (!p || !p->window) {
        return 0;
    }
    #ifdef __APPLE__
    if (p->framedark == dark) {
        return 1;
    }
    SDL_PropertiesID props = SDL_GetWindowProperties(p->window);
    void *win  = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, 0);
    void *cls  = objc_getClass("NSAppearance");
    void *name = dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua;
    void *look = win && cls ? objcsend(cls, "appearanceNamed:", name) : 0;
    if (!look) {
        return 0;
    }
    objcsend<void>(win, "setAppearance:", look);
    p->framedark = dark;
    return 1;
    #else
    (void)dark;
    return 0;  // the window manager's
    #endif
}

static void os_guiclose(Os *os)
{
    GuiSdl *p = guisdl(os);
    if (!p) {
        return;
    }
    os_lock(&p->lock);
    p->closed = 1;
    __atomic_store_n(&os->gui, (void *)0, __ATOMIC_RELEASE);
    os_unlock(&p->lock);
    if (othersock >= 0) {
        // A later launch opens its own window. On Linux this also wakes
        // otherthread's accept, which then ends; the descriptor stays
        // open, so it can't be reused under that accept.
        unlink(otheraddr.sun_path);
        shutdown(othersock, SHUT_RDWR);
    }
    if (p->window) {
        SDL_RemoveEventWatch(sdlwatch, p);
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        SDL_GL_DestroyContext(p->gl);
        SDL_DestroyWindow(p->window);
        p->window = 0;
    }
    SDL_Quit();
}

static void os_guiclipwatch(Os *os, b32 on)
{
    GuiSdl *p = guisdl(os);
    if (p) {
        p->clipwatch = on;
    }
}

static void os_guititle(Os *os, Str title)
{
    GuiSdl *p = guisdl(os);
    if (p && p->window) {
        alignas(16) byte mem[1<<10];
        Arena t = {mem, mem+countof(mem)};
        SDL_SetWindowTitle(p->window, cstr(&t, title));
    }
}

// Linux: SDL's count of clipboard updates, plus one so that 0 still
// means "can't watch" (os_clipseq). macOS asks the pasteboard itself.
static u32 guiclipseq(Os *os)
{
    GuiSdl *p = guisdl(os);
    return p->clipseq + 1;
}

static Str guiclipboard(Os *, Arena *a)
{
    char *s = SDL_GetClipboardText();
    Str   r = fromcstr(s);
    r = clone(a, takehead(r, r.len<(1<<16) ? r.len : 1<<16));
    SDL_free(s);
    return r;
}

// A file URL, which the system opens with its file manager.
static char *fileurl(Arena *a, Str path)
{
    Buf b(a, 16 + 3*path.len);
    print(&b, "file://");
    for (iz i = 0; i < path.len; i++) {
        u8 c = path[i];
        if ((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') ||
                c=='/' || c=='-' || c=='_' || c=='.' || c=='~') {
            putbyte(&b, c);
        } else {
            putbyte(&b, '%');
            putbyte(&b, "0123456789ABCDEF"[c>>4]);
            putbyte(&b, "0123456789ABCDEF"[c&15]);
        }
    }
    return cstr(a, finish(&b));
}

static b32 os_guireveal(Os *os, Arena scratch, Str dir)
{
    // Sequenced: the URL must be in scratch before scratch is copied
    Str url = fromcstr(fileurl(&scratch, dir));
    return os_openurl(os, scratch, url);
}

// The picker's answer, on whichever thread SDL gives it: the folder, an
// empty list if cancelled, or no list if it couldn't be shown.
static void SDLCALL pickdone(void *ud, char const * const *files, int)
{
    gui_picked((Gui *)ud, files && files[0] ? fromcstr(files[0]) : Str{}, !files);
}

static b32 os_guipickdir(Os *os, Gui *g, Arena scratch, Str title, Str at)
{
    GuiSdl *p = guisdl(os);
    if (!p || !p->window) {
        return 0;
    }
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, p->window);
    SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING, cstr(&scratch, title));
    if (at.len) {
        // A trailing slash: the folder to start in, not one to pick
        at = at[at.len-1]=='/' ? at : concat(&scratch, at, "/");
        SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_LOCATION_STRING, cstr(&scratch, at));
    }
    SDL_ShowFileDialogWithProperties(SDL_FILEDIALOG_OPENFOLDER, pickdone, g, props);
    SDL_DestroyProperties(props);
    return 1;
}

// The GUI's start: SIGINT and SIGTERM are blocked in every thread, for
// sigthread to take. On Linux, X11 converts window titles through the C
// library's locale, in which "C" has no em dash: UTF-8 characters, the
// rest of the locale untouched.
static i32 guiposix(Os *os, Arena a, Slice<Str> args)
{
    #ifdef __linux__
    if (!setlocale(LC_CTYPE, "C.UTF-8")) {
        setlocale(LC_CTYPE, "");
    }
    #endif
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &set, 0);
    return app_main(os, a, args);
}
