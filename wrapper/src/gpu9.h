/* The Direct3D 9 side of the port's renderer (gpu9.c). Only plain types here: the Direct3D 7 headers the game's
   side (dd7.c) uses and the Direct3D 9 ones clash, so each side includes its own.

   Numbers that mean the same in Direct3D 7 and 9 pass through unchanged: render state, texture stage state and
   sampler state numbers (already translated by dd7.c), primitive types, FVF codes, clear flags, matrices (16
   floats), viewports, materials (17 floats) and lights (the D3DLIGHT7 and D3DLIGHT9 layouts are the same).
   Pixel formats are D3DFORMAT values: 21 A8R8G8B8, 22 X8R8G8B8, 23 R5G6B5, 24 X1R5G5B5, 25 A1R5G5B5,
   26 A4R4G4B4; depth formats 80 D16, 77 D24X8, 75 D24S8. */
#pragma once
#include <windows.h>

#define GPU_FMT_A8R8G8B8 21
#define GPU_FMT_X8R8G8B8 22
#define GPU_FMT_R5G6B5 23
#define GPU_FMT_X1R5G5B5 24
#define GPU_FMT_A1R5G5B5 25
#define GPU_FMT_A4R4G4B4 26
/* compressed (S3TC): the format number is the FOURCC, in Direct3D 7 and 9 alike; 4x4 pixel blocks of 8 bytes (DXT1)
   or 16 bytes (DXT2..5); a "row" of such a picture is a row of blocks */
#define GPU_FMT_DXT1 0x31545844
#define GPU_FMT_DXT2 0x32545844
#define GPU_FMT_DXT3 0x33545844
#define GPU_FMT_DXT4 0x34545844
#define GPU_FMT_DXT5 0x35545844
#define GPU_FMT_IS_DXT(f) ((f) >= GPU_FMT_DXT1 && (f) <= GPU_FMT_DXT5 && ((f) & 0xffffff) == 0x545844)
#define GPU_FMT_DXT_BLOCK(f) ((f) == GPU_FMT_DXT1 ? 8 : 16)
#define GPU_FMT_D16 80
#define GPU_FMT_D24X8 77
#define GPU_FMT_D24S8 75

typedef struct GpuTex GpuTex;     /* a texture with its mip levels */
typedef struct GpuTarget GpuTarget; /* a render target or a depth buffer */

BOOL gpu_init(HWND hwnd);
/* Render targets and depth buffers made from now on are k times the size the game asks for (see gpu9.c). */
void gpu_set_render_scale(float k);
BOOL gpu_ready(void);
void gpu_adapter_name(char *desc, int desc_size, char *driver, int driver_size, DWORD *vendor, DWORD *device);

GpuTex *gpu_tex_create(int w, int h, int levels, int format);
void gpu_tex_free(GpuTex *t);
void gpu_tex_upload(GpuTex *t, int level, const void *pixels, int pitch, int w, int h);

GpuTarget *gpu_target_create(int w, int h, int format, BOOL depth);
void gpu_target_free(GpuTarget *t);
BOOL gpu_target_read(GpuTarget *t, void *pixels, int pitch);       /* whole surface, same format */
BOOL gpu_target_write(GpuTarget *t, const void *pixels, int pitch);

void gpu_set_targets(GpuTarget *color, GpuTarget *depth);
void gpu_clear(DWORD count, const void *rects, DWORD flags, DWORD color, float z, DWORD stencil);
void gpu_begin_scene(void);
void gpu_end_scene(void);

void gpu_render_state(DWORD state, DWORD value);
void gpu_stage_state(DWORD stage, DWORD type, DWORD value);
void gpu_sampler_state(DWORD stage, DWORD type, DWORD value);
void gpu_transform(DWORD type, const float *m);
void gpu_viewport(DWORD x, DWORD y, DWORD w, DWORD h, float minz, float maxz);
void gpu_material(const void *material);
void gpu_light(DWORD index, const void *light);
void gpu_light_enable(DWORD index, BOOL on);
void gpu_clip_plane(DWORD index, const float *plane);
void gpu_texture(DWORD stage, GpuTex *t);

/* indices: NULL or `index_count` WORDs */
void gpu_draw(DWORD prim, DWORD fvf, const void *vertices, DWORD stride, DWORD vertex_count, const WORD *indices,
              DWORD index_count);

/* Shows `src` (part `sr`, NULL = all) on the window, in the part `dr` of its client area (NULL = all). */
void gpu_present(GpuTarget *src, const RECT *sr, const RECT *dr);
void gpu_trace_id(DWORD color);   /* tests: the next draw in this flat colour */
void gpu_save_next_frame(void);
int gpu_trace_lighting(char *out, int size);   /* tests: Direct3D 9's lighting state as text */   /* tests: the next presented frame saved (HP_FRAMES_DIR) */
/* The same for a picture in memory (X8R8G8B8 or R5G6B5). */
void gpu_present_pixels(const void *pixels, int pitch, int w, int h, int format, const RECT *dr);
/* The next present first fills the whole window with black (a movie starts in the middle of the screen). */
void gpu_black_next_present(void);
/* The game's gamma ramp (IDirectDrawGammaControl: 256 red, 256 green, 256 blue values 0..65535), applied to every
   picture shown. */
void gpu_set_gamma(const WORD ramp[3][256]);
