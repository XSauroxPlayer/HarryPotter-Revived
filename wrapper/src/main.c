/* Harry Potter Revived: the port's DLL.

   HP.exe (the game's Unreal Engine launcher) imports Window.dll, so this DLL takes that name and is loaded before any
   of the game's code runs. The game's own Window.dll is renamed WindowHP.dll and every one of its exports is
   forwarded to it (window.def). The DLL also
   - is the game's DirectDraw 7 / Direct3D 7 (dd7_*.c, gpu9.c), drawn with Direct3D 9: D3DDrv.dll loads "ddraw.dll"
     and gets this module;
   - writes the settings the port needs into the engine's HP.ini before the engine reads it (config.c);
   - keeps the game out of the registry (Galaxy, the sound engine, writes HKCU\Software\Aureal\A3D at start-up);
   - handles the window and the mouse (game.c) and the background test runs (test.c).
   The hooks go into every module of the game's System folder, also those the engine loads later (WinDrv.dll,
   D3DDrv.dll, Galaxy.dll...). Nothing outside the game folder is written. */
#include "port.h"
#include "log.h"
#include "dd7.h"
#include <psapi.h>
#include <shlwapi.h>
#include <stdio.h>
#include <stdlib.h>

char g_system[MAX_PATH];
char g_root[MAX_PATH];
char g_ini[MAX_PATH];
BOOL g_test;
BOOL g_test_window;
HMODULE g_self;

int ini_int(const char *section, const char *key, int def)
{
    return GetPrivateProfileIntA(section, key, def, g_ini);
}

void ini_str(const char *section, const char *key, const char *def, char *out, DWORD size)
{
    GetPrivateProfileStringA(section, key, def, out, size, g_ini);
    char *sc = strchr(out, ';');   /* a comment after the value */
    if (sc) *sc = 0;
    for (int n = lstrlenA(out); n > 0 && (out[n - 1] == ' ' || out[n - 1] == '\t'); ) out[--n] = 0;
}

BOOL hook_iat(HMODULE mod, const char *dll, const char *fn, void *repl, void **orig)
{
    BYTE *base = (BYTE *)mod;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return FALSE;
    BOOL done = FALSE;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress); d->Name; d++) {
        if (lstrcmpiA((char *)base + d->Name, dll)) continue;
        IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA *)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA *addrs = (IMAGE_THUNK_DATA *)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, addrs++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            IMAGE_IMPORT_BY_NAME *ibn = (IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData);
            if (lstrcmpA((char *)ibn->Name, fn)) continue;
            if (addrs->u1.Function == (ULONG_PTR)repl) return TRUE;
            DWORD old;
            VirtualProtect(&addrs->u1.Function, sizeof(void *), PAGE_READWRITE, &old);
            if (orig && !*orig) *orig = (void *)addrs->u1.Function;
            addrs->u1.Function = (ULONG_PTR)repl;
            VirtualProtect(&addrs->u1.Function, sizeof(void *), old, &old);
            done = TRUE;
        }
    }
    return done;
}

/* ---- hooks in every game module ---- */

#define MAX_HOOKS 96
#define MAX_MODULES 64
static Hook g_hooks[MAX_HOOKS];
static int g_nhooks;
static HMODULE g_hooked[MAX_MODULES];
static int g_nhooked;
static CRITICAL_SECTION g_hook_lock;

static void hook_module(HMODULE mod)
{
    for (int i = 0; i < g_nhooks; i++) {
        Hook *h = &g_hooks[i];
        if (!*h->orig) *h->orig = (void *)GetProcAddress(GetModuleHandleA(h->dll), h->fn);
        hook_iat(mod, h->dll, h->fn, h->repl, h->orig);
    }
}

/* The game's modules: HP.exe and the DLLs of the System folder (not this one). New ones get every hook; with
   `again`, those already done get the hooks added since. */
static void hook_game_modules(BOOL again)
{
    HMODULE mods[512];
    DWORD bytes;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &bytes)) return;
    EnterCriticalSection(&g_hook_lock);
    for (DWORD i = 0; i < bytes / sizeof *mods; i++) {
        HMODULE m = mods[i];
        if (m == g_self) continue;
        char path[MAX_PATH];
        if (!GetModuleFileNameA(m, path, MAX_PATH)) continue;
        char *slash = strrchr(path, '\\');
        if (!slash) continue;
        *slash = 0;
        if (lstrcmpiA(path, g_system)) continue;
        BOOL known = FALSE;
        for (int k = 0; k < g_nhooked; k++)
            if (g_hooked[k] == m) known = TRUE;
        if (known && !again) continue;
        if (!known && g_nhooked < MAX_MODULES) {
            g_hooked[g_nhooked++] = m;
            log_line("hooks: %s", slash + 1);
        }
        hook_module(m);
        if (!known && !lstrcmpiA(slash + 1, "Engine.dll")) widescreen_engine_loaded(m);
    }
    LeaveCriticalSection(&g_hook_lock);
}

void hooks_add(const Hook *list, int n)
{
    EnterCriticalSection(&g_hook_lock);
    for (int i = 0; i < n && g_nhooks < MAX_HOOKS; i++) g_hooks[g_nhooks++] = list[i];
    LeaveCriticalSection(&g_hook_lock);
    if (g_nhooked) hook_game_modules(TRUE);
}

/* ---- DirectDraw ---- */

static BOOL own_renderer(void)
{
    char v[16];
    ini_str("display", "renderer", "d3d9", v, sizeof v);
    return lstrcmpiA(v, "system") != 0;
}

HRESULT WINAPI DirectDrawEnumerateExA(LPDDENUMCALLBACKEXA cb, LPVOID ctx, DWORD flags)
{
    cb(NULL, "Primary Display Driver", "display", ctx, NULL);
    return DD_OK;
}

HRESULT WINAPI DirectDrawEnumerateA(LPDDENUMCALLBACKA cb, void *ctx)
{
    cb(NULL, "Primary Display Driver", "display", ctx);
    return DD_OK;
}

HRESULT WINAPI DirectDrawCreateEx(GUID *guid, void **out, const GUID *iid, IUnknown *outer)
{
    return dd7_DirectDrawCreateEx(guid, out, iid, outer);
}

/* WinDrv uses DirectDraw 1 only for the software renderer's full screen, which the port does not use. */
HRESULT WINAPI DirectDrawCreate(GUID *guid, LPDIRECTDRAW *out, IUnknown *outer)
{
    log_line("DirectDrawCreate: not supported (the software renderer's full screen)");
    return DDERR_UNSUPPORTED;
}

/* ---- module loading ---- */

static BOOL is_ddraw(const char *name)
{
    const char *base = name ? strrchr(name, '\\') : NULL;
    base = base ? base + 1 : name;
    return base && !lstrcmpiA(base, "ddraw.dll") && own_renderer();
}

static HMODULE self_again(void)
{
    char self[MAX_PATH];
    GetModuleFileNameA(g_self, self, MAX_PATH);
    return LoadLibraryA(self);   /* one more reference: the game frees it */
}

static HMODULE (WINAPI *real_LoadLibraryW)(LPCWSTR);
static HMODULE (WINAPI *real_LoadLibraryA)(LPCSTR);
static HMODULE (WINAPI *real_LoadLibraryExW)(LPCWSTR, HANDLE, DWORD);

static HMODULE WINAPI my_LoadLibraryA(LPCSTR name)
{
    if (is_ddraw(name)) {
        log_line("LoadLibraryA(%s): the port's renderer", name);
        return self_again();
    }
    HMODULE m = real_LoadLibraryA(name);
    if (m) hook_game_modules(FALSE);
    return m;
}

static HMODULE WINAPI my_LoadLibraryW(LPCWSTR name)
{
    char a[MAX_PATH] = "";
    if (name) WideCharToMultiByte(CP_ACP, 0, name, -1, a, MAX_PATH, NULL, NULL);
    if (is_ddraw(a)) {
        log_line("LoadLibraryW(%s): the port's renderer", a);
        return self_again();
    }
    HMODULE m = real_LoadLibraryW(name);
    log_debug("LoadLibraryW(%s) = %p", a, m);
    if (m) hook_game_modules(FALSE);
    return m;
}

static HMODULE WINAPI my_LoadLibraryExW(LPCWSTR name, HANDLE file, DWORD flags)
{
    HMODULE m = real_LoadLibraryExW(name, file, flags);
    if (m && !(flags & (LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE)))
        hook_game_modules(FALSE);
    return m;
}

/* The game's Window.dll's exports that window.def cannot forward (plain C names): GetProcAddress on this module
   finds them in WindowHP.dll. */
static FARPROC (WINAPI *real_GetProcAddress)(HMODULE, LPCSTR);

/* Core's appUserDir asks shfolder.dll for the Documents folder and keeps the engine's settings (HP.ini, User.ini),
   log and saves in Documents\Harry Potter: the port leaves them in the game folder, where the engine keeps them when
   there is no such folder (System\HP.ini, System\User.ini, the saves in Save\). */
static HRESULT WINAPI my_SHGetFolderPathW(HWND hwnd, int csidl, HANDLE token, DWORD flags, LPWSTR path)
{
    if (path) path[0] = 0;
    log_once("SHGetFolderPathW(%d): the game folder is used instead", csidl);
    return E_FAIL;
}

static FARPROC WINAPI my_GetProcAddress(HMODULE mod, LPCSTR name)
{
    if (!IS_INTRESOURCE(name) && !lstrcmpA(name, "SHGetFolderPathW")) return (FARPROC)my_SHGetFolderPathW;
    FARPROC f = real_GetProcAddress(mod, name);
    if (!f && mod == g_self) {
        HMODULE orig = GetModuleHandleA("WindowHP.dll");
        if (orig) f = real_GetProcAddress(orig, name);
        log_debug("GetProcAddress(Window.dll, %s): WindowHP.dll's %p", IS_INTRESOURCE(name) ? "#" : name, f);
    }
    return f;
}

/* ---- the registry: read, never written ---- */

static LSTATUS WINAPI my_RegCreateKeyExW(HKEY key, LPCWSTR sub, DWORD r, LPWSTR cls, DWORD opt, REGSAM sam,
                                         const LPSECURITY_ATTRIBUTES sa, PHKEY out, LPDWORD disp)
{
    log_line("registry: RegCreateKeyExW %p %ls refused", key, sub ? sub : L"");
    return ERROR_ACCESS_DENIED;
}

static LSTATUS WINAPI my_RegCreateKeyExA(HKEY key, LPCSTR sub, DWORD r, LPSTR cls, DWORD opt, REGSAM sam,
                                         const LPSECURITY_ATTRIBUTES sa, PHKEY out, LPDWORD disp)
{
    log_line("registry: RegCreateKeyExA %p %s refused", key, sub ? sub : "");
    return ERROR_ACCESS_DENIED;
}

static LSTATUS WINAPI my_RegSetValueExW(HKEY key, LPCWSTR name, DWORD r, DWORD type, const BYTE *data, DWORD size)
{
    log_line("registry: RegSetValueExW %ls refused", name ? name : L"");
    return ERROR_ACCESS_DENIED;
}

static LSTATUS WINAPI my_RegSetValueExA(HKEY key, LPCSTR name, DWORD r, DWORD type, const BYTE *data, DWORD size)
{
    log_line("registry: RegSetValueExA %s refused", name ? name : "");
    return ERROR_ACCESS_DENIED;
}

static void *real_RegCreateKeyExW, *real_RegCreateKeyExA, *real_RegSetValueExW, *real_RegSetValueExA;

/* ---- start-up ---- */

static void init(void)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    char *name = strrchr(exe, '\\');
    if (!name || lstrcmpiA(name + 1, "HP.exe")) return;   /* the editor or another program: only Window.dll */
    *name = 0;
    lstrcpyA(g_system, exe);
    lstrcpyA(g_root, exe);
    char *up = strrchr(g_root, '\\');
    if (up) *up = 0;
    wsprintfA(g_ini, "%s\\HPRevived.ini", g_root);
    InitializeCriticalSection(&g_hook_lock);

    char env[16];
    g_test = GetEnvironmentVariableA("HP_TEST", env, sizeof env) && env[0] == '1';
    g_test_window = g_test && !(GetEnvironmentVariableA("HP_TEST_FULLSCREEN", env, sizeof env) && env[0] == '1');
    g_log_level = ini_int("port", "log", 1);
    if (GetEnvironmentVariableA("HP_LOG_LEVEL", env, sizeof env)) g_log_level = atoi(env);
    if (g_log_level > 0) {
        char path[MAX_PATH];
        /* HP.exe's first start runs a second HP.exe to test the renderer ("testrendev="): its own log */
        BOOL detect = StrStrIA(GetCommandLineA(), "testrendev=") != NULL;
        wsprintfA(path, "%s\\HPRevived%s.log", g_system, detect ? "-testrendev" : "");
        log_open(path);
    }
    HMODULE hp = GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)((BYTE *)hp + ((IMAGE_DOS_HEADER *)hp)->e_lfanew);
    log_line("Harry Potter Revived: game %s, HP.exe time stamp %08lx", g_root, nt->FileHeader.TimeDateStamp);

    dd7_init();
    static const Hook base[] = {
        { "KERNEL32.dll", "LoadLibraryW", my_LoadLibraryW, (void **)&real_LoadLibraryW },
        { "KERNEL32.dll", "LoadLibraryA", my_LoadLibraryA, (void **)&real_LoadLibraryA },
        { "KERNEL32.dll", "LoadLibraryExW", my_LoadLibraryExW, (void **)&real_LoadLibraryExW },
        { "KERNEL32.dll", "GetProcAddress", my_GetProcAddress, (void **)&real_GetProcAddress },
        { "ADVAPI32.dll", "RegCreateKeyExW", my_RegCreateKeyExW, &real_RegCreateKeyExW },
        { "ADVAPI32.dll", "RegCreateKeyExA", my_RegCreateKeyExA, &real_RegCreateKeyExA },
        { "ADVAPI32.dll", "RegSetValueExW", my_RegSetValueExW, &real_RegSetValueExW },
        { "ADVAPI32.dll", "RegSetValueExA", my_RegSetValueExA, &real_RegSetValueExA },
    };
    hooks_add(base, ARRAYSIZE(base));
    config_init();
    game_init();
    widescreen_init();
    test_init();
    hook_game_modules(FALSE);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = inst;
        DisableThreadLibraryCalls(inst);
        init();
    } else if (reason == DLL_PROCESS_DETACH) {
        log_line("exit");
        log_close();
    }
    return TRUE;
}
