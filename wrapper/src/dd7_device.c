/* The port's renderer, game side: IDirect3D7, IDirect3DDevice7, IDirect3DVertexBuffer7. See dd7.h.

   The device keeps a copy of every state the game sets (the game reads render states back very often) and sends
   them to gpu9.c translated to Direct3D 9: the texture filter and address states of a stage became sampler states,
   a few old render states are dropped or mapped to their stage 0 equivalents. State blocks are ours: a recorded
   or captured list of states, replayed. */
#include "dd7.h"
#include <stdio.h>
#include "port.h"
#include "log.h"
#include <stdlib.h>
#include <math.h>

#define MAX_LIGHTS 32
#define MAX_STAGES 8
#define MAX_BLOCKS 256
#define XF_COUNT 24          /* Direct3D 7 transform types 1..23 */

typedef struct StateBlock {
    BYTE rs_on[256];
    DWORD rs[256];
    BYTE tss_on[MAX_STAGES][32];
    DWORD tss[MAX_STAGES][32];
    BYTE tex_on[MAX_STAGES];
    Surface *tex[MAX_STAGES];
    BYTE xf_on[XF_COUNT];
    D3DMATRIX xf[XF_COUNT];
    BOOL vp_on, mat_on;
    D3DVIEWPORT7 vp;
    D3DMATERIAL7 mat;
    BYTE light_on[MAX_LIGHTS], light_en_on[MAX_LIGHTS];
    D3DLIGHT7 light[MAX_LIGHTS];
    BOOL light_en[MAX_LIGHTS];
    BYTE clip_on[6];
    float clip[6][4];
} StateBlock;

typedef struct Device {
    IDirect3DDevice7 iface;
    LONG ref;
    DDraw *dd;
    DWORD rs[256];
    DWORD tss[MAX_STAGES][32];
    Surface *tex[MAX_STAGES];
    D3DMATRIX xf[XF_COUNT];
    D3DVIEWPORT7 vp;
    D3DMATERIAL7 mat;
    BOOL light_set[MAX_LIGHTS], light_en[MAX_LIGHTS];
    D3DLIGHT7 light[MAX_LIGHTS];
    float clip[6][4];
    StateBlock *rec;
    StateBlock *blocks[MAX_BLOCKS];
    BYTE *scratch;           /* strided vertices, interleaved */
    DWORD scratch_size;
} Device;

Surface *g_dd7_target;
static Device *g_device;
static const IDirect3DDevice7Vtbl dev_vtbl;
static const IDirect3DVertexBuffer7Vtbl vb_vtbl;

static inline Device *DEV(IDirect3DDevice7 *p) { return (Device *)p; }
static inline DDraw *D3D_DD(IDirect3D7 *p) { return DD7_CONTAINER(p, DDraw, d3d); }

static const D3DMATRIX identity = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };

/* ---- state translation ---- */

static BOOL rs_passes(DWORD s)
{
    return s == 7 || s == 8 || s == 9 || (s >= 14 && s <= 16) || s == 19 || s == 20 || (s >= 22 && s <= 29) ||
           (s >= 34 && s <= 38) || s == 48 || (s >= 52 && s <= 60) || (s >= 128 && s <= 137) ||
           (s >= 139 && s <= 143) || (s >= 145 && s <= 148) || s == 151 || s == 152;
}

static DWORD min_filter(DWORD v) { return v >= 1 && v <= 3 ? v : 1; }
static DWORD mip_filter(DWORD v) { return v >= 1 && v <= 3 ? v - 1 : 0; }

static void tss_send(DWORD stage, DWORD type, DWORD v)
{
    switch (type) {
    case D3DTSS_ADDRESS: gpu_sampler_state(stage, 1, v); gpu_sampler_state(stage, 2, v); return;
    case D3DTSS_ADDRESSU: gpu_sampler_state(stage, 1, v); return;
    case D3DTSS_ADDRESSV: gpu_sampler_state(stage, 2, v); return;
    case D3DTSS_BORDERCOLOR: gpu_sampler_state(stage, 4, v); return;
    case D3DTSS_MAGFILTER: gpu_sampler_state(stage, 5, v == 5 ? 3 : v >= 2 ? 2 : 1); return;
    case D3DTSS_MINFILTER: gpu_sampler_state(stage, 6, min_filter(v)); return;
    case D3DTSS_MIPFILTER: gpu_sampler_state(stage, 7, mip_filter(v)); return;
    case D3DTSS_MIPMAPLODBIAS: gpu_sampler_state(stage, 8, v); return;
    case D3DTSS_MAXMIPLEVEL: gpu_sampler_state(stage, 9, v); return;
    case D3DTSS_MAXANISOTROPY: gpu_sampler_state(stage, 10, v); return;
    }
    if ((type >= 1 && type <= 11) || (type >= 22 && type <= 24)) gpu_stage_state(stage, type, v);
    else log_once("dd7: texture stage state %lu = %lu: not supported", type, v);
}

static void rs_send(DWORD s, DWORD v)
{
    static int forced = -1;   /* tests: HP_DEBUG_AMBIENT=<hex colour> replaces the game's ambient light */
    static DWORD forced_ambient;
    if (forced < 0) {
        char e[16];
        forced = GetEnvironmentVariableA("HP_DEBUG_AMBIENT", e, sizeof e) ? 1 : 0;
        forced_ambient = forced ? strtoul(e, NULL, 16) : 0;
    }
    if (forced && s == D3DRENDERSTATE_AMBIENT) v = forced_ambient;
    if (s == D3DRENDERSTATE_ZENABLE) {
        gpu_render_state(s, g_dd7_target && g_dd7_target->depth ? v : 0);
        return;
    }
    if (rs_passes(s)) {
        gpu_render_state(s, v);
        return;
    }
    switch (s) {
    case D3DRENDERSTATE_ZBIAS: {
        float bias = -(float)v * 0.00002f;
        gpu_render_state(195 /* D3DRS_DEPTHBIAS */, *(DWORD *)&bias);
        return;
    }
    case D3DRENDERSTATE_TEXTUREMAG: gpu_sampler_state(0, 5, v >= 2 ? 2 : 1); return;
    case D3DRENDERSTATE_TEXTUREMIN:   /* D3DFILTER_NEAREST 1, LINEAR 2, MIPNEAREST 3, MIPLINEAR 4, LINEARMIP* 5, 6 */
        gpu_sampler_state(0, 6, v == 2 || v == 4 || v == 6 ? 2 : 1);
        gpu_sampler_state(0, 7, v >= 5 ? 2 : v >= 3 ? 1 : 0);
        return;
    case D3DRENDERSTATE_TEXTUREADDRESS: gpu_sampler_state(0, 1, v); gpu_sampler_state(0, 2, v); return;
    case D3DRENDERSTATE_TEXTUREADDRESSU: gpu_sampler_state(0, 1, v); return;
    case D3DRENDERSTATE_TEXTUREADDRESSV: gpu_sampler_state(0, 2, v); return;
    case D3DRENDERSTATE_BORDERCOLOR: gpu_sampler_state(0, 4, v); return;
    case D3DRENDERSTATE_MIPMAPLODBIAS: gpu_sampler_state(0, 8, v); return;
    case D3DRENDERSTATE_ANISOTROPY: gpu_sampler_state(0, 10, v); return;
    case D3DRENDERSTATE_ANTIALIAS:
    case D3DRENDERSTATE_TEXTUREPERSPECTIVE:
    case D3DRENDERSTATE_LINEPATTERN:
    case D3DRENDERSTATE_STIPPLEDALPHA:
    case D3DRENDERSTATE_FLUSHBATCH:
    case D3DRENDERSTATE_EXTENTS:
    case 30: case 31: case 32: case 39: case 40: case 51:   /* ZVISIBLE, SUBPIXEL(X), STIPPLEENABLE, EDGEANTIALIAS, TRANSLUCENTSORTINDEPENDENT */
        return;
    case D3DRENDERSTATE_COLORKEYENABLE:
    case D3DRENDERSTATE_COLORKEYBLENDENABLE:
        if (v) log_once("dd7: render state %lu (colour keyed textures) on: not supported yet", s);
        return;
    }
    if (s >= 64 && s <= 95) return;   /* stipple pattern */
    log_once("dd7: render state %lu = %lu: not supported", s, v);
}

void device_targets_changed(void)
{
    if (g_device) rs_send(D3DRENDERSTATE_ZENABLE, g_device->rs[D3DRENDERSTATE_ZENABLE]);
}

static DWORD xf_type(DWORD t)
{
    if (t == D3DTRANSFORMSTATE_WORLD) return 256;
    if (t >= D3DTRANSFORMSTATE_WORLD1 && t <= D3DTRANSFORMSTATE_WORLD3) return 257 + t - D3DTRANSFORMSTATE_WORLD1;
    return t;
}

/* ---- setters: recorded while a state block records, else kept and sent ---- */

static void set_rs(Device *d, DWORD s, DWORD v)
{
    if (s >= 256) return;
    if (d->rec) { d->rec->rs_on[s] = 1; d->rec->rs[s] = v; return; }
    d->rs[s] = v;
    rs_send(s, v);
}

static void set_tss(Device *d, DWORD stage, DWORD type, DWORD v)
{
    if (stage >= MAX_STAGES || type >= 32) return;
    if (d->rec) { d->rec->tss_on[stage][type] = 1; d->rec->tss[stage][type] = v; return; }
    d->tss[stage][type] = v;
    tss_send(stage, type, v);
}

static void set_tex(Device *d, DWORD stage, Surface *t)
{
    if (stage >= MAX_STAGES) return;
    Surface **slot = d->rec ? &d->rec->tex[stage] : &d->tex[stage];
    if (d->rec) d->rec->tex_on[stage] = 1;
    if (t) IDirectDrawSurface7_AddRef(&t->iface);
    if (*slot) IDirectDrawSurface7_Release(&(*slot)->iface);
    *slot = t;
    if (!d->rec && !t) gpu_texture(stage, NULL);
}

static void set_xf(Device *d, DWORD t, const D3DMATRIX *m)
{
    if (t >= XF_COUNT) { gpu_transform(xf_type(t), (const float *)m); return; }
    if (d->rec) { d->rec->xf_on[t] = 1; d->rec->xf[t] = *m; return; }
    d->xf[t] = *m;
    gpu_transform(xf_type(t), (const float *)m);
}

static void set_vp(Device *d, const D3DVIEWPORT7 *v)
{
    if (d->rec) { d->rec->vp_on = TRUE; d->rec->vp = *v; return; }
    d->vp = *v;
    gpu_viewport(v->dwX, v->dwY, v->dwWidth, v->dwHeight, v->dvMinZ, v->dvMaxZ);
}

static void set_mat(Device *d, const D3DMATERIAL7 *m)
{
    if (d->rec) { d->rec->mat_on = TRUE; d->rec->mat = *m; return; }
    d->mat = *m;
    gpu_material(m);
}

static void set_light(Device *d, DWORD i, const D3DLIGHT7 *l)
{
    if (i >= MAX_LIGHTS) { gpu_light(i, l); return; }
    if (d->rec) { d->rec->light_on[i] = 1; d->rec->light[i] = *l; return; }
    d->light[i] = *l;
    d->light_set[i] = TRUE;
    gpu_light(i, l);
}

static void set_light_en(Device *d, DWORD i, BOOL on)
{
    if (i >= MAX_LIGHTS) { gpu_light_enable(i, on); return; }
    if (d->rec) { d->rec->light_en_on[i] = 1; d->rec->light_en[i] = on; return; }
    d->light_en[i] = on;
    gpu_light_enable(i, on);
}

static void set_clip(Device *d, DWORD i, const float *p)
{
    if (i >= 6) return;
    if (d->rec) { d->rec->clip_on[i] = 1; memcpy(d->rec->clip[i], p, 16); return; }
    memcpy(d->clip[i], p, 16);
    gpu_clip_plane(i, p);
}

/* ---- state blocks ---- */

static void block_apply(Device *d, const StateBlock *b)
{
    for (int i = 0; i < 256; i++) if (b->rs_on[i]) set_rs(d, i, b->rs[i]);
    for (int s = 0; s < MAX_STAGES; s++) {
        for (int t = 0; t < 32; t++) if (b->tss_on[s][t]) set_tss(d, s, t, b->tss[s][t]);
        if (b->tex_on[s]) set_tex(d, s, b->tex[s]);
    }
    for (int t = 0; t < XF_COUNT; t++) if (b->xf_on[t]) set_xf(d, t, &b->xf[t]);
    if (b->vp_on) set_vp(d, &b->vp);
    if (b->mat_on) set_mat(d, &b->mat);
    for (int i = 0; i < MAX_LIGHTS; i++) {
        if (b->light_on[i]) set_light(d, i, &b->light[i]);
        if (b->light_en_on[i]) set_light_en(d, i, b->light_en[i]);
    }
    for (int i = 0; i < 6; i++) if (b->clip_on[i]) set_clip(d, i, b->clip[i]);
}

static void block_capture(Device *d, StateBlock *b)
{
    for (int i = 0; i < 256; i++) if (b->rs_on[i]) b->rs[i] = d->rs[i];
    for (int s = 0; s < MAX_STAGES; s++) {
        for (int t = 0; t < 32; t++) if (b->tss_on[s][t]) b->tss[s][t] = d->tss[s][t];
        if (b->tex_on[s] && b->tex[s] != d->tex[s]) {
            if (d->tex[s]) IDirectDrawSurface7_AddRef(&d->tex[s]->iface);
            if (b->tex[s]) IDirectDrawSurface7_Release(&b->tex[s]->iface);
            b->tex[s] = d->tex[s];
        }
    }
    for (int t = 0; t < XF_COUNT; t++) if (b->xf_on[t]) b->xf[t] = d->xf[t];
    if (b->vp_on) b->vp = d->vp;
    if (b->mat_on) b->mat = d->mat;
    for (int i = 0; i < MAX_LIGHTS; i++) {
        if (b->light_on[i]) b->light[i] = d->light[i];
        if (b->light_en_on[i]) b->light_en[i] = d->light_en[i];
    }
    for (int i = 0; i < 6; i++) if (b->clip_on[i]) memcpy(b->clip[i], d->clip[i], 16);
}

static void block_free(StateBlock *b)
{
    for (int s = 0; s < MAX_STAGES; s++) if (b->tex[s]) IDirectDrawSurface7_Release(&b->tex[s]->iface);
    free(b);
}

static HRESULT block_add(Device *d, StateBlock *b, DWORD *handle)
{
    for (DWORD i = 0; i < MAX_BLOCKS; i++) {
        if (!d->blocks[i]) {
            d->blocks[i] = b;
            *handle = i + 1;
            return D3D_OK;
        }
    }
    log_once("dd7: more than %d state blocks", MAX_BLOCKS);
    block_free(b);
    return DDERR_OUTOFMEMORY;
}

static StateBlock *block_get(Device *d, DWORD h)
{
    return h >= 1 && h <= MAX_BLOCKS ? d->blocks[h - 1] : NULL;
}

/* ---- default state ---- */

static void device_defaults(Device *d)
{
    static const struct { DWORD s, v; } rs[] = {
        { D3DRENDERSTATE_ZENABLE, D3DZB_TRUE }, { D3DRENDERSTATE_FILLMODE, D3DFILL_SOLID },
        { D3DRENDERSTATE_SHADEMODE, D3DSHADE_GOURAUD }, { D3DRENDERSTATE_ZWRITEENABLE, TRUE },
        { D3DRENDERSTATE_ALPHATESTENABLE, FALSE }, { D3DRENDERSTATE_LASTPIXEL, TRUE },
        { D3DRENDERSTATE_SRCBLEND, D3DBLEND_ONE }, { D3DRENDERSTATE_DESTBLEND, D3DBLEND_ZERO },
        { D3DRENDERSTATE_CULLMODE, D3DCULL_CCW }, { D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL },
        { D3DRENDERSTATE_ALPHAREF, 0 }, { D3DRENDERSTATE_ALPHAFUNC, D3DCMP_ALWAYS },
        { D3DRENDERSTATE_DITHERENABLE, FALSE }, { D3DRENDERSTATE_ALPHABLENDENABLE, FALSE },
        { D3DRENDERSTATE_FOGENABLE, FALSE }, { D3DRENDERSTATE_SPECULARENABLE, FALSE },
        { D3DRENDERSTATE_FOGCOLOR, 0 }, { D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_NONE },
        { D3DRENDERSTATE_FOGSTART, 0 }, { D3DRENDERSTATE_FOGEND, 0x3f800000 }, { D3DRENDERSTATE_FOGDENSITY, 0x3f800000 },
        { D3DRENDERSTATE_RANGEFOGENABLE, FALSE }, { D3DRENDERSTATE_STENCILENABLE, FALSE },
        { D3DRENDERSTATE_STENCILFAIL, D3DSTENCILOP_KEEP }, { D3DRENDERSTATE_STENCILZFAIL, D3DSTENCILOP_KEEP },
        { D3DRENDERSTATE_STENCILPASS, D3DSTENCILOP_KEEP }, { D3DRENDERSTATE_STENCILFUNC, D3DCMP_ALWAYS },
        { D3DRENDERSTATE_STENCILREF, 0 }, { D3DRENDERSTATE_STENCILMASK, 0xffffffff },
        { D3DRENDERSTATE_STENCILWRITEMASK, 0xffffffff }, { D3DRENDERSTATE_TEXTUREFACTOR, 0xffffffff },
        { D3DRENDERSTATE_CLIPPING, TRUE }, { D3DRENDERSTATE_LIGHTING, TRUE }, { D3DRENDERSTATE_AMBIENT, 0 },
        { D3DRENDERSTATE_FOGVERTEXMODE, D3DFOG_NONE }, { D3DRENDERSTATE_COLORVERTEX, TRUE },
        { D3DRENDERSTATE_LOCALVIEWER, TRUE }, { D3DRENDERSTATE_NORMALIZENORMALS, FALSE },
        { D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1 }, { D3DRENDERSTATE_SPECULARMATERIALSOURCE, D3DMCS_COLOR2 },
        { D3DRENDERSTATE_AMBIENTMATERIALSOURCE, D3DMCS_MATERIAL }, { D3DRENDERSTATE_EMISSIVEMATERIALSOURCE, D3DMCS_MATERIAL },
        { D3DRENDERSTATE_VERTEXBLEND, 0 }, { D3DRENDERSTATE_CLIPPLANEENABLE, 0 },
        { D3DRENDERSTATE_TEXTUREPERSPECTIVE, TRUE }, { D3DRENDERSTATE_WRAP0, 0 },
    };
    for (size_t i = 0; i < ARRAYSIZE(rs); i++) set_rs(d, rs[i].s, rs[i].v);
    for (DWORD s = 0; s < MAX_STAGES; s++) {
        set_tss(d, s, D3DTSS_COLOROP, s ? D3DTOP_DISABLE : D3DTOP_MODULATE);
        set_tss(d, s, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        set_tss(d, s, D3DTSS_COLORARG2, D3DTA_CURRENT);
        set_tss(d, s, D3DTSS_ALPHAOP, s ? D3DTOP_DISABLE : D3DTOP_SELECTARG1);
        set_tss(d, s, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        set_tss(d, s, D3DTSS_ALPHAARG2, D3DTA_CURRENT);
        set_tss(d, s, D3DTSS_TEXCOORDINDEX, s);
        set_tss(d, s, D3DTSS_ADDRESSU, D3DTADDRESS_WRAP);
        set_tss(d, s, D3DTSS_ADDRESSV, D3DTADDRESS_WRAP);
        set_tss(d, s, D3DTSS_MAGFILTER, D3DTFG_POINT);
        set_tss(d, s, D3DTSS_MINFILTER, D3DTFN_POINT);
        set_tss(d, s, D3DTSS_MIPFILTER, D3DTFP_NONE);
        set_tss(d, s, D3DTSS_MAXANISOTROPY, 1);
        set_tss(d, s, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    }
    for (DWORD t = 1; t < XF_COUNT; t++) set_xf(d, t, &identity);
    D3DVIEWPORT7 vp = { 0, 0, g_dd7_target->desc.dwWidth, g_dd7_target->desc.dwHeight, 0.0f, 1.0f };
    set_vp(d, &vp);
}

/* ---- caps ---- */

static void fill_device_desc(D3DDEVICEDESC7 *c, const GUID *guid, BOOL hw)
{
    ZeroMemory(c, sizeof *c);
    c->dwDevCaps = D3DDEVCAPS_FLOATTLVERTEX | D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_TLVERTEXSYSTEMMEMORY |
                   D3DDEVCAPS_TEXTURESYSTEMMEMORY | D3DDEVCAPS_DRAWPRIMTLVERTEX | D3DDEVCAPS_DRAWPRIMITIVES2 |
                   D3DDEVCAPS_DRAWPRIMITIVES2EX | D3DDEVCAPS_CANRENDERAFTERFLIP;
    if (hw) c->dwDevCaps |= D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_TEXTUREVIDEOMEMORY | D3DDEVCAPS_TLVERTEXVIDEOMEMORY |
                            D3DDEVCAPS_EXECUTEVIDEOMEMORY | D3DDEVCAPS_CANBLTSYSTONONLOCAL;
    if (IsEqualGUID(guid, &IID_IDirect3DTnLHalDevice)) c->dwDevCaps |= D3DDEVCAPS_HWTRANSFORMANDLIGHT;
    D3DPRIMCAPS p = { sizeof p };
    p.dwMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW;
    p.dwRasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_FOGVERTEX | D3DPRASTERCAPS_FOGTABLE |
                     D3DPRASTERCAPS_MIPMAPLODBIAS | D3DPRASTERCAPS_ZBIAS | D3DPRASTERCAPS_ANISOTROPY |
                     D3DPRASTERCAPS_WFOG | D3DPRASTERCAPS_ZFOG | D3DPRASTERCAPS_FOGRANGE;
    p.dwZCmpCaps = p.dwAlphaCmpCaps = 0xff;
    p.dwSrcBlendCaps = p.dwDestBlendCaps = 0x1fff;
    p.dwShadeCaps = D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB | D3DPSHADECAPS_ALPHAGOURAUDBLEND |
                    D3DPSHADECAPS_FOGGOURAUD;
    p.dwTextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_TRANSPARENCY |
                      D3DPTEXTURECAPS_BORDER | D3DPTEXTURECAPS_POW2;
    p.dwTextureFilterCaps = D3DPTFILTERCAPS_NEAREST | D3DPTFILTERCAPS_LINEAR | D3DPTFILTERCAPS_MIPNEAREST |
                            D3DPTFILTERCAPS_MIPLINEAR | D3DPTFILTERCAPS_LINEARMIPNEAREST | D3DPTFILTERCAPS_LINEARMIPLINEAR |
                            D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MINFANISOTROPIC |
                            D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPFLINEAR | D3DPTFILTERCAPS_MAGFPOINT |
                            D3DPTFILTERCAPS_MAGFLINEAR | D3DPTFILTERCAPS_MAGFANISOTROPIC;
    p.dwTextureBlendCaps = D3DPTBLENDCAPS_DECAL | D3DPTBLENDCAPS_MODULATE | D3DPTBLENDCAPS_DECALALPHA |
                           D3DPTBLENDCAPS_MODULATEALPHA | D3DPTBLENDCAPS_COPY | D3DPTBLENDCAPS_ADD;
    p.dwTextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR | D3DPTADDRESSCAPS_CLAMP |
                             D3DPTADDRESSCAPS_BORDER | D3DPTADDRESSCAPS_INDEPENDENTUV;
    c->dpcLineCaps = c->dpcTriCaps = p;
    c->dwDeviceRenderBitDepth = DDBD_16 | DDBD_32;
    c->dwDeviceZBufferBitDepth = DDBD_16 | DDBD_24 | DDBD_32;
    c->dwMinTextureWidth = c->dwMinTextureHeight = 1;
    c->dwMaxTextureWidth = c->dwMaxTextureHeight = 2048;
    c->dwMaxTextureRepeat = 8192;
    c->dwMaxTextureAspectRatio = 2048;
    c->dwMaxAnisotropy = 16;
    c->dvGuardBandLeft = c->dvGuardBandTop = -16384.0f;
    c->dvGuardBandRight = c->dvGuardBandBottom = 16384.0f;
    c->dwStencilCaps = 0xff;
    c->dwFVFCaps = 8;
    c->dwTextureOpCaps = 0x1fffff | D3DTEXOPCAPS_DOTPRODUCT3;
    c->wMaxTextureBlendStages = 4;
    c->wMaxSimultaneousTextures = 4;
    c->dwMaxActiveLights = 8;
    c->dvMaxVertexW = 1e10f;
    c->deviceGUID = *guid;
    c->wMaxUserClipPlanes = 6;
    c->wMaxVertexBlendMatrices = 4;
    c->dwVertexProcessingCaps = D3DVTXPCAPS_TEXGEN | D3DVTXPCAPS_MATERIALSOURCE7 | D3DVTXPCAPS_VERTEXFOG |
                                D3DVTXPCAPS_DIRECTIONALLIGHTS | D3DVTXPCAPS_POSITIONALLIGHTS | D3DVTXPCAPS_LOCALVIEWER;
}

/* ---- IDirect3D7 ---- */

static HRESULT WINAPI d3d_QueryInterface(IDirect3D7 *This, REFIID riid, LPVOID *obj)
{
    return IDirectDraw7_QueryInterface(&D3D_DD(This)->iface, riid, obj);
}

static ULONG WINAPI d3d_AddRef(IDirect3D7 *This) { return IDirectDraw7_AddRef(&D3D_DD(This)->iface); }
static ULONG WINAPI d3d_Release(IDirect3D7 *This) { return IDirectDraw7_Release(&D3D_DD(This)->iface); }

static HRESULT WINAPI d3d_EnumDevices(IDirect3D7 *This, LPD3DENUMDEVICESCALLBACK7 cb, LPVOID ctx)
{
    static const struct { const GUID *guid; char *desc, *name; BOOL hw; } devs[] = {
        { &IID_IDirect3DRGBDevice, "Microsoft Direct3D RGB Software Emulation", "RGB Emulation", FALSE },
        { &IID_IDirect3DHALDevice, "Microsoft Direct3D Hardware acceleration through Direct3D HAL", "Direct3D HAL", TRUE },
        { &IID_IDirect3DTnLHalDevice, "Microsoft Direct3D Hardware Transform and Lighting acceleration capable device",
          "Direct3D T&L HAL", TRUE },
    };
    for (size_t i = 0; i < ARRAYSIZE(devs); i++) {
        D3DDEVICEDESC7 c;
        fill_device_desc(&c, devs[i].guid, devs[i].hw);
        if (cb(devs[i].desc, devs[i].name, &c, ctx) == D3DENUMRET_CANCEL) break;
    }
    return D3D_OK;
}

static HRESULT WINAPI d3d_CreateDevice(IDirect3D7 *This, REFCLSID cls, LPDIRECTDRAWSURFACE7 target, LPDIRECT3DDEVICE7 *out)
{
    Surface *t = target ? SURF(target) : NULL;
    *out = NULL;
    if (!t || t->kind != S_TARGET) {
        log_line("dd7: CreateDevice on a surface of kind %d: not supported", t ? t->kind : -1);
        return DDERR_INVALIDCAPS;
    }
    if (g_device) {
        log_line("dd7: CreateDevice: a second device is not supported");
        return DDERR_INVALIDPARAMS;
    }
    LOCKED_ENTER();
    Device *d = calloc(1, sizeof *d);
    d->iface.lpVtbl = (IDirect3DDevice7Vtbl *)&dev_vtbl;
    d->ref = 1;
    d->dd = D3D_DD(This);
    IDirectDraw7_AddRef(&d->dd->iface);
    IDirectDrawSurface7_AddRef(target);
    g_dd7_target = t;
    g_device = d;
    gpu_set_targets(t->target, t->depth ? t->depth->target : NULL);
    device_defaults(d);
    LOCKED_LEAVE();
    log_line("dd7: CreateDevice %s on %lux%lu, depth buffer %s", fmt_guid(cls), t->desc.dwWidth, t->desc.dwHeight,
             t->depth ? "yes" : "no");
    *out = &d->iface;
    return D3D_OK;
}

static HRESULT WINAPI d3d_CreateVertexBuffer(IDirect3D7 *This, LPD3DVERTEXBUFFERDESC desc, LPDIRECT3DVERTEXBUFFER7 *out,
                                             DWORD flags)
{
    if (!desc || !out) return DDERR_INVALIDPARAMS;
    VertexBuffer *vb = calloc(1, sizeof *vb);
    vb->iface.lpVtbl = (IDirect3DVertexBuffer7Vtbl *)&vb_vtbl;
    vb->ref = 1;
    vb->desc = *desc;
    vb->desc.dwSize = sizeof vb->desc;
    vb->stride = fvf_stride(desc->dwFVF);
    vb->mem = calloc(desc->dwNumVertices ? desc->dwNumVertices : 1, vb->stride ? vb->stride : 4);
    *out = &vb->iface;
    return D3D_OK;
}

static HRESULT WINAPI d3d_EnumZBufferFormats(IDirect3D7 *This, REFCLSID cls, LPD3DENUMPIXELFORMATSCALLBACK cb, LPVOID ctx)
{
    static const struct { DWORD flags, bits, stencil_bits, z, s; } f[] = {
        { DDPF_ZBUFFER, 16, 0, 0xffff, 0 },
        { DDPF_ZBUFFER, 32, 0, 0xffffff, 0 },
        { DDPF_ZBUFFER | DDPF_STENCILBUFFER, 32, 8, 0xffffff, 0xff000000 },
    };
    for (size_t i = 0; i < ARRAYSIZE(f); i++) {
        DDPIXELFORMAT pf = { sizeof pf, f[i].flags };
        pf.dwZBufferBitDepth = f[i].bits;
        pf.dwStencilBitDepth = f[i].stencil_bits;
        pf.dwZBitMask = f[i].z;
        pf.dwStencilBitMask = f[i].s;
        if (cb(&pf, ctx) == D3DENUMRET_CANCEL) break;
    }
    return D3D_OK;
}

static HRESULT WINAPI d3d_EvictManagedTextures(IDirect3D7 *This) { return D3D_OK; }

const IDirect3D7Vtbl d3d7_vtbl = {
    d3d_QueryInterface, d3d_AddRef, d3d_Release, d3d_EnumDevices, d3d_CreateDevice, d3d_CreateVertexBuffer,
    d3d_EnumZBufferFormats, d3d_EvictManagedTextures,
};

/* ---- IDirect3DDevice7 ---- */

static HRESULT WINAPI dev_QueryInterface(IDirect3DDevice7 *This, REFIID riid, LPVOID *obj)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDirect3DDevice7)) {
        *obj = This;
        IDirect3DDevice7_AddRef(This);
        return S_OK;
    }
    log_once("dd7: device QueryInterface %s: not supported", fmt_guid(riid));
    *obj = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI dev_AddRef(IDirect3DDevice7 *This) { return InterlockedIncrement(&DEV(This)->ref); }

static ULONG WINAPI dev_Release(IDirect3DDevice7 *This)
{
    Device *d = DEV(This);
    LONG r = InterlockedDecrement(&d->ref);
    if (r) return r;
    LOCKED_ENTER();
    for (int s = 0; s < MAX_STAGES; s++) if (d->tex[s]) IDirectDrawSurface7_Release(&d->tex[s]->iface);
    for (int i = 0; i < MAX_BLOCKS; i++) if (d->blocks[i]) block_free(d->blocks[i]);
    if (d->rec) block_free(d->rec);
    if (g_dd7_target) IDirectDrawSurface7_Release(&g_dd7_target->iface);
    g_dd7_target = NULL;
    g_device = NULL;
    IDirectDraw7_Release(&d->dd->iface);
    free(d->scratch);
    free(d);
    LOCKED_LEAVE();
    return 0;
}

static HRESULT WINAPI dev_GetCaps(IDirect3DDevice7 *This, LPD3DDEVICEDESC7 c)
{
    fill_device_desc(c, &IID_IDirect3DHALDevice, TRUE);
    return D3D_OK;
}

static HRESULT WINAPI dev_EnumTextureFormats(IDirect3DDevice7 *This, LPD3DENUMPIXELFORMATSCALLBACK cb, LPVOID ctx)
{
    static const struct { DWORD flags, bits, a, r, g, b; } f[] = {
        { DDPF_RGB | DDPF_ALPHAPIXELS, 32, 0xff000000, 0xff0000, 0xff00, 0xff },
        { DDPF_RGB, 32, 0, 0xff0000, 0xff00, 0xff },
        { DDPF_RGB, 16, 0, 0xf800, 0x7e0, 0x1f },
        { DDPF_RGB | DDPF_ALPHAPIXELS, 16, 0x8000, 0x7c00, 0x3e0, 0x1f },
        { DDPF_RGB, 16, 0, 0x7c00, 0x3e0, 0x1f },
        { DDPF_RGB | DDPF_ALPHAPIXELS, 16, 0xf000, 0xf00, 0xf0, 0xf },
    };
    for (size_t i = 0; i < ARRAYSIZE(f); i++) {
        DDPIXELFORMAT pf = { sizeof pf, f[i].flags };
        pf.dwRGBBitCount = f[i].bits;
        pf.dwRGBAlphaBitMask = f[i].a;
        pf.dwRBitMask = f[i].r;
        pf.dwGBitMask = f[i].g;
        pf.dwBBitMask = f[i].b;
        if (cb(&pf, ctx) == D3DENUMRET_CANCEL) return D3D_OK;
    }
    static const DWORD dxt[] = { GPU_FMT_DXT1, GPU_FMT_DXT3, GPU_FMT_DXT5 };   /* every Direct3D 9 GPU has them */
    for (size_t i = 0; i < ARRAYSIZE(dxt); i++) {
        DDPIXELFORMAT pf = { sizeof pf, DDPF_FOURCC, dxt[i] };
        if (cb(&pf, ctx) == D3DENUMRET_CANCEL) break;
    }
    return D3D_OK;
}

static HRESULT WINAPI dev_BeginScene(IDirect3DDevice7 *This)
{
    LOCKED_ENTER();
    if (dd7_gpu()) gpu_begin_scene();
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_EndScene(IDirect3DDevice7 *This)
{
    LOCKED_ENTER();
    if (gpu_ready()) gpu_end_scene();
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_GetDirect3D(IDirect3DDevice7 *This, LPDIRECT3D7 *out)
{
    DDraw *dd = DEV(This)->dd;
    IDirectDraw7_AddRef(&dd->iface);
    *out = &dd->d3d;
    return D3D_OK;
}

static HRESULT WINAPI dev_SetRenderTarget(IDirect3DDevice7 *This, LPDIRECTDRAWSURFACE7 target, DWORD flags)
{
    Surface *t = target ? SURF(target) : NULL;
    if (!t || t->kind != S_TARGET) return DDERR_INVALIDPARAMS;
    LOCKED_ENTER();
    IDirectDrawSurface7_AddRef(target);
    if (g_dd7_target) IDirectDrawSurface7_Release(&g_dd7_target->iface);
    g_dd7_target = t;
    gpu_set_targets(t->target, t->depth ? t->depth->target : NULL);
    device_targets_changed();
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_GetRenderTarget(IDirect3DDevice7 *This, LPDIRECTDRAWSURFACE7 *out)
{
    if (!g_dd7_target) return DDERR_NOTFOUND;
    IDirectDrawSurface7_AddRef(&g_dd7_target->iface);
    *out = &g_dd7_target->iface;
    return D3D_OK;
}

static HRESULT WINAPI dev_Clear(IDirect3DDevice7 *This, DWORD count, LPD3DRECT rects, DWORD flags, D3DCOLOR color,
                                D3DVALUE z, DWORD stencil)
{
    LOCKED_ENTER();
    if (g_dd7_target && dd7_gpu()) {
        surface_to_gpu(g_dd7_target);
        gpu_clear(count, rects, flags, color, z, stencil);
        if (flags & D3DCLEAR_TARGET) surface_drawn(g_dd7_target);
    }
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_SetTransform(IDirect3DDevice7 *This, D3DTRANSFORMSTATETYPE t, LPD3DMATRIX m)
{
    if (!m) return DDERR_INVALIDPARAMS;
    LOCKED_ENTER();
    set_xf(DEV(This), t, m);
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_GetTransform(IDirect3DDevice7 *This, D3DTRANSFORMSTATETYPE t, LPD3DMATRIX m)
{
    *m = t < XF_COUNT ? DEV(This)->xf[t] : identity;
    return D3D_OK;
}

static HRESULT WINAPI dev_MultiplyTransform(IDirect3DDevice7 *This, D3DTRANSFORMSTATETYPE t, LPD3DMATRIX m)
{
    if (t >= XF_COUNT || !m) return DDERR_INVALIDPARAMS;
    const float *a = (const float *)m, *c = (const float *)&DEV(This)->xf[t];
    D3DMATRIX r;
    float *o = (float *)&r;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a[i * 4 + k] * c[k * 4 + j];
            o[i * 4 + j] = s;
        }
    LOCKED_ENTER();
    set_xf(DEV(This), t, &r);
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_SetViewport(IDirect3DDevice7 *This, LPD3DVIEWPORT7 v)
{
    if (!v) return DDERR_INVALIDPARAMS;
    LOCKED_ENTER();
    set_vp(DEV(This), v);
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_GetViewport(IDirect3DDevice7 *This, LPD3DVIEWPORT7 v) { *v = DEV(This)->vp; return D3D_OK; }

static HRESULT WINAPI dev_SetMaterial(IDirect3DDevice7 *This, LPD3DMATERIAL7 m)
{
    if (!m) return DDERR_INVALIDPARAMS;
    LOCKED_ENTER();
    set_mat(DEV(This), m);
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_GetMaterial(IDirect3DDevice7 *This, LPD3DMATERIAL7 m) { *m = DEV(This)->mat; return D3D_OK; }

static HRESULT WINAPI dev_SetLight(IDirect3DDevice7 *This, DWORD i, LPD3DLIGHT7 l)
{
    if (!l) return DDERR_INVALIDPARAMS;
    LOCKED_ENTER();
    set_light(DEV(This), i, l);
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_GetLight(IDirect3DDevice7 *This, DWORD i, LPD3DLIGHT7 l)
{
    Device *d = DEV(This);
    if (i >= MAX_LIGHTS || !d->light_set[i]) return DDERR_INVALIDPARAMS;
    *l = d->light[i];
    return D3D_OK;
}

static HRESULT WINAPI dev_SetRenderState(IDirect3DDevice7 *This, D3DRENDERSTATETYPE s, DWORD v)
{
    LOCKED_ENTER();
    set_rs(DEV(This), s, v);
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_GetRenderState(IDirect3DDevice7 *This, D3DRENDERSTATETYPE s, LPDWORD v)
{
    if ((DWORD)s >= 256 || !v) return DDERR_INVALIDPARAMS;
    *v = DEV(This)->rs[s];
    return D3D_OK;
}

static HRESULT WINAPI dev_BeginStateBlock(IDirect3DDevice7 *This)
{
    Device *d = DEV(This);
    if (d->rec) return D3DERR_INBEGINSTATEBLOCK;
    d->rec = calloc(1, sizeof *d->rec);
    return D3D_OK;
}

static HRESULT WINAPI dev_EndStateBlock(IDirect3DDevice7 *This, LPDWORD handle)
{
    Device *d = DEV(This);
    if (!d->rec) return D3DERR_NOTINBEGINSTATEBLOCK;
    StateBlock *b = d->rec;
    d->rec = NULL;
    return block_add(d, b, handle);
}

static HRESULT WINAPI dev_ApplyStateBlock(IDirect3DDevice7 *This, DWORD h)
{
    Device *d = DEV(This);
    StateBlock *b = block_get(d, h);
    if (!b) return D3DERR_INVALIDSTATEBLOCK;
    LOCKED_ENTER();
    block_apply(d, b);
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_CaptureStateBlock(IDirect3DDevice7 *This, DWORD h)
{
    Device *d = DEV(This);
    StateBlock *b = block_get(d, h);
    if (!b) return D3DERR_INVALIDSTATEBLOCK;
    LOCKED_ENTER();
    block_capture(d, b);
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_DeleteStateBlock(IDirect3DDevice7 *This, DWORD h)
{
    Device *d = DEV(This);
    StateBlock *b = block_get(d, h);
    if (!b) return D3DERR_INVALIDSTATEBLOCK;
    LOCKED_ENTER();
    block_free(b);
    d->blocks[h - 1] = NULL;
    LOCKED_LEAVE();
    return D3D_OK;
}

/* D3DSBT_ALL 1, PIXELSTATE 2, VERTEXSTATE 3: render and stage states in all three, the rest in "all" and "vertex". */
static HRESULT WINAPI dev_CreateStateBlock(IDirect3DDevice7 *This, D3DSTATEBLOCKTYPE type, LPDWORD handle)
{
    Device *d = DEV(This);
    StateBlock *b = calloc(1, sizeof *b);
    memset(b->rs_on, 1, sizeof b->rs_on);
    memset(b->tss_on, 1, sizeof b->tss_on);
    if (type != D3DSBT_VERTEXSTATE) memset(b->tex_on, 1, sizeof b->tex_on);
    if (type != D3DSBT_PIXELSTATE) {
        memset(b->xf_on + 1, 1, XF_COUNT - 1);
        b->vp_on = b->mat_on = TRUE;
        for (int i = 0; i < MAX_LIGHTS; i++) b->light_on[i] = (BYTE)d->light_set[i];
        memset(b->light_en_on, 1, sizeof b->light_en_on);
        memset(b->clip_on, 1, sizeof b->clip_on);
    }
    LOCKED_ENTER();
    block_capture(d, b);
    LOCKED_LEAVE();
    return block_add(d, b, handle);
}

static HRESULT WINAPI dev_PreLoad(IDirect3DDevice7 *This, LPDIRECTDRAWSURFACE7 s)
{
    LOCKED_ENTER();
    if (s) surface_sync_texture(SURF(s));
    LOCKED_LEAVE();
    return D3D_OK;
}

/* ---- drawing ---- */

static BOOL draw_begin(Device *d)
{
    if (!g_dd7_target || !dd7_gpu()) return FALSE;
    surface_to_gpu(g_dd7_target);
    for (DWORD s = 0; s < MAX_STAGES; s++) {
        Surface *t = d->tex[s];
        if (!t) continue;
        surface_sync_texture(t);
        gpu_texture(s, t->top->tex);
    }
    return TRUE;
}

/* Tests: HP_TRACE_AT=<ms> logs every draw of the first frame after that time (screen box of pre-transformed
   vertices, texture, the game's return addresses). */
static int g_trace = -1;   /* -1 = not set up, 0 = off/done, 1 = waiting, 2 = this frame */
static DWORD g_trace_at;
static BOOL g_trace_ids;   /* HP_TRACE_IDS=1: the traced frame's draws in flat colours (gpu9.c), the frame saved */
static DWORD g_trace_draws;

void dd7_trace_frame_end(void)
{
    static DWORD frames, since;   /* log level 2: frames a second, every 10 s */
    DWORD now = log_ms();
    frames++;
    if (now - since >= 10000) {
        if (since) log_debug("frames: %lu a second", frames * 1000 / (now - since));
        frames = 0;
        since = now;
    }
    if (g_trace < 0) {
        char v[16];
        g_trace = GetEnvironmentVariableA("HP_TRACE_AT", v, sizeof v) ? 1 : 0;
        g_trace_at = g_trace ? (DWORD)atoi(v) : 0;
        g_trace_ids = GetEnvironmentVariableA("HP_TRACE_IDS", v, sizeof v) && v[0] == '1';
    }
    if (g_trace == 2) {
        log_line("trace: frame end");
        g_trace = 0;
        if (g_trace_ids) gpu_save_next_frame();
    }
    else if (g_trace == 1 && log_ms() >= g_trace_at) { log_line("trace: frame start"); g_trace = 2; }
}

static void trace_draw(Device *d, D3DPRIMITIVETYPE prim, DWORD fvf, const BYTE *v, DWORD stride, DWORD vcount,
                       DWORD icount)
{
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
    if ((fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW)
        for (DWORD i = 0; i < vcount; i++) {
            const float *p = (const float *)(v + i * stride);
            x0 = min(x0, p[0]); x1 = max(x1, p[0]); y0 = min(y0, p[1]); y1 = max(y1, p[1]);
            z0 = min(z0, p[2]); z1 = max(z1, p[2]);
        }
    else if ((fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZ) {   /* the screen box through world, view, projection */
        const D3DMATRIX *m[3] = { &d->xf[D3DTRANSFORMSTATE_WORLD], &d->xf[D3DTRANSFORMSTATE_VIEW],
                                  &d->xf[D3DTRANSFORMSTATE_PROJECTION] };
        for (DWORD i = 0; i < vcount; i++) {
            const float *p = (const float *)(v + i * stride);
            float c[4] = { p[0], p[1], p[2], 1 };
            for (int k = 0; k < 3; k++) {
                const float *a = (const float *)m[k];
                float o[4];
                for (int j = 0; j < 4; j++) o[j] = c[0] * a[j] + c[1] * a[4 + j] + c[2] * a[8 + j] + c[3] * a[12 + j];
                memcpy(c, o, sizeof c);
            }
            if (c[3] <= 0) continue;
            float sx = d->vp.dwX + (c[0] / c[3] + 1) * 0.5f * d->vp.dwWidth;
            float sy = d->vp.dwY + (1 - c[1] / c[3]) * 0.5f * d->vp.dwHeight;
            x0 = min(x0, sx); x1 = max(x1, sx); y0 = min(y0, sy); y1 = max(y1, sy);
            z0 = min(z0, c[2] / c[3]); z1 = max(z1, c[2] / c[3]);
        }
    }
    void *st[16];
    USHORT n = RtlCaptureStackBackTrace(2, 16, st, NULL);
    char callers[200] = "";
    for (USHORT i = 0, len = 0; i < n; i++)
        if ((ULONG_PTR)st[i] >= 0x400000 && (ULONG_PTR)st[i] < 0x56e000)
            len += wsprintfA(callers + len, " %p", st[i]);
    DWORD pos = fvf & D3DFVF_POSITION_MASK;
    DWORD off = (pos == D3DFVF_XYZRHW ? 16 : 12 + (pos - D3DFVF_XYZ) * 2) + (fvf & D3DFVF_NORMAL ? 12 : 0) +
                (fvf & 0x20 ? 4 : 0);   /* D3DFVF_RESERVED1, PSIZE in Direct3D 8 and later */
    DWORD c0 = (fvf & D3DFVF_DIFFUSE) && vcount ? *(const DWORD *)(v + off) : 0;
    const Surface *t = d->tex[0];
    DWORD id = ++g_trace_draws, color = 0xff000000 | ((id * 0x9e3779b1u) >> 8);
    if (g_trace_ids) gpu_trace_id(color);
    log_line("trace: #%lu %06lx prim %d fvf %lx v %lu i %lu box %.0f,%.0f..%.0f,%.0f z %.3f..%.3f tex %p %lux%lu fmt %d "
             "blend %lu %lu/%lu atest %lu %lu zfunc %lu zwrite %lu light %lu cvert %lu dsrc %lu mat %.2f,%.2f,%.2f,%.2f "
             "amb %.2f tf %08lx c0 %08lx op %lu %lu %lu a %lu %lu %lu op1 %lu from%s",
             id, color & 0xffffff, prim, fvf, vcount, icount, x0, y0, x1, y1, z0, z1, t, t ? t->desc.dwWidth : 0, t ? t->desc.dwHeight : 0,
             t ? t->format : 0, d->rs[D3DRENDERSTATE_ALPHABLENDENABLE], d->rs[D3DRENDERSTATE_SRCBLEND],
             d->rs[D3DRENDERSTATE_DESTBLEND], d->rs[D3DRENDERSTATE_ALPHATESTENABLE], d->rs[D3DRENDERSTATE_ALPHAREF],
             d->rs[D3DRENDERSTATE_ZFUNC], d->rs[D3DRENDERSTATE_ZWRITEENABLE], d->rs[D3DRENDERSTATE_LIGHTING],
             d->rs[D3DRENDERSTATE_COLORVERTEX], d->rs[D3DRENDERSTATE_DIFFUSEMATERIALSOURCE], d->mat.diffuse.r,
             d->mat.diffuse.g, d->mat.diffuse.b, d->mat.diffuse.a, d->mat.ambient.r, d->rs[D3DRENDERSTATE_TEXTUREFACTOR],
             c0, d->tss[0][D3DTSS_COLOROP], d->tss[0][D3DTSS_COLORARG1], d->tss[0][D3DTSS_COLORARG2],
             d->tss[0][D3DTSS_ALPHAOP], d->tss[0][D3DTSS_ALPHAARG1], d->tss[0][D3DTSS_ALPHAARG2],
             d->tss[1][D3DTSS_COLOROP], callers);
    if (t && t->mem && d->rs[D3DRENDERSTATE_ALPHATESTENABLE]) {   /* the texels an alpha test would drop */
        DWORD n = t->desc.dwWidth * t->desc.dwHeight, low = 0, mask = t->bpp == 4 ? 0xff000000 : 0x8000;
        for (DWORD i = 0; i < n; i++) {
            DWORD p = t->bpp == 4 ? ((const DWORD *)t->mem)[i] : ((const WORD *)t->mem)[i];
            if (!(p & mask) || (t->bpp == 4 && (p >> 24) < 128)) low++;
        }
        log_line("trace:   alpha func %lu, texels below the reference %lu of %lu, first %08lx",
                 d->rs[D3DRENDERSTATE_ALPHAFUNC], low, n, t->bpp == 4 ? ((const DWORD *)t->mem)[0] : ((const WORD *)t->mem)[0]);
    }
    const D3DMATRIX *pj = &d->xf[D3DTRANSFORMSTATE_PROJECTION], *vw = &d->xf[D3DTRANSFORMSTATE_VIEW];
    log_line("trace:   viewport %lu,%lu %lux%lu projection %.3f %.3f %.3f %.3f %.3f %.3f %.3f view pos %.2f,%.2f,%.2f",
             d->vp.dwX, d->vp.dwY, d->vp.dwWidth, d->vp.dwHeight, pj->_11, pj->_22, pj->_31, pj->_32, pj->_33, pj->_34,
             pj->_44, vw->_41, vw->_42, vw->_43);
    char lights[256] = "";
    for (int i = 0, len = 0; i < MAX_LIGHTS && len < 200; i++)
        if (d->light_en[i]) {
            const D3DLIGHT7 *l = &d->light[i];
            len += sprintf(lights + len, " [%d type %d diff %.2f,%.2f,%.2f amb %.2f dir %.2f,%.2f,%.2f range %.0f]", i,
                           l->dltType, l->dcvDiffuse.r, l->dcvDiffuse.g, l->dcvDiffuse.b, l->dcvAmbient.r,
                           l->dvDirection.x, l->dvDirection.y, l->dvDirection.z, l->dvRange);
        }
    log_line("trace:   ambient %08lx sources amb %lu emis %lu spec %lu normalize %lu lights%s",
             d->rs[D3DRENDERSTATE_AMBIENT], d->rs[D3DRENDERSTATE_AMBIENTMATERIALSOURCE],
             d->rs[D3DRENDERSTATE_EMISSIVEMATERIALSOURCE], d->rs[D3DRENDERSTATE_SPECULARENABLE],
             d->rs[D3DRENDERSTATE_NORMALIZENORMALS], lights);
    char real[512];
    gpu_trace_lighting(real, sizeof real);
    log_line("trace:   %s", real);
}

static void draw(Device *d, D3DPRIMITIVETYPE prim, DWORD fvf, const void *v, DWORD stride, DWORD vcount,
                 const WORD *idx, DWORD icount)
{
    if (g_trace == 2) trace_draw(d, prim, fvf, v, stride, vcount, icount);
    LOCKED_ENTER();
    if (draw_begin(d)) {
        gpu_draw(prim, fvf, v, stride, vcount, idx, icount);
        surface_drawn(g_dd7_target);
    }
    LOCKED_LEAVE();
}

static HRESULT WINAPI dev_DrawPrimitive(IDirect3DDevice7 *This, D3DPRIMITIVETYPE prim, DWORD fvf, LPVOID v, DWORD n,
                                        DWORD flags)
{
    draw(DEV(This), prim, fvf, v, fvf_stride(fvf), n, NULL, 0);
    return D3D_OK;
}

static HRESULT WINAPI dev_DrawIndexedPrimitive(IDirect3DDevice7 *This, D3DPRIMITIVETYPE prim, DWORD fvf, LPVOID v,
                                               DWORD vcount, LPWORD idx, DWORD icount, DWORD flags)
{
    draw(DEV(This), prim, fvf, v, fvf_stride(fvf), vcount, idx, icount);
    return D3D_OK;
}

static HRESULT WINAPI dev_SetClipStatus(IDirect3DDevice7 *This, LPD3DCLIPSTATUS s) { return D3D_OK; }

static HRESULT WINAPI dev_GetClipStatus(IDirect3DDevice7 *This, LPD3DCLIPSTATUS s)
{
    ZeroMemory(s, sizeof *s);
    return D3D_OK;
}

/* Strided vertices become interleaved ones, in the FVF's order. */
static const void *interleave(Device *d, DWORD fvf, const D3DDRAWPRIMITIVESTRIDEDDATA *in, DWORD count, DWORD *stride)
{
    DWORD st = fvf_stride(fvf), need = st * count;
    if (need > d->scratch_size) {
        free(d->scratch);
        d->scratch = malloc(need);
        d->scratch_size = need;
    }
    DWORD pos = 0;
    switch (fvf & D3DFVF_POSITION_MASK) {
    case D3DFVF_XYZ: pos = 12; break;
    case D3DFVF_XYZRHW: pos = 16; break;
    default: pos = 12 + 4 * (((fvf & D3DFVF_POSITION_MASK) - D3DFVF_XYZ) / 2); break;
    }
    DWORD ntex = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
    for (DWORD i = 0; i < count; i++) {
        BYTE *o = d->scratch + i * st;
#define TAKE(p, size) do { memcpy(o, (const BYTE *)(p).lpvData + i * (p).dwStride, size); o += size; } while (0)
        TAKE(in->position, pos);
        if (fvf & D3DFVF_NORMAL) TAKE(in->normal, 12);
        if (fvf & D3DFVF_RESERVED1) { memset(o, 0, 4); o += 4; }
        if (fvf & D3DFVF_DIFFUSE) TAKE(in->diffuse, 4);
        if (fvf & D3DFVF_SPECULAR) TAKE(in->specular, 4);
        for (DWORD t = 0; t < ntex && t < 8; t++) {
            static const DWORD size[4] = { 8, 12, 16, 4 };
            TAKE(in->textureCoords[t], size[fvf >> (16 + t * 2) & 3]);
        }
#undef TAKE
    }
    *stride = st;
    return d->scratch;
}

static HRESULT WINAPI dev_DrawPrimitiveStrided(IDirect3DDevice7 *This, D3DPRIMITIVETYPE prim, DWORD fvf,
                                               LPD3DDRAWPRIMITIVESTRIDEDDATA data, DWORD n, DWORD flags)
{
    Device *d = DEV(This);
    DWORD stride;
    LOCKED_ENTER();
    const void *v = interleave(d, fvf, data, n, &stride);
    draw(d, prim, fvf, v, stride, n, NULL, 0);
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_DrawIndexedPrimitiveStrided(IDirect3DDevice7 *This, D3DPRIMITIVETYPE prim, DWORD fvf,
                                                      LPD3DDRAWPRIMITIVESTRIDEDDATA data, DWORD vcount, LPWORD idx,
                                                      DWORD icount, DWORD flags)
{
    Device *d = DEV(This);
    DWORD stride;
    LOCKED_ENTER();
    const void *v = interleave(d, fvf, data, vcount, &stride);
    draw(d, prim, fvf, v, stride, vcount, idx, icount);
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_DrawPrimitiveVB(IDirect3DDevice7 *This, D3DPRIMITIVETYPE prim, LPDIRECT3DVERTEXBUFFER7 b,
                                          DWORD start, DWORD n, DWORD flags)
{
    VertexBuffer *vb = (VertexBuffer *)b;
    if (!vb || start + n > vb->desc.dwNumVertices) return DDERR_INVALIDPARAMS;
    draw(DEV(This), prim, vb->desc.dwFVF, vb->mem + start * vb->stride, vb->stride, n, NULL, 0);
    return D3D_OK;
}

static HRESULT WINAPI dev_DrawIndexedPrimitiveVB(IDirect3DDevice7 *This, D3DPRIMITIVETYPE prim, LPDIRECT3DVERTEXBUFFER7 b,
                                                 DWORD start, DWORD n, LPWORD idx, DWORD icount, DWORD flags)
{
    VertexBuffer *vb = (VertexBuffer *)b;
    if (!vb || start + n > vb->desc.dwNumVertices) return DDERR_INVALIDPARAMS;
    draw(DEV(This), prim, vb->desc.dwFVF, vb->mem + start * vb->stride, vb->stride, n, idx, icount);
    return D3D_OK;
}

static HRESULT WINAPI dev_ComputeSphereVisibility(IDirect3DDevice7 *This, LPD3DVECTOR c, LPD3DVALUE r, DWORD n,
                                                  DWORD flags, LPDWORD out)
{
    for (DWORD i = 0; i < n; i++) out[i] = 0;   /* inside every plane: the game draws, the GPU clips */
    return D3D_OK;
}

static HRESULT WINAPI dev_GetTexture(IDirect3DDevice7 *This, DWORD stage, LPDIRECTDRAWSURFACE7 *out)
{
    Surface *t = stage < MAX_STAGES ? DEV(This)->tex[stage] : NULL;
    if (t) IDirectDrawSurface7_AddRef(&t->iface);
    *out = t ? &t->iface : NULL;
    return D3D_OK;
}

static HRESULT WINAPI dev_SetTexture(IDirect3DDevice7 *This, DWORD stage, LPDIRECTDRAWSURFACE7 s)
{
    Surface *t = s ? SURF(s) : NULL;
    if (t && t->kind != S_TEXTURE) {
        log_once("dd7: SetTexture with a surface of kind %d: not supported", t->kind);
        t = NULL;
    }
    LOCKED_ENTER();
    set_tex(DEV(This), stage, t ? t->top : NULL);
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_GetTextureStageState(IDirect3DDevice7 *This, DWORD stage, D3DTEXTURESTAGESTATETYPE type,
                                               LPDWORD v)
{
    if (stage >= MAX_STAGES || (DWORD)type >= 32) return DDERR_INVALIDPARAMS;
    *v = DEV(This)->tss[stage][type];
    return D3D_OK;
}

static HRESULT WINAPI dev_SetTextureStageState(IDirect3DDevice7 *This, DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD v)
{
    LOCKED_ENTER();
    set_tss(DEV(This), stage, type, v);
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_ValidateDevice(IDirect3DDevice7 *This, LPDWORD passes) { *passes = 1; return D3D_OK; }

/* Load: copies a texture (with its mip levels) or a part of the first level. */
static HRESULT WINAPI dev_Load(IDirect3DDevice7 *This, LPDIRECTDRAWSURFACE7 dst, LPPOINT pt, LPDIRECTDRAWSURFACE7 src,
                               LPRECT sr, DWORD flags)
{
    if (!dst || !src) return DDERR_INVALIDPARAMS;
    LOCKED_ENTER();
    Surface *d = SURF(dst), *s = SURF(src);
    for (int level = 0; d && s; level++, d = d->next, s = s->next) {
        RECT from, to;
        if (sr) SetRect(&from, sr->left >> level, sr->top >> level, max(sr->right >> level, (sr->left >> level) + 1),
                        max(sr->bottom >> level, (sr->top >> level) + 1));
        else SetRect(&from, 0, 0, s->desc.dwWidth, s->desc.dwHeight);
        POINT p = pt ? (POINT){ pt->x >> level, pt->y >> level } : (POINT){ from.left, from.top };
        if (!sr && !pt) p.x = p.y = 0;
        SetRect(&to, p.x, p.y, p.x + from.right - from.left, p.y + from.bottom - from.top);
        surface_copy(d, &to, s, &from);
    }
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_LightEnable(IDirect3DDevice7 *This, DWORD i, BOOL on)
{
    LOCKED_ENTER();
    set_light_en(DEV(This), i, on);
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_GetLightEnable(IDirect3DDevice7 *This, DWORD i, BOOL *on)
{
    if (i >= MAX_LIGHTS) return DDERR_INVALIDPARAMS;
    *on = DEV(This)->light_en[i];
    return D3D_OK;
}

static HRESULT WINAPI dev_SetClipPlane(IDirect3DDevice7 *This, DWORD i, D3DVALUE *p)
{
    if (i >= 6 || !p) return DDERR_INVALIDPARAMS;
    LOCKED_ENTER();
    set_clip(DEV(This), i, p);
    LOCKED_LEAVE();
    return D3D_OK;
}

static HRESULT WINAPI dev_GetClipPlane(IDirect3DDevice7 *This, DWORD i, D3DVALUE *p)
{
    if (i >= 6 || !p) return DDERR_INVALIDPARAMS;
    memcpy(p, DEV(This)->clip[i], 16);
    return D3D_OK;
}

static HRESULT WINAPI dev_GetInfo(IDirect3DDevice7 *This, DWORD id, LPVOID info, DWORD size) { return S_FALSE; }

static const IDirect3DDevice7Vtbl dev_vtbl = {
    dev_QueryInterface, dev_AddRef, dev_Release, dev_GetCaps, dev_EnumTextureFormats, dev_BeginScene, dev_EndScene,
    dev_GetDirect3D, dev_SetRenderTarget, dev_GetRenderTarget, dev_Clear, dev_SetTransform, dev_GetTransform,
    dev_SetViewport, dev_MultiplyTransform, dev_GetViewport, dev_SetMaterial, dev_GetMaterial, dev_SetLight,
    dev_GetLight, dev_SetRenderState, dev_GetRenderState, dev_BeginStateBlock, dev_EndStateBlock, dev_PreLoad,
    dev_DrawPrimitive, dev_DrawIndexedPrimitive, dev_SetClipStatus, dev_GetClipStatus, dev_DrawPrimitiveStrided,
    dev_DrawIndexedPrimitiveStrided, dev_DrawPrimitiveVB, dev_DrawIndexedPrimitiveVB, dev_ComputeSphereVisibility,
    dev_GetTexture, dev_SetTexture, dev_GetTextureStageState, dev_SetTextureStageState, dev_ValidateDevice,
    dev_ApplyStateBlock, dev_CaptureStateBlock, dev_DeleteStateBlock, dev_CreateStateBlock, dev_Load,
    dev_LightEnable, dev_GetLightEnable, dev_SetClipPlane, dev_GetClipPlane, dev_GetInfo,
};

/* ---- IDirect3DVertexBuffer7 ---- */

static HRESULT WINAPI vb_QueryInterface(IDirect3DVertexBuffer7 *This, REFIID riid, LPVOID *obj)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDirect3DVertexBuffer7)) {
        *obj = This;
        IDirect3DVertexBuffer7_AddRef(This);
        return S_OK;
    }
    *obj = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI vb_AddRef(IDirect3DVertexBuffer7 *This) { return InterlockedIncrement(&((VertexBuffer *)This)->ref); }

static ULONG WINAPI vb_Release(IDirect3DVertexBuffer7 *This)
{
    VertexBuffer *vb = (VertexBuffer *)This;
    LONG r = InterlockedDecrement(&vb->ref);
    if (!r) {
        free(vb->mem);
        free(vb);
    }
    return r;
}

static HRESULT WINAPI vb_Lock(IDirect3DVertexBuffer7 *This, DWORD flags, LPVOID *ptr, LPDWORD size)
{
    VertexBuffer *vb = (VertexBuffer *)This;
    *ptr = vb->mem;
    if (size) *size = vb->stride * vb->desc.dwNumVertices;
    return D3D_OK;
}

static HRESULT WINAPI vb_Unlock(IDirect3DVertexBuffer7 *This) { return D3D_OK; }

/* ---- ProcessVertices: the fixed-function pipeline on the CPU, as Direct3D 7 did it ----

   Vertices with a position in the world (D3DFVF_XYZ) become screen vertices (D3DFVF_XYZRHW) in another buffer:
   world, view and projection, then the viewport. With D3DVOP_LIGHT and lighting on, the colour is the material lit
   by the enabled lights (in world space: ambient, diffuse with distance and spot falloff, specular when enabled);
   otherwise the vertex's own colours are kept. Texture coordinates are copied. */

static void xform(const D3DMATRIX *m, const float *in, float w, float *out)
{
    const float *a = (const float *)m;
    for (int j = 0; j < 4; j++) out[j] = in[0] * a[j] + in[1] * a[4 + j] + in[2] * a[8 + j] + w * a[12 + j];
}

static float dot3(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

static void norm3(float *v)
{
    float l = sqrtf(dot3(v, v));
    if (l > 0) { v[0] /= l; v[1] /= l; v[2] /= l; }
}

static DWORD pack_colour(const float *c)
{
    DWORD out = 0;
    for (int i = 0; i < 4; i++) {
        float v = c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i];
        out |= (DWORD)(v * 255 + 0.5f) << (i == 3 ? 24 : 16 - 8 * i);
    }
    return out;
}

static void unpack_colour(DWORD c, float *out)
{
    out[0] = (c >> 16 & 255) / 255.0f; out[1] = (c >> 8 & 255) / 255.0f; out[2] = (c & 255) / 255.0f;
    out[3] = (c >> 24) / 255.0f;
}

/* The material's colour for one of the ...MATERIALSOURCE states: the material or one of the vertex's colours. */
static void material_source(Device *d, DWORD rs, const D3DCOLORVALUE *mat, const DWORD *diffuse,
                            const DWORD *specular, float *out)
{
    DWORD src = d->rs[D3DRENDERSTATE_COLORVERTEX] ? d->rs[rs] : D3DMCS_MATERIAL;
    if (src == D3DMCS_COLOR1 && diffuse) unpack_colour(*diffuse, out);
    else if (src == D3DMCS_COLOR2 && specular) unpack_colour(*specular, out);
    else { out[0] = mat->r; out[1] = mat->g; out[2] = mat->b; out[3] = mat->a; }
}

static void light_vertex(Device *d, const float *pos, const float *normal, const DWORD *vdiffuse,
                         const DWORD *vspecular, DWORD *out_diffuse, DWORD *out_specular)
{
    float amb[4], dif[4], spe[4], emi[4], acc_d[3] = { 0 }, acc_s[3] = { 0 }, glob[4];
    material_source(d, D3DRENDERSTATE_AMBIENTMATERIALSOURCE, &d->mat.ambient, vdiffuse, vspecular, amb);
    material_source(d, D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, &d->mat.diffuse, vdiffuse, vspecular, dif);
    material_source(d, D3DRENDERSTATE_SPECULARMATERIALSOURCE, &d->mat.specular, vdiffuse, vspecular, spe);
    material_source(d, D3DRENDERSTATE_EMISSIVEMATERIALSOURCE, &d->mat.emissive, vdiffuse, vspecular, emi);
    unpack_colour(d->rs[D3DRENDERSTATE_AMBIENT], glob);
    float acc_a[3] = { glob[0], glob[1], glob[2] };
    /* the eye in the world, for specular highlights: the view matrix's inverse translation (rotation only) */
    const float *v = (const float *)&d->xf[D3DTRANSFORMSTATE_VIEW];
    float eye[3] = { -(v[12] * v[0] + v[13] * v[1] + v[14] * v[2]), -(v[12] * v[4] + v[13] * v[5] + v[14] * v[6]),
                     -(v[12] * v[8] + v[13] * v[9] + v[14] * v[10]) };
    BOOL spec_on = d->rs[D3DRENDERSTATE_SPECULARENABLE] && out_specular;
    for (int i = 0; i < MAX_LIGHTS; i++) {
        if (!d->light_en[i]) continue;
        const D3DLIGHT7 *l = &d->light[i];
        float dir[3], atten = 1;
        if (l->dltType == D3DLIGHT_DIRECTIONAL) {
            dir[0] = -l->dvDirection.x; dir[1] = -l->dvDirection.y; dir[2] = -l->dvDirection.z;
            norm3(dir);
        } else {
            dir[0] = l->dvPosition.x - pos[0]; dir[1] = l->dvPosition.y - pos[1]; dir[2] = l->dvPosition.z - pos[2];
            float dist = sqrtf(dot3(dir, dir));
            if (dist > l->dvRange) continue;
            norm3(dir);
            float q = l->dvAttenuation0 + l->dvAttenuation1 * dist + l->dvAttenuation2 * dist * dist;
            atten = q > 0 ? 1 / q : 1;
            if (l->dltType == D3DLIGHT_SPOT) {
                float sd[3] = { l->dvDirection.x, l->dvDirection.y, l->dvDirection.z };
                norm3(sd);
                float rho = -dot3(dir, sd), cphi = cosf(l->dvPhi / 2), ctheta = cosf(l->dvTheta / 2);
                if (rho <= cphi) continue;
                if (rho < ctheta)
                    atten *= powf((rho - cphi) / max(ctheta - cphi, 1e-6f), l->dvFalloff > 0 ? l->dvFalloff : 1);
            }
        }
        acc_a[0] += l->dcvAmbient.r * atten; acc_a[1] += l->dcvAmbient.g * atten; acc_a[2] += l->dcvAmbient.b * atten;
        float nl = normal ? dot3(normal, dir) : 1;
        if (nl <= 0) continue;
        acc_d[0] += l->dcvDiffuse.r * nl * atten; acc_d[1] += l->dcvDiffuse.g * nl * atten;
        acc_d[2] += l->dcvDiffuse.b * nl * atten;
        if (spec_on && normal && d->mat.power > 0) {
            float h[3] = { eye[0] - pos[0], eye[1] - pos[1], eye[2] - pos[2] };
            norm3(h);
            h[0] += dir[0]; h[1] += dir[1]; h[2] += dir[2];
            norm3(h);
            float nh = dot3(normal, h);
            if (nh > 0) {
                float f = powf(nh, d->mat.power) * atten;
                acc_s[0] += l->dcvSpecular.r * f; acc_s[1] += l->dcvSpecular.g * f; acc_s[2] += l->dcvSpecular.b * f;
            }
        }
    }
    float c[4];
    for (int k = 0; k < 3; k++) c[k] = emi[k] + amb[k] * acc_a[k] + dif[k] * acc_d[k];
    c[3] = dif[3];
    *out_diffuse = pack_colour(c);
    if (out_specular) {
        float sc[4] = { spe[0] * acc_s[0], spe[1] * acc_s[1], spe[2] * acc_s[2], 0 };
        *out_specular = spec_on ? pack_colour(sc) : 0;
    }
}

/* Where each part of a vertex is in its format (-1: not there). */
typedef struct { int normal, diffuse, specular, tex; DWORD tex_size; } FvfLayout;

static FvfLayout fvf_layout(DWORD fvf)
{
    FvfLayout l = { -1, -1, -1, -1, 0 };
    int o;
    switch (fvf & D3DFVF_POSITION_MASK) {
    case D3DFVF_XYZRHW: o = 16; break;
    case D3DFVF_XYZ: o = 12; break;
    default: o = 12 + 4 * (((fvf & D3DFVF_POSITION_MASK) - D3DFVF_XYZB1) / 2 + 1); break;
    }
    if (fvf & D3DFVF_NORMAL) { l.normal = o; o += 12; }
    if (fvf & D3DFVF_RESERVED1) o += 4;
    if (fvf & D3DFVF_DIFFUSE) { l.diffuse = o; o += 4; }
    if (fvf & D3DFVF_SPECULAR) { l.specular = o; o += 4; }
    l.tex = o;
    l.tex_size = fvf_stride(fvf) - o;
    return l;
}

static HRESULT process(Device *d, DWORD op, BYTE *dst, DWORD dst_fvf, DWORD dst_stride, const BYTE *src,
                       DWORD src_fvf, DWORD src_stride, DWORD count)
{
    if ((dst_fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW || (src_fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZ) {
        log_once("dd7: ProcessVertices from format %lx to %lx: not supported", src_fvf, dst_fvf);
        return DDERR_INVALIDPARAMS;
    }
    FvfLayout sl = fvf_layout(src_fvf), dl = fvf_layout(dst_fvf);
    D3DMATRIX wv;   /* world then view then projection, in one */
    const float *w = (const float *)&d->xf[D3DTRANSFORMSTATE_WORLD];
    {
        D3DMATRIX t, *m[3] = { &d->xf[D3DTRANSFORMSTATE_WORLD], &d->xf[D3DTRANSFORMSTATE_VIEW],
                               &d->xf[D3DTRANSFORMSTATE_PROJECTION] };
        t = *m[0];
        for (int k = 1; k < 3; k++) {
            const float *a = (const float *)&t, *b = (const float *)m[k];
            float *o = (float *)&wv;
            for (int i = 0; i < 4; i++)
                for (int j = 0; j < 4; j++)
                    o[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] +
                                   a[i * 4 + 3] * b[12 + j];
            t = wv;
        }
    }
    BOOL light = (op & D3DVOP_LIGHT) && d->rs[D3DRENDERSTATE_LIGHTING];
    float hw = d->vp.dwWidth * 0.5f, hh = d->vp.dwHeight * 0.5f, zs = d->vp.dvMaxZ - d->vp.dvMinZ;
    for (DWORD i = 0; i < count; i++, src += src_stride, dst += dst_stride) {
        const float *p = (const float *)src;
        float c[4];
        xform(&wv, p, 1, c);
        float rhw = c[3] != 0 ? 1 / c[3] : 1;
        float *o = (float *)dst;
        o[0] = d->vp.dwX + (1 + c[0] * rhw) * hw;
        o[1] = d->vp.dwY + (1 - c[1] * rhw) * hh;
        o[2] = d->vp.dvMinZ + c[2] * rhw * zs;
        o[3] = rhw;
        const DWORD *vd = sl.diffuse >= 0 ? (const DWORD *)(src + sl.diffuse) : NULL;
        const DWORD *vs = sl.specular >= 0 ? (const DWORD *)(src + sl.specular) : NULL;
        DWORD dif = vd ? *vd : 0xffffffff, spe = vs ? *vs : 0;
        if (light) {
            float pos[4], n[4], *pn = NULL;
            xform(&d->xf[D3DTRANSFORMSTATE_WORLD], p, 1, pos);
            if (sl.normal >= 0) {
                const float *sn = (const float *)(src + sl.normal);
                for (int j = 0; j < 3; j++) n[j] = sn[0] * w[j] + sn[1] * w[4 + j] + sn[2] * w[8 + j];
                norm3(n);
                pn = n;
            }
            light_vertex(d, pos, pn, vd, vs, &dif, dl.specular >= 0 ? &spe : NULL);
        }
        if (dl.diffuse >= 0) *(DWORD *)(dst + dl.diffuse) = dif;
        if (dl.specular >= 0) *(DWORD *)(dst + dl.specular) = spe;
        if (dl.tex_size) {
            DWORD n = min(dl.tex_size, sl.tex_size);
            memcpy(dst + dl.tex, src + sl.tex, n);
            if (n < dl.tex_size) ZeroMemory(dst + dl.tex + n, dl.tex_size - n);
        }
    }
    return D3D_OK;
}

static HRESULT WINAPI vb_ProcessVertices(IDirect3DVertexBuffer7 *This, DWORD op, DWORD dst_index, DWORD count,
                                         LPDIRECT3DVERTEXBUFFER7 src, DWORD src_index, LPDIRECT3DDEVICE7 dev, DWORD flags)
{
    VertexBuffer *dvb = (VertexBuffer *)This, *svb = (VertexBuffer *)src;
    if (!svb || !dev || dst_index + count > dvb->desc.dwNumVertices || src_index + count > svb->desc.dwNumVertices)
        return DDERR_INVALIDPARAMS;
    log_once("dd7: ProcessVertices op %lx, format %lx to %lx (from %p)", op, svb->desc.dwFVF, dvb->desc.dwFVF,
             _ReturnAddress());
    LOCKED_ENTER();
    HRESULT hr = process(DEV(dev), op, dvb->mem + dst_index * dvb->stride, dvb->desc.dwFVF, dvb->stride,
                         svb->mem + src_index * svb->stride, svb->desc.dwFVF, svb->stride, count);
    LOCKED_LEAVE();
    return hr;
}

static HRESULT WINAPI vb_GetVertexBufferDesc(IDirect3DVertexBuffer7 *This, LPD3DVERTEXBUFFERDESC d)
{
    *d = ((VertexBuffer *)This)->desc;
    return D3D_OK;
}

static HRESULT WINAPI vb_Optimize(IDirect3DVertexBuffer7 *This, LPDIRECT3DDEVICE7 dev, DWORD flags)
{
    ((VertexBuffer *)This)->desc.dwCaps |= D3DVBCAPS_OPTIMIZED;
    return D3D_OK;
}

static HRESULT WINAPI vb_ProcessVerticesStrided(IDirect3DVertexBuffer7 *This, DWORD op, DWORD dst_index, DWORD count,
                                                LPD3DDRAWPRIMITIVESTRIDEDDATA data, DWORD fvf, LPDIRECT3DDEVICE7 dev,
                                                DWORD flags)
{
    VertexBuffer *dvb = (VertexBuffer *)This;
    if (!data || !dev || dst_index + count > dvb->desc.dwNumVertices) return DDERR_INVALIDPARAMS;
    log_once("dd7: ProcessVerticesStrided op %lx, format %lx to %lx", op, fvf, dvb->desc.dwFVF);
    LOCKED_ENTER();
    DWORD stride;
    const void *v = interleave(DEV(dev), fvf, data, count, &stride);
    HRESULT hr = v ? process(DEV(dev), op, dvb->mem + dst_index * dvb->stride, dvb->desc.dwFVF, dvb->stride, v, fvf,
                             stride, count)
                   : DDERR_OUTOFMEMORY;
    LOCKED_LEAVE();
    return hr;
}

static const IDirect3DVertexBuffer7Vtbl vb_vtbl = {
    vb_QueryInterface, vb_AddRef, vb_Release, vb_Lock, vb_Unlock, vb_ProcessVertices, vb_GetVertexBufferDesc,
    vb_Optimize, vb_ProcessVerticesStrided,
};
