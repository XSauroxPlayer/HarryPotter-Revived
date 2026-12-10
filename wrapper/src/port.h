#pragma once
#include <windows.h>

/* Folders, without a trailing backslash. */
extern char g_system[MAX_PATH];     /* the game's System folder (HP.exe, the DLLs, HP.ini) */
extern char g_root[MAX_PATH];       /* the game folder (System's parent) */
extern char g_ini[MAX_PATH];        /* <root>\HPRevived.ini: the port's settings */
extern BOOL g_test;                 /* HP_TEST=1: a background test run (test.c) */
extern BOOL g_test_window;          /* a test run in a window (not HP_TEST_FULLSCREEN=1) */
extern HMODULE g_self;

/* Replaces mod's import of dll!fn; FALSE if mod does not import it. */
BOOL hook_iat(HMODULE mod, const char *dll, const char *fn, void *repl, void **orig);
int ini_int(const char *section, const char *key, int def);
void ini_str(const char *section, const char *key, const char *def, char *out, DWORD size);

/* A hook every game module gets (main.c applies the list to each module of the System folder, also those loaded
   later): `orig` receives the real function. */
typedef struct Hook { const char *dll, *fn; void *repl; void **orig; } Hook;
void hooks_add(const Hook *list, int n);

void config_init(void);             /* config.c: HP.ini / User.ini before the engine reads them */
void game_init(void);               /* game.c: the window, the display modes, the mouse */
void widescreen_init(void);
void widescreen_engine_loaded(HMODULE engine);   /* widescreen.c: field of view, 4:3 menus; Engine.dll loaded */
int game_menu_offset(void);            /* game.c: the 4:3 menus' left margin in the game's pixels (0 = none) */
HWND game_window(void);
void game_monitor_size(DWORD *w, DWORD *h);
void game_default_mode(DWORD *w, DWORD *h);   /* full screen at the first start */
float game_render_scale(void);      /* how many times bigger than the game's pictures the GPU draws them */
void game_screen_to_game(POINT *p);
void game_to_screen(POINT *p);
/* tests (test.c) */
void test_init(void);
void test_silence_sound(void);
BOOL test_cursor(POINT *screen);    /* the test's cursor, in screen coordinates; FALSE if not a test */
SHORT test_key_state(int vk);       /* the test's keys for GetKeyState / GetAsyncKeyState */

HRESULT WINAPI dd7_DirectDrawCreateEx(GUID *guid, void **out, const GUID *iid, void *outer);   /* dd7_ddraw.c */
