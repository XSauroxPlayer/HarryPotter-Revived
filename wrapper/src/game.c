/* The window, the display modes and the mouse.

   The engine (WinDrv.dll) makes one window, the viewport ("WWindowsViewportWindow", through Window.dll's
   CreateWindowExW). For full screen it takes the frame off the window, places it at the screen's corner at the
   mode's size, and D3DDrv asks DirectDraw for an exclusive full-screen mode. The port's renderer keeps the desktop's
   mode: full screen is the window over the whole monitor, the game's picture scaled to it keeping its shape (at the
   default mode, the monitor's own size, nothing is scaled). [display] mode=window keeps the engine's framed window.

   The mouse: in the menus the engine takes the cursor's place from the window's mouse messages (client
   coordinates), in play it reads how far the cursor moved and puts it back in the middle (GetCursorPos,
   SetCursorPos). When the picture is scaled both are turned into the game's pixels. */
#include "port.h"
#include "log.h"
#include "dd7.h"
#include <stdlib.h>

static HWND g_hwnd;
static BOOL g_windowed;
static DWORD g_mode_w, g_mode_h;   /* the game's picture in full screen; 0 = not full screen */

HWND game_window(void) { return g_hwnd; }

/* ---- the display modes ---- */

static void add_mode(DWORD sizes[][2], int *n, int max, DWORD w, DWORD h)
{
    for (int i = 0; i < *n; i++)
        if (sizes[i][0] == w && sizes[i][1] == h) return;
    if (*n == max) return;
    int i = *n;
    while (i > 0 && (ULONGLONG)sizes[i - 1][0] * sizes[i - 1][1] > (ULONGLONG)w * h) {
        sizes[i][0] = sizes[i - 1][0];
        sizes[i][1] = sizes[i - 1][1];
        i--;
    }
    sizes[i][0] = w;
    sizes[i][1] = h;
    (*n)++;
}

/* The primary monitor's resolution in pixels (whatever the process's DPI awareness). */
void game_monitor_size(DWORD *w, DWORD *h)
{
    DEVMODEA dm = { .dmSize = sizeof dm };
    if (EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &dm) && dm.dmPelsWidth && dm.dmPelsHeight) {
        *w = dm.dmPelsWidth;
        *h = dm.dmPelsHeight;
    } else {
        *w = GetSystemMetrics(SM_CXSCREEN);
        *h = GetSystemMetrics(SM_CYSCREEN);
    }
}

/* The full screen resolution at the first start: the monitor's divided by the whole number that keeps it at least
   720 pixels high (3440x1440: 1720x720, 3840x2160: 1280x720, 1920x1080: itself). The game's texts and interface are
   drawn at the resolution's size, the 3D at the monitor's (game_render_scale): the original's texts and interface,
   made for 640x480 to 1024x768, stay readable. */
void game_default_mode(DWORD *w, DWORD *h)
{
    DWORD sw, sh;
    game_monitor_size(&sw, &sh);
    DWORD k = max(1, sh / 720);
    *w = sw / k & ~1u;
    *h = sh / k;
}

/* The usual modes that fit the monitor, the monitor's shape at the usual heights, the monitor's size divided by 2
   and 3, and the monitor's own size, smallest first. */
int game_modes(DWORD sizes[][2], int max)
{
    static const DWORD std[][2] = {
        { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1152, 864 }, { 1280, 720 }, { 1280, 960 }, { 1280, 1024 },
        { 1366, 768 }, { 1600, 900 }, { 1600, 1200 }, { 1920, 1080 }, { 1920, 1200 }, { 2560, 1080 }, { 2560, 1440 },
        { 2560, 1600 }, { 3440, 1440 }, { 3840, 2160 },
    };
    static const DWORD heights[] = { 720, 900, 1080, 1440, 1600, 2160 };
    DWORD sw, sh;
    game_monitor_size(&sw, &sh);
    int n = 0;
    for (int i = 0; i < ARRAYSIZE(std); i++)
        if (std[i][0] <= sw && std[i][1] <= sh) add_mode(sizes, &n, max, std[i][0], std[i][1]);
    for (int i = 0; i < ARRAYSIZE(heights); i++)
        if (heights[i] < sh) add_mode(sizes, &n, max, (DWORD)((ULONGLONG)heights[i] * sw / sh) & ~1u, heights[i]);
    for (DWORD k = 2; k <= 3; k++)
        if (sh / k >= 480) add_mode(sizes, &n, max, sw / k & ~1u, sh / k);
    add_mode(sizes, &n, max, sw, sh);
    return n;
}

/* ---- the window ---- */

static BOOL is_viewport_class(LPCWSTR cls)
{
    return cls && !IS_INTRESOURCE(cls) && wcsstr(cls, L"ViewportWindow");
}

static void game_subclass(HWND hwnd);

static HWND (WINAPI *real_CreateWindowExW)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);

static HWND WINAPI my_CreateWindowExW(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD style, int x, int y, int w, int h,
                                      HWND parent, HMENU menu, HINSTANCE inst, LPVOID param)
{
    BOOL viewport = is_viewport_class(cls) && !parent;
    if (viewport) {
        ex &= ~WS_EX_TOPMOST;
        if (g_test) ex |= WS_EX_NOACTIVATE;
    }
    HWND hwnd = real_CreateWindowExW(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
    log_debug("window %p: class %ls '%ls' style %08lx ex %08lx %d,%d %dx%d parent %p", hwnd,
              IS_INTRESOURCE(cls) ? L"#" : cls, name ? name : L"", style, ex, x, y, w, h, parent);
    if (hwnd && viewport) {
        g_hwnd = hwnd;
        game_subclass(hwnd);
        log_line("game window %p", hwnd);
    }
    return hwnd;
}

static BOOL (WINAPI *real_SetWindowPos)(HWND, HWND, int, int, int, int, UINT);

static BOOL WINAPI my_SetWindowPos(HWND hwnd, HWND after, int x, int y, int w, int h, UINT flags)
{
    if (hwnd == g_hwnd && g_hwnd) {
        log_debug("SetWindowPos %d,%d %dx%d after %p flags %x", x, y, w, h, after, flags);
        if (after == HWND_TOPMOST) after = HWND_TOP;
        if (g_test) flags |= SWP_NOACTIVATE | SWP_NOZORDER;
        if (g_mode_w && !g_windowed && !(flags & SWP_NOSIZE)) {   /* full screen: over the monitor */
            MONITORINFO mi = { sizeof mi };
            GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
            x = mi.rcMonitor.left;
            y = mi.rcMonitor.top;
            w = mi.rcMonitor.right - mi.rcMonitor.left;
            h = mi.rcMonitor.bottom - mi.rcMonitor.top;
            flags &= ~SWP_NOMOVE;
        }
    }
    return real_SetWindowPos(hwnd, after, x, y, w, h, flags);
}

/* dd7_ddraw.c, when the game takes the full screen (SetCooperativeLevel, SetDisplayMode): TRUE = cover the monitor.
   w = h = 0: back to a window. */
BOOL game_place_window(HWND hwnd, DWORD w, DWORD h)
{
    if (hwnd != g_hwnd) return FALSE;
    if (w != g_mode_w || h != g_mode_h) log_line("display: full screen %lux%lu", w, h);
    g_mode_w = w;
    g_mode_h = h;
    return w && !g_windowed;
}

/* Full screen at a resolution lower than the monitor's: the game's pictures are drawn on the GPU at the monitor's
   resolution (gpu_set_render_scale), the 3D sharp, the texts and the interface the size the resolution gives them.
   [display] render_scale: 0 = so (auto), 1 = off, more = that factor (also in a window). */
float game_render_scale(void)
{
    char v[16];
    ini_str("display", "render_scale", "0", v, sizeof v);
    float k = (float)atof(v);
    if (k > 0.0f) return min(k, 4.0f);
    if (!g_mode_w || !g_mode_h || g_windowed) return 1.0f;
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoA(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
    float kx = (float)(mi.rcMonitor.right - mi.rcMonitor.left) / g_mode_w;
    float ky = (float)(mi.rcMonitor.bottom - mi.rcMonitor.top) / g_mode_h;
    k = ini_int("display", "stretch", 0) ? max(kx, ky) : min(kx, ky);
    k = k > 1.0f ? min(k, 4.0f) : 1.0f;
    static float logged = 1.0f;
    if (k != logged) log_line("display: %lux%lu drawn at %.0fx%.0f", g_mode_w, g_mode_h, g_mode_w * k, g_mode_h * k);
    logged = k;
    return k;
}

/* ---- the mouse ---- */

/* The part of the client area the game's picture is shown in (as gpu9.c places it). */
static void picture_rect(RECT *d)
{
    RECT c;
    GetClientRect(g_hwnd, &c);
    int bw = c.right, bh = c.bottom;
    SetRect(d, 0, 0, bw, bh);
    if (!g_mode_w || !g_mode_h || ini_int("display", "stretch", 0)) return;
    if ((LONGLONG)bw * g_mode_h > (LONGLONG)bh * g_mode_w) {
        int w = (int)((LONGLONG)bh * g_mode_w / g_mode_h);
        SetRect(d, (bw - w) / 2, 0, (bw - w) / 2 + w, bh);
    } else {
        int h = (int)((LONGLONG)bw * g_mode_h / g_mode_w);
        SetRect(d, 0, (bh - h) / 2, bw, (bh - h) / 2 + h);
    }
}

/* On a picture wider than 4:3 the menus are drawn in a 4:3 box in the middle (widescreen.c): the left margin, in
   the game's pixels. The mouse the game sees is counted from the box (the menus are the only ones that use its
   position; the 3D view uses its movements). */
int game_menu_offset(void)
{
    int w = g_mode_w, h = g_mode_h;
    if (!w) {
        RECT c;
        if (!g_hwnd || !GetClientRect(g_hwnd, &c)) return 0;
        w = c.right;
        h = c.bottom;
    }
    if (w * 3 <= h * 4 || !ini_int("display", "menus_4_3", 1)) return 0;
    return (w - h * 4 / 3) / 2;
}

/* Full screen (the window over the monitor): WinDrv moves the mouse by relative steps, from the centre of the
   client rectangle it reads with GetClientRect (the monitor's pixels), and puts the cursor back there with
   SetCursorPos. The positions it gets must be in the same pixels, so they are left as Windows gives them (a mouse
   step is then one pixel of the game, as in the original at the monitor's resolution). */
static BOOL mouse_raw(void) { return g_mode_w && !g_windowed; }

/* A client point to the game's pixels (a window with a scaled picture), counted from the menus' box. */
static void client_to_game(POINT *p)
{
    if (mouse_raw()) return;
    if (g_mode_w) {
        RECT d;
        picture_rect(&d);
        p->x = (LONG)((LONGLONG)(p->x - d.left) * (LONG)g_mode_w / max(1, d.right - d.left));
        p->y = (LONG)((LONGLONG)(p->y - d.top) * (LONG)g_mode_h / max(1, d.bottom - d.top));
    }
    p->x -= game_menu_offset();
}

static void game_to_client(POINT *p)
{
    if (mouse_raw()) return;
    p->x += game_menu_offset();
    if (!g_mode_w) return;
    RECT d;
    picture_rect(&d);
    p->x = d.left + (LONG)((LONGLONG)p->x * (d.right - d.left) / max(1, (LONG)g_mode_w));
    p->y = d.top + (LONG)((LONGLONG)p->y * (d.bottom - d.top) / max(1, (LONG)g_mode_h));
}

/* Screen points as the game counts them: its window's origin plus the game's pixels. */
void game_screen_to_game(POINT *p)
{
    if (!g_hwnd) return;
    POINT o = { 0, 0 };
    ClientToScreen(g_hwnd, &o);
    POINT c = { p->x - o.x, p->y - o.y };
    client_to_game(&c);
    p->x = o.x + c.x;
    p->y = o.y + c.y;
}

void game_to_screen(POINT *p)
{
    if (!g_hwnd) return;
    POINT o = { 0, 0 };
    ClientToScreen(g_hwnd, &o);
    POINT c = { p->x - o.x, p->y - o.y };
    game_to_client(&c);
    p->x = o.x + c.x;
    p->y = o.y + c.y;
}

static BOOL (WINAPI *real_GetCursorPos)(LPPOINT);

static BOOL WINAPI my_GetCursorPos(LPPOINT p)
{
    if (!p) return FALSE;
    if (!test_cursor(p) && !real_GetCursorPos(p)) return FALSE;
    game_screen_to_game(p);
    return TRUE;
}

static BOOL (WINAPI *real_SetCursorPos)(int, int);

static BOOL WINAPI my_SetCursorPos(int x, int y)
{
    if (g_test) return TRUE;
    POINT p = { x, y };
    game_to_screen(&p);
    return real_SetCursorPos(p.x, p.y);
}

/* The window's mouse messages, in the game's pixels. */
static WNDPROC g_proc;

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_SIZE || msg == WM_ACTIVATE || msg == WM_ACTIVATEAPP || msg == WM_KILLFOCUS || msg == WM_SETFOCUS)
        log_trace("window: message %04x %Ix %Ix", msg, wp, lp);
    if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST && msg != WM_MOUSEWHEEL && msg != WM_MOUSEHWHEEL) {
        POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) };
        client_to_game(&p);
        lp = MAKELPARAM(p.x, p.y);
    }
    return CallWindowProcW(g_proc, hwnd, msg, wp, lp);
}

static void game_subclass(HWND hwnd)
{
    if (g_proc || !hwnd) return;
    g_proc = (WNDPROC)SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)window_proc);
}

/* ---- start-up ---- */

/* Windows' scaling of the desktop (125%, 150%...) would stretch a blurred window and give the game a smaller screen
   than the monitor's: the process sees real pixels. */
static void dpi_aware(void)
{
    HMODULE u = GetModuleHandleA("user32.dll");
    BOOL (WINAPI *ctx)(HANDLE) = (void *)GetProcAddress(u, "SetProcessDpiAwarenessContext");
    if (ctx && ctx((HANDLE)-4 /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */)) return;
    BOOL (WINAPI *aware)(void) = (void *)GetProcAddress(u, "SetProcessDPIAware");
    if (aware) aware();
}

void game_init(void)
{
    char mode[32];
    ini_str("display", "mode", "fullscreen", mode, sizeof mode);
    g_windowed = !lstrcmpiA(mode, "window") || g_test_window;
    log_line("display: %s", g_windowed ? "window" : "full screen");
    dpi_aware();
    static const Hook hooks[] = {
        { "USER32.dll", "CreateWindowExW", my_CreateWindowExW, (void **)&real_CreateWindowExW },
        { "USER32.dll", "SetWindowPos", my_SetWindowPos, (void **)&real_SetWindowPos },
        { "USER32.dll", "GetCursorPos", my_GetCursorPos, (void **)&real_GetCursorPos },
        { "USER32.dll", "SetCursorPos", my_SetCursorPos, (void **)&real_SetCursorPos },
    };
    hooks_add(hooks, ARRAYSIZE(hooks));
}
