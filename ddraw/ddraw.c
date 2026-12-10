/* ddraw.dll for Dracula: Resurrection (2000) on modern Windows.
 *
 * The game draws everything itself into a 640x480 16-bit buffer and only
 * needs DirectDraw to show it: a primary surface with one back buffer,
 * Lock/Unlock, Flip, a colour-fill Blt, WaitForVerticalBlank, and
 * GetPixelFormat (also asked by smackw32.dll). This file implements that
 * much of DirectDraw 1 on plain memory and shows the front buffer in the
 * game's window with GDI, scaled to the window at 4:3. No display mode
 * change, no Direct3D.
 *
 * The game reads the mouse as relative motion: every frame it calls
 * GetCursorPos, takes the distance from the screen centre, and puts the
 * cursor back with SetCursorPos (it draws its own pointer). Those two imports
 * of the exe are redirected here. While the game "has" the mouse, the real
 * cursor is kept in the window and its movement in desktop pixels is handed
 * to the game; otherwise the game sees no movement and the cursor is free.
 * Full screen: the game has the mouse while it is the active window.
 * Window: click in the picture to give it the mouse, Ctrl+Alt to take it back.
 *
 * When it loses focus the game minimises itself (CloseWindow) and pauses
 * until it is activated again; it then creates DirectDraw anew.
 *
 * ddraw.ini next to the game (all optional):
 *   [ddraw]
 *   fullscreen=1     1 = borderless full screen, 0 = window (Alt+Enter switches)
 *   scale=0          window size as a multiple of 640x480 (0 = largest that fits)
 *   smooth=1         1 = smooth scaling, 0 = sharp pixels
 *   fps=60           Flip/vertical blank rate (0 = no limit)
 *   mouse=100        mouse speed in percent
 *   log=0            1 = write ddraw.log
 */
#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define INITGUID
#include <windows.h>
#include <mmsystem.h>
#include <ddraw.h>
#include <stdio.h>
#include <stdarg.h>
#include "coop.h"
#include "widescreen.h"
#include "update.h"

#ifdef COOP_TEST   /* test/ddraw_test.dll: runs on a hidden desktop; never touch the user's mouse */
#define ClipCursor(r) TRUE
void test_mute(void);
void t_shot(const WORD *buf, int w);
#endif

/* ---------------------------------------------------------------- settings */
static int cfg_fullscreen = 1, cfg_scale = 0, cfg_smooth = 1, cfg_fps = 60, cfg_mouse = 100, cfg_log = 0, cfg_wide = 1;
static int cfg_background, cfg_x = -1, cfg_y = -1;
static FILE *logf;

static void dlog(const char *fmt, ...) {
    va_list ap;
    if (!cfg_log) return;
#ifdef COOP_TEST
    if (!logf) logf = fopen("ddraw.log", "a");   /* tests: a restarted game adds to it */
#else
    if (!logf) logf = fopen("ddraw.log", "w");
#endif
    if (!logf) return;
    va_start(ap, fmt);
    vfprintf(logf, fmt, ap);
    va_end(ap);
    fflush(logf);
}

static void load_settings(void) {
    char ini[MAX_PATH], *p;
    GetModuleFileNameA(NULL, ini, MAX_PATH);
    if ((p = strrchr(ini, '\\'))) strcpy(p + 1, "ddraw.ini");
    cfg_fullscreen = GetPrivateProfileIntA("ddraw", "fullscreen", 1, ini);
    cfg_scale = GetPrivateProfileIntA("ddraw", "scale", 0, ini);
    cfg_smooth = GetPrivateProfileIntA("ddraw", "smooth", 1, ini);
    cfg_fps = GetPrivateProfileIntA("ddraw", "fps", 60, ini);
    cfg_mouse = GetPrivateProfileIntA("ddraw", "mouse", 100, ini);
    cfg_log = GetPrivateProfileIntA("ddraw", "log", 0, ini);
    cfg_wide = GetPrivateProfileIntA("ddraw", "widescreen", 1, ini);
    cfg_background = GetPrivateProfileIntA("ddraw", "background", 0, ini);
    cfg_x = GetPrivateProfileIntA("ddraw", "x", -1, ini);
    cfg_y = GetPrivateProfileIntA("ddraw", "y", -1, ini);
}

/* ---------------------------------------------------------------- objects */
typedef struct Surf Surf;
typedef struct DD { IDirectDrawVtbl *lpVtbl; LONG ref; } DD;
typedef struct Pal { IDirectDrawPaletteVtbl *lpVtbl; LONG ref; PALETTEENTRY e[256]; } Pal;
struct Surf {
    IDirectDrawSurfaceVtbl *lpVtbl;
    LONG ref;
    DWORD caps;
    int w, h, pitch;
    HBITMAP dib;            /* the pixels live in a DIB section (GetDC works) */
    void *bits;
    HDC dc;                 /* while GetDC is out */
    HGDIOBJ old;
    Surf *back;             /* primary: its back buffer */
    Surf *front;            /* back buffer: its primary */
    Pal *pal;
    DDCOLORKEY srckey;
    int has_srckey;
};

static IDirectDrawVtbl dd_vtbl;
static IDirectDrawSurfaceVtbl surf_vtbl;
static IDirectDrawPaletteVtbl pal_vtbl;

static HWND game_wnd;
static WNDPROC game_proc;
static int mode_w = 640, mode_h = 480, mode_set;
static Surf *primary;
int ddraw_flip_count;          /* page flips so far (co-op runs once per frame) */
/* how the installer recognises our ddraw.dll (both builds) */
__attribute__((used)) static const char fix_marker[] = "DraculaFix ddraw.dll 1.0";
static RECT pic;            /* where the picture is in the client area */
static RECT gpic;           /* ... and the game's own 640x480 part of it (the middle when widescreen) */
static int pres_w = 640;    /* width of the picture shown: 640, or wider for widescreen */
static int present_kind;    /* 1: a page flip, 2: a movie frame, 0: a repaint */
static WORD *wide_frame;    /* the composed widescreen picture */
static DWORD last_movie_tick;   /* when a movie frame was last shown */
static int movie_count;         /* movies shown so far */
static int windowed;

/* 16-bit 565, the format the game asks for */
static void fill_pf(DDPIXELFORMAT *pf) {
    memset(pf, 0, sizeof *pf);
    pf->dwSize = sizeof *pf;
    pf->dwFlags = DDPF_RGB;
    pf->dwRGBBitCount = 16;
    pf->dwRBitMask = 0xF800;
    pf->dwGBitMask = 0x07E0;
    pf->dwBBitMask = 0x001F;
}

static struct { BITMAPINFOHEADER h; DWORD masks[3]; } bmi565;

static void init_bmi(int w, int h) {
    memset(&bmi565, 0, sizeof bmi565);
    bmi565.h.biSize = sizeof bmi565.h;
    bmi565.h.biWidth = w;
    bmi565.h.biHeight = -h;            /* top-down */
    bmi565.h.biPlanes = 1;
    bmi565.h.biBitCount = 16;
    bmi565.h.biCompression = BI_BITFIELDS;
    bmi565.masks[0] = 0xF800; bmi565.masks[1] = 0x07E0; bmi565.masks[2] = 0x001F;
}

static Surf *surf_new(int w, int h, DWORD caps) {
    Surf *s = (Surf *)calloc(1, sizeof *s);
    s->lpVtbl = &surf_vtbl;
    s->ref = 1;
    s->caps = caps;
    s->w = w; s->h = h;
    s->pitch = (w * 2 + 3) & ~3;
    init_bmi(s->pitch / 2, h);
    s->dib = CreateDIBSection(NULL, (BITMAPINFO *)&bmi565, DIB_RGB_COLORS, &s->bits, NULL, 0);
    if (!s->dib) { free(s); return NULL; }
    memset(s->bits, 0, (size_t)s->pitch * h);
    return s;
}

static void surf_free(Surf *s) {
    if (s->dc) { SelectObject(s->dc, s->old); DeleteDC(s->dc); }
    if (s->dib) DeleteObject(s->dib);
    if (s->pal) s->pal->lpVtbl->Release((IDirectDrawPalette *)s->pal);
    if (s == primary) primary = NULL;
    free(s);
}

/* ---------------------------------------------------------------- showing */
static void update_pic(void) {
    RECT c;
    int cw, ch, w, h;
    if (!game_wnd || !GetClientRect(game_wnd, &c)) return;
    cw = c.right; ch = c.bottom;
    if (cw <= 0 || ch <= 0) { SetRectEmpty(&pic); return; }
    /* largest rectangle of the picture's shape (4:3, or wider), centred */
    if ((long long)cw * mode_h > (long long)ch * pres_w) { h = ch; w = ch * pres_w / mode_h; }
    else { w = cw; h = cw * mode_h / pres_w; }
    pic.left = (cw - w) / 2; pic.top = (ch - h) / 2;
    pic.right = pic.left + w; pic.bottom = pic.top + h;
    gpic = pic;
    gpic.left = pic.left + (int)((long long)w * ((pres_w - mode_w) / 2) / pres_w);
    gpic.right = gpic.left + (int)((long long)w * mode_w / pres_w);
}

/* log=1: once a second, how many pictures the game showed (page flips, and
 * frames drawn straight into the screen: movies) and the longest gap */
static void count_frame(int direct) {
    static LARGE_INTEGER f, start, last;
    static int flips, directs;
    static double worst;
    LARGE_INTEGER now;
    double gap;
    if (!cfg_log) return;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&now);
    if (!start.QuadPart) start = last = now;
    gap = (double)(now.QuadPart - last.QuadPart) * 1000.0 / f.QuadPart;
    if (gap > worst) worst = gap;
    last = now;
    if (direct) directs++; else flips++;
    if (now.QuadPart - start.QuadPart >= f.QuadPart) {
        double secs = (double)(now.QuadPart - start.QuadPart) / f.QuadPart;
        dlog("fps %5.1f (page flips %d, movie frames %d), longest gap %.0f ms\n",
             (flips + directs) / secs, flips, directs, worst);
        start = now; flips = directs = 0; worst = 0;
    }
}

static void present(void) {
    HDC dc;
    RECT c;
    if (!game_wnd || !primary || IsIconic(game_wnd)) return;
    update_pic();
    if (pic.right <= pic.left) return;
    dc = GetDC(game_wnd);
    if (!dc) return;
    GetClientRect(game_wnd, &c);
    /* black bars */
    if (pic.left > 0 || pic.top > 0) {
        HBRUSH b = (HBRUSH)GetStockObject(BLACK_BRUSH);
        RECT r;
        SetRect(&r, 0, 0, c.right, pic.top); FillRect(dc, &r, b);
        SetRect(&r, 0, pic.bottom, c.right, c.bottom); FillRect(dc, &r, b);
        SetRect(&r, 0, pic.top, pic.left, pic.bottom); FillRect(dc, &r, b);
        SetRect(&r, pic.right, pic.top, c.right, pic.bottom); FillRect(dc, &r, b);
    }
    {
        const void *bits = primary->bits;
        int bw = primary->pitch / 2, sw = primary->w;
        static int last_pano, last_movie;
        if (present_kind) {
            last_pano = present_kind == 1 && wide_panorama_this_frame();
            last_movie = present_kind == 2;
            if (last_movie) {   /* a movie frame; more than a second after the last one: a new movie */
                if (GetTickCount() - last_movie_tick > 1000) movie_count++;
                last_movie_tick = GetTickCount();
            }
        }
        if (primary->w == 640 && primary->h == 480) {
            /* the picture shown is composed apart from the game's surfaces: widescreen
             * sides (the wide panorama render, or a glow), then the co-op overlay */
            int w = pres_w > 640 ? pres_w : 640;
            static int frame_w;
            if (!wide_frame || frame_w < w) {
                free(wide_frame);
                wide_frame = (WORD *)calloc((size_t)w * 480, sizeof(WORD));
                frame_w = w;
            }
            if (wide_frame) {
                if (w > 640) wide_compose((const WORD *)primary->bits, primary->pitch / 2, wide_frame, w, 480, last_pano);
                else {
                    int y;
                    for (y = 0; y < 480; y++)
                        memcpy(wide_frame + y * 640, (const BYTE *)primary->bits + y * primary->pitch, 640 * 2);
                }
                if (!last_movie) { coop_overlay(wide_frame, w, 480); update_overlay(wide_frame, w, 480); }
                else coop_movie_overlay(wide_frame, w, 480);
#ifdef COOP_TEST
                t_shot(wide_frame, w);
#endif
                bits = wide_frame; bw = sw = w;
            }
        }
        init_bmi(bw, primary->h);
        if (cfg_smooth && (pic.right - pic.left != sw || pic.bottom - pic.top != primary->h)) {
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, NULL);
        } else SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, pic.left, pic.top, pic.right - pic.left, pic.bottom - pic.top,
                      0, 0, sw, primary->h, bits, (BITMAPINFO *)&bmi565, DIB_RGB_COLORS, SRCCOPY);
    }
    ReleaseDC(game_wnd, dc);
}

/* frame pacing: Flip and WaitForVerticalBlank wait for the next tick */
static LARGE_INTEGER qpf, next_tick;
static void wait_tick(void) {
    LARGE_INTEGER now;
    LONGLONG period;
    if (cfg_fps <= 0) return;
    if (!qpf.QuadPart) { QueryPerformanceFrequency(&qpf); timeBeginPeriod(1); }
    period = qpf.QuadPart / cfg_fps;
    QueryPerformanceCounter(&now);
    if (next_tick.QuadPart == 0 || now.QuadPart - next_tick.QuadPart > period) next_tick = now;
    while (now.QuadPart < next_tick.QuadPart) {
        LONGLONG left_ms = (next_tick.QuadPart - now.QuadPart) * 1000 / qpf.QuadPart;
        if (left_ms > 1) Sleep((DWORD)(left_ms - 1)); else Sleep(0);
        QueryPerformanceCounter(&now);
    }
    next_tick.QuadPart += period;
}

/* game screen position -> client position */
static void to_client(POINT *p) {
    int w = gpic.right - gpic.left, h = gpic.bottom - gpic.top;
    p->x = gpic.left + (int)(((long long)p->x * w + w / 2) / mode_w);
    p->y = gpic.top + (int)(((long long)p->y * h + h / 2) / mode_h);
}

static BOOL (WINAPI *real_GetCursorPos)(LPPOINT);
static BOOL (WINAPI *real_SetCursorPos)(int, int);

/* ---------------------------------------------------------------- the window */
static int active;          /* the game's window is the active one */
static int captured;        /* the game has the mouse */
static POINT game_centre = { 320, 240 };   /* where the game last put its cursor */
static POINT real_centre;   /* ... and where that is on the desktop */

static void clip_mouse(void) {
    if (captured && game_wnd) {
        RECT r = pic;
        MapWindowPoints(game_wnd, NULL, (POINT *)&r, 2);
        ClipCursor(&r);
    } else ClipCursor(NULL);
}

/* the real cursor to the game's cursor position */
static void centre_cursor(void) {
    POINT p = game_centre;
    to_client(&p);
    ClientToScreen(game_wnd, &p);
    real_centre = p;
    real_SetCursorPos(p.x, p.y);
}

static void set_capture(int on) {
    if (!game_wnd || !mode_set) on = 0;
#ifdef COOP_TEST
    on = 0;
#endif
    if (on == captured) return;
    captured = on;
    dlog("mouse %s\n", on ? "captured" : "released");
    if (on) {
        while (ShowCursor(FALSE) >= 0) ;
        centre_cursor();
    } else {
        while (ShowCursor(TRUE) < 0) ;
    }
    clip_mouse();
}

/* full screen: the game has the mouse whenever it is active; window: only after a click */
static void update_capture(void) {
    if (!active) set_capture(0);
    else if (!windowed) set_capture(1);
}

static void place_window(void) {
    HMONITOR mon;
    MONITORINFO mi;
    UINT act = GetForegroundWindow() == game_wnd ? 0 : SWP_NOACTIVATE;
    if (!game_wnd) return;
    mon = MonitorFromWindow(game_wnd, MONITOR_DEFAULTTOPRIMARY);
    mi.cbSize = sizeof mi;
    GetMonitorInfoA(mon, &mi);
    pres_w = mode_w;
    if (cfg_wide && mode_w == 640 && mode_h == 480) {   /* widescreen: as wide as the monitor's shape */
        int mw = mi.rcMonitor.right - mi.rcMonitor.left, mh = mi.rcMonitor.bottom - mi.rcMonitor.top;
        int w = mh > 0 ? (int)((long long)mode_h * mw / mh) & ~1 : mode_w;
        pres_w = w < mode_w ? mode_w : w > 2 * mode_w ? 2 * mode_w : w;
    }
    wide_set_width(pres_w);
    coop_set_side((pres_w - mode_w) / 2);
    if (!windowed) {
        SetWindowLongA(game_wnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowLongA(game_wnd, GWL_EXSTYLE, GetWindowLongA(game_wnd, GWL_EXSTYLE) & ~(WS_EX_WINDOWEDGE | WS_EX_TOPMOST));
        SetWindowPos(game_wnd, HWND_NOTOPMOST, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW | act);
    } else {
        DWORD style = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
        int ww = mi.rcWork.right - mi.rcWork.left, wh = mi.rcWork.bottom - mi.rcWork.top;
        int k = cfg_scale;
        RECT r;
        if (k <= 0) {
            for (k = 1; ; k++) {
                SetRect(&r, 0, 0, pres_w * (k + 1), mode_h * (k + 1));
                AdjustWindowRect(&r, style, FALSE);
                if (r.right - r.left > ww || r.bottom - r.top > wh) break;
            }
        }
        SetRect(&r, 0, 0, pres_w * k, mode_h * k);
        AdjustWindowRect(&r, style, FALSE);
        SetWindowLongA(game_wnd, GWL_STYLE, style);
        SetWindowLongA(game_wnd, GWL_EXSTYLE, GetWindowLongA(game_wnd, GWL_EXSTYLE) & ~WS_EX_TOPMOST);
        SetWindowPos(game_wnd, HWND_NOTOPMOST,
                     cfg_x >= 0 ? mi.rcWork.left + cfg_x : mi.rcWork.left + (ww - (r.right - r.left)) / 2,
                     cfg_y >= 0 ? mi.rcWork.top + cfg_y : mi.rcWork.top + (wh - (r.bottom - r.top)) / 2,
                     r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW | act);
    }
    update_pic();
    active = GetForegroundWindow() == game_wnd;   /* it may have been activated before we watched */
    if (windowed) set_capture(0);
    update_capture();
    clip_mouse();
    present();
}

/* the game ignores WM_CLOSE (it only quits from its own menu), so closing
 * the window from the taskbar, the title bar or Alt+F4 ends it here */
static void quit_game(void) {
    dlog("window closed: quitting\n");
    coop_leave();
    ClipCursor(NULL);
    while (ShowCursor(TRUE) < 0) ;
    if (logf) fclose(logf), logf = NULL;
    ExitProcess(0);
}

/* an update was put in place (update.c): the same game again, with the new ddraw.dll */
void ddraw_restart(void) {
    char exe[MAX_PATH], dir[MAX_PATH], *p;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    dlog("update: starting the game again\n");
    coop_leave();
    ClipCursor(NULL);
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    snprintf(dir, sizeof dir, "%s", exe);
    if ((p = strrchr(dir, '\\'))) *p = 0;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (game_wnd) ShowWindow(game_wnd, SW_HIDE);   /* out of the way of the new one */
    if (CreateProcessA(exe, GetCommandLineA(), NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (logf) fclose(logf), logf = NULL;
    ExitProcess(0);
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if ((msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_CHAR) && coop_key(msg, wp, lp))
        return 0;   /* co-op: the joiner's own keys are not the game's */
    switch (msg) {
    case WM_CLOSE:
        quit_game();
        return 0;
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_CLOSE) { quit_game(); return 0; }
        break;
    case WM_SYSKEYDOWN:
        if (wp == VK_F4) { quit_game(); return 0; }
        if (wp == VK_RETURN && (lp & (1 << 29))) {
            if (!(lp & (1 << 30))) { windowed = !windowed; place_window(); }
            return 0;
        }
        /* fall through */
    case WM_KEYDOWN:
        /* Ctrl+Alt: the window gives the mouse back */
        if (windowed && captured && (wp == VK_CONTROL || wp == VK_MENU) &&
            (GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_MENU) & 0x8000))
            set_capture(0);
        break;
    case WM_SYSCHAR:
        if (wp == VK_RETURN) return 0;
        break;
    case WM_SIZE:
    case WM_MOVE:
        update_pic();
        clip_mouse();
        if (captured) centre_cursor();
        present();
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        present();
        break;
    case WM_ACTIVATE:
        active = LOWORD(wp) != WA_INACTIVE && !HIWORD(wp);
        dlog("WM_ACTIVATE %d\n", active);
        update_capture();
        break;
    case WM_ACTIVATEAPP:
        dlog("WM_ACTIVATEAPP %d\n", (int)wp);
        if (!wp) { active = 0; update_capture(); }
        if (!wp && cfg_background) return 0;   /* background=1: the game does not pause when another window is in front */
        break;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN:
        /* the click that gives a window the mouse is not passed to the game */
        if (windowed && active && !captured && mode_set) {
            POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) };
            if (PtInRect(&pic, p)) { set_capture(1); return 0; }
        }
        if (msg == WM_LBUTTONDOWN) update_click();   /* the menu's "update" line */
        /* fall through */
    case WM_MOUSEMOVE: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
    case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN: case WM_MBUTTONUP: case WM_MBUTTONDBLCLK:
        if (mode_set) {
            if (!captured) return 0;   /* a free cursor passing over the window */
            lp = MAKELPARAM(game_centre.x, game_centre.y);
        }
        break;
    }
    return CallWindowProcA(game_proc, hwnd, msg, wp, lp);
}

/* ---------------------------------------------------------------- the exe's imports */
/* GetCursorPos: the game's last position plus how far the real cursor moved
 * since then (in desktop pixels, like on the original 640x480 screen) */
static BOOL WINAPI my_GetCursorPos(LPPOINT p) {
    POINT r;
    if (!game_wnd || !mode_set) return real_GetCursorPos(p);
    coop_input_tick();   /* co-op joiner: the host's view, cursor and clicks */
    *p = game_centre;
    if (coop_p2_has_mouse()) {   /* co-op joiner: the mouse plays player 2, the game's cursor follows the host */
        if (captured && real_GetCursorPos(&r))
            coop_p2_mouse_move((r.x - real_centre.x) * cfg_mouse / 100, (r.y - real_centre.y) * cfg_mouse / 100);
        return TRUE;
    }
    if (captured && !coop_freeze_mouse() && real_GetCursorPos(&r)) {   /* held while a co-op vote is open */
        p->x += (r.x - real_centre.x) * cfg_mouse / 100;
        p->y += (r.y - real_centre.y) * cfg_mouse / 100;
    }
    return TRUE;
}

static BOOL WINAPI my_SetCursorPos(int x, int y) {
    if (!game_wnd || !mode_set) return real_SetCursorPos(x, y);
    game_centre.x = x; game_centre.y = y;
    if (captured) centre_cursor();
    return TRUE;
}

/* CloseWindow: the game minimising itself when it loses focus. A window
 * stays where it is (paused); full screen goes to the taskbar without
 * activating anything else. */
static BOOL WINAPI my_CloseWindow(HWND hwnd) {
    dlog("game minimises (%s)\n", windowed ? "kept as a window" : "full screen");
    if (hwnd == game_wnd && windowed) return TRUE;
    return ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
}

static void patch_import(HMODULE mod, const char *dll, const char *name, void *repl) {
    BYTE *base = (BYTE *)mod;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY *d = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    IMAGE_IMPORT_DESCRIPTOR *imp;
    if (!d->VirtualAddress) return;
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + d->VirtualAddress); imp->Name; imp++) {
        IMAGE_THUNK_DATA *names, *addrs;
        if (lstrcmpiA((char *)(base + imp->Name), dll)) continue;
        names = (IMAGE_THUNK_DATA *)(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        addrs = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; names++, addrs++) {
            IMAGE_IMPORT_BY_NAME *ibn;
            DWORD old;
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            ibn = (IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData);
            if (strcmp((char *)ibn->Name, name)) continue;
            VirtualProtect(&addrs->u1.Function, sizeof(void *), PAGE_READWRITE, &old);
            addrs->u1.Function = (ULONG_PTR)repl;
            VirtualProtect(&addrs->u1.Function, sizeof(void *), old, &old);
            dlog("hooked %s!%s\n", dll, name);
        }
    }
}

#ifdef COOP_TEST   /* which files the game looks for */
static HANDLE WINAPI t_CreateFileA(LPCSTR n, DWORD a, DWORD sh, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t) {
    HANDLE h = CreateFileA(n, a, sh, sa, c, f, t);
    dlog("CreateFile %s -> %s\n", n, h == INVALID_HANDLE_VALUE ? "no" : "ok");
    return h;
}
static HANDLE WINAPI t_FindFirstFileA(LPCSTR n, LPWIN32_FIND_DATAA d) {
    HANDLE h = FindFirstFileA(n, d);
    dlog("FindFirstFile %s -> %s\n", n, h == INVALID_HANDLE_VALUE ? "no" : "ok");
    return h;
}
#endif

static void hook_imports(void) {
    HMODULE exe = GetModuleHandleA(NULL);
    patch_import(exe, "USER32.dll", "GetCursorPos", (void *)my_GetCursorPos);
    patch_import(exe, "USER32.dll", "SetCursorPos", (void *)my_SetCursorPos);
    patch_import(exe, "USER32.dll", "CloseWindow", (void *)my_CloseWindow);
#ifdef COOP_TEST
    test_mute();
    patch_import(exe, "KERNEL32.dll", "CreateFileA", (void *)t_CreateFileA);
    patch_import(exe, "KERNEL32.dll", "FindFirstFileA", (void *)t_FindFirstFileA);
#endif
    coop_install(patch_import, dlog);
    update_start(dlog);
    if (cfg_wide) wide_install(patch_import);
}

/* ---------------------------------------------------------------- for co-op (coop.c) */
HWND ddraw_window(void) { return game_wnd; }
int ddraw_in_movie(void) { return GetTickCount() - last_movie_tick < 400; }
int ddraw_movie_count(void) { return movie_count; }

/* a key the host's game took, given to ours as if typed */
void ddraw_game_key(UINT msg, WPARAM wp, LPARAM lp) {
    if (game_wnd && game_proc) CallWindowProcA(game_proc, game_wnd, msg, wp, lp);
}

/* a window of ours over the game (host / join): the mouse is free meanwhile */
void ddraw_dialog_mode(int on) {
    if (on) { set_capture(0); ClipCursor(NULL); }
    else { active = GetForegroundWindow() == game_wnd; update_capture(); }
}

/* ================================================================ IDirectDraw */
#define THIS_DD DD *This = (DD *)iface

static HRESULT WINAPI dd_QueryInterface(IDirectDraw *iface, REFIID riid, void **out) {
    THIS_DD;
    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IDirectDraw)) {
        This->ref++; *out = This; return S_OK;
    }
    dlog("DirectDraw QueryInterface: unsupported interface\n");
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI dd_AddRef(IDirectDraw *iface) { THIS_DD; return ++This->ref; }
static ULONG WINAPI dd_Release(IDirectDraw *iface) {
    THIS_DD;
    LONG r = --This->ref;
    if (r == 0) { ClipCursor(NULL); free(This); }
    return r;
}
static HRESULT WINAPI dd_Compact(IDirectDraw *iface) { return DD_OK; }
static HRESULT WINAPI dd_CreateClipper(IDirectDraw *iface, DWORD f, LPDIRECTDRAWCLIPPER *c, IUnknown *o) {
    dlog("CreateClipper (not supported)\n");
    return DDERR_UNSUPPORTED;
}
static HRESULT WINAPI dd_CreatePalette(IDirectDraw *iface, DWORD flags, LPPALETTEENTRY e, LPDIRECTDRAWPALETTE *out, IUnknown *o) {
    Pal *p = (Pal *)calloc(1, sizeof *p);
    p->lpVtbl = &pal_vtbl; p->ref = 1;
    if (e) memcpy(p->e, e, sizeof p->e);
    *out = (IDirectDrawPalette *)p;
    return DD_OK;
}
static HRESULT WINAPI dd_CreateSurface(IDirectDraw *iface, LPDDSURFACEDESC d, LPDIRECTDRAWSURFACE *out, IUnknown *o) {
    DWORD caps = (d->dwFlags & DDSD_CAPS) ? d->ddsCaps.dwCaps : 0;
    Surf *s;
    dlog("CreateSurface flags %lx caps %lx %ldx%ld back %ld\n", d->dwFlags, caps, d->dwWidth, d->dwHeight, d->dwBackBufferCount);
    if (caps & DDSCAPS_PRIMARYSURFACE) {
        s = surf_new(mode_w, mode_h, (caps & ~DDSCAPS_SYSTEMMEMORY) | DDSCAPS_FRONTBUFFER | DDSCAPS_VISIBLE | DDSCAPS_VIDEOMEMORY);
        if (!s) return DDERR_OUTOFMEMORY;
        if ((d->dwFlags & DDSD_BACKBUFFERCOUNT) && d->dwBackBufferCount >= 1) {
            s->back = surf_new(mode_w, mode_h, DDSCAPS_BACKBUFFER | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_VIDEOMEMORY);
            if (!s->back) { surf_free(s); return DDERR_OUTOFMEMORY; }
            s->back->front = s;
        }
        primary = s;
    } else {
        if (!(d->dwFlags & DDSD_WIDTH) || !(d->dwFlags & DDSD_HEIGHT)) return DDERR_INVALIDPARAMS;
        s = surf_new(d->dwWidth, d->dwHeight, caps | DDSCAPS_OFFSCREENPLAIN);
        if (!s) return DDERR_OUTOFMEMORY;
    }
    if (d->dwFlags & DDSD_CKSRCBLT) { s->srckey = d->ddckCKSrcBlt; s->has_srckey = 1; }
    *out = (IDirectDrawSurface *)s;
    return DD_OK;
}
static HRESULT WINAPI dd_DuplicateSurface(IDirectDraw *iface, LPDIRECTDRAWSURFACE s, LPDIRECTDRAWSURFACE *d) { return DDERR_UNSUPPORTED; }
static HRESULT WINAPI dd_EnumDisplayModes(IDirectDraw *iface, DWORD flags, LPDDSURFACEDESC filter, LPVOID ctx, LPDDENUMMODESCALLBACK cb) {
    static const int modes[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 } };
    int i;
    for (i = 0; i < 3; i++) {
        DDSURFACEDESC d;
        memset(&d, 0, sizeof d);
        d.dwSize = sizeof d;
        d.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
        d.dwWidth = modes[i][0]; d.dwHeight = modes[i][1];
        d.lPitch = modes[i][0] * 2;
        d.dwRefreshRate = 60;
        fill_pf(&d.ddpfPixelFormat);
        if (filter && (filter->dwFlags & DDSD_WIDTH) && filter->dwWidth != d.dwWidth) continue;
        if (filter && (filter->dwFlags & DDSD_HEIGHT) && filter->dwHeight != d.dwHeight) continue;
        if (cb(&d, ctx) == DDENUMRET_CANCEL) break;
    }
    return DD_OK;
}
static HRESULT WINAPI dd_EnumSurfaces(IDirectDraw *iface, DWORD f, LPDDSURFACEDESC d, LPVOID c, LPDDENUMSURFACESCALLBACK cb) { return DDERR_UNSUPPORTED; }
static HRESULT WINAPI dd_FlipToGDISurface(IDirectDraw *iface) { return DD_OK; }
static HRESULT WINAPI dd_GetCaps(IDirectDraw *iface, LPDDCAPS drv, LPDDCAPS hel) {
    if (drv) { DWORD n = drv->dwSize; memset(drv, 0, n); drv->dwSize = n; drv->dwCaps = DDCAPS_BLT | DDCAPS_BLTCOLORFILL; }
    if (hel) { DWORD n = hel->dwSize; memset(hel, 0, n); hel->dwSize = n; hel->dwCaps = DDCAPS_BLT | DDCAPS_BLTCOLORFILL; }
    return DD_OK;
}
static HRESULT WINAPI dd_GetDisplayMode(IDirectDraw *iface, LPDDSURFACEDESC d) {
    memset(d, 0, sizeof *d);
    d->dwSize = sizeof *d;
    d->dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
    d->dwWidth = mode_w; d->dwHeight = mode_h; d->lPitch = mode_w * 2; d->dwRefreshRate = 60;
    fill_pf(&d->ddpfPixelFormat);
    return DD_OK;
}
static HRESULT WINAPI dd_GetFourCCCodes(IDirectDraw *iface, LPDWORD n, LPDWORD c) { if (n) *n = 0; return DD_OK; }
static HRESULT WINAPI dd_GetGDISurface(IDirectDraw *iface, LPDIRECTDRAWSURFACE *s) {
    if (!primary) return DDERR_NOTFOUND;
    primary->ref++; *s = (IDirectDrawSurface *)primary; return DD_OK;
}
static HRESULT WINAPI dd_GetMonitorFrequency(IDirectDraw *iface, LPDWORD f) { *f = 60; return DD_OK; }
static HRESULT WINAPI dd_GetScanLine(IDirectDraw *iface, LPDWORD l) { *l = 0; return DD_OK; }
static HRESULT WINAPI dd_GetVerticalBlankStatus(IDirectDraw *iface, LPBOOL b) { *b = TRUE; return DD_OK; }
static HRESULT WINAPI dd_Initialize(IDirectDraw *iface, GUID *g) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI dd_RestoreDisplayMode(IDirectDraw *iface) { return DD_OK; }
static HRESULT WINAPI dd_SetCooperativeLevel(IDirectDraw *iface, HWND hwnd, DWORD flags) {
    dlog("SetCooperativeLevel %p %lx\n", hwnd, flags);
    if (hwnd && hwnd != game_wnd) {
        game_wnd = hwnd;
        game_proc = (WNDPROC)SetWindowLongA(hwnd, GWL_WNDPROC, (LONG)wnd_proc);
        hook_imports();
    }
    return DD_OK;
}
static HRESULT WINAPI dd_SetDisplayMode(IDirectDraw *iface, DWORD w, DWORD h, DWORD bpp) {
    dlog("SetDisplayMode %lux%lux%lu\n", w, h, bpp);
    if (bpp != 16) return DDERR_INVALIDMODE;
    mode_w = w; mode_h = h; mode_set = 1;
    place_window();
    return DD_OK;
}
static HRESULT WINAPI dd_WaitForVerticalBlank(IDirectDraw *iface, DWORD f, HANDLE e) { wait_tick(); return DD_OK; }

static IDirectDrawVtbl dd_vtbl = {
    dd_QueryInterface, dd_AddRef, dd_Release, dd_Compact, dd_CreateClipper, dd_CreatePalette,
    dd_CreateSurface, dd_DuplicateSurface, dd_EnumDisplayModes, dd_EnumSurfaces, dd_FlipToGDISurface,
    dd_GetCaps, dd_GetDisplayMode, dd_GetFourCCCodes, dd_GetGDISurface, dd_GetMonitorFrequency,
    dd_GetScanLine, dd_GetVerticalBlankStatus, dd_Initialize, dd_RestoreDisplayMode,
    dd_SetCooperativeLevel, dd_SetDisplayMode, dd_WaitForVerticalBlank,
};

/* ================================================================ IDirectDrawSurface */
#define THIS_S Surf *This = (Surf *)iface

static HRESULT WINAPI s_QueryInterface(IDirectDrawSurface *iface, REFIID riid, void **out) {
    THIS_S;
    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IDirectDrawSurface)) {
        This->ref++; *out = This; return S_OK;
    }
    dlog("Surface QueryInterface: unsupported interface\n");
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI s_AddRef(IDirectDrawSurface *iface) { THIS_S; return ++This->ref; }
static ULONG WINAPI s_Release(IDirectDrawSurface *iface) {
    THIS_S;
    LONG r = --This->ref;
    if (r == 0) {
        if (This->back) { This->back->front = NULL; if (--This->back->ref == 0) surf_free(This->back); }
        if (This->front) This->front->back = NULL;
        surf_free(This);
    }
    return r;
}
static HRESULT WINAPI s_AddAttachedSurface(IDirectDrawSurface *iface, LPDIRECTDRAWSURFACE a) { return DDERR_UNSUPPORTED; }
static HRESULT WINAPI s_AddOverlayDirtyRect(IDirectDrawSurface *iface, LPRECT r) { return DDERR_UNSUPPORTED; }

static int clip_rect(RECT *r, const Surf *s) {
    if (r->left < 0) r->left = 0;
    if (r->top < 0) r->top = 0;
    if (r->right > s->w) r->right = s->w;
    if (r->bottom > s->h) r->bottom = s->h;
    return r->right > r->left && r->bottom > r->top;
}

static HRESULT WINAPI s_Blt(IDirectDrawSurface *iface, LPRECT dr, LPDIRECTDRAWSURFACE src, LPRECT sr, DWORD flags, LPDDBLTFX fx) {
    THIS_S;
    RECT d;
    int x, y;
    if (dr) d = *dr; else SetRect(&d, 0, 0, This->w, This->h);
    if (flags & DDBLT_COLORFILL) {
        WORD c = fx ? (WORD)fx->dwFillColor : 0;
        if (!clip_rect(&d, This)) return DD_OK;
        for (y = d.top; y < d.bottom; y++) {
            WORD *p = (WORD *)((BYTE *)This->bits + y * This->pitch);
            for (x = d.left; x < d.right; x++) p[x] = c;
        }
    } else if (src) {
        Surf *s = (Surf *)src;
        RECT r;
        int dw, dh, sw, sh, key = -1;
        if (sr) r = *sr; else SetRect(&r, 0, 0, s->w, s->h);
        dw = d.right - d.left; dh = d.bottom - d.top; sw = r.right - r.left; sh = r.bottom - r.top;
        if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return DD_OK;
        if ((flags & DDBLT_KEYSRC) && s->has_srckey) key = (WORD)s->srckey.dwColorSpaceLowValue;
        if ((flags & DDBLT_KEYSRCOVERRIDE) && fx) key = (WORD)fx->ddckSrcColorkey.dwColorSpaceLowValue;
        for (y = 0; y < dh; y++) {
            int ty = d.top + y, sy = r.top + y * sh / dh;
            WORD *dp, *sp;
            if (ty < 0 || ty >= This->h || sy < 0 || sy >= s->h) continue;
            dp = (WORD *)((BYTE *)This->bits + ty * This->pitch);
            sp = (WORD *)((BYTE *)s->bits + sy * s->pitch);
            for (x = 0; x < dw; x++) {
                int tx = d.left + x, sx = r.left + x * sw / dw;
                WORD c;
                if (tx < 0 || tx >= This->w || sx < 0 || sx >= s->w) continue;
                c = sp[sx];
                if (key >= 0 && c == key) continue;
                dp[tx] = c;
            }
        }
    } else {
        dlog("Blt flags %lx (not supported)\n", flags);
        return DD_OK;
    }
    if (This == primary) present();
    return DD_OK;
}
static HRESULT WINAPI s_BltBatch(IDirectDrawSurface *iface, LPDDBLTBATCH b, DWORD n, DWORD f) { return DDERR_UNSUPPORTED; }
static HRESULT WINAPI s_BltFast(IDirectDrawSurface *iface, DWORD x, DWORD y, LPDIRECTDRAWSURFACE src, LPRECT sr, DWORD trans) {
    Surf *s = (Surf *)src;
    RECT r, d;
    DDBLTFX fx;
    DWORD flags = DDBLT_WAIT;
    if (!s) return DDERR_INVALIDPARAMS;
    if (sr) r = *sr; else SetRect(&r, 0, 0, s->w, s->h);
    SetRect(&d, x, y, x + r.right - r.left, y + r.bottom - r.top);
    if (trans & DDBLTFAST_SRCCOLORKEY) flags |= DDBLT_KEYSRC;
    memset(&fx, 0, sizeof fx);
    fx.dwSize = sizeof fx;
    return s_Blt(iface, &d, src, &r, flags, &fx);
}
static HRESULT WINAPI s_DeleteAttachedSurface(IDirectDrawSurface *iface, DWORD f, LPDIRECTDRAWSURFACE a) { return DDERR_UNSUPPORTED; }
static HRESULT WINAPI s_EnumAttachedSurfaces(IDirectDrawSurface *iface, LPVOID ctx, LPDDENUMSURFACESCALLBACK cb) {
    THIS_S;
    if (This->back) {
        DDSURFACEDESC d;
        This->back->lpVtbl->GetSurfaceDesc((IDirectDrawSurface *)This->back, (d.dwSize = sizeof d, &d));
        This->back->ref++;
        cb((IDirectDrawSurface *)This->back, &d, ctx);
    }
    return DD_OK;
}
static HRESULT WINAPI s_EnumOverlayZOrders(IDirectDrawSurface *iface, DWORD f, LPVOID c, LPDDENUMSURFACESCALLBACK cb) { return DDERR_UNSUPPORTED; }
static HRESULT WINAPI s_Flip(IDirectDrawSurface *iface, LPDIRECTDRAWSURFACE over, DWORD flags) {
    THIS_S;
    Surf *b = This->back;
    if (!b) return DDERR_NOTFLIPPABLE;
    /* the memory changes places, as on a real flipping chain */
    { HBITMAP t = This->dib; This->dib = b->dib; b->dib = t; }
    { void *t = This->bits; This->bits = b->bits; b->bits = t; }
    wait_tick();
    present_kind = 1;
    present();
    present_kind = 0;
    count_frame(0);
    ddraw_flip_count++;
    return DD_OK;
}
static HRESULT WINAPI s_GetAttachedSurface(IDirectDrawSurface *iface, LPDDSCAPS caps, LPDIRECTDRAWSURFACE *out) {
    THIS_S;
    if (This->back && (caps->dwCaps & (DDSCAPS_BACKBUFFER | DDSCAPS_FLIP))) {
        This->back->ref++;
        *out = (IDirectDrawSurface *)This->back;
        return DD_OK;
    }
    *out = NULL;
    return DDERR_NOTFOUND;
}
static HRESULT WINAPI s_GetBltStatus(IDirectDrawSurface *iface, DWORD f) { return DD_OK; }
static HRESULT WINAPI s_GetCaps(IDirectDrawSurface *iface, LPDDSCAPS caps) { THIS_S; caps->dwCaps = This->caps; return DD_OK; }
static HRESULT WINAPI s_GetClipper(IDirectDrawSurface *iface, LPDIRECTDRAWCLIPPER *c) { return DDERR_NOCLIPPERATTACHED; }
static HRESULT WINAPI s_GetColorKey(IDirectDrawSurface *iface, DWORD f, LPDDCOLORKEY k) {
    THIS_S;
    if (!(f & DDCKEY_SRCBLT) || !This->has_srckey) return DDERR_NOCOLORKEY;
    *k = This->srckey;
    return DD_OK;
}
static HRESULT WINAPI s_GetDC(IDirectDrawSurface *iface, HDC *out) {
    THIS_S;
    if (This->dc) return DDERR_DCALREADYCREATED;
    This->dc = CreateCompatibleDC(NULL);
    This->old = SelectObject(This->dc, This->dib);
    *out = This->dc;
    return DD_OK;
}
static HRESULT WINAPI s_GetFlipStatus(IDirectDrawSurface *iface, DWORD f) { return DD_OK; }
static HRESULT WINAPI s_GetOverlayPosition(IDirectDrawSurface *iface, LPLONG x, LPLONG y) { return DDERR_NOTAOVERLAYSURFACE; }
static HRESULT WINAPI s_GetPalette(IDirectDrawSurface *iface, LPDIRECTDRAWPALETTE *p) {
    THIS_S;
    if (!This->pal) return DDERR_NOPALETTEATTACHED;
    This->pal->ref++; *p = (IDirectDrawPalette *)This->pal; return DD_OK;
}
static HRESULT WINAPI s_GetPixelFormat(IDirectDrawSurface *iface, LPDDPIXELFORMAT pf) { fill_pf(pf); return DD_OK; }
static HRESULT WINAPI s_GetSurfaceDesc(IDirectDrawSurface *iface, LPDDSURFACEDESC d) {
    THIS_S;
    memset(d, 0, sizeof *d);
    d->dwSize = sizeof *d;
    d->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
    d->dwWidth = This->w; d->dwHeight = This->h; d->lPitch = This->pitch;
    d->ddsCaps.dwCaps = This->caps;
    if (This->back) { d->dwFlags |= DDSD_BACKBUFFERCOUNT; d->dwBackBufferCount = 1; }
    fill_pf(&d->ddpfPixelFormat);
    return DD_OK;
}
static HRESULT WINAPI s_Initialize(IDirectDrawSurface *iface, LPDIRECTDRAW dd, LPDDSURFACEDESC d) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI s_IsLost(IDirectDrawSurface *iface) { return DD_OK; }
static HRESULT WINAPI s_Lock(IDirectDrawSurface *iface, LPRECT r, LPDDSURFACEDESC d, DWORD flags, HANDLE e) {
    THIS_S;
    s_GetSurfaceDesc(iface, d);
    d->dwFlags |= DDSD_LPSURFACE;
    d->lpSurface = This->bits;
    if (r) d->lpSurface = (BYTE *)This->bits + r->top * This->pitch + r->left * 2;
    return DD_OK;
}
static HRESULT WINAPI s_ReleaseDC(IDirectDrawSurface *iface, HDC dc) {
    THIS_S;
    if (!This->dc) return DDERR_NODC;
    GdiFlush();
    SelectObject(This->dc, This->old);
    DeleteDC(This->dc);
    This->dc = NULL;
    if (This == primary) present();
    return DD_OK;
}
static HRESULT WINAPI s_Restore(IDirectDrawSurface *iface) { return DD_OK; }
static HRESULT WINAPI s_SetClipper(IDirectDrawSurface *iface, LPDIRECTDRAWCLIPPER c) { return DD_OK; }
static HRESULT WINAPI s_SetColorKey(IDirectDrawSurface *iface, DWORD f, LPDDCOLORKEY k) {
    THIS_S;
    if (f & DDCKEY_SRCBLT) { if (k) { This->srckey = *k; This->has_srckey = 1; } else This->has_srckey = 0; }
    return DD_OK;
}
static HRESULT WINAPI s_SetOverlayPosition(IDirectDrawSurface *iface, LONG x, LONG y) { return DDERR_NOTAOVERLAYSURFACE; }
static HRESULT WINAPI s_SetPalette(IDirectDrawSurface *iface, LPDIRECTDRAWPALETTE p) {
    THIS_S;
    if (p) ((Pal *)p)->ref++;
    if (This->pal) This->pal->lpVtbl->Release((IDirectDrawPalette *)This->pal);
    This->pal = (Pal *)p;
    return DD_OK;
}
static HRESULT WINAPI s_Unlock(IDirectDrawSurface *iface, LPVOID p) {
    THIS_S;
    if (This == primary) { present_kind = 2; present(); present_kind = 0; count_frame(1); }   /* drawing straight into the front buffer (movies) */
    return DD_OK;
}
static HRESULT WINAPI s_UpdateOverlay(IDirectDrawSurface *iface, LPRECT a, LPDIRECTDRAWSURFACE b, LPRECT c, DWORD f, LPDDOVERLAYFX fx) { return DDERR_NOTAOVERLAYSURFACE; }
static HRESULT WINAPI s_UpdateOverlayDisplay(IDirectDrawSurface *iface, DWORD f) { return DDERR_NOTAOVERLAYSURFACE; }
static HRESULT WINAPI s_UpdateOverlayZOrder(IDirectDrawSurface *iface, DWORD f, LPDIRECTDRAWSURFACE r) { return DDERR_NOTAOVERLAYSURFACE; }

static IDirectDrawSurfaceVtbl surf_vtbl = {
    s_QueryInterface, s_AddRef, s_Release, s_AddAttachedSurface, s_AddOverlayDirtyRect, s_Blt,
    s_BltBatch, s_BltFast, s_DeleteAttachedSurface, s_EnumAttachedSurfaces, s_EnumOverlayZOrders,
    s_Flip, s_GetAttachedSurface, s_GetBltStatus, s_GetCaps, s_GetClipper, s_GetColorKey, s_GetDC,
    s_GetFlipStatus, s_GetOverlayPosition, s_GetPalette, s_GetPixelFormat, s_GetSurfaceDesc,
    s_Initialize, s_IsLost, s_Lock, s_ReleaseDC, s_Restore, s_SetClipper, s_SetColorKey,
    s_SetOverlayPosition, s_SetPalette, s_Unlock, s_UpdateOverlay, s_UpdateOverlayDisplay,
    s_UpdateOverlayZOrder,
};

/* ================================================================ IDirectDrawPalette (8-bit modes, not offered) */
static HRESULT WINAPI p_QueryInterface(IDirectDrawPalette *iface, REFIID riid, void **out) { *out = NULL; return E_NOINTERFACE; }
static ULONG WINAPI p_AddRef(IDirectDrawPalette *iface) { return ++((Pal *)iface)->ref; }
static ULONG WINAPI p_Release(IDirectDrawPalette *iface) {
    Pal *p = (Pal *)iface;
    LONG r = --p->ref;
    if (r == 0) free(p);
    return r;
}
static HRESULT WINAPI p_GetCaps(IDirectDrawPalette *iface, LPDWORD c) { *c = DDPCAPS_8BIT | DDPCAPS_ALLOW256; return DD_OK; }
static HRESULT WINAPI p_GetEntries(IDirectDrawPalette *iface, DWORD f, DWORD base, DWORD n, LPPALETTEENTRY e) {
    Pal *p = (Pal *)iface;
    if (base + n > 256) return DDERR_INVALIDPARAMS;
    memcpy(e, p->e + base, n * sizeof *e);
    return DD_OK;
}
static HRESULT WINAPI p_Initialize(IDirectDrawPalette *iface, LPDIRECTDRAW dd, DWORD f, LPPALETTEENTRY e) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI p_SetEntries(IDirectDrawPalette *iface, DWORD f, DWORD base, DWORD n, LPPALETTEENTRY e) {
    Pal *p = (Pal *)iface;
    if (base + n > 256) return DDERR_INVALIDPARAMS;
    memcpy(p->e + base, e, n * sizeof *e);
    return DD_OK;
}
static IDirectDrawPaletteVtbl pal_vtbl = {
    p_QueryInterface, p_AddRef, p_Release, p_GetCaps, p_GetEntries, p_Initialize, p_SetEntries,
};

/* ================================================================ exports */
HRESULT WINAPI DirectDrawCreate(GUID *guid, LPDIRECTDRAW *out, IUnknown *outer) {
    static int settings_read;
    DD *dd = (DD *)calloc(1, sizeof *dd);
    if (!settings_read) {   /* the game creates DirectDraw again after each Alt+Tab */
        settings_read = 1;
        load_settings();
        windowed = !cfg_fullscreen;
    }
    dlog("DirectDrawCreate\n");
    dd->lpVtbl = &dd_vtbl;
    dd->ref = 1;
    *out = (IDirectDraw *)dd;
    return DD_OK;
}

HRESULT WINAPI DirectDrawEnumerateA(LPDDENUMCALLBACKA cb, LPVOID ctx) {
    cb(NULL, "Primary Display Driver", "display", ctx);
    return DD_OK;
}

HRESULT WINAPI DirectDrawCreateClipper(DWORD f, LPDIRECTDRAWCLIPPER *c, IUnknown *o) { return DDERR_UNSUPPORTED; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID r) {
    if (reason == DLL_PROCESS_ATTACH) {
        HMODULE u = GetModuleHandleA("user32.dll");
        DisableThreadLibraryCalls(h);
        real_GetCursorPos = (void *)GetProcAddress(u, "GetCursorPos");
        real_SetCursorPos = (void *)GetProcAddress(u, "SetCursorPos");
    }
    if (reason == DLL_PROCESS_DETACH) { ClipCursor(NULL); if (logf) fclose(logf); }
    return TRUE;
}
