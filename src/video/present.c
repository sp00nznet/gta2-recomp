/*
 * A finished frame: the front buffer, RGB565.
 *
 *   the GPU (the remaster)  gpu3d composites it, the game's 2D, over the 3D
 *                           it drew this frame (d3d.c), at the window's size,
 *                           or offscreen when headless;
 *   --classic               the software rasterizer's frame to pcrecomp's
 *                           presenter (present_show), GDI if it can't draw.
 *
 * Either way present_hook sees the frame first (the host's --shot, which on
 * the GPU asks gpu3d for its picture instead).
 */
#include "video.h"
#include "gpu3d/gpu3d.h"
#include "present/present.h"
#include <stdio.h>

int present_headless;
volatile LONG present_frames;
void (*present_hook)(const uint8_t* bits, int w, int h, int pitch, long frame);
void (*video_window_hook)(HWND w);
int video_gpu_w = 1920, video_gpu_h = 1080;
volatile LONG video_resized;

/* gpu3d, the first time a 3D draw or a picture needs it: the game's window,
 * or headless an offscreen picture of video_gpu_w x video_gpu_h. Without
 * Direct3D 11 the software rasterizer draws, as --classic. */
int video_gpu_open(void) {
    static int tried;
    if (!video_gpu) return 0;
    if (gpu3d_ready()) return 1;
    HWND w = present_headless ? NULL : dd_window();
    if (tried || (!present_headless && !w)) return 0;   /* not yet: no window */
    tried = 1;
    if (!gpu3d_open(w, video_gpu_w, video_gpu_h)) {
        fprintf(stderr, "[video] no Direct3D 11: the software rasterizer draws\n");
        video_gpu = 0;
        return 0;
    }
    fprintf(stderr, "[video] gpu3d on %s, %s\n", gpu3d_adapter(), w ? "in the game's window" : "offscreen");
    return 1;
}

void video_present(Surf* f) {
    long n = InterlockedIncrement(&present_frames);
    if (f->bpp != 16) return;
    if (present_hook) present_hook(f->bits, f->w, f->h, f->pitch, n);
    if (video_gpu && video_gpu_open()) {
        if (InterlockedExchange(&video_resized, 0)) gpu3d_resize();
        gpu3d_image img = { f->bits, f->w, f->h, f->pitch, 16, 0xF800, 0x07E0, 0x001F, 0, NULL, 0, 0, 0 };
        gpu3d_view(f->w, f->h, 1);
        gpu3d_present(&img, d3d_frame_3d() ? (int)KEY16 : -1);
        d3d_frame_done();
        return;
    }
    HWND w = dd_window();
    if (present_headless || !w) return;
    present_frame pf = { f->bits, f->w, f->h, 16, f->pitch, NULL, 0, 0 };
    if (present_show(w, &pf)) return;
    struct { BITMAPINFOHEADER h; DWORD m[3]; } bi = { { sizeof(BITMAPINFOHEADER), f->pitch / 2, -f->h, 1, 16, BI_BITFIELDS },
                                                     { 0xF800, 0x07E0, 0x001F } };
    RECT rc;
    GetClientRect(w, &rc);
    HDC dc = GetDC(w);
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, 0, 0, rc.right, rc.bottom, 0, 0, f->w, f->h, f->bits, (BITMAPINFO*)&bi, DIB_RGB_COLORS, SRCCOPY);
    ReleaseDC(w, dc);
}
