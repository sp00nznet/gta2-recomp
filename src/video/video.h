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
 *   raster.c  the classic backend: a software rasterizer into the render target.
 *   present.c a finished frame to the window and to the frame hook.
 *
 * The remaster's backend is pcrecomp's runtime/gpu3d (Direct3D 11): d3d.c
 * hands it the same screen-space triangles and state it hands raster.c, and
 * present.c composites the game's 2D over them at the window's size. With
 * --classic (or no Direct3D 11) raster.c draws, as before, and the frame goes
 * to the shared presenter (present_show).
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
    void*     gtex;         /* gpu3d's copy of the texture */
} Surf;

/* The 3D's holes in the 2D (gpu3d's key): a 5-6-5 value that marks where the
 * 3D shows through the game's 2D. */
#define KEY16 0x0001u

/* dd.c */
HRESULT WINAPI dd_DirectDrawCreate(GUID* guid, void** out, void* outer);
HRESULT WINAPI dd_DirectDrawEnumerateA(void* cb, void* ctx);
Surf* dd_surf(void* iface);          /* any of a surface's interfaces -> the surface, or NULL */
HWND  dd_window(void);
void  dd_mode(int* w, int* h, int* bpp);
void  dd_extra_mode(int w, int h);   /* listed after the usual 640x480 .. 1024x768 */

/* d3d.c */
HRESULT d3d_create(void** out);      /* IDirect3D3, from IDirectDraw::QueryInterface */
extern void* d3d_texture2_vt[];      /* Surf.vtex */

/* d3d.c: the GPU path */
extern int video_gpu;                /* 1: gpu3d draws the 3D; 0 (--classic): raster.c */
int  d3d_frame_3d(void);             /* this frame's 3D went to gpu3d (its 2D is keyed) */
void d3d_frame_done(void);
void d3d_compare(void);              /* the next 3D frame: both renderers (d3d_compare_shadow) */
const Surf* d3d_compare_shadow(void);   /* that frame's software 3D, or NULL */
extern long d3d_draws, d3d_tris;     /* totals, for the frame-rate line */
extern void (*d3d_scene_hook)(void); /* the host's, at each BeginScene */

/* present.c */
void video_present(Surf* front);
int  video_gpu_open(void);           /* gpu3d, the first time it is needed; 0: classic */
extern int video_gpu_w, video_gpu_h; /* headless: the offscreen picture's size */
extern volatile LONG video_resized;  /* the window's client area changed */
extern void (*video_window_hook)(HWND w);   /* the game's window, at SetCooperativeLevel */
extern int  present_headless;       /* no GDI drawing, only the hook */
extern volatile LONG present_frames;
/* every presented frame: RGB565, w x h, pitch bytes per row */
extern void (*present_hook)(const uint8_t* bits, int w, int h, int pitch, long frame);

#define VLOG(...) do { if (video_log) fprintf(stderr, __VA_ARGS__); } while (0)
extern int video_log;
