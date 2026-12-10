/* HarryPotter.exe: starts System\HP.exe, the game's own program, from the game folder.

   HarryPotter.exe [arguments...]   (the arguments go to HP.exe, e.g. a map name)

   The port's settings (HPRevived.ini, next to this program) are applied by the port's System\Window.dll when HP.exe
   starts: nothing to write here, nothing goes outside the game folder or to the registry. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <string.h>

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmd, int show)
{
    (void)inst; (void)prev; (void)cmd;
    WCHAR dir[MAX_PATH], exe[MAX_PATH];
    GetModuleFileNameW(NULL, dir, MAX_PATH);
    *wcsrchr(dir, L'\\') = 0;
    wsprintfW(exe, L"%s\\System\\HP.exe", dir);
    lstrcatW(dir, L"\\System");

    static WCHAR line[8192];
    int argc;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int len = wsprintfW(line, L"\"%s\"", exe);
    for (int i = 1; argv && i < argc; i++)
        if (len + lstrlenW(argv[i]) + 4 < (int)ARRAYSIZE(line)) len += wsprintfW(line + len, L" %s", argv[i]);

    STARTUPINFOW si = { sizeof si };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = (WORD)show;
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, line, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        WCHAR msg[MAX_PATH + 64];
        wsprintfW(msg, L"Cannot start %s (error %lu).", exe, GetLastError());
        MessageBoxW(NULL, msg, L"Harry Potter", MB_ICONERROR);
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
