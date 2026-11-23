/*
 * The rasterizer's interface: screen-space vertices and an API-neutral state
 * block. d3d.c fills these from the Direct3D calls; raster.c draws them in
 * software. A GPU backend implements the same four functions.
 */
#pragma once
#include "video.h"

typedef struct { float x, y, z, rhw; uint32_t diffuse, specular; float u, v; } rvert;

enum { RB_ZERO = 1, RB_ONE, RB_SRCCOLOR, RB_INVSRCCOLOR, RB_SRCALPHA, RB_INVSRCALPHA, RB_DESTALPHA,
       RB_INVDESTALPHA, RB_DESTCOLOR, RB_INVDESTCOLOR, RB_SRCALPHASAT, RB_BOTHSRCALPHA, RB_BOTHINVSRCALPHA };
enum { RT_DECAL = 1, RT_MODULATE, RT_DECALALPHA, RT_MODULATEALPHA, RT_DECALMASK, RT_MODULATEMASK, RT_COPY, RT_ADD };

typedef struct {
    Surf* tex;          /* NULL: untextured */
    int   bilinear;
    int   clamp;        /* texture address: 0 wrap, 1 clamp */
    int   colorkey;     /* the texture's source colour key makes texels transparent */
    int   texop;        /* RT_* */
    int   blend, src, dst;   /* RB_* */
    int   atest, afunc, aref;   /* afunc: D3DCMP_* */
    int   ztest, zwrite, zfunc;
    int   specular;
    int   flat;         /* flat shading: the first vertex's colours */
    int   cull;         /* D3DCULL_* */
    int   fog;  uint32_t fogcolor;
} rstate;

void raster_triangle(Surf* rt, const rvert* a, const rvert* b, const rvert* c, const rstate* st);
void raster_line(Surf* rt, const rvert* a, const rvert* b, const rstate* st);
void raster_clear(Surf* rt, const RECT* r, int target, uint32_t argb, int depth, float z);
void raster_scissor(int x0, int y0, int x1, int y1);   /* the viewport */
