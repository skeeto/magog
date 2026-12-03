// GUI platform for Windows: Win32 and Direct3D 11
//
// This file has two halves. Compiled on its own with MAGOG_GUIEDGE, it
// is the edge translation unit: windows.h, D3D11, ImGui's Win32 and DX11
// backends, the window procedure, and the embedded resources, all behind
// extern "C" functions. Included by main_win32.cpp, it is the other
// side: the GUI's os_* functions, calling those. So main_win32.cpp stays
// free of headers. Trimmed from prospero's src/gui_win32.cpp.
//
// The window procedure renders from inside Windows' modal loops: a
// resize renders at once from WM_SIZE, and a timer armed while a move,
// resize or menu loop runs keeps owed frames and deadlines going. Wakes
// arrive as a posted message, which those loops dispatch too.
//
// The system's theme is the registry's AppsUseLightTheme, read again
// when WM_SETTINGCHANGE names "ImmersiveColorSet". The title bar takes
// the theme in effect through DWM (DWMWA_USE_IMMERSIVE_DARK_MODE, 20,
// or 19 before Windows 10 20H1).
//
// One window per data folder: its class is named after it, and a second
// launch finds the first by that class, lets it come forward, and posts
// it the registered "magog-raise" message (w32gui_findother).
//
// This is free and unencumbered software released into the public domain.

struct W32Hooks {
    void  *gui;
    void (*input)(void *gui, int kind);   // an input message went to ImGui
    void (*wake)(void *gui);              // the wake flag was cleared
    void (*force)(void *gui);             // must present: resize, expose
    void (*tick)(void *gui);              // draw a frame if one is due
    void (*frame)(void *gui);             // draw a frame now
    void (*scale)(void *gui, float);      // the DPI scale changed
    void (*minimized)(void *gui, int);
    void (*close)(void *gui);             // the user asks to close it
    void (*systheme)(void *gui, int dark);// the system's theme changed
    void (*placed)(void *gui, int const *geom);  // moved, resized: GEOM_*
    void (*raise)(void *gui);             // another launch asked for it
    void (*focus)(void *gui, int on);     // the app (de)activated
    void (*clip)(void *gui);              // the clipboard changed
};

// Window geometry, in pixels of the virtual screen: the frame when not
// maximized, as an array of these
enum {
    GEOM_X, GEOM_Y, GEOM_W, GEOM_H,
    GEOM_MAX,    // maximized
    GEOM_OK,     // known: else centered on the primary display, W and H
                 // the client area's first size, maximized if MAX
    GEOM_COUNT,
};

// Input kinds, as gui.cpp numbers them (INPUT_*)
enum {
    W32IN_MOVE, W32IN_BUTTON, W32IN_WHEEL, W32IN_KEY, W32IN_TEXT,
    W32IN_FOCUS, W32IN_OTHER,
};

extern "C" void     *w32gui_open(W32Hooks *, unsigned short const *title,
                                 unsigned short const *cls, int const *geom);
extern "C" void      w32gui_show(void *);
extern "C" int       w32gui_wait(void *, long long us);
extern "C" void      w32gui_wake(void *);
extern "C" void      w32gui_newframe(void *);
extern "C" void      w32gui_present(void *, int present, unsigned clear);
extern "C" long long w32gui_refresh(void *);
extern "C" void      w32gui_keyrepeat(void *, float *delay, float *interval);
extern "C" void      w32gui_raise(void *);
extern "C" void      w32gui_flash(void *);
extern "C" int       w32gui_focused(void *);
extern "C" int       w32gui_systheme(void *);       // 1 if apps should be dark
extern "C" int       w32gui_theme(void *, int dark); // the title bar's
extern "C" void      w32gui_title(void *, unsigned short const *title);
extern "C" void      w32gui_close(void *);
extern "C" int       w32gui_displays(int *xywh, int max);  // work areas
extern "C" float     w32gui_scale0(void);  // the primary display's DPI scale
extern "C" int       w32gui_where(void *, int *geom);
extern "C" void      w32gui_place(void *, int const *geom);
extern "C" void      w32gui_clipwatch(void *, int on);
// The folder picker, on a thread of its own, over the window, starting
// in at (empty for the dialog's own), which calls done with the folder
// chosen, empty if cancelled, and a copy of ctx (at most 32 bytes)
extern "C" int       w32gui_opendir(void *, unsigned short const *title,
                                    unsigned short const *at,
                                    void (*done)(void *ctx, unsigned short const *path),
                                    void const *ctx, int ctxlen);
extern "C" int       w32gui_reveal(unsigned short const *dir);
// Another magog's window of this class: let it come forward, and ask it
// to. 1 if there was one.
extern "C" int       w32gui_findother(unsigned short const *cls);


#if MAGOG_GUIEDGE

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>    // SHOpenFolderAndSelectItems
#include <shobjidl.h>  // IFileOpenDialog
#include <dwmapi.h>
#include <d3d11.h>
#include <dxgi.h>
#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

// Resources: the icon (assets/magog.ico, by tools/icons.py: BMPs to 64,
// then a 256 PNG) and its group, the version information (MAGOG_VERSION_
// FIXED and MAGOG_VERSION_UTF16, set by CMake), and the manifest
// (per-monitor DPI awareness v2, common controls v6, from
// assets/magog.manifest.in, configured into the build directory), by the
// assembler's include path (-Wa,-I, set by CMake). The pattern is
// platform/gui_windows.c in skeeto/tugz. Each .incbin of the icon is a
// slice at its offset in the file, which tools/icons.py --offsets
// prints, and must follow it. Strings are UTF-16, as numbers.
__asm__(
    "    .section .rsrc,\"dr\"\n"
    "    .p2align 2\n"
    ".Lroot: .long 0, 0\n"
    "    .short 0, 0, 0, 4\n"
    "    .long 3, 0x80000000 + (.Licons - .Lroot)\n"    // RT_ICON
    "    .long 14, 0x80000000 + (.Lgroups - .Lroot)\n"  // RT_GROUP_ICON
    "    .long 16, 0x80000000 + (.Lvers - .Lroot)\n"    // RT_VERSION
    "    .long 24, 0x80000000 + (.Lmans - .Lroot)\n"    // RT_MANIFEST
    ".Licons: .long 0, 0\n"
    "    .short 0, 0, 0, 8\n"
    "    .irp i, 1, 2, 3, 4, 5, 6, 7, 8\n"
    "    .long \\i, 0x80000000 + (.Licon\\i - .Lroot)\n"
    "    .endr\n"
    "    .irp i, 1, 2, 3, 4, 5, 6, 7, 8\n"
    ".Licon\\i: .long 0, 0\n"
    "    .short 0, 0, 0, 1\n"
    "    .long 0, .Licondata\\i - .Lroot\n"
    "    .endr\n"
    ".Lgroups: .long 0, 0\n"
    "    .short 0, 0, 0, 1\n"
    "    .long 1, 0x80000000 + (.Lgroup - .Lroot)\n"
    ".Lgroup: .long 0, 0\n"
    "    .short 0, 0, 0, 1\n"
    "    .long 0, .Lgroupdata - .Lroot\n"
    "    .irp i, 1, 2, 3, 4, 5, 6, 7, 8\n"
    ".Licondata\\i:\n"
    "    .rva .Lico\\i\n"
    "    .long .Lico\\i\\()end - .Lico\\i, 0, 0\n"
    "    .endr\n"
    ".Lgroupdata:\n"
    "    .rva .Lgrp\n"
    "    .long .Lgrpend - .Lgrp, 0, 0\n"
    ".Lvers: .long 0, 0\n"
    "    .short 0, 0, 0, 1\n"
    "    .long 1, 0x80000000 + (.Lverid - .Lroot)\n"
    ".Lverid: .long 0, 0\n"
    "    .short 0, 0, 0, 1\n"
    "    .long 0x409, .Lverdata - .Lroot\n"
    ".Lverdata:\n"
    "    .rva .Lvi\n"
    "    .long .Lviend - .Lvi, 0, 0\n"
    ".Lmans: .long 0, 0\n"
    "    .short 0, 0, 0, 1\n"
    "    .long 1, 0x80000000 + (.Lmanid - .Lroot)\n"
    ".Lmanid: .long 0, 0\n"
    "    .short 0, 0, 0, 1\n"
    "    .long 0x409, .Lmandata - .Lroot\n"
    ".Lmandata:\n"
    "    .rva .Lman\n"
    "    .long .Lmanend - .Lman, 0, 0\n"
    "    .p2align 2\n"
    ".Lgrp: .short 0, 1, 8\n"
    "    .incbin \"assets/magog.ico\", 6, 12\n"
    "    .short 1\n"
    "    .incbin \"assets/magog.ico\", 22, 12\n"
    "    .short 2\n"
    "    .incbin \"assets/magog.ico\", 38, 12\n"
    "    .short 3\n"
    "    .incbin \"assets/magog.ico\", 54, 12\n"
    "    .short 4\n"
    "    .incbin \"assets/magog.ico\", 70, 12\n"
    "    .short 5\n"
    "    .incbin \"assets/magog.ico\", 86, 12\n"
    "    .short 6\n"
    "    .incbin \"assets/magog.ico\", 102, 12\n"
    "    .short 7\n"
    "    .incbin \"assets/magog.ico\", 118, 12\n"
    "    .short 8\n"
    ".Lgrpend:\n"
    "    .p2align 3\n"
    ".Lico1: .incbin \"assets/magog.ico\", 134, 1128\n"    // 16x16
    ".Lico1end:\n"
    "    .p2align 3\n"
    ".Lico2: .incbin \"assets/magog.ico\", 1262, 1720\n"   // 20x20
    ".Lico2end:\n"
    "    .p2align 3\n"
    ".Lico3: .incbin \"assets/magog.ico\", 2982, 2440\n"   // 24x24
    ".Lico3end:\n"
    "    .p2align 3\n"
    ".Lico4: .incbin \"assets/magog.ico\", 5422, 4264\n"   // 32x32
    ".Lico4end:\n"
    "    .p2align 3\n"
    ".Lico5: .incbin \"assets/magog.ico\", 9686, 6760\n"   // 40x40
    ".Lico5end:\n"
    "    .p2align 3\n"
    ".Lico6: .incbin \"assets/magog.ico\", 16446, 9640\n"  // 48x48
    ".Lico6end:\n"
    "    .p2align 3\n"
    ".Lico7: .incbin \"assets/magog.ico\", 26086, 16936\n" // 64x64
    ".Lico7end:\n"
    "    .p2align 3\n"
    ".Lico8: .incbin \"assets/magog.ico\", 43022\n"        // 256x256, PNG
    ".Lico8end:\n"
    "    .p2align 3\n"
    ".Lman: .incbin \"magog.manifest\"\n"
    ".Lmanend:\n"
    "    .p2align 2\n"
    ".Lvi: .short .Lviend - .Lvi, 52, 0\n"
    "    .short 86, 83, 95, 86, 69, 82, 83, 73, 79, 78, 95, 73, 78, 70, 79, 0\n"
    "    .p2align 2\n"
    "    .long 0xfeef04bd, 0x10000, " MAGOG_VERSION_FIXED ", "
             MAGOG_VERSION_FIXED ", 0x3f, 0, 0x40004, 1, 0, 0, 0\n"
    ".Lsfi: .short .Lsfiend - .Lsfi, 0, 1\n"
    "    .short 83, 116, 114, 105, 110, 103, 70, 105, 108, 101, 73, 110, 102, 111, 0\n"
    "    .p2align 2\n"
    ".Lst: .short .Lstend - .Lst, 0, 1\n"
    "    .short 48, 52, 48, 57, 48, 52, 66, 48, 0\n"
    "    .p2align 2\n"
    // FileDescription: "Magog"
    ".Ls0: .short .Ls0end - .Ls0, 6, 1\n"
    "    .short 70, 105, 108, 101, 68, 101, 115, 99, 114, 105, 112, 116, 105, 111, 110, 0\n"
    "    .p2align 2\n"
    "    .short 77, 97, 103, 111, 103, 0\n"
    ".Ls0end:\n"
    "    .p2align 2\n"
    // ProductName: "Magog"
    ".Ls1: .short .Ls1end - .Ls1, 6, 1\n"
    "    .short 80, 114, 111, 100, 117, 99, 116, 78, 97, 109, 101, 0\n"
    "    .p2align 2\n"
    "    .short 77, 97, 103, 111, 103, 0\n"
    ".Ls1end:\n"
    "    .p2align 2\n"
    ".Ls2: .short .Ls2end - .Ls2, (.Ls2end - .Ls2v)/2, 1\n"
    "    .short 70, 105, 108, 101, 86, 101, 114, 115, 105, 111, 110, 0\n"
    "    .p2align 2\n"
    ".Ls2v: .short " MAGOG_VERSION_UTF16 ", 0\n"
    ".Ls2end:\n"
    "    .p2align 2\n"
    ".Ls3: .short .Ls3end - .Ls3, (.Ls3end - .Ls3v)/2, 1\n"
    "    .short 80, 114, 111, 100, 117, 99, 116, 86, 101, 114, 115, 105, 111, 110, 0\n"
    "    .p2align 2\n"
    ".Ls3v: .short " MAGOG_VERSION_UTF16 ", 0\n"
    ".Ls3end:\n"
    "    .p2align 2\n"
    // OriginalFilename: "Magog.exe"
    ".Ls4: .short .Ls4end - .Ls4, 10, 1\n"
    "    .short 79, 114, 105, 103, 105, 110, 97, 108, 70, 105, 108, 101, 110, 97, 109, 101, 0\n"
    "    .p2align 2\n"
    "    .short 77, 97, 103, 111, 103, 46, 101, 120, 101, 0\n"
    ".Ls4end:\n"
    "    .p2align 2\n"
    ".Lstend:\n"
    ".Lsfiend:\n"
    ".Lvfi: .short .Lvfiend - .Lvfi, 0, 1\n"
    "    .short 86, 97, 114, 70, 105, 108, 101, 73, 110, 102, 111, 0\n"
    "    .p2align 2\n"
    ".Lvar: .short .Lvarend - .Lvar, 4, 0\n"
    "    .short 84, 114, 97, 110, 115, 108, 97, 116, 105, 111, 110, 0\n"
    "    .p2align 2\n"
    "    .short 0x409, 1200\n"
    ".Lvarend:\n"
    ".Lvfiend:\n"
    ".Lviend:\n"
    "    .text\n"
);

enum {
    WM_APP_WAKE  = WM_APP + 1,
    WM_APP_FRONT,             // the folder picker (wp) to bring forward
    TIMER_MODAL  = 1,
};

struct W32Gui {
    W32Hooks                hooks;
    HWND                    hwnd;
    HWND                    msgwin;      // hidden, for wakes
    HANDLE                  timer;       // high-resolution waitable timer
    ID3D11Device           *device;
    ID3D11DeviceContext    *context;
    IDXGISwapChain         *swapchain;
    ID3D11RenderTargetView *rtv;
    UINT                    raisemsg;    // "magog-raise", registered
    int                     warp;        // the hardware device failed: WARP
    int                     presented;   // this device has shown a frame
    LONG                    wakeflag;    // a wake message is queued
    int                     occluded;
    int                     inmodal;     // inside a move, size or menu loop
    LPARAM                  lastmove;    // the last WM_MOUSEMOVE's position
    int                     width, height;
    int                     framedark;   // the title bar: -1 unset, 0, 1
    int                     showmax;     // show it maximized
    int                     clipon;      // a clipboard format listener
    float                   repdelay;    // the key repeat (keyrepeat): seconds
    float                   repgap;      // to the first repeat, and between
    wchar_t                 cls[64];
};

// The Keyboard control panel's repeat delay and rate, asked again at
// each press, so a change counts at once.
static void keyrepeat(W32Gui *w)
{
    UINT delay = 1, speed = 31;  // the defaults
    SystemParametersInfoW(SPI_GETKEYBOARDDELAY, 0, &delay, 0);
    SystemParametersInfoW(SPI_GETKEYBOARDSPEED, 0, &speed, 0);
    delay = delay>3  ? 3  : delay;
    speed = speed>31 ? 31 : speed;
    w->repdelay = 0.25f * (float)(delay + 1);
    w->repgap   = 1 / (2.5f + 27.5f*(float)speed/31);
}

extern "C" void w32gui_keyrepeat(void *p, float *delay, float *interval)
{
    W32Gui *w = (W32Gui *)p;
    *delay    = w->repdelay;
    *interval = w->repgap;
}

// The program's icon at a system metric's size, shared: loaded once.
static HICON appicon(int metric)
{
    int n = GetSystemMetrics(metric);
    return (HICON)LoadImageW(GetModuleHandleW(0), MAKEINTRESOURCEW(1),
                             IMAGE_ICON, n, n, LR_SHARED);
}

// Whether apps should be dark, as Settings > Personalization > Colors
// says. Light where unset, as before Windows 10 1809.
static int systemdark()
{
    DWORD v = 1, n = sizeof(v);
    LSTATUS r = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme", RRF_RT_REG_DWORD, 0, &v, &n
    );
    return r==ERROR_SUCCESS && v==0;
}

static int makertv(W32Gui *w)
{
    ID3D11Texture2D *back = 0;
    if (FAILED(w->swapchain->GetBuffer(0, IID_PPV_ARGS(&back)))) {
        return 0;
    }
    HRESULT r = w->device->CreateRenderTargetView(back, 0, &w->rtv);
    back->Release();
    return SUCCEEDED(r);
}

static void resetdevice(W32Gui *w);

static void resize(W32Gui *w, int width, int height)
{
    if (!w->swapchain || width<=0 || height<=0) {
        return;
    }
    if (width==w->width && height==w->height) {
        return;
    }
    if (w->rtv) {
        w->rtv->Release();
        w->rtv = 0;
    }
    w->width  = width;
    w->height = height;
    HRESULT r = w->swapchain->ResizeBuffers(0, (UINT)width, (UINT)height,
                                            DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(r) || !makertv(w)) {
        resetdevice(w);
    }
}

static int inputkind(UINT msg)
{
    switch (msg) {
    case WM_MOUSEMOVE:
    case WM_NCMOUSEMOVE:
        return W32IN_MOVE;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_LBUTTONUP:
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: case WM_RBUTTONUP:
    case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: case WM_MBUTTONUP:
    case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK: case WM_XBUTTONUP:
        return W32IN_BUTTON;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        return W32IN_WHEEL;
    case WM_KEYDOWN: case WM_KEYUP: case WM_SYSKEYDOWN: case WM_SYSKEYUP:
        return W32IN_KEY;
    case WM_CHAR:
        return W32IN_TEXT;
    case WM_SETFOCUS: case WM_KILLFOCUS: case WM_MOUSELEAVE:
    case WM_NCMOUSELEAVE:
        return W32IN_FOCUS;
    case WM_INPUTLANGCHANGE: case WM_DEVICECHANGE: case WM_SETTINGCHANGE:
        return W32IN_OTHER;
    }
    return -1;
}

// The window's geometry (GEOM_*), unless minimized: its frame, or when
// maximized, the frame it is restored to, whose workspace coordinates
// are offset by the primary display's task bar, if at its top or left.
static int geomnow(W32Gui *w, int *geom)
{
    if (!w->hwnd || IsIconic(w->hwnd) || !IsWindowVisible(w->hwnd)) {
        return 0;
    }
    int  max = IsZoomed(w->hwnd) != 0;
    RECT r;
    if (max) {
        WINDOWPLACEMENT wp = {};
        wp.length = sizeof(wp);
        GetWindowPlacement(w->hwnd, &wp);
        r = wp.rcNormalPosition;
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
        OffsetRect(&r, mi.rcWork.left - mi.rcMonitor.left, mi.rcWork.top - mi.rcMonitor.top);
    } else {
        GetWindowRect(w->hwnd, &r);
    }
    geom[GEOM_X]   = r.left;
    geom[GEOM_Y]   = r.top;
    geom[GEOM_W]   = r.right - r.left;
    geom[GEOM_H]   = r.bottom - r.top;
    geom[GEOM_MAX] = max;
    geom[GEOM_OK]  = 1;
    return 1;
}

static void placed(W32Gui *w)
{
    int geom[GEOM_COUNT];
    if (geomnow(w, geom)) {
        w->hooks.placed(w->hooks.gui, geom);
    }
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    W32Gui *w = (W32Gui *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!w) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    W32Hooks *h = &w->hooks;
    if (msg && msg==w->raisemsg) {
        h->raise(h->gui);
        return 0;
    }
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) {
        return 1;
    }
    if ((msg==WM_KEYDOWN || msg==WM_SYSKEYDOWN) && !(lp & (1<<30))) {
        keyrepeat(w);  // a press, not a repeat
    }
    int kind = inputkind(msg);
    if (msg == WM_MOUSEMOVE) {
        // Windows repeats the last position when windows change around
        // a still pointer: no input, so no frame
        kind = lp==w->lastmove ? -1 : kind;
        w->lastmove = lp;
    } else if (msg==WM_MOUSELEAVE || msg==WM_NCMOUSEMOVE) {
        w->lastmove = -1;
    }
    if (kind >= 0) {
        h->input(h->gui, kind);
    }

    switch (msg) {
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_XBUTTONDBLCLK:
        return TRUE;  // no WM_APPCOMMAND from DefWindowProc as well
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) {
            h->minimized(h->gui, 1);
            return 0;
        }
        resize(w, LOWORD(lp), HIWORD(lp));
        h->minimized(h->gui, 0);
        h->force(h->gui);
        h->frame(h->gui);  // at once, even inside a modal resize
        placed(w);
        return 0;

    case WM_MOVE:
        placed(w);
        return 0;

    case WM_ENTERSIZEMOVE:
    case WM_ENTERMENULOOP:
        w->inmodal = 1;
        SetTimer(hwnd, TIMER_MODAL, 10, 0);
        return 0;
    case WM_EXITSIZEMOVE:
    case WM_EXITMENULOOP:
        w->inmodal = 0;
        KillTimer(hwnd, TIMER_MODAL);
        return 0;
    case WM_TIMER:
        if (wp == TIMER_MODAL) {
            h->tick(h->gui);
            return 0;
        }
        break;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        w->occluded = 0;
        h->minimized(h->gui, 0);
        h->force(h->gui);
        if (w->inmodal) {
            h->frame(h->gui);
        }
    } return 0;

    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE && w->occluded) {
            w->occluded = 0;
            h->minimized(h->gui, 0);
            h->force(h->gui);
        }
        break;
    case WM_ACTIVATEAPP:
        h->focus(h->gui, wp != 0);
        break;

    case WM_CLIPBOARDUPDATE:
        h->clip(h->gui);
        return 0;

    case WM_DPICHANGED: {
        RECT *r = (RECT *)lp;
        SetWindowPos(hwnd, 0, r->left, r->top, r->right-r->left,
                     r->bottom-r->top, SWP_NOZORDER|SWP_NOACTIVATE);
        h->scale(h->gui, (float)HIWORD(wp) / 96.0f);
        h->force(h->gui);
    } return 0;

    case WM_SETTINGCHANGE:
        if (lp && !lstrcmpW((LPCWSTR)lp, L"ImmersiveColorSet")) {
            h->systheme(h->gui, systemdark());
        }
        break;

    case WM_SYSKEYDOWN:
        // No menu loop for F10 or Alt, but Alt+F4 still closes.
        if (wp != VK_F4) {
            return 0;
        }
        break;
    case WM_SYSCOMMAND:
        if ((wp & 0xfff0) == SC_KEYMENU) {
            return 0;
        }
        break;

    case WM_CLOSE:
        // A request the core may decline: it closes the window itself
        h->close(h->gui);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// The hidden window's: wakes, and bringing the folder picker forward.
static LRESULT CALLBACK msgproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    W32Gui *w = (W32Gui *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!w) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    switch (msg) {
    case WM_APP_WAKE:
        // Cleared before draining: a post during the drain wakes again.
        InterlockedExchange(&w->wakeflag, 0);
        w->hooks.wake(w->hooks.gui);
        return 0;
    case WM_APP_FRONT: {
        HWND d = (HWND)wp;
        if (IsWindow(d) && IsWindowVisible(d) && GetForegroundWindow()!=d) {
            SetForegroundWindow(d);
        }
    } return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int makedevice(W32Gui *w, D3D_DRIVER_TYPE type)
{
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount       = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage       = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow      = w->hwnd;
    sd.SampleDesc.Count  = 1;
    sd.Windowed          = TRUE;
    sd.SwapEffect        = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got;
    HRESULT r = D3D11CreateDeviceAndSwapChain(
        0, type, 0, 0, levels, 2, D3D11_SDK_VERSION, &sd, &w->swapchain,
        &w->device, &got, &w->context
    );
    if (r == DXGI_ERROR_INVALID_CALL) {
        // Before Windows 10: no flip discard, so the classic model.
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        r = D3D11CreateDeviceAndSwapChain(
            0, type, 0, 0, levels, 2, D3D11_SDK_VERSION, &sd, &w->swapchain,
            &w->device, &got, &w->context
        );
    }
    return r == S_OK;
}

static void dropdevice(W32Gui *w)
{
    if (w->rtv)       w->rtv->Release();
    if (w->swapchain) w->swapchain->Release();
    if (w->context)   w->context->Release();
    if (w->device)    w->device->Release();
    w->rtv       = 0;
    w->swapchain = 0;
    w->context   = 0;
    w->device    = 0;
}

// The device, swap chain and render target: hardware, else WARP, as a
// VM or a remote session may have no GPU.
static int makedevices(W32Gui *w)
{
    int ok = 0;
    if (!w->warp) {
        ok = makedevice(w, D3D_DRIVER_TYPE_HARDWARE) && makertv(w);
        if (!ok) {
            dropdevice(w);
            w->warp = 1;
        }
    }
    if (!ok) {
        ok = makedevice(w, D3D_DRIVER_TYPE_WARP) && makertv(w);
        if (!ok) {
            dropdevice(w);
            return 0;
        }
    }
    IDXGIFactory *factory = 0;
    if (SUCCEEDED(w->swapchain->GetParent(IID_PPV_ARGS(&factory)))) {
        factory->MakeWindowAssociation(w->hwnd, DXGI_MWA_NO_ALT_ENTER);
        factory->Release();
    }
    w->presented = 0;
    return 1;
}

// A new device for one removed or reset. One lost before it ever showed
// a frame gives way to WARP for good.
static void resetdevice(W32Gui *w)
{
    if (!w->presented) {
        w->warp = 1;
    }
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    dropdevice(w);
    if (!makedevices(w)) {
        MessageBoxW(w->hwnd, L"Could not create a Direct3D 11 device.",
                    L"Magog", MB_ICONERROR);
        ExitProcess(2);
    }
    ImGui_ImplWin32_Init(w->hwnd);
    ImGui_ImplDX11_Init(w->device, w->context);
    w->hooks.force(w->hooks.gui);
}

static int makewindow(W32Gui *w, unsigned short const *title, int const *geom);

extern "C" void *w32gui_open(W32Hooks *hooks, unsigned short const *title,
                             unsigned short const *cls, int const *geom)
{
    W32Gui *w = (W32Gui *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(W32Gui));
    if (!w) {
        return 0;
    }
    w->hooks     = *hooks;
    w->framedark = -1;
    lstrcpynW(w->cls, (wchar_t const *)cls, 64);
    keyrepeat(w);
    w->raisemsg = RegisterWindowMessageW(L"magog-raise");
    // A high-resolution timer waits precisely without raising the
    // system timer rate (Windows 10 1803+); otherwise a plain one.
    w->timer = CreateWaitableTimerExW(0, 0, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                      TIMER_ALL_ACCESS);
    if (!w->timer) {
        w->timer = CreateWaitableTimerW(0, 0, 0);
    }

    HINSTANCE   inst = GetModuleHandleW(0);
    WNDCLASSEXW wc   = {};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_CLASSDC;
    wc.lpfnWndProc   = wndproc;
    wc.hInstance     = inst;
    wc.hCursor       = LoadCursorW(0, (LPCWSTR)IDC_ARROW);
    wc.hIcon         = appicon(SM_CXICON);
    wc.hIconSm       = appicon(SM_CXSMICON);
    wc.lpszClassName = w->cls;
    RegisterClassExW(&wc);

    WNDCLASSEXW mc   = {};
    mc.cbSize        = sizeof(mc);
    mc.lpfnWndProc   = msgproc;
    mc.hInstance     = inst;
    mc.lpszClassName = L"magog-msg";
    RegisterClassExW(&mc);
    w->msgwin = CreateWindowExW(0, L"magog-msg", L"magog", 0, 0, 0, 0, 0,
                                HWND_MESSAGE, 0, inst, 0);
    if (!w->msgwin) {
        return 0;
    }
    SetWindowLongPtrW(w->msgwin, GWLP_USERDATA, (LONG_PTR)w);
    CoInitializeEx(0, COINIT_APARTMENTTHREADED);
    return makewindow(w, title, geom) ? w : 0;
}

// The main window, its device, and ImGui's backends for them. It goes
// where geom says (fitted to the displays already), else centered on
// the primary display, its client area geom's first size.
static int makewindow(W32Gui *w, unsigned short const *title, int const *geom)
{
    W32Hooks *hooks = &w->hooks;
    HINSTANCE inst  = GetModuleHandleW(0);
    int       at    = geom[GEOM_OK];
    w->showmax = geom[GEOM_MAX];
    DWORD style = WS_OVERLAPPEDWINDOW | (w->showmax ? WS_MAXIMIZE : 0);
    RECT  r     = {0, 0, geom[GEOM_W], geom[GEOM_H]};
    int   x     = geom[GEOM_X];
    int   y     = geom[GEOM_Y];
    if (!at) {
        AdjustWindowRectEx(&r, WS_OVERLAPPEDWINDOW, 0, 0);
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
        RECT wa = mi.rcWork;
        x = wa.left + ((wa.right-wa.left) - (r.right-r.left))/2;
        y = wa.top  + ((wa.bottom-wa.top) - (r.bottom-r.top))/2;
        x = x<wa.left ? wa.left : x;
        y = y<wa.top  ? wa.top  : y;
    }
    w->hwnd = CreateWindowExW(
        0, w->cls, (LPCWSTR)title, style, x, y,
        r.right-r.left, r.bottom-r.top, 0, 0, inst, 0
    );
    if (!w->hwnd) {
        return 0;
    }
    float scale = ImGui_ImplWin32_GetDpiScaleForHwnd(w->hwnd);
    if (!makedevices(w)) {
        DestroyWindow(w->hwnd);
        w->hwnd = 0;
        return 0;
    }
    RECT cr;
    GetClientRect(w->hwnd, &cr);
    w->width  = cr.right;
    w->height = cr.bottom;
    ImGui_ImplWin32_Init(w->hwnd);
    ImGui_ImplDX11_Init(w->device, w->context);
    hooks->scale(hooks->gui, scale);
    SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, (LONG_PTR)w);
    return 1;
}

struct Displays {
    int *xywh;
    int  max;
    int  n;
};

static BOOL CALLBACK adddisplay(HMONITOR m, HDC, LPRECT, LPARAM arg)
{
    Displays   *d  = (Displays *)arg;
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (d->n<d->max && GetMonitorInfoW(m, &mi)) {
        int i = d->n++;
        if (mi.dwFlags & MONITORINFOF_PRIMARY) {
            for (; i > 0; i--) {  // the primary first
                for (int k = 0; k < 4; k++) {
                    d->xywh[4*i+k] = d->xywh[4*(i-1)+k];
                }
            }
        }
        RECT r = mi.rcWork;
        d->xywh[4*i+0] = r.left;
        d->xywh[4*i+1] = r.top;
        d->xywh[4*i+2] = r.right - r.left;
        d->xywh[4*i+3] = r.bottom - r.top;
    }
    return TRUE;
}

extern "C" int w32gui_displays(int *xywh, int max)
{
    Displays d = {xywh, max, 0};
    EnumDisplayMonitors(0, 0, adddisplay, (LPARAM)&d);
    return d.n;
}

extern "C" float w32gui_scale0(void)
{
    return ImGui_ImplWin32_GetDpiScaleForMonitor(
        MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY)
    );
}

extern "C" int w32gui_where(void *p, int *geom)
{
    return geomnow((W32Gui *)p, geom);
}

extern "C" void w32gui_place(void *p, int const *geom)
{
    W32Gui *w = (W32Gui *)p;
    if (!w->hwnd || !geom[GEOM_OK]) {
        return;
    }
    if (IsZoomed(w->hwnd)) {
        ShowWindow(w->hwnd, SW_RESTORE);
    }
    SetWindowPos(w->hwnd, 0, geom[GEOM_X], geom[GEOM_Y], geom[GEOM_W],
                 geom[GEOM_H], SWP_NOZORDER|SWP_NOACTIVATE);
    if (geom[GEOM_MAX]) {
        ShowWindow(w->hwnd, SW_MAXIMIZE);
    }
}

extern "C" void w32gui_show(void *p)
{
    W32Gui *w = (W32Gui *)p;
    ShowWindow(w->hwnd, w->showmax ? SW_SHOWMAXIMIZED : SW_SHOWDEFAULT);
}

extern "C" int w32gui_wait(void *p, long long us)
{
    W32Gui *w = (W32Gui *)p;
    if (us < 0) {
        MsgWaitForMultipleObjectsEx(0, 0, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    } else if (us > 0) {
        LARGE_INTEGER due;
        due.QuadPart = -us * 10;  // relative, in 100 ns units
        SetWaitableTimer(w->timer, &due, 0, 0, 0, 0);
        MsgWaitForMultipleObjectsEx(1, &w->timer, INFINITE, QS_ALLINPUT,
                                    MWMO_INPUTAVAILABLE);
    }
    MSG m;
    while (PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) {
        if (m.message == WM_QUIT) {
            return 0;
        }
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 1;
}

extern "C" void w32gui_wake(void *p)
{
    W32Gui *w = (W32Gui *)p;
    if (!InterlockedExchange(&w->wakeflag, 1)) {
        PostMessageW(w->msgwin, WM_APP_WAKE, 0, 0);
    }
}

extern "C" void w32gui_newframe(void *)
{
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
}

extern "C" void w32gui_present(void *p, int present, unsigned clear)
{
    W32Gui     *w  = (W32Gui *)p;
    ImDrawData *dd = ImGui::GetDrawData();
    if (!present) {
        // Texture changes must reach the GPU even when the picture holds.
        for (int i = 0; dd->Textures && i < dd->Textures->Size; i++) {
            ImTextureData *tex = (*dd->Textures)[i];
            if (tex->Status != ImTextureStatus_OK) {
                ImGui_ImplDX11_UpdateTexture(tex);
            }
        }
        return;
    }
    float rgba[4] = {
        (float)(clear&255)/255, (float)(clear>>8&255)/255,
        (float)(clear>>16&255)/255, 1,
    };
    w->context->OMSetRenderTargets(1, &w->rtv, 0);
    w->context->ClearRenderTargetView(w->rtv, rgba);
    ImGui_ImplDX11_RenderDrawData(dd);
    HRESULT r = w->swapchain->Present(1, 0);
    if (r == DXGI_STATUS_OCCLUDED) {
        // Nothing shows: rest until painted or activated again.
        w->occluded = 1;
        w->hooks.minimized(w->hooks.gui, 1);
    } else if (FAILED(r)) {
        resetdevice(w);
    } else {
        w->presented = 1;
    }
}

extern "C" long long w32gui_refresh(void *p)
{
    W32Gui *w = (W32Gui *)p;
    HDC dc = GetDC(w->hwnd);
    int hz = GetDeviceCaps(dc, VREFRESH);
    ReleaseDC(w->hwnd, dc);
    return 1000000 / (hz>1 ? hz : 60);
}

extern "C" void w32gui_raise(void *p)
{
    W32Gui *w = (W32Gui *)p;
    if (IsIconic(w->hwnd) || !IsWindowVisible(w->hwnd)) {
        ShowWindow(w->hwnd, SW_RESTORE);
    }
    SetForegroundWindow(w->hwnd);
}

// The taskbar button flashes until the window is brought forward.
extern "C" void w32gui_flash(void *p)
{
    W32Gui    *w = (W32Gui *)p;
    FLASHWINFO f = {};
    f.cbSize  = sizeof(f);
    f.hwnd    = w->hwnd;
    f.dwFlags = FLASHW_ALL | FLASHW_TIMERNOFG;
    FlashWindowEx(&f);
}

// The foreground window is ours, and not minimized.
extern "C" int w32gui_focused(void *p)
{
    W32Gui *w   = (W32Gui *)p;
    HWND    fg  = GetForegroundWindow();
    DWORD   pid = 0;
    if (!fg || IsIconic(w->hwnd)) {
        return 0;
    }
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

extern "C" int w32gui_systheme(void *)
{
    return systemdark();
}

extern "C" int w32gui_theme(void *p, int dark)
{
    W32Gui *w = (W32Gui *)p;
    if (w->framedark == dark) {
        return 1;
    }
    BOOL    v = dark;
    HRESULT r = DwmSetWindowAttribute(w->hwnd, 20, &v, sizeof(v));
    if (FAILED(r)) {
        r = DwmSetWindowAttribute(w->hwnd, 19, &v, sizeof(v));
    }
    if (FAILED(r)) {
        return 0;
    }
    if (w->framedark>=0 && IsWindowVisible(w->hwnd)) {
        BOOL active = GetActiveWindow() == w->hwnd;
        SendMessageW(w->hwnd, WM_NCACTIVATE, !active, 0);
        SendMessageW(w->hwnd, WM_NCACTIVATE, active, 0);
    }
    w->framedark = dark;
    return 1;
}

extern "C" void w32gui_title(void *p, unsigned short const *title)
{
    W32Gui *w = (W32Gui *)p;
    SetWindowTextW(w->hwnd, (wchar_t const *)title);
}

extern "C" void w32gui_clipwatch(void *p, int on)
{
    W32Gui *w = (W32Gui *)p;
    if (on && !w->clipon) {
        w->clipon = AddClipboardFormatListener(w->hwnd) != 0;
    } else if (!on && w->clipon) {
        RemoveClipboardFormatListener(w->hwnd);
        w->clipon = 0;
    }
}

extern "C" void w32gui_close(void *p)
{
    W32Gui *w = (W32Gui *)p;
    w32gui_clipwatch(w, 0);
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    dropdevice(w);
    SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, 0);
    DestroyWindow(w->hwnd);
    SetWindowLongPtrW(w->msgwin, GWLP_USERDATA, 0);
    DestroyWindow(w->msgwin);
}

// The folder picker runs on a thread of its own, so that the window's
// loop never waits on it. Its owner is a hidden window of that thread
// over the main window, which places it there. To be in front, a CBT
// hook on that thread names the dialog as it activates to the GUI
// thread (WM_APP_FRONT), which has the foreground to give it.
struct W32Pick {
    wchar_t title[256];
    wchar_t path[32768];
    void  (*done)(void *, unsigned short const *);
    char    ctx[32];
    HWND    main;
    HWND    msgwin;
};

static thread_local HWND pickmsgwin;
static thread_local int  pickfront;

static LRESULT CALLBACK pickcbt(int code, WPARAM wp, LPARAM lp)
{
    if (code==HCBT_ACTIVATE && !pickfront) {
        wchar_t cls[16];
        if (GetClassNameW((HWND)wp, cls, 16) && !lstrcmpW(cls, L"#32770")) {
            pickfront = 1;
            PostMessageW(pickmsgwin, WM_APP_FRONT, wp, 0);
        }
    }
    return CallNextHookEx(0, code, wp, lp);
}

// IFileOpenDialog picking folders, starting in s->path, where it puts
// the answer. 0 if cancelled, or if no dialog could be shown.
static int pickdir(W32Pick *s, HWND owner)
{
    IFileOpenDialog *d = 0;
    if (FAILED(CoCreateInstance(__uuidof(FileOpenDialog), 0, CLSCTX_INPROC_SERVER,
                                __uuidof(IFileOpenDialog), (void **)&d))) {
        return 0;
    }
    FILEOPENDIALOGOPTIONS o = 0;
    d->GetOptions(&o);
    d->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST |
                  FOS_NOCHANGEDIR);
    d->SetTitle(s->title);
    for (wchar_t *c = s->path; *c; c++) {
        *c = *c=='/' ? '\\' : *c;  // the shell parses only backslashes
    }
    IShellItem *at = 0;
    if (s->path[0] && SUCCEEDED(SHCreateItemFromParsingName(s->path, 0, __uuidof(IShellItem),
                                                            (void **)&at))) {
        d->SetFolder(at);
        at->Release();
    }
    int         ok = 0;
    IShellItem *r  = 0;
    if (SUCCEEDED(d->Show(owner)) && SUCCEEDED(d->GetResult(&r))) {
        wchar_t *path = 0;
        if (SUCCEEDED(r->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
            lstrcpynW(s->path, path, sizeof(s->path)/sizeof(s->path[0]));
            CoTaskMemFree(path);
            ok = 1;
        }
        r->Release();
    }
    d->Release();
    return ok;
}

static DWORD WINAPI pickthread(void *arg)
{
    W32Pick *s  = (W32Pick *)arg;
    HRESULT  co = CoInitializeEx(0, COINIT_APARTMENTTHREADED);
    RECT     r  = {};
    HWND     ow = 0;
    if (s->main && GetWindowRect(s->main, &r)) {
        ow = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP,
                             r.left, r.top, r.right-r.left, r.bottom-r.top,
                             0, 0, GetModuleHandleW(0), 0);
    }
    pickmsgwin = s->msgwin;
    pickfront  = 0;
    HHOOK hook = SetWindowsHookExW(WH_CBT, pickcbt, 0, GetCurrentThreadId());
    if (!pickdir(s, ow)) {
        s->path[0] = 0;
    }
    if (hook) {
        UnhookWindowsHookEx(hook);
    }
    if (ow) {
        DestroyWindow(ow);
    }
    s->done(s->ctx, (unsigned short const *)s->path);
    if (SUCCEEDED(co)) {
        CoUninitialize();
    }
    HeapFree(GetProcessHeap(), 0, s);
    return 0;
}

extern "C" int w32gui_opendir(void *p, unsigned short const *title,
                              unsigned short const *at,
                              void (*done)(void *, unsigned short const *),
                              void const *ctx, int ctxlen)
{
    W32Gui  *w = (W32Gui *)p;
    W32Pick *s = (W32Pick *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(W32Pick));
    if (!s || ctxlen>(int)sizeof(s->ctx)) {
        if (s) HeapFree(GetProcessHeap(), 0, s);
        return 0;
    }
    s->main   = w->hwnd;
    s->msgwin = w->msgwin;
    lstrcpynW(s->title, (wchar_t const *)title, sizeof(s->title)/sizeof(s->title[0]));
    lstrcpynW(s->path, (wchar_t const *)at, sizeof(s->path)/sizeof(s->path[0]));
    memcpy(s->ctx, ctx, (size_t)ctxlen);
    s->done = done;
    HANDLE t = CreateThread(0, 0, pickthread, s, 0, 0);
    if (!t) {
        HeapFree(GetProcessHeap(), 0, s);
        return 0;
    }
    CloseHandle(t);
    return 1;
}

// Opened as a folder: as a plain file name, "open" would rather run a
// program beside it of the same name and an executable extension (a
// "Game" folder next to "Game.bat"), or one found on the PATH.
extern "C" int w32gui_reveal(unsigned short const *dir)
{
    // A file: its folder, with it selected (a "Folder" open of a file
    // does nothing)
    DWORD attr = GetFileAttributesW((wchar_t const *)dir);
    if (attr!=INVALID_FILE_ATTRIBUTES && !(attr&FILE_ATTRIBUTE_DIRECTORY)) {
        PIDLIST_ABSOLUTE id = ILCreateFromPathW((wchar_t const *)dir);
        if (!id) {
            return 0;
        }
        HRESULT hr = SHOpenFolderAndSelectItems(id, 0, 0, 0);
        ILFree(id);
        return SUCCEEDED(hr);
    }
    SHELLEXECUTEINFOW e = {};
    e.cbSize  = sizeof(e);
    e.fMask   = SEE_MASK_CLASSNAME;
    e.lpClass = L"Folder";
    e.lpVerb  = L"open";
    e.lpFile  = (wchar_t const *)dir;
    e.nShow   = SW_SHOWNORMAL;
    return ShellExecuteExW(&e);
}

extern "C" int w32gui_findother(unsigned short const *cls)
{
    HWND h = FindWindowW((wchar_t const *)cls, 0);
    if (!h) {
        return 0;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    AllowSetForegroundWindow(pid);
    PostMessageW(h, RegisterWindowMessageW(L"magog-raise"), 0, 0);
    return 1;
}

// CRT startup lands here (-municode), and the core takes over.
extern "C" void magog_main();

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    magog_main();
    return 0;
}


#else  // the core's side, included by main_win32.cpp


static_assert((i32)W32IN_MOVE==(i32)INPUT_MOVE && (i32)W32IN_OTHER==(i32)INPUT_OTHER);

static void hookinput(void *g, int kind)  { gui_input((Gui *)g, kind); }
static void hookwake(void *p)
{
    Gui *g = (Gui *)p;
    if (g->sched.inframe) {
        g->wakelater = 1;  // a COM call's reentry inside a frame
        scheddirty(&g->sched);
        return;
    }
    gui_wake(g);
}
static void hookforce(void *g)            { gui_force((Gui *)g); }
static void hookframe(void *g)            { gui_frame((Gui *)g); }
static void hookscale(void *g, float s)   { gui_scale((Gui *)g, s); }
static void hookminimized(void *g, int m) { gui_minimized((Gui *)g, m); }
static void hookclose(void *g)            { gui_close((Gui *)g); }
static void hooksystheme(void *g, int d)  { gui_systheme((Gui *)g, d); }
static void hookraise(void *g)            { gui_raise((Gui *)g); }
static void hookfocus(void *g, int on)    { gui_focus((Gui *)g, on); }
static void hookclip(void *p)
{
    Gui *g = (Gui *)p;
    if (g->sched.inframe) {
        g->cliplater = 1;
        scheddirty(&g->sched);
        return;
    }
    gui_clip(g);
}

static WinGeom fromgeom(int const *geom)
{
    WinGeom r = {};
    r.box = {geom[GEOM_X], geom[GEOM_Y], geom[GEOM_W], geom[GEOM_H]};
    r.max = geom[GEOM_MAX];
    r.ok  = geom[GEOM_OK];
    return r;
}

static void hookplaced(void *g, int const *geom)
{
    gui_placed((Gui *)g, fromgeom(geom));
}

static void hooktick(void *p)
{
    Gui *g = (Gui *)p;
    g->sched.now = os_ticks(g->os);
    if (schedtimer(&g->sched)) {
        gui_timer(g);
    }
    if (scheddue(&g->sched)) {
        gui_frame(g);
    }
}

static i32 os_guidisplays(Os *, WinBox *out, i32 max)
{
    int xywh[4*16];
    int n = w32gui_displays(xywh, max<16 ? max : 16);
    for (int i = 0; i < n; i++) {
        out[i] = {xywh[4*i], xywh[4*i+1], xywh[4*i+2], xywh[4*i+3]};
    }
    return n;
}

// A geometry fitted to the displays as they are now (place.cpp), as
// GEOM_* for the edge.
static void fitgeom(Os *os, WinGeom g, int *geom)
{
    WinBox disp[16];
    i32    n = os_guidisplays(os, disp, countof(disp));
    WinBox b = g.ok ? placewindow(g.box, disp, n) : g.box;
    geom[GEOM_X]   = b.x;
    geom[GEOM_Y]   = b.y;
    geom[GEOM_W]   = b.w;
    geom[GEOM_H]   = b.h;
    geom[GEOM_MAX] = g.max;
    geom[GEOM_OK]  = g.ok;
}

static WinGeom os_guiwhere(Os *os)
{
    int geom[GEOM_COUNT] = {};
    return os->gui && w32gui_where(os->gui, geom) ? fromgeom(geom) : WinGeom{};
}

static void os_guiplace(Os *os, WinGeom g)
{
    int geom[GEOM_COUNT];
    fitgeom(os, g, geom);
    if (os->gui) {
        w32gui_place(os->gui, geom);
    }
}

static void os_wake(Os *os)
{
    // Any thread, while the UI thread may clear it: loaded once
    void *w = __atomic_load_n(&os->gui, __ATOMIC_ACQUIRE);
    if (w) {
        w32gui_wake(w);  // never freed, so a stale one is still safe
    }
}

// Another magog's window for this data folder: raised, and 1.
static b32 os_guiother(Os *, Arena scratch, Str cls)
{
    return w32gui_findother((unsigned short *)towide(&scratch, cls).data);
}

// Opening the window draws frames at once (WM_SIZE), which start over
// the frame arena: nothing from it may be held across os_guiopen. So
// the strings are widened onto the stack.
static b32 os_guiopen(Os *os, Gui *g, Str title, Str cls)
{
    alignas(16) byte mem[1<<10];
    Arena t = {mem, mem+countof(mem)};
    unsigned short *wtitle = (unsigned short *)towide(&t, title).data;
    unsigned short *wcls   = (unsigned short *)towide(&t, cls).data;
    WinGeom at = g->geom;
    if (!at.ok) {
        WinBox d = {};
        os_guidisplays(os, &d, 1);
        at = firstgeom(d, w32gui_scale0());
    }
    int geom[GEOM_COUNT];
    fitgeom(os, at, geom);
    W32Hooks h = {};
    h.gui       = g;
    h.input     = hookinput;
    h.wake      = hookwake;
    h.force     = hookforce;
    h.tick      = hooktick;
    h.frame     = hookframe;
    h.scale     = hookscale;
    h.minimized = hookminimized;
    h.close     = hookclose;
    h.systheme  = hooksystheme;
    h.placed    = hookplaced;
    h.raise     = hookraise;
    h.focus     = hookfocus;
    h.clip      = hookclip;
    os->gui = w32gui_open(&h, wtitle, wcls, geom);
    if (!os->gui) {
        return 0;
    }
    gui_systheme(g, w32gui_systheme(os->gui));  // the title bar before it shows
    w32gui_show(os->gui);
    return 1;
}

static b32  os_guiwait(Os *os, i64 us)       { return w32gui_wait(os->gui, us); }
static void os_guinewframe(Os *os)           { w32gui_newframe(os->gui); }
static void os_guipresent(Os *os, b32 present, u32 clear)
{
    w32gui_present(os->gui, present, clear);
}
static i64  os_guirefresh(Os *os)            { return w32gui_refresh(os->gui); }
static void os_guikeyrepeat(Os *os, f32 *delay, f32 *interval)
{
    w32gui_keyrepeat(os->gui, delay, interval);
}
static void os_guiraise(Os *os)              { if (os->gui) w32gui_raise(os->gui); }
static void os_guiflash(Os *os)              { if (os->gui) w32gui_flash(os->gui); }
static b32  os_guifocused(Os *os)            { return os->gui && w32gui_focused(os->gui); }
static b32  os_guitheme(Os *os, b32 dark)    { return os->gui && w32gui_theme(os->gui, dark); }
static void os_guiclose(Os *os)
{
    if (os->gui) {
        w32gui_close(os->gui);
        __atomic_store_n(&os->gui, (void *)0, __ATOMIC_RELEASE);
    }
}
static void os_guiclipwatch(Os *os, b32 on)
{
    if (os->gui) w32gui_clipwatch(os->gui, on);
}

static void os_guititle(Os *os, Str title)
{
    alignas(16) byte mem[1<<10];
    Arena t = {mem, mem+countof(mem)};
    if (!os->gui) return;
    w32gui_title(os->gui, (unsigned short *)towide(&t, title).data);
}

static b32 os_guireveal(Os *, Arena scratch, Str dir)
{
    dir = clone(&scratch, dir);  // not the caller's to change
    for (iz i = 0; i < dir.len; i++) {
        dir.data[i] = dir.data[i]=='/' ? '\\' : dir.data[i];
    }
    return w32gui_reveal((unsigned short *)towide(&scratch, dir).data);
}

// The folder picker's answer, on its thread: as UTF-8 with forward
// slashes, handed to the core, which posts it to the GUI thread.
static void pickdone(void *ctx, unsigned short const *path)
{
    Gui *g = *(Gui **)ctx;
    iz   n = 0;
    for (; path[n]; n++) {}
    alignas(16) static byte mem[1<<17];  // one picker at a time
    Arena a = {mem, mem+countof(mem)};
    Str   s = fromwide(&a, (c16 *)path, n);
    for (iz i = 0; i < s.len; i++) {
        s.data[i] = s.data[i]=='\\' ? '/' : s.data[i];
    }
    gui_picked(g, s, 0);
}

static b32 os_guipickdir(Os *os, Gui *g, Arena scratch, Str title, Str at)
{
    for (iz i = 0; i < at.len; i++) {
        at.data[i] = at.data[i]=='/' ? '\\' : at.data[i];
    }
    unsigned short *wt = (unsigned short *)towide(&scratch, title).data;
    unsigned short *wa = (unsigned short *)towide(&scratch, at).data;
    return w32gui_opendir(os->gui, wt, wa, pickdone, &g, sizeof(g));
}

#endif
