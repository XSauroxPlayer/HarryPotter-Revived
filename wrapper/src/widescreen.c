/* Wide pictures: the 3D view's field of view and the menus.

   Field of view. The engine's FovAngle (90 degrees) is the horizontal angle whatever the shape of the
   picture (FSceneNode::ComputeRenderSize: Proj.Z = SizeX / 2 / tan(FovAngle / 2)), so a picture wider than 4:3
   loses its top and bottom. With [display] widescreen_fov=1 the angle becomes the one of a 4:3 picture as high as
   this one, widened to the sides ("Hor+"): the 4:3 picture is unchanged, the wider ones show more.

   Engine.dll was built with incremental linking: every exported function is a 5-byte `jmp body` thunk, which the
   exports, the other modules and Engine itself all go through. The two thunks that turn FovAngle into a
   projection jump here instead:
   - FSceneNode::ComputeRenderSize (the world's frames, Canvas.DrawPortal's too): FovAngle is widened for the call;
   - APlayerPawn::execScreenToWorld (UnrealScript's screen-to-world projection): the same, with the viewport's
     shape, so that it matches the picture.

   Menus. The menus (UWindow: the book, its pages, the message boxes, the spell book; HPConsole) are laid out on
   640x480 and scaled by the canvas' width / 640, so a wider picture cuts their bottom off. With [display]
   menus_4_3=1 the console draws on a 4:3 box in the middle of the canvas: the scripts then scale by the height /
   480 and the menus keep their shape, the bands at the sides showing the picture behind. The game's HUD and
   subtitles (the player's PostRender, before the console's) keep the whole width. The mouse the game sees is
   counted from the box (game.c, game_menu_offset). UGameEngine::Draw sends the console its PostRender event with
   FindFunctionChecked (imported from Core: hooked, it tells the console's PostRender function) and the virtual
   UObject::ProcessEvent (Core.dll is built with incremental linking too: its thunk is redirected). */
#include "port.h"
#include "log.h"
#include <math.h>

/* Offsets in HP's Engine (UE1 v433): FSceneNode.Viewport 0x00, .X 0xa8, .Y 0xac; UViewport.Actor 0x30,
   .SizeX 0x70, .SizeY 0x74; AActor.FovAngle 0x370 (as ComputeRenderSize and execScreenToWorld read them). */
#define FRAME_VIEWPORT 0x00
#define FRAME_X 0xa8
#define FRAME_Y 0xac
#define VIEWPORT_ACTOR 0x30
#define VIEWPORT_SIZEX 0x70
#define VIEWPORT_SIZEY 0x74
#define ACTOR_FOV 0x370
/* UCanvas (as UCanvas::Update writes them): OrgX 0x34, ClipX 0x3c, ClipY 0x40 (floats), SizeX 0x60 (int) */
#define CANVAS_ORGX 0x34
#define CANVAS_CLIPX 0x3c
#define CANVAS_CLIPY 0x40
#define CANVAS_SIZEX 0x60

typedef void(__fastcall *ComputeRenderSizeFn)(BYTE *frame, void *edx);
typedef void(__fastcall *ScreenToWorldFn)(BYTE *pawn, void *edx, void *stack, void *result);
typedef void *(__fastcall *FindFunctionCheckedFn)(BYTE *object, void *edx, int name, int global);
typedef void(__fastcall *ProcessEventFn)(BYTE *object, void *edx, void *function, void *parms, void *result);
typedef const WCHAR *(__fastcall *GetNameFn)(BYTE *object, void *edx);
static ComputeRenderSizeFn real_ComputeRenderSize;
static FindFunctionCheckedFn real_FindFunctionChecked;
static ProcessEventFn real_ProcessEvent;
static GetNameFn object_name;            /* UObject::GetName */
static const int *g_post_render_name;    /* Engine's ENGINE_PostRender (an FName: its index) */
static void *g_console_post_render;      /* the console class' PostRender function */
#define OBJECT_CLASS 0x24                /* UObject.Class */
static ScreenToWorldFn real_ScreenToWorld;
static BYTE *g_viewport;   /* the last viewport a world frame was drawn for (the game has one) */

/* The horizontal angle that shows, at w x h, what `fov` shows at 4:3 with the same height. */
static float hor_plus(float fov, int w, int h)
{
    if (w <= 0 || h <= 0 || w * 3 <= h * 4 || fov <= 0.0f || fov >= 179.0f) return fov;
    double t = tan(fov * 3.14159265358979 / 360.0) * (double)w * 3.0 / ((double)h * 4.0);
    return (float)(atan(t) * 360.0 / 3.14159265358979);
}

static void __fastcall my_ComputeRenderSize(BYTE *frame, void *edx)
{
    BYTE *viewport = *(BYTE **)(frame + FRAME_VIEWPORT);
    BYTE *actor = viewport ? *(BYTE **)(viewport + VIEWPORT_ACTOR) : NULL;
    if (!actor) {
        real_ComputeRenderSize(frame, edx);
        return;
    }
    g_viewport = viewport;
    float *fov = (float *)(actor + ACTOR_FOV), old = *fov;
    *fov = hor_plus(old, *(int *)(frame + FRAME_X), *(int *)(frame + FRAME_Y));
    real_ComputeRenderSize(frame, edx);
    *fov = old;
}

static void __fastcall my_ScreenToWorld(BYTE *pawn, void *edx, void *stack, void *result)
{
    BYTE *viewport = g_viewport;
    if (!viewport || *(BYTE **)(viewport + VIEWPORT_ACTOR) != pawn) {
        real_ScreenToWorld(pawn, edx, stack, result);
        return;
    }
    float *fov = (float *)(pawn + ACTOR_FOV), old = *fov;
    *fov = hor_plus(old, *(int *)(viewport + VIEWPORT_SIZEX), *(int *)(viewport + VIEWPORT_SIZEY));
    real_ScreenToWorld(pawn, edx, stack, result);
    *fov = old;
}

static void *__fastcall my_FindFunctionChecked(BYTE *object, void *edx, int name, int global)
{
    void *f = real_FindFunctionChecked(object, edx, name, global);
    if (!g_console_post_render && g_post_render_name && name == *g_post_render_name && object && object_name) {
        BYTE *cls = *(BYTE **)(object + OBJECT_CLASS);
        const WCHAR *n = cls ? object_name(cls, NULL) : NULL;
        if (n && wcsstr(n, L"Console")) {
            g_console_post_render = f;
            log_line("widescreen: the menus (%ls) drawn in a 4:3 box", n);
        }
    }
    return f;
}

static void console_post_render(BYTE *console, void *edx, void *function, void *parms, void *result)
{
    BYTE *canvas = *(BYTE **)parms;
    float *org = (float *)(canvas + CANVAS_ORGX), *clip = (float *)(canvas + CANVAS_CLIPX);
    int *size = (int *)(canvas + CANVAS_SIZEX);
    float h = *(float *)(canvas + CANVAS_CLIPY), w = h * 4.0f / 3.0f;
    if (*org != 0.0f || *clip <= w + 1.0f) {   /* a canvas already moved, or not wider than 4:3 */
        real_ProcessEvent(console, edx, function, parms, result);
        return;
    }
    float old_org = *org, old_clip = *clip;
    int old_size = *size;
    *org = (float)(int)((old_clip - w) / 2);
    *clip = w;
    *size = (int)w;
    real_ProcessEvent(console, edx, function, parms, result);
    *org = old_org;
    *clip = old_clip;
    *size = old_size;
}

static void __fastcall my_ProcessEvent(BYTE *object, void *edx, void *function, void *parms, void *result)
{
    if (function == g_console_post_render && function && parms) console_post_render(object, edx, function, parms, result);
    else real_ProcessEvent(object, edx, function, parms, result);
}

void widescreen_init(void)
{
    static const Hook hooks[] = {
        { "Core.dll", "?FindFunctionChecked@UObject@@QAEPAVUFunction@@VFName@@H@Z", my_FindFunctionChecked,
          (void **)&real_FindFunctionChecked },
    };
    if (ini_int("display", "menus_4_3", 1)) hooks_add(hooks, ARRAYSIZE(hooks));
}

/* Points the exported thunk `name` (E9 rel32) at `repl`; *orig gets the body it jumped to. */
static BOOL redirect_thunk(HMODULE engine, const char *name, void *repl, void **orig)
{
    BYTE *p = (BYTE *)GetProcAddress(engine, name);
    if (!p || p[0] != 0xE9) {
        log_line("widescreen: %s is not a jump thunk (%p)", name, p);
        return FALSE;
    }
    *orig = p + 5 + *(LONG *)(p + 1);
    DWORD old;
    if (!VirtualProtect(p + 1, 4, PAGE_EXECUTE_READWRITE, &old)) return FALSE;
    *(LONG *)(p + 1) = (LONG)((BYTE *)repl - (p + 5));
    VirtualProtect(p + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return TRUE;
}

void widescreen_engine_loaded(HMODULE engine)
{
    static BOOL done;
    if (done) return;
    done = TRUE;
    HMODULE core = GetModuleHandleA("Core.dll");
    void *pe;
    if (ini_int("display", "menus_4_3", 1) && core && real_FindFunctionChecked &&
        redirect_thunk(core, "?ProcessEvent@UObject@@UAEXPAVUFunction@@PAX1@Z", my_ProcessEvent, &pe)) {
        real_ProcessEvent = (ProcessEventFn)pe;
        object_name = (GetNameFn)GetProcAddress(core, "?GetName@UObject@@QBEPBGXZ");
        g_post_render_name = (const int *)GetProcAddress(engine, "?ENGINE_PostRender@@3VFName@@A");
    }
    if (!ini_int("display", "widescreen_fov", 1)) return;
    void *crs, *stw;
    if (!redirect_thunk(engine, "?ComputeRenderSize@FSceneNode@@QAEXXZ", my_ComputeRenderSize, &crs)) return;
    real_ComputeRenderSize = (ComputeRenderSizeFn)crs;
    if (redirect_thunk(engine, "?execScreenToWorld@APlayerPawn@@QAEXAAUFFrame@@QAX@Z", my_ScreenToWorld, &stw))
        real_ScreenToWorld = (ScreenToWorldFn)stw;
    log_line("widescreen: field of view widened (Hor+)");
}
