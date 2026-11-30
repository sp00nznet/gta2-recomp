/*
 * Direct3D for GTA2's d3ddll.dll: DirectX 6 immediate mode.
 *
 * The renderer QueryInterfaces IDirectDraw4 for IDirect3D3, makes one
 * IDirect3DDevice3 on the back buffer and draws pre-transformed, pre-lit
 * triangles (D3DFVF_TLVERTEX) with DrawPrimitive; its state goes in through
 * the legacy render states (TEXTUREMAPBLEND, COLORKEYENABLE, SRCBLEND...),
 * its textures are IDirect3DTexture2 interfaces of surfaces dd.c made. The
 * objects here keep that state and hand every primitive to gpu3d (the
 * remaster: Direct3D 11 at the window's size) or to raster.h (--classic).
 *
 * The device answers as a hardware (HAL) device with 16-bit rendering and
 * depth, and textures in 565, 1555 and 4444.
 */
#include "raster.h"
#include "gpu3d/gpu3d.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UNIMPL(what) do { static int once; if (!once++) fprintf(stderr, "[d3d] unimplemented: %s\n", what); } while (0)
#define NI(name, ...) static HRESULT WINAPI name(void* t, __VA_ARGS__) { (void)t; UNIMPL(#name); return DDERR_UNSUPPORTED; }
#define NI0(name) static HRESULT WINAPI name(void* t) { (void)t; UNIMPL(#name); return DDERR_UNSUPPORTED; }

static void* d3d_vt[12];
static void* dev_vt[42];
static void* vp_vt[21];
static void* mat_vt[6];

typedef struct { void* vt; LONG refs; D3DMATERIAL m; } Mat;
typedef struct { void* vt; LONG refs; D3DVIEWPORT2 vp; Mat* bg; } VP;
typedef struct {
    void* vt; LONG refs;
    Surf* target;
    Surf* tex;
    VP* vp;
    DWORD rs[256];
    DWORD tss[8][32];
    long draws, tris;
} Dev;

static struct { void* vt; LONG refs; } g_d3d = { d3d_vt, 1 };
static Dev* g_dev;

static HRESULT WINAPI no_qi(void* t, REFIID r, void** o) {
    (void)t;
    fprintf(stderr, "[d3d] QueryInterface {%08lX-%04X-%04X} refused\n", r->Data1, r->Data2, r->Data3);
    *o = NULL;
    return E_NOINTERFACE;
}
typedef struct { void* vt; LONG refs; } Obj;
static ULONG WINAPI o_AddRef(Obj* o) { return ++o->refs; }
static ULONG WINAPI o_Release(Obj* o) { return o->refs > 0 ? --o->refs : 0; }   /* ponytail: never freed */

/* ------------------------------------------------------------- caps */

static void device_desc(D3DDEVICEDESC* d, int hal) {
    DWORD size = d->dwSize && d->dwSize < sizeof *d ? d->dwSize : sizeof *d;
    memset(d, 0, size);
    D3DDEVICEDESC c;
    memset(&c, 0, sizeof c);
    c.dwSize = size;
    if (hal) {
        D3DPRIMCAPS p;
        memset(&p, 0, sizeof p);
        p.dwSize = sizeof p;
        p.dwMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW;
        p.dwRasterCaps = D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_SUBPIXEL | D3DPRASTERCAPS_FOGVERTEX | D3DPRASTERCAPS_DITHER;
        p.dwZCmpCaps = p.dwAlphaCmpCaps = 0xFF;
        p.dwSrcBlendCaps = p.dwDestBlendCaps = 0x1FFF;
        p.dwShadeCaps = D3DPSHADECAPS_COLORFLATRGB | D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB |
                        D3DPSHADECAPS_ALPHAFLATBLEND | D3DPSHADECAPS_ALPHAGOURAUDBLEND | D3DPSHADECAPS_FOGGOURAUD;
        p.dwTextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_TRANSPARENCY | D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_POW2;
        p.dwTextureFilterCaps = D3DPTFILTERCAPS_NEAREST | D3DPTFILTERCAPS_LINEAR | D3DPTFILTERCAPS_MAGFPOINT |
                                D3DPTFILTERCAPS_MAGFLINEAR | D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR;
        p.dwTextureBlendCaps = 0xFF;
        p.dwTextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_CLAMP;
        c.dwFlags = 0x7FF;   /* every D3DDD_ field is valid */
        c.dcmColorModel = D3DCOLOR_RGB;
        c.dwDevCaps = D3DDEVCAPS_FLOATTLVERTEX | D3DDEVCAPS_TLVERTEXSYSTEMMEMORY | D3DDEVCAPS_TEXTUREVIDEOMEMORY |
                      D3DDEVCAPS_DRAWPRIMTLVERTEX | D3DDEVCAPS_CANRENDERAFTERFLIP |
                      D3DDEVCAPS_EXECUTESYSTEMMEMORY;
        c.dpcLineCaps = c.dpcTriCaps = p;
        c.dwDeviceRenderBitDepth = DDBD_16;
        c.dwDeviceZBufferBitDepth = DDBD_16;
        c.dwMaxVertexCount = 65535;
        c.dwMinTextureWidth = c.dwMinTextureHeight = 1;
        c.dwMaxTextureWidth = c.dwMaxTextureHeight = 2048;
        c.dwMaxTextureRepeat = 2048;
        c.dwMaxTextureAspectRatio = 2048;
        c.dwMaxAnisotropy = 1;
        c.wMaxTextureBlendStages = 1;
        c.wMaxSimultaneousTextures = 1;
        c.dwFVFCaps = 1;
        c.dwTextureOpCaps = 0xFFFFFFFF;
    }
    memcpy(d, &c, size);
}

/* ------------------------------------------------------------- IDirect3D3 */

static HRESULT WINAPI d_QueryInterface(void* t, REFIID r, void** o) {
    if (IsEqualGUID(r, &IID_IDirect3D3) || IsEqualGUID(r, &IID_IUnknown)) { *o = t; g_d3d.refs++; return DD_OK; }
    return no_qi(t, r, o);
}

/* Two devices, in the order DirectX 6 lists them: RGB emulation, then the
 * HAL. d3ddll takes the second one it accepts (gbh_Init asks for device 2);
 * both are this rasterizer. */
static HRESULT WINAPI d_EnumDevices(void* t, LPD3DENUMDEVICESCALLBACK cb, void* ctx) {
    (void)t;
    D3DDEVICEDESC full, none;
    full.dwSize = none.dwSize = sizeof full;
    device_desc(&full, 1);
    device_desc(&none, 0);
    GUID rgb = IID_IDirect3DRGBDevice, hal = IID_IDirect3DHALDevice;
    HRESULT r = cb(&rgb, "Microsoft Direct3D RGB Software Emulation", "RGB Emulation", &none, &full, ctx);
    if (r != D3DENUMRET_CANCEL) r = cb(&hal, "GTA2 recomp software rasterizer", "Direct3D HAL", &full, &none, ctx);
    VLOG("[d3d] EnumDevices: callback -> %ld\n", r);
    return DD_OK;
}

static HRESULT WINAPI d_FindDevice(void* t, D3DFINDDEVICESEARCH* s, D3DFINDDEVICERESULT* r) {
    (void)t; (void)s;
    r->guid = IID_IDirect3DHALDevice;
    r->ddHwDesc.dwSize = r->ddSwDesc.dwSize = sizeof(D3DDEVICEDESC);
    device_desc(&r->ddHwDesc, 1);
    device_desc(&r->ddSwDesc, 0);
    return DD_OK;
}

static HRESULT WINAPI d_CreateDevice(void* t, REFCLSID cls, void* target, void** out, void* outer) {
    (void)t; (void)cls; (void)outer;
    Surf* s = dd_surf(target);
    if (!s) return DDERR_INVALIDPARAMS;
    Dev* d = (Dev*)calloc(1, sizeof *d);
    d->vt = dev_vt, d->refs = 1, d->target = s;
    DWORD* rs = d->rs;
    rs[D3DRENDERSTATE_TEXTUREPERSPECTIVE] = 1;
    rs[D3DRENDERSTATE_ZENABLE] = s->zbuf != NULL;
    rs[D3DRENDERSTATE_ZWRITEENABLE] = 1;
    rs[D3DRENDERSTATE_SHADEMODE] = D3DSHADE_GOURAUD;
    rs[D3DRENDERSTATE_SRCBLEND] = D3DBLEND_ONE;
    rs[D3DRENDERSTATE_DESTBLEND] = D3DBLEND_ZERO;
    rs[D3DRENDERSTATE_TEXTUREMAPBLEND] = D3DTBLEND_MODULATE;
    rs[D3DRENDERSTATE_CULLMODE] = D3DCULL_CCW;
    rs[D3DRENDERSTATE_ZFUNC] = D3DCMP_LESSEQUAL;
    rs[D3DRENDERSTATE_ALPHAFUNC] = D3DCMP_ALWAYS;
    rs[D3DRENDERSTATE_TEXTUREMAG] = D3DFILTER_NEAREST;
    rs[D3DRENDERSTATE_TEXTUREMIN] = D3DFILTER_NEAREST;
    rs[D3DRENDERSTATE_TEXTUREADDRESS] = D3DTADDRESS_WRAP;
    g_dev = d;
    *out = d;
    fprintf(stderr, "[d3d] CreateDevice on a %dx%d target%s\n", s->w, s->h, s->zbuf ? " with a z-buffer" : "");
    return DD_OK;
}

static HRESULT WINAPI d_CreateViewport(void* t, void** out, void* outer) {
    (void)t; (void)outer;
    VP* v = (VP*)calloc(1, sizeof *v);
    v->vt = vp_vt, v->refs = 1;
    *out = v;
    return DD_OK;
}
static HRESULT WINAPI d_CreateMaterial(void* t, void** out, void* outer) {
    (void)t; (void)outer;
    Mat* m = (Mat*)calloc(1, sizeof *m);
    m->vt = mat_vt, m->refs = 1;
    *out = m;
    return DD_OK;
}
static HRESULT WINAPI d_EnumZBufferFormats(void* t, REFCLSID c, LPD3DENUMPIXELFORMATSCALLBACK cb, void* ctx) {
    (void)t; (void)c;
    DDPIXELFORMAT pf;
    memset(&pf, 0, sizeof pf);
    pf.dwSize = sizeof pf;
    pf.dwFlags = DDPF_ZBUFFER;
    pf.dwZBufferBitDepth = 16;
    pf.dwZBitMask = 0xFFFF;
    cb(&pf, ctx);
    return DD_OK;
}
static HRESULT WINAPI d_EvictManagedTextures(void* t) { (void)t; return DD_OK; }
NI(d_CreateLight, void** l, void* o)
NI(d_CreateVertexBuffer, void* d, void** b, DWORD f, void* o)

static void* d3d_vt[12] = { d_QueryInterface, o_AddRef, o_Release, d_EnumDevices, d_CreateLight, d_CreateMaterial,
                            d_CreateViewport, d_FindDevice, d_CreateDevice, d_CreateVertexBuffer,
                            d_EnumZBufferFormats, d_EvictManagedTextures };

HRESULT d3d_create(void** out) {
    g_d3d.refs++;
    *out = &g_d3d;
    fprintf(stderr, "[d3d] IDirect3D3 -> our software Direct3D\n");
    return DD_OK;
}

/* ------------------------------------------------------------- material */
static HRESULT WINAPI m_SetMaterial(Mat* m, D3DMATERIAL* d) { m->m = *d; return DD_OK; }
static HRESULT WINAPI m_GetMaterial(Mat* m, D3DMATERIAL* d) { *d = m->m; return DD_OK; }
static HRESULT WINAPI m_GetHandle(Mat* m, void* dev, D3DMATERIALHANDLE* h) { (void)dev; *h = (D3DMATERIALHANDLE)(uintptr_t)m; return DD_OK; }
static void* mat_vt[6] = { no_qi, o_AddRef, o_Release, m_SetMaterial, m_GetMaterial, m_GetHandle };

/* ------------------------------------------------------------- viewport */

static uint32_t to_argb(const D3DCOLORVALUE* c) {
    float f[4] = { c->a, c->r, c->g, c->b };
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int k = (int)(f[i] * 255 + 0.5f);
        v = v << 8 | (uint32_t)(k < 0 ? 0 : k > 255 ? 255 : k);
    }
    return v;
}

static HRESULT WINAPI v_Initialize(VP* v, void* d) { (void)v; (void)d; return DD_OK; }
static HRESULT WINAPI v_GetViewport(VP* v, D3DVIEWPORT* o) {
    memset(o, 0, sizeof *o);
    o->dwSize = sizeof *o, o->dwX = v->vp.dwX, o->dwY = v->vp.dwY, o->dwWidth = v->vp.dwWidth, o->dwHeight = v->vp.dwHeight;
    o->dvMinZ = v->vp.dvMinZ, o->dvMaxZ = v->vp.dvMaxZ;
    return DD_OK;
}
static HRESULT WINAPI v_SetViewport(VP* v, D3DVIEWPORT* i) {
    v->vp.dwX = i->dwX, v->vp.dwY = i->dwY, v->vp.dwWidth = i->dwWidth, v->vp.dwHeight = i->dwHeight;
    v->vp.dvMinZ = i->dvMinZ, v->vp.dvMaxZ = i->dvMaxZ;
    return DD_OK;
}
static HRESULT WINAPI v_GetViewport2(VP* v, D3DVIEWPORT2* o) { *o = v->vp; return DD_OK; }
static HRESULT WINAPI v_SetViewport2(VP* v, D3DVIEWPORT2* i) { v->vp = *i; return DD_OK; }
static HRESULT WINAPI v_SetBackground(VP* v, D3DMATERIALHANDLE h) { v->bg = (Mat*)(uintptr_t)h; return DD_OK; }
static HRESULT WINAPI v_GetBackground(VP* v, D3DMATERIALHANDLE* h, BOOL* valid) {
    *h = (D3DMATERIALHANDLE)(uintptr_t)v->bg; *valid = v->bg != NULL; return DD_OK;
}
static int begin_gpu(Dev* d);
static void fill_key(Surf* t, RECT r);
static int g_cmp_frame;
static Surf g_shadow;
static HRESULT clear(VP* v, DWORD n, D3DRECT* rects, DWORD flags, uint32_t argb, float z) {
    Surf* rt = g_dev ? g_dev->target : NULL;
    if (!rt) return DD_OK;
    RECT whole = { (LONG)v->vp.dwX, (LONG)v->vp.dwY, (LONG)(v->vp.dwX + v->vp.dwWidth), (LONG)(v->vp.dwY + v->vp.dwHeight) };
    if (video_gpu && begin_gpu(g_dev)) {   /* the 3D target; a target clear makes the 2D there holes too */
        D3DRECT all = { whole.left, whole.top, whole.right, whole.bottom };
        if (!n || !rects) n = 1, rects = &all;
        for (DWORD i = 0; i < n; i++) {
            RECT r = { rects[i].x1, rects[i].y1, rects[i].x2, rects[i].y2 };
            gpu3d_clear(r.left, r.top, r.right, r.bottom, flags & D3DCLEAR_TARGET, argb & 0xFFFFFFu, flags & D3DCLEAR_ZBUFFER, z);
            if (flags & D3DCLEAR_TARGET) fill_key(rt, r);
            if (g_cmp_frame) raster_clear(&g_shadow, &r, flags & D3DCLEAR_TARGET, argb, flags & D3DCLEAR_ZBUFFER, z);
        }
        return DD_OK;
    }
    if (!n || !rects) { raster_clear(rt, &whole, flags & D3DCLEAR_TARGET, argb, flags & D3DCLEAR_ZBUFFER, z); return DD_OK; }
    for (DWORD i = 0; i < n; i++) {
        RECT r = { rects[i].x1, rects[i].y1, rects[i].x2, rects[i].y2 };
        raster_clear(rt, &r, flags & D3DCLEAR_TARGET, argb, flags & D3DCLEAR_ZBUFFER, z);
    }
    return DD_OK;
}
static HRESULT WINAPI v_Clear(VP* v, DWORD n, D3DRECT* r, DWORD flags) {
    return clear(v, n, r, flags, v->bg ? to_argb(&v->bg->m.diffuse) : 0, 1.0f);
}
static HRESULT WINAPI v_Clear2(VP* v, DWORD n, D3DRECT* r, DWORD flags, D3DCOLOR c, D3DVALUE z, DWORD stencil) {
    (void)stencil;
    return clear(v, n, r, flags, c, z);
}
static HRESULT WINAPI v_AddLight(VP* v, void* l) { (void)v; (void)l; return DD_OK; }
NI(v_TransformVertices, DWORD n, void* d, DWORD f, DWORD* o)
NI(v_LightElements, DWORD n, void* d)
NI(v_SetBackgroundDepth, void* s)
NI(v_GetBackgroundDepth, void** s, BOOL* b)
NI(v_NextLight, void* a, void** b, DWORD f)
NI(v_GetBackgroundDepth2, void** s, BOOL* b)
static void* vp_vt[21] = { no_qi, o_AddRef, o_Release, v_Initialize, v_GetViewport, v_SetViewport,
                           v_TransformVertices, v_LightElements, v_SetBackground, v_GetBackground,
                           v_SetBackgroundDepth, v_GetBackgroundDepth, v_Clear, v_AddLight, v_AddLight,
                           v_NextLight, v_GetViewport2, v_SetViewport2, v_SetBackgroundDepth,
                           v_GetBackgroundDepth2, v_Clear2 };

/* ------------------------------------------------------------- device */

static HRESULT WINAPI e_GetCaps(Dev* d, D3DDEVICEDESC* hal, D3DDEVICEDESC* hel) {
    (void)d;
    if (hal) device_desc(hal, 1);
    if (hel) device_desc(hel, 0);
    return DD_OK;
}
static HRESULT WINAPI e_AddViewport(Dev* d, VP* v) { if (!d->vp) d->vp = v; return DD_OK; }
static HRESULT WINAPI e_DeleteViewport(Dev* d, VP* v) { if (d->vp == v) d->vp = NULL; return DD_OK; }
static HRESULT WINAPI e_SetCurrentViewport(Dev* d, VP* v) { d->vp = v; return DD_OK; }
static HRESULT WINAPI e_GetCurrentViewport(Dev* d, VP** v) { *v = d->vp; if (d->vp) d->vp->refs++; return d->vp ? DD_OK : D3DERR_NOCURRENTVIEWPORT; }

static HRESULT WINAPI e_EnumTextureFormats(Dev* d, LPD3DENUMPIXELFORMATSCALLBACK cb, void* ctx) {
    (void)d;
    static const DWORD f[][5] = {   /* bits, R, G, B, A */
        { 16, 0xF800, 0x07E0, 0x001F, 0 },
        { 16, 0x7C00, 0x03E0, 0x001F, 0x8000 },
        { 16, 0x0F00, 0x00F0, 0x000F, 0xF000 },
    };
    for (int i = 0; i < 3; i++) {
        DDPIXELFORMAT pf;
        memset(&pf, 0, sizeof pf);
        pf.dwSize = sizeof pf;
        pf.dwFlags = DDPF_RGB | (f[i][4] ? DDPF_ALPHAPIXELS : 0);
        pf.dwRGBBitCount = f[i][0];
        pf.dwRBitMask = f[i][1], pf.dwGBitMask = f[i][2], pf.dwBBitMask = f[i][3], pf.dwRGBAlphaBitMask = f[i][4];
        if (cb(&pf, ctx) == D3DENUMRET_CANCEL) break;
    }
    return DD_OK;
}
void (*d3d_scene_hook)(void);
static HRESULT WINAPI e_BeginScene(Dev* d) { (void)d; if (d3d_scene_hook) d3d_scene_hook(); return DD_OK; }
static HRESULT WINAPI e_EndScene(Dev* d) { (void)d; return DD_OK; }
static HRESULT WINAPI e_GetDirect3D(Dev* d, void** o) { (void)d; *o = &g_d3d; g_d3d.refs++; return DD_OK; }
static HRESULT WINAPI e_SetRenderTarget(Dev* d, void* s, DWORD f) { (void)f; Surf* t = dd_surf(s); if (t) d->target = t; return DD_OK; }
static HRESULT WINAPI e_GetRenderTarget(Dev* d, void** s) { *s = d->target; d->target->refs++; return DD_OK; }
static HRESULT WINAPI e_GetRenderState(Dev* d, DWORD s, DWORD* v) { *v = s < 256 ? d->rs[s] : 0; return DD_OK; }
static HRESULT WINAPI e_SetRenderState(Dev* d, DWORD s, DWORD v) {
    if (s < 256) d->rs[s] = v;
    VLOG("[d3d] SetRenderState(%lu, %lu)\n", s, v);
    return DD_OK;
}
static HRESULT WINAPI e_LightState(Dev* d, DWORD s, DWORD v) { (void)d; (void)s; (void)v; return DD_OK; }
static HRESULT WINAPI e_Transform(Dev* d, DWORD s, void* m) { (void)d; (void)s; (void)m; return DD_OK; }
static HRESULT WINAPI e_GetTexture(Dev* d, DWORD stage, void** t) {
    *t = stage == 0 && d->tex ? &d->tex->vtex : NULL;
    return DD_OK;
}
static HRESULT WINAPI e_SetTexture(Dev* d, DWORD stage, void* t) {
    if (stage == 0) d->tex = t ? dd_surf(t) : NULL;
    return DD_OK;
}
static HRESULT WINAPI e_GetTextureStageState(Dev* d, DWORD st, DWORD ty, DWORD* v) { *v = st < 8 && ty < 32 ? d->tss[st][ty] : 0; return DD_OK; }
static HRESULT WINAPI e_SetTextureStageState(Dev* d, DWORD st, DWORD ty, DWORD v) {
    if (st < 8 && ty < 32) d->tss[st][ty] = v;
    if (st == 0) {   /* the stage-0 states the legacy render states also name */
        if (ty == D3DTSS_ADDRESS) d->rs[D3DRENDERSTATE_TEXTUREADDRESS] = v;
        if (ty == D3DTSS_MAGFILTER) d->rs[D3DRENDERSTATE_TEXTUREMAG] = v == D3DTFG_LINEAR ? D3DFILTER_LINEAR : D3DFILTER_NEAREST;
        if (ty == D3DTSS_MINFILTER) d->rs[D3DRENDERSTATE_TEXTUREMIN] = v == D3DTFN_LINEAR ? D3DFILTER_LINEAR : D3DFILTER_NEAREST;
        if (ty == D3DTSS_COLOROP || ty == D3DTSS_ALPHAOP) UNIMPL("SetTextureStageState COLOROP/ALPHAOP");
    }
    return DD_OK;
}
static HRESULT WINAPI e_ValidateDevice(Dev* d, DWORD* passes) { (void)d; *passes = 1; return DD_OK; }
static HRESULT WINAPI e_ClipStatus(Dev* d, void* c) { (void)d; (void)c; return DD_OK; }

static void state(Dev* d, rstate* s) {
    const DWORD* rs = d->rs;
    memset(s, 0, sizeof *s);
    s->tex = d->tex;
    DWORD mag = rs[D3DRENDERSTATE_TEXTUREMAG];
    s->bilinear = mag == D3DFILTER_LINEAR || mag >= D3DFILTER_MIPLINEAR;
    s->clamp = rs[D3DRENDERSTATE_TEXTUREADDRESS] == D3DTADDRESS_CLAMP;
    s->colorkey = rs[D3DRENDERSTATE_COLORKEYENABLE] && d->tex && d->tex->has_ck;
    s->texop = (int)rs[D3DRENDERSTATE_TEXTUREMAPBLEND];
    s->blend = rs[D3DRENDERSTATE_ALPHABLENDENABLE] != 0;
    s->src = (int)rs[D3DRENDERSTATE_SRCBLEND], s->dst = (int)rs[D3DRENDERSTATE_DESTBLEND];
    s->atest = rs[D3DRENDERSTATE_ALPHATESTENABLE] != 0;
    s->afunc = (int)rs[D3DRENDERSTATE_ALPHAFUNC], s->aref = (int)rs[D3DRENDERSTATE_ALPHAREF];
    s->ztest = rs[D3DRENDERSTATE_ZENABLE] != 0;
    s->zwrite = s->ztest && rs[D3DRENDERSTATE_ZWRITEENABLE];
    s->zfunc = (int)rs[D3DRENDERSTATE_ZFUNC];
    s->specular = rs[D3DRENDERSTATE_SPECULARENABLE] != 0;
    s->flat = rs[D3DRENDERSTATE_SHADEMODE] == D3DSHADE_FLAT;
    s->cull = (int)rs[D3DRENDERSTATE_CULLMODE];
    s->fog = rs[D3DRENDERSTATE_FOGENABLE] != 0;
    s->fogcolor = rs[D3DRENDERSTATE_FOGCOLOR];
    if (d->vp) raster_scissor((int)d->vp->vp.dwX, (int)d->vp->vp.dwY, (int)(d->vp->vp.dwX + d->vp->vp.dwWidth),
                              (int)(d->vp->vp.dwY + d->vp->vp.dwHeight));
    else raster_scissor(0, 0, d->target->w, d->target->h);
}

/* FVF vertices -> rvert. Only pre-transformed ones: GTA2 transforms itself. */
static int decode(DWORD fvf, const uint8_t* src, DWORD n, rvert* out) {
    if (fvf == D3DVT_TLVERTEX) fvf = D3DFVF_TLVERTEX;   /* a DirectX 5 vertex type passed as an FVF */
    if ((fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW) { UNIMPL("untransformed vertices"); return 0; }
    int stride = 16, diff = -1, spec = -1, tex = -1;
    if (fvf & D3DFVF_DIFFUSE) diff = stride, stride += 4;
    if (fvf & D3DFVF_SPECULAR) spec = stride, stride += 4;
    int ntex = (int)((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT);
    if (ntex) tex = stride, stride += 8 * ntex;
    for (DWORD i = 0; i < n; i++, src += stride) {
        const float* p = (const float*)src;
        out[i].x = p[0], out[i].y = p[1], out[i].z = p[2], out[i].rhw = p[3];
        out[i].diffuse = diff >= 0 ? *(const uint32_t*)(src + diff) : 0xFFFFFFFFu;
        out[i].specular = spec >= 0 ? *(const uint32_t*)(src + spec) : 0;
        out[i].u = tex >= 0 ? *(const float*)(src + tex) : 0, out[i].v = tex >= 0 ? *(const float*)(src + tex + 4) : 0;
    }
    return 1;
}

/* ------------------------------------------------------------- the GPU */

int video_gpu = 1;
long d3d_draws, d3d_tris;
static int g_began;
static volatile LONG g_cmp_due;
int d3d_frame_3d(void) { return g_began; }
void d3d_frame_done(void) { g_began = 0, g_cmp_frame = 0; }
void d3d_compare(void) { InterlockedExchange(&g_cmp_due, 1); }
const Surf* d3d_compare_shadow(void) { return g_cmp_frame ? &g_shadow : NULL; }

static RECT view_rect(Dev* d) {
    RECT r = { 0, 0, d->target->w, d->target->h };
    if (d->vp && d->vp->vp.dwWidth && d->vp->vp.dwHeight)
        SetRect(&r, (int)d->vp->vp.dwX, (int)d->vp->vp.dwY, (int)(d->vp->vp.dwX + d->vp->vp.dwWidth),
                (int)(d->vp->vp.dwY + d->vp->vp.dwHeight));
    return r;
}

static void fill_key(Surf* t, RECT r) {
    if (r.left < 0) r.left = 0;
    if (r.top < 0) r.top = 0;
    if (r.right > t->w) r.right = t->w;
    if (r.bottom > t->h) r.bottom = t->h;
    for (int y = r.top; y < r.bottom; y++) {
        uint16_t* p = (uint16_t*)(t->bits + (size_t)y * t->pitch);
        for (int x = r.left; x < r.right; x++) p[x] = KEY16;
    }
    t->version++;
}

/* A frame's first 3D: what the game drew so far is the under layer, and the
 * view becomes the key, so whatever 2D the game draws after it (blits, text)
 * is the over layer at the present. On a compare frame the software
 * rasterizer draws the same 3D into a shadow of the back buffer. */
static int begin_gpu(Dev* d) {
    Surf* t = d->target;
    if (!t || t->bpp != 16 || !video_gpu_open()) return 0;
    if (g_began) return 1;
    g_began = 1;
    gpu3d_view(t->w, t->h, 1);
    gpu3d_image under = { t->bits, t->w, t->h, t->pitch, 16, 0xF800, 0x07E0, 0x001F, 0, NULL, 0, 0, 0 };
    gpu3d_begin(&under, KEY16);
    g_cmp_frame = g_cmp_due && InterlockedExchange(&g_cmp_due, 0);
    if (g_cmp_frame) {
        if (g_shadow.w != t->w || g_shadow.h != t->h) {
            free(g_shadow.bits);
            g_shadow = *t;
            g_shadow.bits = (uint8_t*)malloc((size_t)t->pitch * t->h);
            g_shadow.tcache = g_shadow.gtex = NULL;
        }
        g_shadow.zbuf = t->zbuf;   /* the software z-buffer: nothing else writes it on the GPU path */
        memcpy(g_shadow.bits, t->bits, (size_t)t->pitch * t->h);
    }
    fill_key(t, view_rect(d));
    return 1;
}

static void gpu_state(Dev* d, gpu3d_state* s) {
    const DWORD* rs = d->rs;
    Surf* x = d->tex;
    memset(s, 0, sizeof *s);
    if (x && x->bits && (x->bpp == 16 || x->bpp == 32)) {
        const DDPIXELFORMAT* pf = &x->pf;
        gpu3d_image img = { x->bits, x->w, x->h, x->pitch, x->bpp, pf->dwRBitMask, pf->dwGBitMask, pf->dwBBitMask,
                            (pf->dwFlags & DDPF_ALPHAPIXELS) ? pf->dwRGBAlphaBitMask : 0, NULL, x->has_ck,
                            x->ck.dwColorSpaceLowValue, x->ck.dwColorSpaceHighValue };
        gpu3d_texture((gpu3d_tex**)&x->gtex, x->version, &img);
        s->tex = (gpu3d_tex*)x->gtex;
    }
    DWORD mag = rs[D3DRENDERSTATE_TEXTUREMAG], addr = rs[D3DRENDERSTATE_TEXTUREADDRESS];
    s->linear = mag == D3DFILTER_LINEAR || mag >= D3DFILTER_MIPLINEAR;
    s->clamp = addr == D3DTADDRESS_CLAMP ? 1 : addr == D3DTADDRESS_MIRROR ? 2 : 0;
    s->perspective = rs[D3DRENDERSTATE_TEXTUREPERSPECTIVE] != 0;
    s->colorkey = rs[D3DRENDERSTATE_COLORKEYENABLE] && x && x->has_ck;
    s->texop = (int)rs[D3DRENDERSTATE_TEXTUREMAPBLEND];
    s->blend = rs[D3DRENDERSTATE_ALPHABLENDENABLE] != 0;
    s->src = (int)rs[D3DRENDERSTATE_SRCBLEND], s->dst = (int)rs[D3DRENDERSTATE_DESTBLEND];
    s->atest = rs[D3DRENDERSTATE_ALPHATESTENABLE] != 0;
    s->afunc = (int)rs[D3DRENDERSTATE_ALPHAFUNC], s->aref = (int)rs[D3DRENDERSTATE_ALPHAREF];
    s->ztest = rs[D3DRENDERSTATE_ZENABLE] != 0;
    s->zwrite = s->ztest && rs[D3DRENDERSTATE_ZWRITEENABLE];
    s->zfunc = (int)rs[D3DRENDERSTATE_ZFUNC];
    s->specular = rs[D3DRENDERSTATE_SPECULARENABLE] != 0;
    s->fog = rs[D3DRENDERSTATE_FOGENABLE] != 0;
    s->fogcolor = rs[D3DRENDERSTATE_FOGCOLOR] & 0xFFFFFFu;
    s->flat = rs[D3DRENDERSTATE_SHADEMODE] == D3DSHADE_FLAT;
    s->cull = (int)rs[D3DRENDERSTATE_CULLMODE];
}

/* Strips and fans as lists, in raster.c's vertex order (so flat shading takes
 * the same vertex's colour). rvert has gpu3d_vertex's layout. 0: not drawn
 * here (no GPU yet), so the software rasterizer draws it. */
static int gpu_draw(Dev* d, DWORD prim, const rvert* v, DWORD nv, const WORD* idx, DWORD n) {
    static uint16_t* ib;
    static DWORD cap;
    if (prim != D3DPT_TRIANGLELIST && prim != D3DPT_TRIANGLESTRIP && prim != D3DPT_TRIANGLEFAN) {
        UNIMPL("lines and points on the GPU");
        return 1;
    }
    DWORD nt = prim == D3DPT_TRIANGLELIST ? n / 3 : n >= 3 ? n - 2 : 0;
    if (!nt) return 1;
    if (!begin_gpu(d)) return 0;
    if (nt * 3 > cap) { cap = nt * 3 + 768; ib = (uint16_t*)realloc(ib, cap * 2); }
#define I(k) (uint16_t)(idx ? idx[k] : (k))
    for (DWORD t = 0, o = 0; t < nt; t++, o += 3) {
        if (prim == D3DPT_TRIANGLELIST) ib[o] = I(3 * t), ib[o + 1] = I(3 * t + 1), ib[o + 2] = I(3 * t + 2);
        else if (prim == D3DPT_TRIANGLEFAN) ib[o] = I(0), ib[o + 1] = I(t + 1), ib[o + 2] = I(t + 2);
        else if (t & 1) ib[o] = I(t + 1), ib[o + 1] = I(t), ib[o + 2] = I(t + 2);
        else ib[o] = I(t), ib[o + 1] = I(t + 1), ib[o + 2] = I(t + 2);
    }
#undef I
    gpu3d_state st;
    gpu_state(d, &st);
    gpu3d_triangles((const gpu3d_vertex*)v, (int)nv, ib, (int)(nt * 3), &st);
    d->draws++, d->tris += (long)nt, d3d_draws++, d3d_tris += (long)nt;
    if (g_cmp_frame) {
        rstate rs;
        state(d, &rs);
        for (DWORD k = 0; k < nt * 3; k += 3) raster_triangle(&g_shadow, &v[ib[k]], &v[ib[k + 1]], &v[ib[k + 2]], &rs);
    }
    return 1;
}

static void draw(Dev* d, DWORD prim, const rvert* v, DWORD nv, const WORD* idx, DWORD n) {
    if (video_gpu && gpu_draw(d, prim, v, nv, idx, n)) return;
    rstate st;
    state(d, &st);
    d->draws++, d3d_draws++;
#define V(i) (&v[idx ? idx[i] : (i)])
    switch (prim) {
    case D3DPT_TRIANGLELIST:
        for (DWORD i = 0; i + 2 < n; i += 3) raster_triangle(d->target, V(i), V(i + 1), V(i + 2), &st), d->tris++;
        break;
    case D3DPT_TRIANGLESTRIP:
        for (DWORD i = 0; i + 2 < n; i++)
            if (i & 1) raster_triangle(d->target, V(i + 1), V(i), V(i + 2), &st), d->tris++;
            else raster_triangle(d->target, V(i), V(i + 1), V(i + 2), &st), d->tris++;
        break;
    case D3DPT_TRIANGLEFAN:
        for (DWORD i = 1; i + 1 < n; i++) raster_triangle(d->target, V(0), V(i), V(i + 1), &st), d->tris++;
        break;
    case D3DPT_LINELIST:
        for (DWORD i = 0; i + 1 < n; i += 2) raster_line(d->target, V(i), V(i + 1), &st);
        break;
    case D3DPT_LINESTRIP:
        for (DWORD i = 0; i + 1 < n; i++) raster_line(d->target, V(i), V(i + 1), &st);
        break;
    case D3DPT_POINTLIST:
        for (DWORD i = 0; i < n; i++) raster_line(d->target, V(i), V(i), &st);
        break;
    }
#undef V
}

static rvert* scratch(DWORD n) {
    static rvert* buf;
    static DWORD cap;
    if (n > cap) { cap = n + 256; buf = (rvert*)realloc(buf, cap * sizeof *buf); }
    return buf;
}

static HRESULT WINAPI e_DrawPrimitive(Dev* d, D3DPRIMITIVETYPE prim, DWORD fvf, void* verts, DWORD n, DWORD flags) {
    (void)flags;
    rvert* v = scratch(n);
    if (!decode(fvf, (const uint8_t*)verts, n, v)) return DDERR_INVALIDPARAMS;
    draw(d, prim, v, n, NULL, n);
    return DD_OK;
}
static HRESULT WINAPI e_DrawIndexedPrimitive(Dev* d, D3DPRIMITIVETYPE prim, DWORD fvf, void* verts, DWORD nv,
                                             WORD* idx, DWORD ni, DWORD flags) {
    (void)flags;
    rvert* v = scratch(nv);
    if (!decode(fvf, (const uint8_t*)verts, nv, v)) return DDERR_INVALIDPARAMS;
    draw(d, prim, v, nv, idx, ni);
    return DD_OK;
}

static HRESULT WINAPI e_QueryInterface(void* t, REFIID r, void** o) {
    if (IsEqualGUID(r, &IID_IDirect3DDevice3) || IsEqualGUID(r, &IID_IUnknown)) { *o = t; ((Obj*)t)->refs++; return DD_OK; }
    return no_qi(t, r, o);
}

NI(e_GetStats, void* s)
NI(e_NextViewport, void* a, void** b, DWORD f)
NI(e_Begin, DWORD a, DWORD b, DWORD c)
NI(e_BeginIndexed, DWORD a, DWORD b, void* c, DWORD d, DWORD e)
NI(e_Vertex, void* v)
NI(e_Index, DWORD i)
NI(e_End, DWORD f)
NI(e_DrawPrimitiveStrided, DWORD a, DWORD b, void* c, DWORD d, DWORD e)
NI(e_DrawIndexedPrimitiveStrided, DWORD a, DWORD b, void* c, DWORD d, void* e, DWORD f, DWORD g)
NI(e_DrawPrimitiveVB, DWORD a, void* b, DWORD c, DWORD d, DWORD e)
NI(e_DrawIndexedPrimitiveVB, DWORD a, void* b, void* c, DWORD d, DWORD e)
NI(e_ComputeSphereVisibility, void* a, void* b, DWORD c, DWORD d, DWORD* e)

static void* dev_vt[42] = {
    e_QueryInterface, o_AddRef, o_Release, e_GetCaps, e_GetStats, e_AddViewport, e_DeleteViewport, e_NextViewport,
    e_EnumTextureFormats, e_BeginScene, e_EndScene, e_GetDirect3D, e_SetCurrentViewport, e_GetCurrentViewport,
    e_SetRenderTarget, e_GetRenderTarget, e_Begin, e_BeginIndexed, e_Vertex, e_Index, e_End, e_GetRenderState,
    e_SetRenderState, e_LightState /* Get */, e_LightState, e_Transform, e_Transform, e_Transform,
    e_DrawPrimitive, e_DrawIndexedPrimitive, e_ClipStatus, e_ClipStatus, e_DrawPrimitiveStrided,
    e_DrawIndexedPrimitiveStrided, e_DrawPrimitiveVB, e_DrawIndexedPrimitiveVB, e_ComputeSphereVisibility,
    e_GetTexture, e_SetTexture, e_GetTextureStageState, e_SetTextureStageState, e_ValidateDevice,
};

/* ------------------------------------------------------------- texture */
#define TSURF(t) ((Surf*)((void**)(t) - 1))
static HRESULT WINAPI t_QueryInterface(void* t, REFIID r, void** o) {
    return ((HRESULT (WINAPI*)(Surf*, REFIID, void**))(*(void***)TSURF(t))[0])(TSURF(t), r, o);
}
static ULONG WINAPI t_AddRef(void* t) { return ++TSURF(t)->refs; }
static ULONG WINAPI t_Release(void* t) { Surf* s = TSURF(t); return s->refs > 0 ? --s->refs : 0; }
static HRESULT WINAPI t_GetHandle(void* t, void* dev, D3DTEXTUREHANDLE* h) { (void)dev; *h = (D3DTEXTUREHANDLE)(uintptr_t)TSURF(t); return DD_OK; }
static HRESULT WINAPI t_PaletteChanged(void* t, DWORD a, DWORD b) { (void)a; (void)b; TSURF(t)->version++; return DD_OK; }
static HRESULT WINAPI t_Load(void* t, void* src) {
    Surf* d = TSURF(t), * s = dd_surf(src);
    if (!s || s->w != d->w || s->h != d->h || s->bpp != d->bpp) { UNIMPL("Texture2::Load between different surfaces"); return DDERR_INVALIDPARAMS; }
    for (int y = 0; y < d->h; y++) memcpy(d->bits + y * d->pitch, s->bits + y * s->pitch, (size_t)d->w * d->bpp / 8);
    if (s->has_ck) d->ck = s->ck, d->has_ck = 1;
    d->version++;
    return DD_OK;
}
void* d3d_texture2_vt[6] = { t_QueryInterface, t_AddRef, t_Release, t_GetHandle, t_PaletteChanged, t_Load };
