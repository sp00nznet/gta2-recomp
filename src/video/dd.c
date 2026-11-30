/*
 * DirectDraw for GTA2's Dmavideo.dll and d3ddll.dll: IDirectDraw (v1, what
 * DirectDrawCreate returns) and IDirectDraw4 (what both DLLs QueryInterface
 * for), and IDirectDrawSurface4.
 *
 * Nothing reaches the display: SetDisplayMode and exclusive mode are only
 * remembered, every surface is host memory in the mode's format (RGB565 at
 * 16 bits), and a Flip, or a Blt into the primary, hands the front buffer to
 * present.c. The vtables are arrays in the SDK's method order; every method
 * has its SDK arity (stdcall: the callee pops), and one nothing has needed
 * yet logs itself once and fails.
 */
#include "video.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int video_log;

#define UNIMPL(what) do { static int once; if (!once++) fprintf(stderr, "[dd] unimplemented: %s\n", what); } while (0)
#define NI(name, ...) static HRESULT WINAPI name(void* t, __VA_ARGS__) { (void)t; UNIMPL(#name); return DDERR_UNSUPPORTED; }
#define NI0(name) static HRESULT WINAPI name(void* t) { (void)t; UNIMPL(#name); return DDERR_UNSUPPORTED; }

static void* surf4_vt[45];
static void* dd1_vt[23];
static void* dd4_vt[28];
static void* pal_vt[7];
static void* clip_vt[9];

static struct { void* vt1; void* vt4; LONG refs; HWND hwnd; DWORD coop; int w, h, bpp; Surf* primary; } g_dd;

HWND dd_window(void) { return g_dd.hwnd; }
void dd_mode(int* w, int* h, int* bpp) { *w = g_dd.w; *h = g_dd.h; *bpp = g_dd.bpp; }

Surf* dd_surf(void* p) {
    if (!p) return NULL;
    if (*(void**)p == (void*)surf4_vt) return (Surf*)p;
    if (*(void**)p == (void*)d3d_texture2_vt) return (Surf*)((void**)p - 1);
    fprintf(stderr, "[dd] a surface that is not ours: %p\n", p);
    return NULL;
}

static void pf_rgb(DDPIXELFORMAT* pf, int bpp) {
    memset(pf, 0, sizeof *pf);
    pf->dwSize = sizeof *pf;
    pf->dwFlags = DDPF_RGB;
    pf->dwRGBBitCount = bpp;
    if (bpp == 16) pf->dwRBitMask = 0xF800, pf->dwGBitMask = 0x07E0, pf->dwBBitMask = 0x001F;
    else if (bpp == 32 || bpp == 24) pf->dwRBitMask = 0xFF0000, pf->dwGBitMask = 0xFF00, pf->dwBBitMask = 0xFF;
    else if (bpp == 8) pf->dwFlags |= DDPF_PALETTEINDEXED8;
}

static Surf* surf_new(int w, int h, const DDPIXELFORMAT* pf, DWORD caps) {
    Surf* s = (Surf*)calloc(1, sizeof *s);
    s->vt4 = surf4_vt;
    s->vtex = d3d_texture2_vt;
    s->refs = 1;
    s->caps = caps;
    s->w = w, s->h = h;
    if (caps & DDSCAPS_ZBUFFER) {
        memset(&s->pf, 0, sizeof s->pf);
        s->pf.dwSize = sizeof s->pf;
        s->pf.dwFlags = DDPF_ZBUFFER;
        s->pf.dwZBufferBitDepth = 16;
        s->pf.dwZBitMask = 0xFFFF;
        s->bpp = 16;
        s->depth = (float*)calloc((size_t)w * h, sizeof(float));
    } else if (pf) s->pf = *pf, s->bpp = pf->dwRGBBitCount ? (int)pf->dwRGBBitCount : 16;
    else pf_rgb(&s->pf, g_dd.bpp), s->bpp = g_dd.bpp;
    s->pitch = ((w * s->bpp / 8) + 3) & ~3;
    s->bits = (uint8_t*)calloc((size_t)s->pitch * h + 16, 1);
    VLOG("[dd] surface %p %dx%d %dbpp caps %08lX\n", (void*)s, w, h, s->bpp, caps);
    return s;
}

static void desc_fill(Surf* s, DDSURFACEDESC2* d) {
    DWORD size = d->dwSize == sizeof(DDSURFACEDESC) ? sizeof(DDSURFACEDESC) : sizeof(DDSURFACEDESC2);
    memset(d, 0, size);
    d->dwSize = size;
    d->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
    d->dwWidth = s->w;
    d->dwHeight = s->h;
    d->lPitch = s->pitch;
    d->ddpfPixelFormat = s->pf;
    d->ddsCaps.dwCaps = s->caps;
    if (s->back) d->dwFlags |= DDSD_BACKBUFFERCOUNT, d->dwBackBufferCount = 1;
    if (s->has_ck) d->dwFlags |= DDSD_CKSRCBLT, d->ddckCKSrcBlt = s->ck;
}

/* ---------------------------------------------------------------- IUnknown */

/* IDirectDrawGammaControl: kept, not applied. ponytail: apply the ramp in
 * present.c if the brightness setting should show. */
static DDGAMMARAMP g_gamma;
static HRESULT WINAPI g_QI(void* t, REFIID r, void** o) { (void)t; (void)r; *o = NULL; return E_NOINTERFACE; }
static ULONG WINAPI g_Ref(void* t) { (void)t; return 1; }
static HRESULT WINAPI g_Get(void* t, DWORD f, DDGAMMARAMP* r) { (void)t; (void)f; *r = g_gamma; return DD_OK; }
static HRESULT WINAPI g_Set(void* t, DWORD f, DDGAMMARAMP* r) {
    (void)t; (void)f;
    if (!r) return DD_OK;
    g_gamma = *r;
    static int n;
    if (n++ < 4) fprintf(stderr, "[dd] gamma ramp: red 0 %u, 64 %u, 128 %u, 192 %u, 255 %u\n", r->red[0], r->red[64],
                         r->red[128], r->red[192], r->red[255]);
    return DD_OK;
}
static void* gamma_vt[5] = { g_QI, g_Ref, g_Ref, g_Get, g_Set };
static void* g_gamma_obj = gamma_vt;

static HRESULT WINAPI s_QueryInterface(Surf* s, REFIID r, void** o) {
    if (IsEqualGUID(r, &IID_IDirectDrawGammaControl)) { *o = &g_gamma_obj; return DD_OK; }
    if (IsEqualGUID(r, &IID_IDirect3DTexture2)) { *o = &s->vtex; s->refs++; return DD_OK; }
    if (IsEqualGUID(r, &IID_IDirectDrawSurface4) || IsEqualGUID(r, &IID_IDirectDrawSurface3) ||
        IsEqualGUID(r, &IID_IDirectDrawSurface2) || IsEqualGUID(r, &IID_IDirectDrawSurface) ||
        IsEqualGUID(r, &IID_IUnknown)) { *o = s; s->refs++; return DD_OK; }
    fprintf(stderr, "[dd] surface QueryInterface {%08lX-%04X-%04X} refused\n", r->Data1, r->Data2, r->Data3);
    *o = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI s_AddRef(Surf* s) { return ++s->refs; }
/* ponytail: surfaces are never freed. GTA2 makes its few at mode set and its
 * textures once per level; free them when a long session shows it matters. */
static ULONG WINAPI s_Release(Surf* s) { return s->refs > 0 ? --s->refs : 0; }

/* -------------------------------------------------------------------- blits */

static RECT full(Surf* s) { RECT r = { 0, 0, s->w, s->h }; return r; }

/* A windowed primary is blitted to in screen coordinates. */
static void to_client(Surf* d, RECT* r) {
    if (!(d->caps & DDSCAPS_PRIMARYSURFACE) || !g_dd.hwnd || (g_dd.coop & DDSCL_FULLSCREEN)) return;
    POINT o = { 0, 0 };
    ClientToScreen(g_dd.hwnd, &o);
    OffsetRect(r, -o.x, -o.y);
}

static int clip_rect(RECT* r, int w, int h) {
    if (r->left < 0) r->left = 0;
    if (r->top < 0) r->top = 0;
    if (r->right > w) r->right = w;
    if (r->bottom > h) r->bottom = h;
    return r->right > r->left && r->bottom > r->top;
}

static void fill(Surf* d, RECT r, DWORD c) {
    if (!clip_rect(&r, d->w, d->h)) return;
    int bp = d->bpp / 8;
    for (int y = r.top; y < r.bottom; y++) {
        uint8_t* p = d->bits + y * d->pitch + r.left * bp;
        for (int x = r.left; x < r.right; x++, p += bp)
            if (bp == 2) *(uint16_t*)p = (uint16_t)c;
            else if (bp == 4) *(uint32_t*)p = c;
            else memcpy(p, &c, bp);
    }
    d->version++;
}

static void depth_fill(Surf* z, RECT r, float v) {
    if (!z->depth || !clip_rect(&r, z->w, z->h)) return;
    for (int y = r.top; y < r.bottom; y++)
        for (int x = r.left; x < r.right; x++) z->depth[y * z->w + x] = v;
}

/* Copy src rectangle sr to dst rectangle dr, nearest-neighbour when the sizes
 * differ, skipping source pixels in [klo, khi] when keyed. */
static void blit(Surf* d, RECT dr, Surf* s, RECT sr, int keyed, DWORD klo, DWORD khi) {
    int dw = dr.right - dr.left, dh = dr.bottom - dr.top, sw = sr.right - sr.left, sh = sr.bottom - sr.top;
    int bp = d->bpp / 8;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0 || s->bpp != d->bpp) {
        if (s->bpp != d->bpp) UNIMPL("Blt between formats");
        return;
    }
    for (int y = 0; y < dh; y++) {
        int dy = dr.top + y, sy = sr.top + y * sh / dh;
        if (dy < 0 || dy >= d->h || sy < 0 || sy >= s->h) continue;
        uint8_t* drow = d->bits + dy * d->pitch;
        const uint8_t* srow = s->bits + sy * s->pitch;
        if (!keyed && dw == sw && dr.left >= 0 && dr.right <= d->w && sr.left >= 0 && sr.right <= s->w) {
            memmove(drow + dr.left * bp, srow + sr.left * bp, (size_t)dw * bp);
            continue;
        }
        for (int x = 0; x < dw; x++) {
            int dx = dr.left + x, sx = sr.left + x * sw / dw;
            if (dx < 0 || dx >= d->w || sx < 0 || sx >= s->w) continue;
            DWORD v = 0;
            memcpy(&v, srow + sx * bp, bp);
            if (keyed && v >= klo && v <= khi) continue;
            memcpy(drow + dx * bp, &v, bp);
        }
    }
    d->version++;
}

static void after_write(Surf* d) {
    if ((d->caps & DDSCAPS_PRIMARYSURFACE) && !d->back) video_present(d);
}

static HRESULT WINAPI s_Blt(Surf* d, RECT* dr, void* src, RECT* sr, DWORD flags, DDBLTFX* fx) {
    RECT r = dr ? *dr : full(d);
    if (dr) to_client(d, &r);
    if (flags & DDBLT_COLORFILL) { fill(d, r, fx->dwFillColor); after_write(d); return DD_OK; }
    if (flags & DDBLT_DEPTHFILL) { depth_fill(d, r, fx->dwFillDepth >= 0xFFFF ? 1.0f : fx->dwFillDepth / 65535.0f); return DD_OK; }
    Surf* s = dd_surf(src);
    if (!s) { UNIMPL("Blt without a source"); return DD_OK; }
    RECT q = sr ? *sr : full(s);
    if (flags & DDBLT_KEYSRCOVERRIDE) blit(d, r, s, q, 1, fx->ddckSrcColorkey.dwColorSpaceLowValue, fx->ddckSrcColorkey.dwColorSpaceHighValue);
    else if ((flags & DDBLT_KEYSRC) && s->has_ck) blit(d, r, s, q, 1, s->ck.dwColorSpaceLowValue, s->ck.dwColorSpaceHighValue);
    else blit(d, r, s, q, 0, 0, 0);
    after_write(d);
    return DD_OK;
}

static HRESULT WINAPI s_BltFast(Surf* d, DWORD x, DWORD y, void* src, RECT* sr, DWORD flags) {
    Surf* s = dd_surf(src);
    if (!s) return DDERR_INVALIDPARAMS;
    RECT q = sr ? *sr : full(s);
    RECT r = { (LONG)x, (LONG)y, (LONG)x + q.right - q.left, (LONG)y + q.bottom - q.top };
    if ((flags & DDBLTFAST_SRCCOLORKEY) && s->has_ck) blit(d, r, s, q, 1, s->ck.dwColorSpaceLowValue, s->ck.dwColorSpaceHighValue);
    else blit(d, r, s, q, 0, 0, 0);
    after_write(d);
    return DD_OK;
}

static HRESULT WINAPI s_Flip(Surf* s, void* over, DWORD flags) {
    (void)over; (void)flags;
    if (!s->back) { video_present(s); return DD_OK; }
    uint8_t* t = s->bits; s->bits = s->back->bits; s->back->bits = t;
    s->version++, s->back->version++;
    video_present(s);
    return DD_OK;
}

static HRESULT WINAPI s_GetAttachedSurface(Surf* s, DDSCAPS2* caps, void** out) {
    Surf* a = (caps->dwCaps & DDSCAPS_ZBUFFER) ? s->zbuf : s->back;
    if (!a) { *out = NULL; return DDERR_NOTFOUND; }
    a->refs++;
    *out = a;
    return DD_OK;
}
static HRESULT WINAPI s_AddAttachedSurface(Surf* s, void* a) {
    Surf* z = dd_surf(a);
    if (!z) return DDERR_INVALIDPARAMS;
    if (z->caps & DDSCAPS_ZBUFFER) s->zbuf = z, z->refs++;
    else UNIMPL("AddAttachedSurface of a non-z surface");
    return DD_OK;
}
static HRESULT WINAPI s_DeleteAttachedSurface(Surf* s, DWORD f, void* a) {
    (void)f;
    if (s->zbuf && (!a || dd_surf(a) == s->zbuf)) s->zbuf = NULL;
    return DD_OK;
}

static HRESULT WINAPI s_Lock(Surf* s, RECT* r, DDSURFACEDESC2* d, DWORD flags, HANDLE ev) {
    (void)flags; (void)ev;
    desc_fill(s, d);
    d->dwFlags |= DDSD_LPSURFACE;
    d->lpSurface = s->bits + (r ? r->top * s->pitch + r->left * (s->bpp / 8) : 0);
    return DD_OK;
}
static HRESULT WINAPI s_Unlock(Surf* s, void* r) {
    (void)r;
    s->version++;
    after_write(s);
    return DD_OK;
}
static HRESULT WINAPI s_GetSurfaceDesc(Surf* s, DDSURFACEDESC2* d) { desc_fill(s, d); return DD_OK; }
static HRESULT WINAPI s_GetPixelFormat(Surf* s, DDPIXELFORMAT* p) { *p = s->pf; return DD_OK; }
static HRESULT WINAPI s_GetCaps(Surf* s, DDSCAPS2* c) {
    memset(c, 0, sizeof(DDSCAPS));   /* v1 callers pass a DDSCAPS */
    c->dwCaps = s->caps;
    return DD_OK;
}
static HRESULT WINAPI s_SetColorKey(Surf* s, DWORD flags, DDCOLORKEY* k) {
    if (!(flags & DDCKEY_SRCBLT)) { UNIMPL("SetColorKey other than SRCBLT"); return DD_OK; }
    if (k) s->ck = *k, s->has_ck = 1;
    else s->has_ck = 0;
    s->version++;
    return DD_OK;
}
static HRESULT WINAPI s_GetColorKey(Surf* s, DWORD flags, DDCOLORKEY* k) {
    if (!(flags & DDCKEY_SRCBLT) || !s->has_ck) return DDERR_NOCOLORKEY;
    *k = s->ck;
    return DD_OK;
}
static HRESULT WINAPI s_IsLost(Surf* s) { (void)s; return DD_OK; }
static HRESULT WINAPI s_Restore(Surf* s) { (void)s; return DD_OK; }
static HRESULT WINAPI s_GetBltStatus(Surf* s, DWORD f) { (void)s; (void)f; return DD_OK; }
static HRESULT WINAPI s_GetFlipStatus(Surf* s, DWORD f) { (void)s; (void)f; return DD_OK; }
static HRESULT WINAPI s_SetClipper(Surf* s, void* c) { s->clip = c; return DD_OK; }
static HRESULT WINAPI s_GetClipper(Surf* s, void** c) { *c = s->clip; return s->clip ? DD_OK : DDERR_NOCLIPPERATTACHED; }
static HRESULT WINAPI s_SetPalette(Surf* s, void* p) { s->pal = p; return DD_OK; }
static HRESULT WINAPI s_GetPalette(Surf* s, void** p) { *p = s->pal; return s->pal ? DD_OK : DDERR_NOPALETTEATTACHED; }
static HRESULT WINAPI s_GetDDInterface(Surf* s, void** o) { (void)s; *o = &g_dd.vt4; return DD_OK; }
static HRESULT WINAPI s_PageLock(Surf* s, DWORD f) { (void)s; (void)f; return DD_OK; }
static HRESULT WINAPI s_GetUniquenessValue(Surf* s, DWORD* v) { *v = s->version; return DD_OK; }
static HRESULT WINAPI s_ChangeUniquenessValue(Surf* s) { s->version++; return DD_OK; }

/* GetDC: a DIB section in the surface's format, filled from it and written
 * back on ReleaseDC, so GDI text lands in the surface. */
static HRESULT WINAPI s_GetDC(Surf* s, HDC* out) {
    if (!s->hdc) {
        struct { BITMAPINFOHEADER h; DWORD m[3]; } bi = { { sizeof(BITMAPINFOHEADER), s->w, -s->h, 1, (WORD)s->bpp,
                                                             s->bpp == 16 ? BI_BITFIELDS : BI_RGB } };
        bi.m[0] = s->pf.dwRBitMask, bi.m[1] = s->pf.dwGBitMask, bi.m[2] = s->pf.dwBBitMask;
        s->hdc = CreateCompatibleDC(NULL);
        s->hbm = CreateDIBSection(s->hdc, (BITMAPINFO*)&bi, DIB_RGB_COLORS, &s->dib, NULL, 0);
        SelectObject(s->hdc, s->hbm);
    }
    GdiFlush();
    for (int y = 0; y < s->h; y++) memcpy((uint8_t*)s->dib + y * s->pitch, s->bits + y * s->pitch, s->pitch);
    *out = s->hdc;
    return DD_OK;
}
static HRESULT WINAPI s_ReleaseDC(Surf* s, HDC dc) {
    (void)dc;
    GdiFlush();
    for (int y = 0; y < s->h; y++) memcpy(s->bits + y * s->pitch, (uint8_t*)s->dib + y * s->pitch, s->pitch);
    s->version++;
    after_write(s);
    return DD_OK;
}

NI(s_AddOverlayDirtyRect, RECT* r)
NI(s_BltBatch, void* a, DWORD n, DWORD f)
NI(s_EnumAttachedSurfaces, void* c, void* cb)
NI(s_EnumOverlayZOrders, DWORD f, void* c, void* cb)
NI(s_GetOverlayPosition, LONG* x, LONG* y)
NI(s_Initialize, void* dd, void* d)
NI(s_SetOverlayPosition, LONG x, LONG y)
NI(s_UpdateOverlay, RECT* a, void* b, RECT* c, DWORD d, void* e)
NI(s_UpdateOverlayDisplay, DWORD f)
NI(s_UpdateOverlayZOrder, DWORD f, void* r)
NI(s_SetSurfaceDesc, void* d, DWORD f)
NI(s_SetPrivateData, REFGUID g, void* d, DWORD n, DWORD f)
NI(s_GetPrivateData, REFGUID g, void* d, DWORD* n)
NI(s_FreePrivateData, REFGUID g)

static void* surf4_vt[45] = {
    s_QueryInterface, s_AddRef, s_Release, s_AddAttachedSurface, s_AddOverlayDirtyRect, s_Blt, s_BltBatch,
    s_BltFast, s_DeleteAttachedSurface, s_EnumAttachedSurfaces, s_EnumOverlayZOrders, s_Flip,
    s_GetAttachedSurface, s_GetBltStatus, s_GetCaps, s_GetClipper, s_GetColorKey, s_GetDC, s_GetFlipStatus,
    s_GetOverlayPosition, s_GetPalette, s_GetPixelFormat, s_GetSurfaceDesc, s_Initialize, s_IsLost, s_Lock,
    s_ReleaseDC, s_Restore, s_SetClipper, s_SetColorKey, s_SetOverlayPosition, s_SetPalette, s_Unlock,
    s_UpdateOverlay, s_UpdateOverlayDisplay, s_UpdateOverlayZOrder,
    /* Surface2+ */ s_GetDDInterface, s_PageLock, s_PageLock,
    /* Surface3 */ s_SetSurfaceDesc,
    /* Surface4 */ s_SetPrivateData, s_GetPrivateData, s_FreePrivateData, s_GetUniquenessValue, s_ChangeUniquenessValue,
};

/* ------------------------------------------------------- palette, clipper */
typedef struct { void* vt; LONG refs; PALETTEENTRY e[256]; } Pal;
static HRESULT WINAPI p_QueryInterface(void* t, REFIID r, void** o) { (void)t; (void)r; *o = NULL; return E_NOINTERFACE; }
static ULONG WINAPI p_AddRef(Pal* p) { return ++p->refs; }
static ULONG WINAPI p_Release(Pal* p) { return p->refs > 0 ? --p->refs : 0; }
static HRESULT WINAPI p_GetCaps(Pal* p, DWORD* c) { (void)p; *c = DDPCAPS_8BIT; return DD_OK; }
static HRESULT WINAPI p_GetEntries(Pal* p, DWORD f, DWORD i, DWORD n, PALETTEENTRY* e) {
    (void)f; if (i + n > 256) return DDERR_INVALIDPARAMS; memcpy(e, p->e + i, n * sizeof *e); return DD_OK;
}
static HRESULT WINAPI p_SetEntries(Pal* p, DWORD f, DWORD i, DWORD n, PALETTEENTRY* e) {
    (void)f; if (i + n > 256) return DDERR_INVALIDPARAMS; memcpy(p->e + i, e, n * sizeof *e); return DD_OK;
}
NI(p_Initialize, void* dd, DWORD f, void* e)
static void* pal_vt[7] = { p_QueryInterface, p_AddRef, p_Release, p_GetCaps, p_GetEntries, p_Initialize, p_SetEntries };

typedef struct { void* vt; LONG refs; HWND hwnd; } Clip;
static ULONG WINAPI c_AddRef(Clip* c) { return ++c->refs; }
static ULONG WINAPI c_Release(Clip* c) { return c->refs > 0 ? --c->refs : 0; }
static HRESULT WINAPI c_GetHWnd(Clip* c, HWND* w) { *w = c->hwnd; return DD_OK; }
static HRESULT WINAPI c_SetHWnd(Clip* c, DWORD f, HWND w) { (void)f; c->hwnd = w; return DD_OK; }
static HRESULT WINAPI c_IsClipListChanged(Clip* c, BOOL* b) { (void)c; *b = FALSE; return DD_OK; }
NI(c_GetClipList, RECT* r, void* l, DWORD* n)
NI(c_Initialize, void* dd, DWORD f)
NI(c_SetClipList, void* l, DWORD f)
static void* clip_vt[9] = { p_QueryInterface, c_AddRef, c_Release, c_GetClipList, c_GetHWnd, c_Initialize,
                            c_IsClipListChanged, c_SetClipList, c_SetHWnd };

/* ------------------------------------------------------------- DirectDraw */

static HRESULT WINAPI d_QueryInterface(void* t, REFIID r, void** o) {
    (void)t;
    if (IsEqualGUID(r, &IID_IDirectDraw4) || IsEqualGUID(r, &IID_IDirectDraw2)) { *o = &g_dd.vt4; g_dd.refs++; return DD_OK; }
    if (IsEqualGUID(r, &IID_IDirectDraw) || IsEqualGUID(r, &IID_IUnknown)) { *o = &g_dd.vt1; g_dd.refs++; return DD_OK; }
    if (IsEqualGUID(r, &IID_IDirect3D3)) return d3d_create(o);
    fprintf(stderr, "[dd] QueryInterface {%08lX-%04X-%04X} refused\n", r->Data1, r->Data2, r->Data3);
    *o = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI d_AddRef(void* t) { (void)t; return ++g_dd.refs; }
static ULONG WINAPI d_Release(void* t) { (void)t; return g_dd.refs > 1 ? --g_dd.refs : 1; }   /* one per process */
static HRESULT WINAPI d_Compact(void* t) { (void)t; return DD_OK; }

static HRESULT WINAPI d_CreateClipper(void* t, DWORD f, void** out, void* outer) {
    (void)t; (void)f; (void)outer;
    Clip* c = (Clip*)calloc(1, sizeof *c);
    c->vt = clip_vt, c->refs = 1;
    *out = c;
    return DD_OK;
}
static HRESULT WINAPI d_CreatePalette(void* t, DWORD f, PALETTEENTRY* e, void** out, void* outer) {
    (void)t; (void)outer;
    Pal* p = (Pal*)calloc(1, sizeof *p);
    p->vt = pal_vt, p->refs = 1;
    if (e) memcpy(p->e, e, ((f & DDPCAPS_8BIT) ? 256 : 16) * sizeof *e);
    *out = p;
    return DD_OK;
}

static HRESULT WINAPI d_CreateSurface(void* t, DDSURFACEDESC2* d, void** out, void* outer) {
    (void)t; (void)outer;
    DWORD caps = d->ddsCaps.dwCaps;
    const DDPIXELFORMAT* pf = (d->dwFlags & DDSD_PIXELFORMAT) ? &d->ddpfPixelFormat : NULL;
    Surf* s;
    if (caps & DDSCAPS_PRIMARYSURFACE) {
        s = surf_new(g_dd.w, g_dd.h, NULL, caps | DDSCAPS_VIDEOMEMORY | DDSCAPS_VISIBLE | DDSCAPS_FRONTBUFFER);
        if ((caps & DDSCAPS_FLIP) && (d->dwFlags & DDSD_BACKBUFFERCOUNT) && d->dwBackBufferCount) {
            DWORD bc = DDSCAPS_BACKBUFFER | DDSCAPS_FLIP | DDSCAPS_VIDEOMEMORY | (caps & DDSCAPS_3DDEVICE);
            s->back = surf_new(g_dd.w, g_dd.h, NULL, bc);
        }
        g_dd.primary = s;
    } else {
        if (!(d->dwFlags & DDSD_WIDTH) || !(d->dwFlags & DDSD_HEIGHT)) return DDERR_INVALIDPARAMS;
        if (!(caps & DDSCAPS_SYSTEMMEMORY)) caps |= DDSCAPS_VIDEOMEMORY;
        if (caps & DDSCAPS_TEXTURE) caps |= DDSCAPS_LOCALVIDMEM;
        s = surf_new((int)d->dwWidth, (int)d->dwHeight, (caps & DDSCAPS_ZBUFFER) ? NULL : pf, caps);
    }
    if (d->dwFlags & DDSD_CKSRCBLT) s->ck = d->ddckCKSrcBlt, s->has_ck = 1;
    *out = s;
    return DD_OK;
}

static HRESULT add_mode(void* cb, void* ctx, int w, int h, int bpp, int v1) {
    DDSURFACEDESC2 d;
    memset(&d, 0, sizeof d);
    d.dwSize = v1 ? sizeof(DDSURFACEDESC) : sizeof d;
    d.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
    d.dwWidth = w, d.dwHeight = h, d.lPitch = w * bpp / 8, d.dwRefreshRate = 60;
    pf_rgb(&d.ddpfPixelFormat, bpp);
    return ((HRESULT (WINAPI*)(void*, void*))cb)(&d, ctx);
}
/* The modes a card of the day listed, and the host's --res. */
static int g_extra_w, g_extra_h;
void dd_extra_mode(int w, int h) { g_extra_w = w, g_extra_h = h; }
static HRESULT enum_modes(void* cb, int v1, void* ctx) {
    static const int m[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 } };
    for (int i = 0; i < 3; i++)
        if (add_mode(cb, ctx, m[i][0], m[i][1], 16, v1) == DDENUMRET_CANCEL) return DD_OK;
    if (g_extra_w) add_mode(cb, ctx, g_extra_w, g_extra_h, 16, v1);
    return DD_OK;
}
static HRESULT WINAPI d1_EnumDisplayModes(void* t, DWORD f, void* d, void* ctx, void* cb) { (void)t; (void)f; (void)d; return enum_modes(cb, 1, ctx); }
static HRESULT WINAPI d4_EnumDisplayModes(void* t, DWORD f, void* d, void* ctx, void* cb) { (void)t; (void)f; (void)d; return enum_modes(cb, 0, ctx); }

static HRESULT WINAPI d_FlipToGDISurface(void* t) { (void)t; return DD_OK; }
static HRESULT WINAPI d_GetCaps(void* t, DDCAPS* hal, DDCAPS* hel) {
    (void)t;
    DDCAPS c;
    memset(&c, 0, sizeof c);
    c.dwCaps = DDCAPS_3D | DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_BLTSTRETCH | DDCAPS_COLORKEY |
               DDCAPS_BLTDEPTHFILL | DDCAPS_CANBLTSYSMEM;
    c.dwCKeyCaps = DDCKEYCAPS_SRCBLT;
    c.dwVidMemTotal = c.dwVidMemFree = 64u << 20;
    c.dwZBufferBitDepths = DDBD_16;
    c.ddsCaps.dwCaps = DDSCAPS_3DDEVICE | DDSCAPS_TEXTURE | DDSCAPS_ZBUFFER | DDSCAPS_FLIP | DDSCAPS_PRIMARYSURFACE |
                       DDSCAPS_BACKBUFFER | DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
    if (hal) { DWORD n = hal->dwSize ? hal->dwSize : sizeof c; c.dwSize = n; memcpy(hal, &c, n < sizeof c ? n : sizeof c); }
    if (hel) { DWORD n = hel->dwSize ? hel->dwSize : sizeof c; c.dwSize = n; memcpy(hel, &c, n < sizeof c ? n : sizeof c); }
    return DD_OK;
}
static HRESULT WINAPI d_GetDisplayMode(void* t, DDSURFACEDESC2* d) {
    (void)t;
    DWORD size = d->dwSize == sizeof(DDSURFACEDESC) ? sizeof(DDSURFACEDESC) : sizeof(DDSURFACEDESC2);
    memset(d, 0, size);
    d->dwSize = size;
    d->dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
    d->dwWidth = g_dd.w, d->dwHeight = g_dd.h, d->lPitch = g_dd.w * g_dd.bpp / 8, d->dwRefreshRate = 60;
    pf_rgb(&d->ddpfPixelFormat, g_dd.bpp);
    return DD_OK;
}
static HRESULT WINAPI d_GetMonitorFrequency(void* t, DWORD* f) { (void)t; *f = 60; return DD_OK; }
static HRESULT WINAPI d_GetVerticalBlankStatus(void* t, BOOL* b) { (void)t; *b = TRUE; return DD_OK; }
static HRESULT WINAPI d_RestoreDisplayMode(void* t) { (void)t; return DD_OK; }
static HRESULT WINAPI d_SetCooperativeLevel(void* t, HWND w, DWORD f) {
    (void)t;
    VLOG("[dd] SetCooperativeLevel(%p, %08lX)\n", (void*)w, f);
    int first = w && w != g_dd.hwnd;
    g_dd.hwnd = w, g_dd.coop = f;
    if (first && video_window_hook) video_window_hook(w);
    return DD_OK;
}
static HRESULT WINAPI d4_SetDisplayMode(void* t, DWORD w, DWORD h, DWORD bpp, DWORD hz, DWORD f) {
    (void)t; (void)hz; (void)f;
    fprintf(stderr, "[dd] SetDisplayMode %lux%lux%lu (kept off the real display)\n", w, h, bpp);
    if (bpp != 16) return DDERR_INVALIDMODE;
    g_dd.w = (int)w, g_dd.h = (int)h, g_dd.bpp = (int)bpp;
    return DD_OK;
}
static HRESULT WINAPI d1_SetDisplayMode(void* t, DWORD w, DWORD h, DWORD bpp) { return d4_SetDisplayMode(t, w, h, bpp, 0, 0); }
static HRESULT WINAPI d_WaitForVerticalBlank(void* t, DWORD f, HANDLE e) { (void)t; (void)f; (void)e; return DD_OK; }
static HRESULT WINAPI d_GetAvailableVidMem(void* t, DDSCAPS2* c, DWORD* total, DWORD* free_) {
    (void)t; (void)c;
    if (total) *total = 64u << 20;
    if (free_) *free_ = 60u << 20;
    return DD_OK;
}
static HRESULT WINAPI d_RestoreAllSurfaces(void* t) { (void)t; return DD_OK; }
static HRESULT WINAPI d_TestCooperativeLevel(void* t) { (void)t; return DD_OK; }
static HRESULT WINAPI d_GetDeviceIdentifier(void* t, DDDEVICEIDENTIFIER* id, DWORD f) {
    (void)t; (void)f;
    memset(id, 0, sizeof *id);
    strcpy(id->szDriver, "gta2-recomp");
    strcpy(id->szDescription, "GTA2 recomp software Direct3D");
    return DD_OK;
}
NI(d_DuplicateSurface, void* a, void** b)
NI(d_EnumSurfaces, DWORD f, void* d, void* c, void* cb)
NI(d_GetFourCCCodes, DWORD* n, DWORD* c)
NI(d_GetGDISurface, void** s)
NI(d_GetScanLine, DWORD* l)
NI(d_Initialize, GUID* g)
NI(d_GetSurfaceFromDC, HDC dc, void** s)

static void* dd1_vt[23] = {
    d_QueryInterface, d_AddRef, d_Release, d_Compact, d_CreateClipper, d_CreatePalette, d_CreateSurface,
    d_DuplicateSurface, d1_EnumDisplayModes, d_EnumSurfaces, d_FlipToGDISurface, d_GetCaps, d_GetDisplayMode,
    d_GetFourCCCodes, d_GetGDISurface, d_GetMonitorFrequency, d_GetScanLine, d_GetVerticalBlankStatus,
    d_Initialize, d_RestoreDisplayMode, d_SetCooperativeLevel, d1_SetDisplayMode, d_WaitForVerticalBlank,
};
static void* dd4_vt[28] = {
    d_QueryInterface, d_AddRef, d_Release, d_Compact, d_CreateClipper, d_CreatePalette, d_CreateSurface,
    d_DuplicateSurface, d4_EnumDisplayModes, d_EnumSurfaces, d_FlipToGDISurface, d_GetCaps, d_GetDisplayMode,
    d_GetFourCCCodes, d_GetGDISurface, d_GetMonitorFrequency, d_GetScanLine, d_GetVerticalBlankStatus,
    d_Initialize, d_RestoreDisplayMode, d_SetCooperativeLevel, d4_SetDisplayMode, d_WaitForVerticalBlank,
    d_GetAvailableVidMem, d_GetSurfaceFromDC, d_RestoreAllSurfaces, d_TestCooperativeLevel, d_GetDeviceIdentifier,
};

/* ------------------------------------------------------------ the exports */

HRESULT WINAPI dd_DirectDrawCreate(GUID* guid, void** out, void* outer) {
    (void)guid; (void)outer;
    if (!g_dd.vt1) {
        g_dd.vt1 = dd1_vt, g_dd.vt4 = dd4_vt;
        g_dd.w = 640, g_dd.h = 480, g_dd.bpp = 16;
    }
    g_dd.refs++;
    *out = &g_dd.vt1;
    fprintf(stderr, "[dd] DirectDrawCreate -> our software DirectDraw\n");
    return DD_OK;
}

HRESULT WINAPI dd_DirectDrawEnumerateA(void* cb, void* ctx) {
    ((BOOL (WINAPI*)(GUID*, char*, char*, void*))cb)(NULL, "Primary Display Driver", "display", ctx);
    return DD_OK;
}
