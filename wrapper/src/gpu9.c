/* The port's renderer, Direct3D 9 side: one Direct3D 9Ex device on the game window. See gpu9.h.

   - The swap chain has the size of the window's client area (changed when the window changes) and keeps its
     picture between presents (D3DSWAPEFFECT_COPY): the game copies parts of its picture to the screen (a movie
     in a band of the window), each copy is presented at once.
   - Textures are dynamic textures, written whole level by level from the game side's memory copy.
   - Render targets have a system memory twin for the game's reads and writes (Lock).
   - Render scale (gpu_set_render_scale): render targets and depth buffers are made k times the size the game asked
     for. The game keeps drawing in its own pixels: viewports, clear rectangles and pre-transformed (XYZRHW) vertices
     are scaled here to the current target, the 3D pipeline follows the viewport by itself. The game's reads and
     writes of a scaled target go through a copy at its own size (scaled on the GPU). */
#include "gpu9.h"
#include "port.h"
#include "log.h"
#include <d3d9.h>
#include <d3dcommon.h>
#include <stdio.h>
#include <stdlib.h>

struct GpuTex { IDirect3DTexture9 *tex; int w, h, levels, format; };
struct GpuTarget {
    IDirect3DSurface9 *surf, *sys;
    IDirect3DSurface9 *lowres;    /* scaled targets: a render target at the game's size, for Lock */
    int w, h;                     /* on the GPU */
    int lw, lh;                   /* the game's size */
    float kx, ky;                 /* w / lw, h / lh */
    int format;
    BOOL depth;
};

static IDirect3D9Ex *g_d3d;
static IDirect3DDevice9Ex *g_dev;
static HWND g_hwnd;
static D3DPRESENT_PARAMETERS g_pp;
static BOOL g_in_scene;
static IDirect3DSurface9 *g_pix_sys, *g_pix_vid;    /* gpu_present_pixels */
static int g_pix_w, g_pix_h;
static DWORD g_frame_ms, g_next_frame;   /* frame dump (tests): HP_FRAMES=<seconds> HP_FRAMES_DIR=<folder> */
static int g_frame_no;
static char g_frame_dir[MAX_PATH];
static float g_scale = 1.0f;             /* gpu_set_render_scale */
static GpuTarget *g_color;               /* the current render target */
static GpuTarget *g_depth;               /* the current depth buffer */
static int g_out_w, g_out_h;             /* the part of the back buffer shown: the client area's size */
static BYTE *g_scaled_verts;             /* gpu_draw: pre-transformed vertices scaled to the target */
static DWORD g_scaled_size;

static BOOL g_black_next;
void gpu_black_next_present(void) { g_black_next = TRUE; }
void gpu_set_render_scale(float k) { g_scale = k > 0.0f ? k : 1.0f; }

static void client_size(int *w, int *h)
{
    RECT r;
    GetClientRect(g_hwnd, &r);
    *w = r.right > 0 ? r.right : 1;
    *h = r.bottom > 0 ? r.bottom : 1;
}

BOOL gpu_init(HWND hwnd)
{
    if (g_dev) return TRUE;
    g_hwnd = hwnd;
    HRESULT hr = Direct3DCreate9Ex(D3D_SDK_VERSION, &g_d3d);
    if (FAILED(hr)) {
        log_line("gpu: Direct3DCreate9Ex failed %08lx", hr);
        return FALSE;
    }
    /* The swap chain is made as big as the monitor at once: when the window changes size (in full screen it is
       made as big as the monitor after the game's device exists) only a part of it is drawn and presented. A
       ResetEx would put the device's render target, depth buffer and states back to their defaults. */
    int w, h;
    client_size(&w, &h);
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
    ZeroMemory(&g_pp, sizeof g_pp);
    g_pp.BackBufferWidth = max(w, mi.rcMonitor.right - mi.rcMonitor.left);
    g_pp.BackBufferHeight = max(h, mi.rcMonitor.bottom - mi.rcMonitor.top);
    g_pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    g_pp.BackBufferCount = 1;
    g_pp.SwapEffect = D3DSWAPEFFECT_COPY;
    g_pp.hDeviceWindow = hwnd;
    g_pp.Windowed = TRUE;
    g_pp.PresentationInterval = ini_int("display", "vsync", 1) ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_IMMEDIATE;
    hr = IDirect3D9Ex_CreateDeviceEx(g_d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
                                     D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &g_pp, NULL, &g_dev);
    if (FAILED(hr)) {
        log_line("gpu: CreateDeviceEx failed %08lx", hr);
        return FALSE;
    }
    log_line("gpu: Direct3D 9Ex device, window %dx%d, swap chain %ux%u", w, h, g_pp.BackBufferWidth,
             g_pp.BackBufferHeight);
    char v[32];
    if (GetEnvironmentVariableA("HP_FRAMES", v, sizeof v) && GetEnvironmentVariableA("HP_FRAMES_DIR", g_frame_dir, MAX_PATH)) {
        g_frame_ms = (DWORD)(atof(v) * 1000);
        g_next_frame = GetTickCount() + g_frame_ms;
    }
    return TRUE;
}

BOOL gpu_ready(void) { return g_dev != NULL; }

void gpu_adapter_name(char *desc, int desc_size, char *driver, int driver_size, DWORD *vendor, DWORD *device)
{
    D3DADAPTER_IDENTIFIER9 id = { 0 };
    if (g_d3d) IDirect3D9Ex_GetAdapterIdentifier(g_d3d, D3DADAPTER_DEFAULT, 0, &id);
    lstrcpynA(desc, id.Description[0] ? id.Description : "Direct3D 9", desc_size);
    lstrcpynA(driver, id.Driver[0] ? id.Driver : "d3d9.dll", driver_size);
    *vendor = id.VendorId;
    *device = id.DeviceId;
}

/* ---- textures ---- */

static int bytes_per_pixel(int format)
{
    return format == GPU_FMT_A8R8G8B8 || format == GPU_FMT_X8R8G8B8 || format == GPU_FMT_D24X8 ||
           format == GPU_FMT_D24S8 ? 4 : 2;
}

GpuTex *gpu_tex_create(int w, int h, int levels, int format)
{
    GpuTex *t = calloc(1, sizeof *t);
    HRESULT hr = IDirect3DDevice9Ex_CreateTexture(g_dev, w, h, levels, D3DUSAGE_DYNAMIC, (D3DFORMAT)format,
                                                  D3DPOOL_DEFAULT, &t->tex, NULL);
    if (FAILED(hr)) {
        log_once("gpu: CreateTexture %dx%d levels %d format %d failed %08lx", w, h, levels, format, hr);
        free(t);
        return NULL;
    }
    t->w = w; t->h = h; t->levels = levels; t->format = format;
    return t;
}

void gpu_tex_free(GpuTex *t)
{
    if (!t) return;
    IDirect3DTexture9_Release(t->tex);
    free(t);
}

void gpu_tex_upload(GpuTex *t, int level, const void *pixels, int pitch, int w, int h)
{
    D3DLOCKED_RECT lr;
    /* D3DLOCK_DISCARD drops the whole texture, the other levels too: only for level 0, which comes first
       (dd7_ddraw.c uploads every level, in order). */
    DWORD flags = level ? 0 : D3DLOCK_DISCARD;
    if (!t || level >= t->levels || FAILED(IDirect3DTexture9_LockRect(t->tex, level, &lr, NULL, flags))) return;
    int row = w * bytes_per_pixel(t->format);
    if (GPU_FMT_IS_DXT(t->format)) {   /* rows of 4x4 blocks */
        row = max(1, (w + 3) / 4) * GPU_FMT_DXT_BLOCK(t->format);
        h = max(1, (h + 3) / 4);
    }
    for (int y = 0; y < h; y++) memcpy((BYTE *)lr.pBits + y * lr.Pitch, (const BYTE *)pixels + y * pitch, row);
    IDirect3DTexture9_UnlockRect(t->tex, level);
}

/* ---- render targets ---- */

GpuTarget *gpu_target_create(int lw, int lh, int format, BOOL depth)
{
    GpuTarget *t = calloc(1, sizeof *t);
    int w = (int)(lw * g_scale + 0.5f), h = (int)(lh * g_scale + 0.5f);
    HRESULT hr = depth
        ? IDirect3DDevice9Ex_CreateDepthStencilSurface(g_dev, w, h, (D3DFORMAT)format, D3DMULTISAMPLE_NONE, 0, FALSE, &t->surf, NULL)
        : IDirect3DDevice9Ex_CreateRenderTarget(g_dev, w, h, (D3DFORMAT)format, D3DMULTISAMPLE_NONE, 0, FALSE, &t->surf, NULL);
    if (FAILED(hr)) {
        log_line("gpu: create %s %dx%d format %d failed %08lx", depth ? "depth buffer" : "render target", w, h, format, hr);
        free(t);
        return NULL;
    }
    t->w = w; t->h = h; t->lw = lw; t->lh = lh; t->format = format; t->depth = depth;
    t->kx = (float)w / lw;
    t->ky = (float)h / lh;
    if (w != lw || h != lh) log_debug("gpu: %s %dx%d drawn at %dx%d", depth ? "depth buffer" : "render target", lw, lh, w, h);
    if (!depth) {
        IDirect3DSurface9 *old = NULL;
        IDirect3DDevice9Ex_GetRenderTarget(g_dev, 0, &old);
        IDirect3DDevice9Ex_SetRenderTarget(g_dev, 0, t->surf);
        IDirect3DDevice9Ex_Clear(g_dev, 0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
        IDirect3DDevice9Ex_SetRenderTarget(g_dev, 0, old);
        if (old) IDirect3DSurface9_Release(old);
    }
    return t;
}

void gpu_target_free(GpuTarget *t)
{
    if (!t) return;
    if (t == g_color) g_color = NULL;
    if (t == g_depth) g_depth = NULL;
    IDirect3DSurface9_Release(t->surf);
    if (t->sys) IDirect3DSurface9_Release(t->sys);
    if (t->lowres) IDirect3DSurface9_Release(t->lowres);
    free(t);
}

static BOOL scaled(const GpuTarget *t) { return t->w != t->lw || t->h != t->lh; }

/* The memory twin at the game's size and, for a scaled target, the render target at that size it goes through. */
static BOOL target_sys(GpuTarget *t)
{
    if (!t->sys && FAILED(IDirect3DDevice9Ex_CreateOffscreenPlainSurface(g_dev, t->lw, t->lh, (D3DFORMAT)t->format,
                                                                          D3DPOOL_SYSTEMMEM, &t->sys, NULL)))
        return FALSE;
    return !scaled(t) || t->lowres ||
           SUCCEEDED(IDirect3DDevice9Ex_CreateRenderTarget(g_dev, t->lw, t->lh, (D3DFORMAT)t->format, D3DMULTISAMPLE_NONE,
                                                           0, FALSE, &t->lowres, NULL));
}

static void end_scene_for_copy(void)
{
    if (g_in_scene) {
        IDirect3DDevice9Ex_EndScene(g_dev);
        g_in_scene = FALSE;
    }
}

BOOL gpu_target_read(GpuTarget *t, void *pixels, int pitch)
{
    if (!t || t->depth || !target_sys(t)) return FALSE;
    end_scene_for_copy();
    if (scaled(t)) {
        log_once("gpu: the game reads a scaled render target (%dx%d drawn at %dx%d)", t->lw, t->lh, t->w, t->h);
        if (FAILED(IDirect3DDevice9Ex_StretchRect(g_dev, t->surf, NULL, t->lowres, NULL, D3DTEXF_LINEAR)) ||
            FAILED(IDirect3DDevice9Ex_GetRenderTargetData(g_dev, t->lowres, t->sys))) return FALSE;
    } else if (FAILED(IDirect3DDevice9Ex_GetRenderTargetData(g_dev, t->surf, t->sys))) return FALSE;
    D3DLOCKED_RECT lr;
    if (FAILED(IDirect3DSurface9_LockRect(t->sys, &lr, NULL, D3DLOCK_READONLY))) return FALSE;
    int row = t->lw * bytes_per_pixel(t->format);
    for (int y = 0; y < t->lh; y++) memcpy((BYTE *)pixels + y * pitch, (BYTE *)lr.pBits + y * lr.Pitch, row);
    IDirect3DSurface9_UnlockRect(t->sys);
    return TRUE;
}

BOOL gpu_target_write(GpuTarget *t, const void *pixels, int pitch)
{
    if (!t || t->depth || !target_sys(t)) return FALSE;
    D3DLOCKED_RECT lr;
    if (FAILED(IDirect3DSurface9_LockRect(t->sys, &lr, NULL, 0))) return FALSE;
    int row = t->lw * bytes_per_pixel(t->format);
    for (int y = 0; y < t->lh; y++) memcpy((BYTE *)lr.pBits + y * lr.Pitch, (const BYTE *)pixels + y * pitch, row);
    IDirect3DSurface9_UnlockRect(t->sys);
    end_scene_for_copy();
    if (!scaled(t)) return SUCCEEDED(IDirect3DDevice9Ex_UpdateSurface(g_dev, t->sys, NULL, t->surf, NULL));
    log_once("gpu: the game writes a scaled render target (%dx%d drawn at %dx%d)", t->lw, t->lh, t->w, t->h);
    return SUCCEEDED(IDirect3DDevice9Ex_UpdateSurface(g_dev, t->sys, NULL, t->lowres, NULL)) &&
           SUCCEEDED(IDirect3DDevice9Ex_StretchRect(g_dev, t->lowres, NULL, t->surf, NULL, D3DTEXF_LINEAR));
}

void gpu_set_targets(GpuTarget *color, GpuTarget *depth)
{
    if (color) {
        IDirect3DDevice9Ex_SetRenderTarget(g_dev, 0, color->surf);
        g_color = color;
    }
    g_depth = depth;
    IDirect3DDevice9Ex_SetDepthStencilSurface(g_dev, depth ? depth->surf : NULL);
}

static void scene(void)
{
    if (!g_in_scene && SUCCEEDED(IDirect3DDevice9Ex_BeginScene(g_dev))) g_in_scene = TRUE;
}

void gpu_begin_scene(void) { scene(); }
void gpu_end_scene(void) { end_scene_for_copy(); }

void gpu_clear(DWORD count, const void *rects, DWORD flags, DWORD color, float z, DWORD stencil)
{
    IDirect3DSurface9 *ds = NULL;
    if (FAILED(IDirect3DDevice9Ex_GetDepthStencilSurface(g_dev, &ds)) || !ds) flags &= ~(D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL);
    if (ds) {
        D3DSURFACE_DESC d;
        IDirect3DSurface9_GetDesc(ds, &d);
        if (d.Format != D3DFMT_D24S8) flags &= ~D3DCLEAR_STENCIL;
        IDirect3DSurface9_Release(ds);
    }
    if (!flags) return;
    if (count && rects && g_color && scaled(g_color)) {
        D3DRECT r[16];
        for (DWORD done = 0; done < count; ) {   /* in batches of 16 */
            DWORD n = min(count - done, 16);
            for (DWORD i = 0; i < n; i++) {
                const D3DRECT *in = (const D3DRECT *)rects + done + i;
                r[i].x1 = (LONG)(in->x1 * g_color->kx + 0.5f); r[i].x2 = (LONG)(in->x2 * g_color->kx + 0.5f);
                r[i].y1 = (LONG)(in->y1 * g_color->ky + 0.5f); r[i].y2 = (LONG)(in->y2 * g_color->ky + 0.5f);
            }
            IDirect3DDevice9Ex_Clear(g_dev, n, r, flags, color, z, stencil);
            done += n;
        }
        return;
    }
    IDirect3DDevice9Ex_Clear(g_dev, count, rects, flags, color, z, stencil);
}

/* ---- state ---- */

void gpu_render_state(DWORD state, DWORD value) { IDirect3DDevice9Ex_SetRenderState(g_dev, state, value); }
void gpu_stage_state(DWORD stage, DWORD type, DWORD value) { IDirect3DDevice9Ex_SetTextureStageState(g_dev, stage, type, value); }
void gpu_sampler_state(DWORD stage, DWORD type, DWORD value)
{
    static int nomip = -1;   /* tests: HP_DEBUG_NOMIP=1 draws every texture from its first level */
    if (nomip < 0) nomip = GetEnvironmentVariableA("HP_DEBUG_NOMIP", NULL, 0) ? 1 : 0;
    if (nomip && type == D3DSAMP_MIPFILTER) value = D3DTEXF_NONE;
    IDirect3DDevice9Ex_SetSamplerState(g_dev, stage, type, value);
}
void gpu_transform(DWORD type, const float *m) { IDirect3DDevice9Ex_SetTransform(g_dev, type, (const D3DMATRIX *)m); }
void gpu_material(const void *m) { IDirect3DDevice9Ex_SetMaterial(g_dev, m); }
void gpu_light(DWORD index, const void *light) { IDirect3DDevice9Ex_SetLight(g_dev, index, light); }
void gpu_light_enable(DWORD index, BOOL on) { IDirect3DDevice9Ex_LightEnable(g_dev, index, on); }
void gpu_clip_plane(DWORD index, const float *plane) { IDirect3DDevice9Ex_SetClipPlane(g_dev, index, plane); }
void gpu_texture(DWORD stage, GpuTex *t) { IDirect3DDevice9Ex_SetTexture(g_dev, stage, t ? (IDirect3DBaseTexture9 *)t->tex : NULL); }

void gpu_viewport(DWORD x, DWORD y, DWORD w, DWORD h, float minz, float maxz)
{
    D3DVIEWPORT9 v = { x, y, w, h, minz, maxz };
    if (g_color && scaled(g_color)) {
        v.X = (DWORD)(x * g_color->kx + 0.5f);
        v.Y = (DWORD)(y * g_color->ky + 0.5f);
        v.Width = min((DWORD)((x + w) * g_color->kx + 0.5f), (DWORD)g_color->w) - v.X;
        v.Height = min((DWORD)((y + h) * g_color->ky + 0.5f), (DWORD)g_color->h) - v.Y;
    }
    IDirect3DDevice9Ex_SetViewport(g_dev, &v);
}

/* ---- drawing ---- */

static DWORD prim_count(DWORD prim, DWORD n)
{
    switch (prim) {
    case D3DPT_POINTLIST: return n;
    case D3DPT_LINELIST: return n / 2;
    case D3DPT_LINESTRIP: return n > 1 ? n - 1 : 0;
    case D3DPT_TRIANGLELIST: return n / 3;
    case D3DPT_TRIANGLESTRIP:
    case D3DPT_TRIANGLEFAN: return n > 2 ? n - 2 : 0;
    }
    return 0;
}

/* Tests (HP_TRACE_IDS=1 with HP_TRACE_AT): every draw of the traced frame in a flat colour of its own, without
   blending or fog, the frame saved: a pixel's colour names the draw that made it (dd7_device.c logs the colours). */
static DWORD g_id_color;
static BOOL g_save_next;
void gpu_trace_id(DWORD color) { g_id_color = color; }

/* Tests: the lighting state Direct3D 9 really has, for the trace. */
int gpu_trace_lighting(char *out, int size)
{
    DWORD v[6];
    static const DWORD rs[] = { D3DRS_LIGHTING, D3DRS_AMBIENT, D3DRS_COLORVERTEX, D3DRS_DIFFUSEMATERIALSOURCE,
                                D3DRS_AMBIENTMATERIALSOURCE, D3DRS_EMISSIVEMATERIALSOURCE };
    for (int i = 0; i < 6; i++) IDirect3DDevice9Ex_GetRenderState(g_dev, rs[i], &v[i]);
    D3DMATERIAL9 m;
    IDirect3DDevice9Ex_GetMaterial(g_dev, &m);
    int len = _snprintf(out, size, "d3d9: lighting %lu ambient %08lx cvert %lu src %lu/%lu/%lu mat amb %.2f diff %.2f emis %.2f lights",
                        v[0], v[1], v[2], v[3], v[4], v[5], m.Ambient.r, m.Diffuse.r, m.Emissive.r);
    for (DWORD i = 0; i < 8 && len < size - 64; i++) {
        BOOL on = FALSE;
        D3DLIGHT9 l;
        if (FAILED(IDirect3DDevice9Ex_GetLightEnable(g_dev, i, &on)) || !on) continue;
        IDirect3DDevice9Ex_GetLight(g_dev, i, &l);
        len += _snprintf(out + len, size - len, " [%lu type %d diff %.2f dir %.2f,%.2f,%.2f]", i, l.Type, l.Diffuse.r,
                         l.Direction.x, l.Direction.y, l.Direction.z);
    }
    return len;
}
void gpu_save_next_frame(void) { g_save_next = TRUE; }

void gpu_draw(DWORD prim, DWORD fvf, const void *vertices, DWORD stride, DWORD vertex_count, const WORD *indices,
              DWORD index_count)
{
    if (g_id_color) {
        DWORD c = g_id_color;
        g_id_color = 0;
        static const DWORD rs[] = { D3DRS_ALPHABLENDENABLE, D3DRS_FOGENABLE, D3DRS_TEXTUREFACTOR };
        static const DWORD ts[] = { D3DTSS_COLOROP, D3DTSS_COLORARG1 };
        DWORD rv[ARRAYSIZE(rs)], tv[ARRAYSIZE(ts)], op1;
        for (int i = 0; i < ARRAYSIZE(rs); i++) IDirect3DDevice9Ex_GetRenderState(g_dev, rs[i], &rv[i]);
        for (int i = 0; i < ARRAYSIZE(ts); i++) IDirect3DDevice9Ex_GetTextureStageState(g_dev, 0, ts[i], &tv[i]);
        IDirect3DDevice9Ex_GetTextureStageState(g_dev, 1, D3DTSS_COLOROP, &op1);
        IDirect3DDevice9Ex_SetRenderState(g_dev, D3DRS_ALPHABLENDENABLE, FALSE);
        IDirect3DDevice9Ex_SetRenderState(g_dev, D3DRS_FOGENABLE, FALSE);
        IDirect3DDevice9Ex_SetRenderState(g_dev, D3DRS_TEXTUREFACTOR, c);
        IDirect3DDevice9Ex_SetTextureStageState(g_dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        IDirect3DDevice9Ex_SetTextureStageState(g_dev, 0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
        IDirect3DDevice9Ex_SetTextureStageState(g_dev, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        gpu_draw(prim, fvf, vertices, stride, vertex_count, indices, index_count);
        for (int i = 0; i < ARRAYSIZE(rs); i++) IDirect3DDevice9Ex_SetRenderState(g_dev, rs[i], rv[i]);
        for (int i = 0; i < ARRAYSIZE(ts); i++) IDirect3DDevice9Ex_SetTextureStageState(g_dev, 0, ts[i], tv[i]);
        IDirect3DDevice9Ex_SetTextureStageState(g_dev, 1, D3DTSS_COLOROP, op1);
        return;
    }
    DWORD n = prim_count(prim, indices ? index_count : vertex_count);
    if (!n || !vertex_count) return;
    /* Pre-transformed vertices are in the game's pixels: moved to the scaled target's, pixel centres kept. */
    if ((fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW && g_color && scaled(g_color)) {
        DWORD need = stride * vertex_count;
        if (need > g_scaled_size) {
            free(g_scaled_verts);
            g_scaled_verts = malloc(need);
            g_scaled_size = g_scaled_verts ? need : 0;
            if (!g_scaled_verts) return;
        }
        memcpy(g_scaled_verts, vertices, need);
        float kx = g_color->kx, ky = g_color->ky;
        for (DWORD i = 0; i < vertex_count; i++) {
            float *p = (float *)(g_scaled_verts + i * stride);
            p[0] = (p[0] + 0.5f) * kx - 0.5f;
            p[1] = (p[1] + 0.5f) * ky - 0.5f;
        }
        vertices = g_scaled_verts;
    }
    scene();
    IDirect3DDevice9Ex_SetFVF(g_dev, fvf);
    if (indices)
        IDirect3DDevice9Ex_DrawIndexedPrimitiveUP(g_dev, prim, 0, vertex_count, n, indices, D3DFMT_INDEX16, vertices, stride);
    else
        IDirect3DDevice9Ex_DrawPrimitiveUP(g_dev, prim, n, vertices, stride);
}

/* ---- the screen ---- */

/* The back buffer, whose top left part as big as the client area (g_out_w x g_out_h) is shown. Only a client area
   bigger than the swap chain makes it grow (ResetEx), the game's targets then set again. */
static IDirect3DSurface9 *back_buffer(void)
{
    int w, h;
    client_size(&w, &h);
    if ((UINT)w > g_pp.BackBufferWidth || (UINT)h > g_pp.BackBufferHeight) {
        g_pp.BackBufferWidth = max((UINT)w, g_pp.BackBufferWidth);
        g_pp.BackBufferHeight = max((UINT)h, g_pp.BackBufferHeight);
        end_scene_for_copy();
        HRESULT hr = IDirect3DDevice9Ex_ResetEx(g_dev, &g_pp, NULL);
        log_line("gpu: window %dx%d, swap chain made bigger, ResetEx %08lx (the game's states are lost)", w, h, hr);
        if (g_color) gpu_set_targets(g_color, g_depth);
    }
    if (w != g_out_w || h != g_out_h) log_debug("gpu: window %dx%d", w, h);
    g_out_w = w;
    g_out_h = h;
    IDirect3DSurface9 *bb = NULL;
    IDirect3DDevice9Ex_GetBackBuffer(g_dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
    return bb;
}

/* Saves the part of the back buffer shown as <HP_FRAMES_DIR>\NNN.bmp. */
static void save_frame(IDirect3DSurface9 *bb)
{
    int w = g_out_w, h = g_out_h;
    IDirect3DSurface9 *sys = NULL;
    if (FAILED(IDirect3DDevice9Ex_CreateOffscreenPlainSurface(g_dev, g_pp.BackBufferWidth, g_pp.BackBufferHeight,
                                                              D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, NULL)))
        return;
    D3DLOCKED_RECT lr;
    if (SUCCEEDED(IDirect3DDevice9Ex_GetRenderTargetData(g_dev, bb, sys)) &&
        SUCCEEDED(IDirect3DSurface9_LockRect(sys, &lr, NULL, D3DLOCK_READONLY))) {
        char path[MAX_PATH];
        wsprintfA(path, "%s\\%03d.bmp", g_frame_dir, ++g_frame_no);
        FILE *f = fopen(path, "wb");
        if (f) {
            BITMAPFILEHEADER fh = { 0x4d42, sizeof fh + sizeof(BITMAPINFOHEADER) + w * h * 4, 0, 0,
                                    sizeof fh + sizeof(BITMAPINFOHEADER) };
            BITMAPINFOHEADER ih = { sizeof ih, w, -h, 1, 32 };
            fwrite(&fh, sizeof fh, 1, f);
            fwrite(&ih, sizeof ih, 1, f);
            for (int y = 0; y < h; y++) fwrite((BYTE *)lr.pBits + y * lr.Pitch, w * 4, 1, f);
            fclose(f);
            log_line("frame %s (%dx%d)", path, w, h);
        }
        IDirect3DSurface9_UnlockRect(sys);
    }
    IDirect3DSurface9_Release(sys);
}

/* The whole picture (dr NULL) keeps its shape: scaled to fit the window, black bands at the sides or top and
   bottom ([display] stretch=1 fills the window instead). */

/* ---- gamma (the game's brightness) ----
   Direct3D 9 only sets a monitor's gamma ramp in exclusive full screen, so the ramp is applied when a picture is
   shown: the picture is copied into a texture, drawn into the back buffer by a pixel shader that looks each colour
   up in a 256x1 texture holding the ramp. The shader is compiled with Windows' d3dcompiler_47.dll; without it the
   ramp is not applied. */
static const char g_gamma_hlsl[] =
    "sampler2D img : register(s0); sampler2D ramp : register(s1);\n"
    "float4 main(float2 uv : TEXCOORD0) : COLOR {\n"
    "  float3 c = tex2D(img, uv).rgb * (255.0 / 256.0) + 0.5 / 256.0;\n"
    "  return float4(tex2D(ramp, float2(c.r, 0.5)).r, tex2D(ramp, float2(c.g, 0.5)).g,\n"
    "                tex2D(ramp, float2(c.b, 0.5)).b, 1.0);\n"
    "}\n";
static WORD g_ramp[3][256];
static BOOL g_gamma_on, g_ramp_dirty, g_gamma_failed;
static IDirect3DPixelShader9 *g_gamma_ps;
static IDirect3DTexture9 *g_gamma_lut, *g_gamma_img;
static IDirect3DStateBlock9 *g_gamma_state;

void gpu_set_gamma(const WORD ramp[3][256])
{
    BOOL identity = TRUE;
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < 256; i++)
            if (abs((int)ramp[c][i] - i * 257) > 257) identity = FALSE;
    memcpy(g_ramp, ramp, sizeof g_ramp);
    g_ramp_dirty = TRUE;
    if (identity != !g_gamma_on) log_line("gpu: gamma ramp %s (middle %u %u %u)", identity ? "off" : "on",
                                           ramp[0][128], ramp[1][128], ramp[2][128]);
    g_gamma_on = !identity;
}

typedef HRESULT(WINAPI *D3DCompileFn)(const void *, SIZE_T, const char *, const void *, void *, const char *,
                                      const char *, UINT, UINT, ID3DBlob **, ID3DBlob **);

static BOOL gamma_ready(void)
{
    if (g_gamma_failed) return FALSE;
    if (!g_gamma_ps) {
        HMODULE dll = LoadLibraryA("d3dcompiler_47.dll");
        D3DCompileFn compile = dll ? (D3DCompileFn)GetProcAddress(dll, "D3DCompile") : NULL;
        ID3DBlob *code = NULL, *errors = NULL;
        if (!compile || FAILED(compile(g_gamma_hlsl, sizeof g_gamma_hlsl - 1, "gamma", NULL, NULL, "main", "ps_2_0", 0,
                                       0, &code, &errors)) ||
            FAILED(IDirect3DDevice9Ex_CreatePixelShader(g_dev, code->lpVtbl->GetBufferPointer(code), &g_gamma_ps)) ||
            FAILED(IDirect3DDevice9Ex_CreateTexture(g_dev, 256, 1, 1, D3DUSAGE_DYNAMIC, D3DFMT_X8R8G8B8,
                                                    D3DPOOL_DEFAULT, &g_gamma_lut, NULL)) ||
            FAILED(IDirect3DDevice9Ex_CreateTexture(g_dev, g_pp.BackBufferWidth, g_pp.BackBufferHeight, 1,
                                                    D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT,
                                                    &g_gamma_img, NULL)) ||
            FAILED(IDirect3DDevice9Ex_CreateStateBlock(g_dev, D3DSBT_ALL, &g_gamma_state))) {
            log_line("gpu: no gamma shader (%s): the game's brightness is not applied",
                     errors ? (const char *)errors->lpVtbl->GetBufferPointer(errors) : compile ? "Direct3D" : "no d3dcompiler_47.dll");
            g_gamma_failed = TRUE;
        }
        if (code) code->lpVtbl->Release(code);
        if (errors) errors->lpVtbl->Release(errors);
        if (g_gamma_failed) return FALSE;
    }
    if (g_ramp_dirty) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(IDirect3DTexture9_LockRect(g_gamma_lut, 0, &lr, NULL, D3DLOCK_DISCARD))) {
            DWORD *p = lr.pBits;
            for (int i = 0; i < 256; i++)
                p[i] = (DWORD)(g_ramp[0][i] >> 8) << 16 | (DWORD)(g_ramp[1][i] >> 8) << 8 | g_ramp[2][i] >> 8;
            IDirect3DTexture9_UnlockRect(g_gamma_lut, 0);
            g_ramp_dirty = FALSE;
        }
    }
    return TRUE;
}

/* Draws src's part sr into the back buffer's part d through the gamma shader; FALSE = not done. The device's
   states are the game's: kept in a state block and set back, with its render target and depth buffer. */
static BOOL show_with_gamma(IDirect3DSurface9 *src, const RECT *sr, IDirect3DSurface9 *bb, const RECT *d)
{
    IDirect3DSurface9 *img = NULL;
    if (!gamma_ready() || FAILED(IDirect3DTexture9_GetSurfaceLevel(g_gamma_img, 0, &img))) return FALSE;
    HRESULT hr = IDirect3DDevice9Ex_StretchRect(g_dev, src, sr, img, d, D3DTEXF_LINEAR);
    IDirect3DSurface9_Release(img);
    if (FAILED(hr)) return FALSE;
    IDirect3DStateBlock9_Capture(g_gamma_state);
    IDirect3DDevice9Ex_SetRenderTarget(g_dev, 0, bb);
    IDirect3DDevice9Ex_SetDepthStencilSurface(g_dev, NULL);
    IDirect3DDevice9Ex_SetPixelShader(g_dev, g_gamma_ps);
    IDirect3DDevice9Ex_SetVertexShader(g_dev, NULL);
    IDirect3DDevice9Ex_SetTexture(g_dev, 0, (IDirect3DBaseTexture9 *)g_gamma_img);
    IDirect3DDevice9Ex_SetTexture(g_dev, 1, (IDirect3DBaseTexture9 *)g_gamma_lut);
    for (DWORD s = 0; s < 2; s++) {
        IDirect3DDevice9Ex_SetSamplerState(g_dev, s, D3DSAMP_MINFILTER, s ? D3DTEXF_LINEAR : D3DTEXF_POINT);
        IDirect3DDevice9Ex_SetSamplerState(g_dev, s, D3DSAMP_MAGFILTER, s ? D3DTEXF_LINEAR : D3DTEXF_POINT);
        IDirect3DDevice9Ex_SetSamplerState(g_dev, s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        IDirect3DDevice9Ex_SetSamplerState(g_dev, s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        IDirect3DDevice9Ex_SetSamplerState(g_dev, s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        IDirect3DDevice9Ex_SetSamplerState(g_dev, s, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    static const DWORD off[] = { D3DRS_ZENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_ALPHATESTENABLE, D3DRS_FOGENABLE,
                                 D3DRS_STENCILENABLE, D3DRS_SCISSORTESTENABLE, D3DRS_CLIPPLANEENABLE,
                                 D3DRS_SRGBWRITEENABLE, D3DRS_LIGHTING };
    for (int i = 0; i < ARRAYSIZE(off); i++) IDirect3DDevice9Ex_SetRenderState(g_dev, off[i], FALSE);
    IDirect3DDevice9Ex_SetRenderState(g_dev, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice9Ex_SetRenderState(g_dev, D3DRS_COLORWRITEENABLE, 15);
    float bw = (float)g_pp.BackBufferWidth, bh = (float)g_pp.BackBufferHeight;
    float x0 = d->left - 0.5f, y0 = d->top - 0.5f, x1 = d->right - 0.5f, y1 = d->bottom - 0.5f;
    float u0 = d->left / bw, v0 = d->top / bh, u1 = d->right / bw, v1 = d->bottom / bh;
    float quad[4][6] = { { x0, y0, 0, 1, u0, v0 }, { x1, y0, 0, 1, u1, v0 }, { x0, y1, 0, 1, u0, v1 },
                         { x1, y1, 0, 1, u1, v1 } };
    IDirect3DDevice9Ex_SetFVF(g_dev, D3DFVF_XYZRHW | D3DFVF_TEX1);
    if (SUCCEEDED(IDirect3DDevice9Ex_BeginScene(g_dev))) {
        IDirect3DDevice9Ex_DrawPrimitiveUP(g_dev, D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]);
        IDirect3DDevice9Ex_EndScene(g_dev);
    }
    if (g_color) IDirect3DDevice9Ex_SetRenderTarget(g_dev, 0, g_color->surf);
    IDirect3DDevice9Ex_SetDepthStencilSurface(g_dev, g_depth ? g_depth->surf : NULL);
    IDirect3DStateBlock9_Apply(g_gamma_state);
    return TRUE;
}

/* The game's frame rate. The engine has no limit of its own on a client and the game was made for the monitors of
   2001: at 240 frames a second its time runs ahead of the real one and the dialogue lines are cut before their
   end. [display] max_fps (0 = no limit) holds the frames to that rate: with vsync, by waiting whole refreshes (so
   every frame lasts the same number of them), else with a high-resolution timer. */
static void limit_frame_rate(void)
{
    static LONGLONG period, last, freq;
    static HANDLE timer;
    if (!freq) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        freq = f.QuadPart;
        int fps = ini_int("display", "max_fps", 60);
        period = fps > 0 ? freq / fps : 0;
        timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        log_line("gpu: frames limited to %d a second", fps > 0 ? fps : 0);
    }
    if (!period) return;
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    if (last && t.QuadPart - last < period) {
        if (g_pp.PresentationInterval == D3DPRESENT_INTERVAL_ONE) {
            /* the present waits for the next refresh: wait the ones before it, until less than half a refresh
               of the period is left */
            DEVMODEW dm = { .dmSize = sizeof dm };
            static LONGLONG refresh;
            if (!refresh) refresh = EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1 ?
                                    freq / dm.dmDisplayFrequency : freq / 60;
            for (int i = 0; i < 16; i++) {
                QueryPerformanceCounter(&t);
                if (t.QuadPart - last + refresh / 2 >= period) break;
                if (FAILED(IDirect3DDevice9Ex_WaitForVBlank(g_dev, 0))) break;
            }
        } else {
            LONGLONG left = period - (t.QuadPart - last);
            if (timer) {
                LARGE_INTEGER due = { .QuadPart = -(left * 10000000 / freq) };
                if (SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE)) WaitForSingleObject(timer, 100);
            }
            do QueryPerformanceCounter(&t); while (t.QuadPart - last < period);
        }
        QueryPerformanceCounter(&t);
    }
    last = t.QuadPart;
}

static void show(IDirect3DSurface9 *src, const RECT *sr, const RECT *dr, int src_w, int src_h)
{
    end_scene_for_copy();
    IDirect3DSurface9 *bb = back_buffer();
    if (!bb) return;
    int bw = g_out_w, bh = g_out_h;
    RECT out = { 0, 0, bw, bh }, d;
    if (dr) d = *dr;
    else {
        int sw = sr ? sr->right - sr->left : src_w, sh = sr ? sr->bottom - sr->top : src_h;
        SetRect(&d, 0, 0, bw, bh);
        if (sw > 0 && sh > 0 && !ini_int("display", "stretch", 0)) {
            if ((LONGLONG)bw * sh > (LONGLONG)bh * sw) {   /* window wider than the picture */
                int w = (int)((LONGLONG)bh * sw / sh);
                SetRect(&d, (bw - w) / 2, 0, (bw - w) / 2 + w, bh);
            } else {
                int h = (int)((LONGLONG)bw * sh / sw);
                SetRect(&d, 0, (bh - h) / 2, bw, (bh - h) / 2 + h);
            }
            if (d.left > 0 || d.top > 0) IDirect3DDevice9Ex_ColorFill(g_dev, bb, &out, 0);
        }
    }
    if (g_black_next) {
        IDirect3DDevice9Ex_ColorFill(g_dev, bb, &out, 0);
        g_black_next = FALSE;
    }
    IntersectRect(&d, &d, &out);
    if (!IsRectEmpty(&d) && !(g_gamma_on && show_with_gamma(src, sr, bb, &d)))
        IDirect3DDevice9Ex_StretchRect(g_dev, src, sr, bb, &d, D3DTEXF_LINEAR);
    if (g_save_next && g_frame_dir[0]) {
        g_save_next = FALSE;
        save_frame(bb);
    } else if (g_frame_ms && (LONG)(GetTickCount() - g_next_frame) >= 0) {
        g_next_frame = GetTickCount() + g_frame_ms;
        save_frame(bb);
    }
    IDirect3DSurface9_Release(bb);
    limit_frame_rate();
    IDirect3DDevice9Ex_PresentEx(g_dev, &out, NULL, NULL, NULL, 0);
}

void gpu_present(GpuTarget *src, const RECT *sr, const RECT *dr)
{
    if (!src || src->depth) return;
    RECT r;
    if (sr && scaled(src)) {   /* the game's part of the picture, in GPU pixels */
        SetRect(&r, (LONG)(sr->left * src->kx + 0.5f), (LONG)(sr->top * src->ky + 0.5f),
                (LONG)(sr->right * src->kx + 0.5f), (LONG)(sr->bottom * src->ky + 0.5f));
        sr = &r;
    }
    show(src->surf, sr, dr, src->w, src->h);
}

void gpu_present_pixels(const void *pixels, int pitch, int w, int h, int format, const RECT *dr)
{
    if (w != g_pix_w || h != g_pix_h) {
        if (g_pix_sys) IDirect3DSurface9_Release(g_pix_sys);
        if (g_pix_vid) IDirect3DSurface9_Release(g_pix_vid);
        g_pix_sys = g_pix_vid = NULL;
        IDirect3DDevice9Ex_CreateOffscreenPlainSurface(g_dev, w, h, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &g_pix_sys, NULL);
        IDirect3DDevice9Ex_CreateOffscreenPlainSurface(g_dev, w, h, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &g_pix_vid, NULL);
        g_pix_w = w;
        g_pix_h = h;
    }
    D3DLOCKED_RECT lr;
    if (!g_pix_sys || !g_pix_vid || FAILED(IDirect3DSurface9_LockRect(g_pix_sys, &lr, NULL, 0))) return;
    for (int y = 0; y < h; y++) {
        DWORD *out = (DWORD *)((BYTE *)lr.pBits + y * lr.Pitch);
        const BYTE *in = (const BYTE *)pixels + y * pitch;
        if (format == GPU_FMT_R5G6B5) {
            for (int x = 0; x < w; x++) {
                WORD p = ((const WORD *)in)[x];
                out[x] = (p >> 11 & 31) * 255 / 31 << 16 | (p >> 5 & 63) * 255 / 63 << 8 | (p & 31) * 255 / 31;
            }
        } else memcpy(out, in, w * 4);
    }
    IDirect3DSurface9_UnlockRect(g_pix_sys);
    end_scene_for_copy();
    IDirect3DDevice9Ex_UpdateSurface(g_dev, g_pix_sys, NULL, g_pix_vid, NULL);
    show(g_pix_vid, NULL, dr, w, h);
}
