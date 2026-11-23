/*
 * A finished frame: the front buffer, RGB565, to the game's window with GDI
 * (the path GTA1's DirectDraw shim takes) and to present_hook, which takes
 * screenshots and recordings from the frame buffer itself -- on a private
 * desktop a GDI copy of the window is black.
 *
 * ponytail: a Direct3D 11 presenter (sharp scaling, vsync) replaces the
 * StretchDIBits here; nothing else has to change.
 */
#include "video.h"

int present_headless;
volatile LONG present_frames;
void (*present_hook)(const uint8_t* bits, int w, int h, int pitch, long frame);

void present_frame(Surf* f) {
    long n = InterlockedIncrement(&present_frames);
    if (f->bpp != 16) return;
    if (present_hook) present_hook(f->bits, f->w, f->h, f->pitch, n);
    HWND w = dd_window();
    if (present_headless || !w) return;
    struct { BITMAPINFOHEADER h; DWORD m[3]; } bi = { { sizeof(BITMAPINFOHEADER), f->pitch / 2, -f->h, 1, 16, BI_BITFIELDS },
                                                     { 0xF800, 0x07E0, 0x001F } };
    RECT rc;
    GetClientRect(w, &rc);
    HDC dc = GetDC(w);
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, 0, 0, rc.right, rc.bottom, 0, 0, f->w, f->h, f->bits, (BITMAPINFO*)&bi, DIB_RGB_COLORS, SRCCOPY);
    ReleaseDC(w, dc);
}
