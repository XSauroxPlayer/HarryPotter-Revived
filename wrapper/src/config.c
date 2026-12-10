/* The engine's settings: System\HP.ini (made from Default.ini at the first start) and User.ini (from DefUser.ini).

   This runs before HP.exe's WinMain, so the engine reads what is written here:
   - the renderer is Direct3D (D3DDrv, drawn by the port); the defaults name the software renderer and Glide;
   - the language ([game] language of HPRevived.ini: it or en; auto = Windows' language), which picks the texts
     (*.ita / *.int) and the voices (Sounds\AllDialog.ita_uax / AllDialog.uax): [Engine.Engine] Language, in HP.ini
     and in Default.ini (Core's appInit copies Default.ini's language over HP.ini's at every start);
   - at the first start, full screen at game_default_mode (texts readable, 3D at the monitor's resolution), 32-bit
     colour and textures, trilinear filtering;
   - the card HP.exe checks to pick the renderer, the largest resolution of the options menu, no renderer test
     at each start (see below);
   - DirectInput off (WinDrv reads the mouse and keyboard from window messages; Windows' DirectInput writes every
     program that uses it in the registry).
   The command line's INI= and USERINI= (tests) name other files, as for the engine. */
#include "port.h"
#include "log.h"
#include <stdio.h>
#include <shlwapi.h>

static WCHAR g_hp_ini[MAX_PATH], g_user_ini[MAX_PATH];

/* The engine's own parsing of "INI=name": the value runs to the next space. */
static BOOL cmd_value(const WCHAR *cmd, const WCHAR *key, WCHAR *out, int size)
{
    int n = lstrlenW(key);
    for (const WCHAR *p = cmd; *p; p++) {
        if ((p == cmd || p[-1] == ' ' || p[-1] == '-' || p[-1] == '"') && !_wcsnicmp(p, key, n)) {
            p += n;
            int i = 0;
            while (*p && *p != ' ' && *p != '"' && i < size - 1) out[i++] = *p++;
            out[i] = 0;
            return i > 0;
        }
    }
    return FALSE;
}

static void ini_path(const WCHAR *name, WCHAR *out)
{
    if (wcschr(name, '\\') || wcschr(name, '/') || wcschr(name, ':')) {
        if (name[1] == ':' || name[0] == '\\') lstrcpynW(out, name, MAX_PATH);
        else swprintf(out, MAX_PATH, L"%hs\\%s", g_system, name);
    } else swprintf(out, MAX_PATH, L"%hs\\%s", g_system, name);
}

static void set(const WCHAR *ini, const WCHAR *section, const WCHAR *key, const WCHAR *value)
{
    WCHAR now[256];
    GetPrivateProfileStringW(section, key, L"\x01", now, ARRAYSIZE(now), ini);
    if (!lstrcmpiW(now, value)) return;
    WritePrivateProfileStringW(section, key, value, ini);
    log_line("config: [%ls] %ls=%ls (was %ls)", section, key, value, now[0] == 1 ? L"unset" : now);
}

/* Windows' language when the game has it (Italian), else English. */
static const WCHAR *language(void)
{
    char v[16];
    ini_str("game", "language", "auto", v, sizeof v);
    if (!lstrcmpiA(v, "it")) return L"ita";
    if (!lstrcmpiA(v, "en")) return L"int";
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_ITALIAN ? L"ita" : L"int";
}

/* HP.exe's WinMain reads its command line with GetCommandLineW. Without "-nodetect", every start runs a second
   HP.exe ("testrendev=D3DDrv.D3DRenderDevice log=Detected.log", FUN_1090e030) to try Direct3D, and waits for it. */
static WCHAR g_cmdline[4096];

static LPWSTR WINAPI my_GetCommandLineW(void) { return g_cmdline; }

void config_init(void)
{
    const WCHAR *cmd = GetCommandLineW();
    log_line("command line: %ls", cmd);
    if (!StrStrIW(cmd, L"testrendev=") && !StrStrIW(cmd, L"nodetect")) {
        swprintf(g_cmdline, ARRAYSIZE(g_cmdline), L"%s -nodetect", cmd);
        hook_iat(GetModuleHandleA(NULL), "KERNEL32.dll", "GetCommandLineW", my_GetCommandLineW, NULL);
    } else lstrcpynW(g_cmdline, cmd, ARRAYSIZE(g_cmdline));
    WCHAR name[MAX_PATH];
    ini_path(cmd_value(cmd, L"INI=", name, MAX_PATH) ? name : L"HP.ini", g_hp_ini);
    ini_path(cmd_value(cmd, L"USERINI=", name, MAX_PATH) ? name : L"User.ini", g_user_ini);

    BOOL first = GetFileAttributesW(g_hp_ini) == INVALID_FILE_ATTRIBUTES;
    if (first) {
        WCHAR def[MAX_PATH];
        swprintf(def, MAX_PATH, L"%hs\\Default.ini", g_system);
        if (!CopyFileW(def, g_hp_ini, TRUE)) log_line("config: cannot copy %ls (%lu)", def, GetLastError());
        log_line("config: first start, %ls made from Default.ini", g_hp_ini);
    }
    if (GetFileAttributesW(g_user_ini) == INVALID_FILE_ATTRIBUTES) {
        WCHAR def[MAX_PATH];
        swprintf(def, MAX_PATH, L"%hs\\DefUser.ini", g_system);
        CopyFileW(def, g_user_ini, TRUE);
    }

    const WCHAR *ini = g_hp_ini;
    if (GetPrivateProfileIntW(L"FirstRun", L"FirstRun", 0, ini) < 433) set(ini, L"FirstRun", L"FirstRun", L"433");
    /* HP.exe picks the renderer at every start from the card D3DDrv saw (FUN_10901950): software for a card listed
       with Softwareonly in Default.ini or with less than 4 MB, Direct3D else; and the card's topRes becomes the
       options menu's largest resolution ([optionsettings] MaxRes, 1024 by default). The card is the one the port's
       renderer reports (dd7_ddraw.c, GetDeviceIdentifier), with 1 GB; the menu offers every mode. */
    set(ini, L"D3DDrv.D3DRenderDevice", L"dwVendorId", L"4318");
    set(ini, L"D3DDrv.D3DRenderDevice", L"dwDeviceId", L"336");
    set(ini, L"CARDCAP", L"VRAM", L"1048576");
    WCHAR maxres[16];
    DWORD sw, sh;
    game_monitor_size(&sw, &sh);
    swprintf(maxres, 16, L"%lu", max(sw, 1024));
    set(ini, L"optionsettings", L"MaxRes", maxres);
    set(ini, L"Engine.Engine", L"GameRenderDevice", L"D3DDrv.D3DRenderDevice");
    set(ini, L"Engine.Engine", L"WindowedRenderDevice", L"D3DDrv.D3DRenderDevice");
    set(ini, L"Engine.Engine", L"RenderDevice", L"D3DDrv.D3DRenderDevice");
    set(ini, L"Engine.Engine", L"Language", language());
    WCHAR def[MAX_PATH];
    swprintf(def, MAX_PATH, L"%hs\\Default.ini", g_system);
    set(def, L"Engine.Engine", L"Language", language());
    set(ini, L"WinDrv.WindowsClient", L"UseDirectInput", L"False");
    /* D3DDrv's precaching uploads the meshes' skins before they are drawn, without the polygons' PF_Masked: a
       texture is cached once, so masked skins (Harry's and Dumbledore's glasses) keep their see-through colour
       opaque. Without it every texture is uploaded the first time it is drawn, with its polygons' flags. */
    set(ini, L"D3DDrv.D3DRenderDevice", L"UsePrecache", L"False");

    char mode[16];
    ini_str("display", "mode", "fullscreen", mode, sizeof mode);
    BOOL window = !lstrcmpiA(mode, "window") || g_test_window;
    set(ini, L"WinDrv.WindowsClient", L"StartupFullscreen", window ? L"False" : L"True");

    if (first) {
        WCHAR w[16], h[16];
        DWORD dw, dh;
        game_default_mode(&dw, &dh);
        swprintf(w, 16, L"%lu", dw);
        swprintf(h, 16, L"%lu", dh);
        set(ini, L"WinDrv.WindowsClient", L"FullscreenViewportX", w);
        set(ini, L"WinDrv.WindowsClient", L"FullscreenViewportY", h);
        set(ini, L"WinDrv.WindowsClient", L"FullscreenColorBits", L"32");
        set(ini, L"WinDrv.WindowsClient", L"WindowedColorBits", L"32");
        set(ini, L"D3DDrv.D3DRenderDevice", L"Use32BitTextures", L"True");
        set(ini, L"D3DDrv.D3DRenderDevice", L"UseTrilinear", L"True");
    }
}
