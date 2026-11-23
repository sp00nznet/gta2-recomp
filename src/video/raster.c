/*
 * The software rasterizer: perspective-correct textured triangles into an
 * RGB565 render target, with the fixed-function pixel pipeline of a DirectX 6
 * card -- texture map blend, colour key, specular add, fog, alpha test,
 * alpha blend and a depth buffer.
 *
 * Edge functions over the bounding box, D3D's top-left fill rule, pixel
 * centres on integer coordinates (as in Direct3D up to version 9). Texture
 * coordinates are interpolated as u/w, v/w and 1/w; colour and depth in
 * screen space, as the cards of the day did.
 */
#include "raster.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------- textures */

typedef struct { int w, h, alpha; uint32_t* argb; uint8_t* key; } TCache;

static int mask_shift(uint32_t m) { int s = 0; if (!m) return 0; while (!(m & 1)) m >>= 1, s++; return s; }
static uint32_t chan(uint32_t v, uint32_t m) {
    if (!m) return 255;
    uint32_t mx = m >> mask_shift(m);
    return ((v & m) >> mask_shift(m)) * 255u / mx;
}

static TCache* texture(Surf* s) {
    TCache* t = (TCache*)s->tcache;
    if (t && s->tcache_ver == s->version) return t;
    if (!t || t->w != s->w || t->h != s->h) {
        if (t) free(t->argb), free(t->key), free(t);
        t = (TCache*)calloc(1, sizeof *t);
        t->w = s->w, t->h = s->h;
        t->argb = (uint32_t*)malloc((size_t)s->w * s->h * 4);
        t->key = (uint8_t*)malloc((size_t)s->w * s->h);
        s->tcache = t;
    }
    const DDPIXELFORMAT* pf = &s->pf;
    t->alpha = (pf->dwFlags & DDPF_ALPHAPIXELS) && pf->dwRGBAlphaBitMask;
    int bp = s->bpp / 8;
    if (s->bpp == 8) { static int once; if (!once++) fprintf(stderr, "[raster] 8-bit textures are not converted\n"); }
    for (int y = 0; y < s->h; y++) {
        const uint8_t* row = s->bits + y * s->pitch;
        for (int x = 0; x < s->w; x++) {
            uint32_t v = 0;
            memcpy(&v, row + x * bp, bp);
            uint32_t a = t->alpha ? chan(v, pf->dwRGBAlphaBitMask) : 255;
            t->argb[y * s->w + x] = a << 24 | chan(v, pf->dwRBitMask) << 16 | chan(v, pf->dwGBitMask) << 8 | chan(v, pf->dwBBitMask);
            t->key[y * s->w + x] = s->has_ck && v >= s->ck.dwColorSpaceLowValue && v <= s->ck.dwColorSpaceHighValue;
        }
    }
    s->tcache_ver = s->version;
    return t;
}

static int wrapi(int i, int n, int clamp) {
    if (clamp) return i < 0 ? 0 : i >= n ? n - 1 : i;
    i %= n;
    return i < 0 ? i + n : i;
}

/* -> 0 when the texel is keyed out (colour key on) */
static int sample(const TCache* t, float u, float v, const rstate* st, uint32_t* out) {
    float fu = u * t->w, fv = v * t->h;
    int x = wrapi((int)floorf(fu), t->w, st->clamp), y = wrapi((int)floorf(fv), t->h, st->clamp);
    int i = y * t->w + x;
    if (st->colorkey && t->key[i]) return 0;
    if (!st->bilinear) { *out = t->argb[i]; return 1; }
    fu -= 0.5f, fv -= 0.5f;
    int x0 = (int)floorf(fu), y0 = (int)floorf(fv);
    int ax = (int)((fu - x0) * 256), ay = (int)((fv - y0) * 256);
    int xs[2] = { wrapi(x0, t->w, st->clamp), wrapi(x0 + 1, t->w, st->clamp) };
    int ys[2] = { wrapi(y0, t->h, st->clamp), wrapi(y0 + 1, t->h, st->clamp) };
    uint32_t c[4];
    for (int k = 0; k < 4; k++) {
        int j = ys[k >> 1] * t->w + xs[k & 1];
        c[k] = (st->colorkey && t->key[j]) ? t->argb[i] : t->argb[j];   /* a keyed neighbour never bleeds in */
    }
    uint32_t r = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        int top = (int)(c[0] >> sh & 255) * (256 - ax) + (int)(c[1] >> sh & 255) * ax;
        int bot = (int)(c[2] >> sh & 255) * (256 - ax) + (int)(c[3] >> sh & 255) * ax;
        r |= (uint32_t)(((top * (256 - ay) + bot * ay) >> 16) & 255) << sh;
    }
    *out = r;
    return 1;
}

/* ------------------------------------------------------------- pipeline */

static int g_sx0, g_sy0, g_sx1 = 1 << 30, g_sy1 = 1 << 30;
void raster_scissor(int x0, int y0, int x1, int y1) { g_sx0 = x0, g_sy0 = y0, g_sx1 = x1, g_sy1 = y1; }

static int cmp(int func, float a, float b) {
    switch (func) {
    case D3DCMP_NEVER: return 0;
    case D3DCMP_LESS: return a < b;
    case D3DCMP_EQUAL: return a == b;
    case D3DCMP_LESSEQUAL: return a <= b;
    case D3DCMP_GREATER: return a > b;
    case D3DCMP_NOTEQUAL: return a != b;
    case D3DCMP_GREATEREQUAL: return a >= b;
    default: return 1;
    }
}

static void factor(int f, const int s[4], const int d[4], int out[4]) {
    switch (f) {
    case RB_ZERO: out[0] = out[1] = out[2] = out[3] = 0; break;
    case RB_SRCCOLOR: memcpy(out, s, 16); break;
    case RB_INVSRCCOLOR: for (int i = 0; i < 4; i++) out[i] = 255 - s[i]; break;
    case RB_SRCALPHA: case RB_BOTHSRCALPHA: out[0] = out[1] = out[2] = out[3] = s[3]; break;
    case RB_INVSRCALPHA: case RB_BOTHINVSRCALPHA: out[0] = out[1] = out[2] = out[3] = 255 - s[3]; break;
    case RB_DESTALPHA: out[0] = out[1] = out[2] = out[3] = 255; break;   /* 565 has no alpha: 1 */
    case RB_INVDESTALPHA: out[0] = out[1] = out[2] = out[3] = 0; break;
    case RB_DESTCOLOR: memcpy(out, d, 16); break;
    case RB_INVDESTCOLOR: for (int i = 0; i < 4; i++) out[i] = 255 - d[i]; break;
    case RB_SRCALPHASAT: { int f2 = s[3] < 255 - d[3] ? s[3] : 255 - d[3]; out[0] = out[1] = out[2] = f2; out[3] = 255; } break;
    default: out[0] = out[1] = out[2] = out[3] = 255; break;   /* RB_ONE */
    }
}

/* One pixel: c is the interpolated diffuse (a,r,g,b 0..255), sp the specular. */
static int shade(uint16_t* px, const int c[4], const int sp[4], int textured, uint32_t tx, int tex_alpha,
                  const rstate* st) {
    int s[4];   /* r g b a */
    if (textured) {
        int t[4] = { (int)(tx >> 16 & 255), (int)(tx >> 8 & 255), (int)(tx & 255), (int)(tx >> 24) };
        switch (st->texop) {
        case RT_DECAL: case RT_COPY: memcpy(s, t, 16); break;
        case RT_DECALALPHA:
            for (int i = 0; i < 3; i++) s[i] = (c[i] * (255 - t[3]) + t[i] * t[3]) / 255;
            s[3] = c[3];
            break;
        case RT_ADD:
            for (int i = 0; i < 3; i++) { int v = c[i] + t[i]; s[i] = v > 255 ? 255 : v; }
            s[3] = c[3];
            break;
        case RT_MODULATEALPHA:
            for (int i = 0; i < 4; i++) s[i] = c[i] * t[i] / 255;
            break;
        default:   /* MODULATE: alpha from the texture if it has one, else the vertex */
            for (int i = 0; i < 3; i++) s[i] = c[i] * t[i] / 255;
            s[3] = tex_alpha ? t[3] : c[3];
            break;
        }
    } else memcpy(s, c, 16);
    if (st->specular)
        for (int i = 0; i < 3; i++) { int v = s[i] + sp[i]; s[i] = v > 255 ? 255 : v; }
    if (st->fog) {   /* vertex fog: the specular alpha is the fog factor (255 = no fog) */
        int f = sp[3], fc[3] = { (int)(st->fogcolor >> 16 & 255), (int)(st->fogcolor >> 8 & 255), (int)(st->fogcolor & 255) };
        for (int i = 0; i < 3; i++) s[i] = (s[i] * f + fc[i] * (255 - f)) / 255;
    }
    if (st->atest && !cmp(st->afunc, (float)s[3], (float)st->aref)) return 0;
    if (st->blend) {
        uint16_t p = *px;
        int d[4] = { (p >> 11) * 255 / 31, (p >> 5 & 63) * 255 / 63, (p & 31) * 255 / 31, 255 };
        int fs[4], fd[4];
        int sf = st->src, df = st->dst;
        if (sf == RB_BOTHSRCALPHA) df = RB_INVSRCALPHA;
        if (sf == RB_BOTHINVSRCALPHA) df = RB_SRCALPHA;
        factor(sf, s, d, fs);
        factor(df, s, d, fd);
        for (int i = 0; i < 3; i++) { int v = (s[i] * fs[i] + d[i] * fd[i]) / 255; s[i] = v > 255 ? 255 : v; }
    }
    *px = (uint16_t)((s[0] >> 3) << 11 | (s[1] >> 2) << 5 | s[2] >> 3);
    return 1;
}

static void unpack(uint32_t c, float o[4]) {
    o[0] = (float)(c >> 16 & 255), o[1] = (float)(c >> 8 & 255), o[2] = (float)(c & 255), o[3] = (float)(c >> 24);
}

void raster_triangle(Surf* rt, const rvert* a, const rvert* b, const rvert* c, const rstate* st) {
    float area = (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x);
    if (area == 0 || !(area == area)) return;
    if ((st->cull == D3DCULL_CCW && area < 0) || (st->cull == D3DCULL_CW && area > 0)) return;
    if (area < 0) { const rvert* t = b; b = c; c = t; area = -area; }
    const rvert* v[3] = { a, b, c };

    float fx0 = fminf(a->x, fminf(b->x, c->x)), fx1 = fmaxf(a->x, fmaxf(b->x, c->x));
    float fy0 = fminf(a->y, fminf(b->y, c->y)), fy1 = fmaxf(a->y, fmaxf(b->y, c->y));
    int x0 = (int)ceilf(fx0), x1 = (int)floorf(fx1), y0 = (int)ceilf(fy0), y1 = (int)floorf(fy1);
    if (x0 < g_sx0) x0 = g_sx0;
    if (y0 < g_sy0) y0 = g_sy0;
    if (x1 > g_sx1 - 1) x1 = g_sx1 - 1;
    if (y1 > g_sy1 - 1) y1 = g_sy1 - 1;
    if (x1 > rt->w - 1) x1 = rt->w - 1;
    if (y1 > rt->h - 1) y1 = rt->h - 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x0 > x1 || y0 > y1) return;

    /* edge k is opposite vertex k: from v[k+1] to v[k+2] */
    float A[3], B[3], C[3];
    int tl[3];
    for (int k = 0; k < 3; k++) {
        const rvert* p = v[(k + 1) % 3], * q = v[(k + 2) % 3];
        float dx = q->x - p->x, dy = q->y - p->y;
        A[k] = -dy, B[k] = dx, C[k] = dy * p->x - dx * p->y;
        tl[k] = dy < 0 || (dy == 0 && dx > 0);
    }

    float col[3][4], spc[3][4], uw[3], vw[3], rhw[3], z[3];
    for (int k = 0; k < 3; k++) {
        const rvert* p = st->flat ? a : v[k];
        unpack(p->diffuse, col[k]);
        unpack(p->specular, spc[k]);
        rhw[k] = v[k]->rhw > 0 ? v[k]->rhw : 1.0f;
        uw[k] = v[k]->u * rhw[k], vw[k] = v[k]->v * rhw[k];
        z[k] = v[k]->z;
    }
    TCache* t = st->tex ? texture(st->tex) : NULL;
    float inv = 1.0f / area;
    Surf* zb = rt->zbuf;
    int ztest = st->ztest && zb && zb->depth && zb->w >= rt->w;

    for (int y = y0; y <= y1; y++) {
        uint16_t* row = (uint16_t*)(rt->bits + y * rt->pitch);
        float* zrow = ztest ? zb->depth + y * zb->w : NULL;
        for (int x = x0; x <= x1; x++) {
            float w[3];
            int in = 1;
            for (int k = 0; k < 3; k++) {
                w[k] = A[k] * x + B[k] * y + C[k];
                if (w[k] < 0 || (w[k] == 0 && !tl[k])) { in = 0; break; }
            }
            if (!in) continue;
            float b0 = w[0] * inv, b1 = w[1] * inv, b2 = w[2] * inv;
            float zz = b0 * z[0] + b1 * z[1] + b2 * z[2];
            if (ztest && !cmp(st->zfunc, zz, zrow[x])) continue;
            int cc[4], ss[4];
            for (int i = 0; i < 4; i++) {
                cc[i] = (int)(b0 * col[0][i] + b1 * col[1][i] + b2 * col[2][i] + 0.5f);
                ss[i] = (int)(b0 * spc[0][i] + b1 * spc[1][i] + b2 * spc[2][i] + 0.5f);
                cc[i] = cc[i] < 0 ? 0 : cc[i] > 255 ? 255 : cc[i];
                ss[i] = ss[i] < 0 ? 0 : ss[i] > 255 ? 255 : ss[i];
            }
            uint32_t tx = 0;
            if (t) {
                float r = b0 * rhw[0] + b1 * rhw[1] + b2 * rhw[2];
                float u = (b0 * uw[0] + b1 * uw[1] + b2 * uw[2]) / r, vv = (b0 * vw[0] + b1 * vw[1] + b2 * vw[2]) / r;
                if (!sample(t, u, vv, st, &tx)) continue;
            }
            if (shade(&row[x], cc, ss, t != NULL, tx, t ? t->alpha : 0, st) && st->zwrite && zb && zb->depth &&
                x < zb->w && y < zb->h)
                zb->depth[y * zb->w + x] = zz;
        }
    }
    rt->version++;
}

void raster_line(Surf* rt, const rvert* a, const rvert* b, const rstate* st) {
    float dx = b->x - a->x, dy = b->y - a->y;
    int n = (int)(fmaxf(fabsf(dx), fabsf(dy)) + 1);
    float c[4];
    unpack(a->diffuse, c);
    int cc[4] = { (int)c[0], (int)c[1], (int)c[2], (int)c[3] }, ss[4] = { 0, 0, 0, 255 };
    rstate s2 = *st;
    s2.tex = NULL, s2.fog = 0;
    for (int i = 0; i < n; i++) {
        int x = (int)(a->x + dx * i / n + 0.5f), y = (int)(a->y + dy * i / n + 0.5f);
        if (x < g_sx0 || y < g_sy0 || x >= g_sx1 || y >= g_sy1 || x < 0 || y < 0 || x >= rt->w || y >= rt->h) continue;
        shade((uint16_t*)(rt->bits + y * rt->pitch) + x, cc, ss, 0, 0, 0, &s2);
    }
    rt->version++;
}

void raster_clear(Surf* rt, const RECT* r, int target, uint32_t argb, int depth, float z) {
    RECT q = *r;
    if (q.left < 0) q.left = 0;
    if (q.top < 0) q.top = 0;
    if (q.right > rt->w) q.right = rt->w;
    if (q.bottom > rt->h) q.bottom = rt->h;
    uint16_t c = (uint16_t)((argb >> 19 & 31) << 11 | (argb >> 10 & 63) << 5 | (argb >> 3 & 31));
    for (int y = q.top; y < q.bottom; y++) {
        if (target) {
            uint16_t* row = (uint16_t*)(rt->bits + y * rt->pitch);
            for (int x = q.left; x < q.right; x++) row[x] = c;
        }
        if (depth && rt->zbuf && rt->zbuf->depth && y < rt->zbuf->h)
            for (int x = q.left; x < q.right && x < rt->zbuf->w; x++) rt->zbuf->depth[y * rt->zbuf->w + x] = z;
    }
    if (target) rt->version++;
}
