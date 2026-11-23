/*
 * The video layer: our own DirectDraw 4 and Direct3D 3 (DirectX 6 immediate
 * mode), the only two COM APIs GTA2's video and renderer DLLs talk to.
 *
 *   dd.c      IDirectDraw/IDirectDraw4, IDirectDrawSurface4, palette, clipper.
 *             Every surface is plain host memory (flat: a host pointer is a
 *             guest pointer), so the game's Lock writes straight into it.
 *   d3d.c     IDirect3D3, IDirect3DDevice3, IDirect3DViewport3,
 *             IDirect3DTexture2: keeps the state the renderer sets and turns
 *             each DrawPrimitive into raster_*() calls.
 *   raster.c  the backend: a software rasterizer into the render target.
 *   present.c a finished frame to the window (GDI) and to the frame hook.
 *
 * raster.h is the seam a GPU backend (Direct3D 11, as RA2's and Gunman's
 * presenters) would replace: it takes screen-space vertices and a small,
 * API-neutral state block, never a Direct3D object.
 */
#pragma once
#define CINTERFACE
#ifndef DIRECT3D_VERSION
#define DIRECT3D_VERSION 0x0600
#endif
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include <stdint.h>

typedef struct Surf {
    void*     vt4;          /* IDirectDrawSurface4  (must be first) */
    void*     vtex;         /* IDirect3DTexture2, the same object */
    LONG      refs;
    DWORD     caps;         /* DDSCAPS_* */
    int       w, h, pitch, bpp;
    DDPIXELFORMAT pf;
    uint8_t*  bits;
    float*    depth;        /* a z-buffer surface's depth values */
    struct Surf* back;      /* a flipping primary's back buffer */
    struct Surf* zbuf;      /* attached depth buffer */
    DDCOLORKEY ck;          /* source colour key */
    int       has_ck;
    void*     pal;
    void*     clip;
    HDC       hdc;          /* GetDC: a DIB section copy of bits */
    HBITMAP   hbm;
    void*     dib;
    uint32_t  version;      /* bumped on every write: textures convert again */
    void*     tcache;       /* raster.c's converted copy */
    uint32_t  tcache_ver;
    DWORD     tex_handle;
} Surf;

/* dd.c */
HRESULT WINAPI dd_DirectDrawCreate(GUID* guid, void** out, void* outer);
HRESULT WINAPI dd_DirectDrawEnumerateA(void* cb, void* ctx);
Surf* dd_surf(void* iface);          /* any of a surface's interfaces -> the surface, or NULL */
HWND  dd_window(void);
void  dd_mode(int* w, int* h, int* bpp);

/* d3d.c */
HRESULT d3d_create(void** out);      /* IDirect3D3, from IDirectDraw::QueryInterface */
extern void* d3d_texture2_vt[];      /* Surf.vtex */

/* present.c */
void present_frame(Surf* front);
extern int  present_headless;       /* no GDI drawing, only the hook */
extern volatile LONG present_frames;
/* every presented frame: RGB565, w x h, pitch bytes per row */
extern void (*present_hook)(const uint8_t* bits, int w, int h, int pitch, long frame);

#define VLOG(...) do { if (video_log) fprintf(stderr, __VA_ARGS__); } while (0)
extern int video_log;
