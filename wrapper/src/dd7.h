/* The port's renderer, game side: DirectDraw 7 and Direct3D 7 objects (dd7_ddraw.c, dd7_device.c) on gpu9.c.

   Written for Force Commander, then Black & White and AirXonix Revived; the game's renderer creates them through
   DirectDrawCreateEx and uses:
   - a primary surface, a clipper on the game window, an off-screen 3D render target with a depth buffer attached,
     copied to the primary with Blt each frame (or a flip chain in full screen);
   - textures (with mip levels) in system memory and "video memory", copied with IDirect3DDevice7::Load;
   - the fixed-function pipeline: transforms, lights, material, render and texture stage states, state blocks,
     vertex buffers and user-memory vertices.
   Every surface the game can lock keeps its pixels in memory (`mem`); textures go to the GPU when used after a
   change, render targets live on the GPU and are read back only when the game locks them. */
#pragma once
#include <windows.h>
#include <stddef.h>
#include <ddraw.h>
#include <d3d.h>
#include "gpu9.h"

enum { S_PRIMARY, S_TARGET, S_DEPTH, S_TEXTURE, S_PLAIN };

typedef struct DDraw {
    IDirectDraw7 iface;
    IDirect3D7 d3d;
    IDirectDraw2 dd2;                 /* the old interface: the game asks it only for GetAvailableVidMem */
    LONG ref;
    HWND hwnd;
    DWORD mode_w, mode_h, mode_bpp;   /* display mode the game set (full screen); the desktop is left alone */
    BOOL fullscreen;                  /* exclusive full-screen cooperative level */
} DDraw;

typedef struct PrivData {          /* SetPrivateData */
    struct PrivData *next;
    GUID guid;
    DWORD size, flags;
    BYTE data[1];
} PrivData;

typedef struct Surface Surface;
struct Surface {
    IDirectDrawSurface7 iface;
    IDirectDrawSurface iface1;        /* the first version (dd7_ddraw.c) */
    LONG ref;
    DDraw *dd;
    DDSURFACEDESC2 desc;
    int kind;
    int bpp;                          /* bytes per pixel */
    int format;                       /* GPU_FMT_* */
    BYTE *mem;                        /* pixels, desc.lPitch per row (not for depth buffers and the primary) */
    Surface *top;                     /* texture: the first mip level (itself for the first) */
    Surface *next;                    /* texture: the next mip level */
    int level;
    GpuTex *tex;                      /* texture, on the first level */
    BOOL dirty;                       /* texture: changed since the upload (on the first level) */
    GpuTarget *target;                /* render target or depth buffer */
    BOOL gpu_newer, cpu_newer;        /* render target: which copy is newer */
    Surface *depth;                   /* render target: attached depth buffer */
    Surface *back;                    /* primary of a flip chain: the back buffer */
    Surface *owner;                   /* a flip chain's back buffer: its primary, which destroys it (as DirectDraw
                                         does: releasing it to 0 while the primary lives does not) */
    IDirectDrawClipper *clipper;
    DDCOLORKEY ckey;
    BOOL has_ckey;
    DWORD lock_flags;
    BYTE *shot;                       /* primary: what a Lock returns, a copy of the last picture drawn */
    HDC dc;                           /* GetDC: a 32-bit DIB with a copy of the pixels */
    HBITMAP dib, old_bitmap;
    DWORD *dib_bits;
    PrivData *priv;
};

typedef struct VertexBuffer {
    IDirect3DVertexBuffer7 iface;
    LONG ref;
    D3DVERTEXBUFFERDESC desc;
    DWORD stride;
    BYTE *mem;
} VertexBuffer;

extern CRITICAL_SECTION g_dd7_lock;
#define LOCKED_ENTER() EnterCriticalSection(&g_dd7_lock)
#define LOCKED_LEAVE() LeaveCriticalSection(&g_dd7_lock)

#define DD7_CONTAINER(p, type, field) ((type *)((BYTE *)(p) - offsetof(type, field)))
static inline Surface *SURF(IDirectDrawSurface7 *p) { return (Surface *)p; }
static inline DDraw *DDRAW(IDirectDraw7 *p) { return (DDraw *)p; }

/* dd7_ddraw.c */
void dd7_init(void);                      /* the renderer's lock, at start-up */
BOOL dd7_gpu(void);                       /* the Direct3D 9 device, created on the game window when first needed */
void surface_sync_texture(Surface *s);    /* uploads a changed texture */
void surface_to_gpu(Surface *s);          /* render target: writes the memory copy if it is newer */
void surface_drawn(Surface *s);           /* render target: the GPU copy is now newer */
DWORD fvf_stride(DWORD fvf);
void surface_free_private(Surface *s);     /* drops its SetPrivateData list */
void surface_copy(Surface *dst, const RECT *dr, Surface *src, const RECT *sr);   /* in memory, no colour key */
HWND game_window(void);                   /* game.c */
BOOL game_place_window(HWND hwnd, DWORD w, DWORD h);   /* game.c: full screen on hwnd; TRUE = cover the monitor */
int game_modes(DWORD sizes[][2], int max);   /* game.c: the display modes offered */

/* dd7_device.c */
extern const IDirect3D7Vtbl d3d7_vtbl;
extern Surface *g_dd7_target;             /* the device's render target */
void device_targets_changed(void);
void dd7_trace_frame_end(void);          /* tests: HP_TRACE_AT, at each Flip */
