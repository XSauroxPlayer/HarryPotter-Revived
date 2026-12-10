/* HarryPotter.exe: asks the language and the display mode, then starts System\HP.exe, the game's own program.

   HarryPotter.exe [arguments...]   (the arguments go to HP.exe, e.g. a map name; with arguments nothing is asked)

   The choice is written to HPRevived.ini, next to this program ([game] language, [display] mode); the port's
   System\Window.dll applies it when HP.exe starts. [launcher] ask=0 ("don't ask again") starts the game at once;
   holding Shift while starting shows the choice again. Nothing goes outside the game folder or to the registry. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <string.h>
#include "resource.h"

static WCHAR g_dir[MAX_PATH], g_ini[MAX_PATH];

/* The window's texts in the language chosen in it. */
static void set_texts(HWND d, BOOL it)
{
    static const struct { int id; const WCHAR *it, *en; } texts[] = {
        { IDC_LANG_GROUP, L"Lingua (testi e voci)", L"Language (texts and voices)" },
        { IDC_MODE_GROUP, L"Schermo", L"Display" },
        { IDC_FULLSCREEN, L"Schermo intero", L"Full screen" },
        { IDC_WINDOW, L"Finestra", L"Window" },
        { IDC_DONT_ASK, L"Non chiedere più (tieni premuto Maiusc all'avvio per vedere di nuovo questa finestra)",
          L"Don't ask again (hold Shift while starting to see this window again)" },
        { IDOK, L"Gioca", L"Play" },
        { IDCANCEL, L"Esci", L"Quit" },
    };
    for (int i = 0; i < ARRAYSIZE(texts); i++) SetDlgItemTextW(d, texts[i].id, it ? texts[i].it : texts[i].en);
    SetWindowTextW(d, it ? L"Harry Potter e la Pietra Filosofale" : L"Harry Potter and the Philosopher's Stone");
}

static INT_PTR CALLBACK choice_proc(HWND d, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)lp;
    switch (msg) {
    case WM_INITDIALOG: {
        WCHAR v[32];
        GetPrivateProfileStringW(L"game", L"language", L"auto", v, ARRAYSIZE(v), g_ini);
        BOOL it = !lstrcmpiW(v, L"it") ||
                  (lstrcmpiW(v, L"en") && PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_ITALIAN);
        CheckRadioButton(d, IDC_ITALIAN, IDC_ENGLISH, it ? IDC_ITALIAN : IDC_ENGLISH);
        GetPrivateProfileStringW(L"display", L"mode", L"fullscreen", v, ARRAYSIZE(v), g_ini);
        CheckRadioButton(d, IDC_FULLSCREEN, IDC_WINDOW, !lstrcmpiW(v, L"window") ? IDC_WINDOW : IDC_FULLSCREEN);
        set_texts(d, it);
        HICON icon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDI_GAME));
        if (icon) {
            SendMessageW(d, WM_SETICON, ICON_BIG, (LPARAM)icon);
            SendMessageW(d, WM_SETICON, ICON_SMALL, (LPARAM)icon);
        }
        SetForegroundWindow(d);
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_ITALIAN:
        case IDC_ENGLISH:
            set_texts(d, IsDlgButtonChecked(d, IDC_ITALIAN) == BST_CHECKED);
            return TRUE;
        case IDOK:
            WritePrivateProfileStringW(L"game", L"language",
                                       IsDlgButtonChecked(d, IDC_ITALIAN) == BST_CHECKED ? L"it" : L"en", g_ini);
            WritePrivateProfileStringW(L"display", L"mode",
                                       IsDlgButtonChecked(d, IDC_WINDOW) == BST_CHECKED ? L"window" : L"fullscreen",
                                       g_ini);
            WritePrivateProfileStringW(L"launcher", L"ask",
                                       IsDlgButtonChecked(d, IDC_DONT_ASK) == BST_CHECKED ? L"0" : L"1", g_ini);
            EndDialog(d, IDOK);
            return TRUE;
        case IDCANCEL:
            EndDialog(d, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmd, int show)
{
    (void)prev; (void)cmd;
    GetModuleFileNameW(NULL, g_dir, MAX_PATH);
    *wcsrchr(g_dir, L'\\') = 0;
    wsprintfW(g_ini, L"%s\\HPRevived.ini", g_dir);

    int argc;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    BOOL ask = GetPrivateProfileIntW(L"launcher", L"ask", 1, g_ini) || GetKeyState(VK_SHIFT) < 0;
    if (argc <= 1 && ask && DialogBoxW(inst, MAKEINTRESOURCEW(IDD_CHOICE), NULL, choice_proc) != IDOK) return 0;

    WCHAR exe[MAX_PATH], sys[MAX_PATH];
    wsprintfW(exe, L"%s\\System\\HP.exe", g_dir);
    wsprintfW(sys, L"%s\\System", g_dir);
    static WCHAR line[8192];
    int len = wsprintfW(line, L"\"%s\"", exe);
    for (int i = 1; argv && i < argc; i++)
        if (len + lstrlenW(argv[i]) + 4 < (int)ARRAYSIZE(line)) len += wsprintfW(line + len, L" %s", argv[i]);

    STARTUPINFOW si = { sizeof si };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = (WORD)show;
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, line, NULL, NULL, FALSE, 0, NULL, sys, &si, &pi)) {
        WCHAR msg[MAX_PATH + 64];
        wsprintfW(msg, L"Cannot start %s (error %lu).", exe, GetLastError());
        MessageBoxW(NULL, msg, L"Harry Potter", MB_ICONERROR);
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
