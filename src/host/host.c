/*
 * GTA2 (1999) - static recompilation host.
 *
 * A 32-bit host on pcrecomp's runtime/native32 (the native bridge, callbacks,
 * the machine lock) and its module loader (modules32.c). Three lifted modules
 * at their own bases:
 *
 *   gta2.exe      0x00400000   the game (TAC removed: work/gta2_unpacked.exe)
 *   d3ddll.dll    0x00E00000   the renderer, gbh_* on Direct3D (DirectX 6)
 *   dmavideo.dll  0x01000000   video: DirectDraw modes, surfaces, flips
 *
 * The game names the two DLLs in HKLM\SOFTWARE\DMA Design Ltd\GTA2\Screen and
 * LoadLibrary's them; modules32 answers with the lifted modules and their
 * lifted exports. That key, and the rest of the game's settings, come from a
 * private .reg file (work/gta2.reg, native32_registry): the real registry is
 * never written. DirectDraw and Direct3D are ours (src/video), Miles is
 * GTA1's shim (src/sound), Bink and DirectPlay are answered "not available".
 *
 * Nothing original runs: every guest instruction is lifted C.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "native32.h"
#include "recomp_trace.h"
#include "../video/video.h"
#include "gpu3d/gpu3d.h"
#include "present/present.h"

#define EXE_BASE 0x00400000u
#define ARG(n) MEM32(g_esp + 4 + 4 * (n))

static native32_module_t g_mods[] = {
    { "gta2.exe", EXE_BASE }, { "d3ddll.dll", 0x00E00000u }, { "dmavideo.dll", 0x01000000u },
};
#define NMODS ((int)(sizeof g_mods / sizeof g_mods[0]))
static char g_game_dir[MAX_PATH], g_map_dir[MAX_PATH];
static DWORD g_watchdog_s;
void mss_install(void);

/* ---- imports answered here ------------------------------------------------ */

static void shim_MessageBoxA(void) {
    fprintf(stderr, "[messagebox] %s: %s\n", ARG(2) ? (char*)(uintptr_t)ARG(2) : "", ARG(1) ? (char*)(uintptr_t)ARG(1) : "");
    g_eax = IDOK;
    g_esp += 4 + 4 * 4;
}
static void shim_DialogBoxParamA(void) {
    fprintf(stderr, "[dialog] DialogBoxParamA(template %u) refused\n", ARG(1));
    g_eax = (uint32_t)-1;
    g_esp += 4 + 5 * 4;
}
static void shim_OutputDebugStringA(void) {
    if (ARG(0)) fprintf(stderr, "[debug] %s%s", (char*)(uintptr_t)ARG(0), strchr((char*)(uintptr_t)ARG(0), '\n') ? "" : "\n");
    g_esp += 4 + 4;
}
static void shim_ShellExecuteA(void) {
    fprintf(stderr, "[shell] ShellExecuteA(%s, %s) refused\n", ARG(1) ? (char*)(uintptr_t)ARG(1) : "",
            ARG(2) ? (char*)(uintptr_t)ARG(2) : "");
    g_eax = 2;   /* <= 32: failed */
    g_esp += 4 + 6 * 4;
}
/* The player's name for a new save is the registry's PlayerName; this keeps
 * the host's account name out of it either way. */
static void shim_GetUserNameA(void) {
    char* out = (char*)(uintptr_t)ARG(0);
    DWORD* n = (DWORD*)(uintptr_t)ARG(1);
    if (*n >= 7) strcpy(out, "Player"), *n = 7, g_eax = 1;
    else *n = 7, g_eax = 0, SetLastError(ERROR_INSUFFICIENT_BUFFER);
    g_esp += 4 + 2 * 4;
}
/* GTA2's DirectX check (the SDK's GetDXVersion) takes a DirectMusic
 * object as "DirectX 6 is installed" and only Releases it: an IUnknown that
 * does nothing else is the whole answer. */
static HRESULT __stdcall unk_qi(void* t, const GUID* r, void** o) { (void)t; (void)r; *o = NULL; return E_NOINTERFACE; }
static ULONG __stdcall unk_ref(void* t) { (void)t; return 1; }
static void* g_unk_vt[3] = { (void*)unk_qi, (void*)unk_ref, (void*)unk_ref };
static void* g_unk = g_unk_vt;
static void shim_CoCreateInstance(void) {
    const GUID* c = (const GUID*)(uintptr_t)ARG(0);
    if (c->Data1 == 0x636B9F10u) {   /* CLSID_DirectMusic */
        MEM32(ARG(4)) = (uint32_t)(uintptr_t)&g_unk;
        g_eax = 0;
        g_esp += 4 + 5 * 4;
        return;
    }
    fprintf(stderr, "[com] CoCreateInstance {%08lX-%04X-%04X} refused\n", c->Data1, c->Data2, c->Data3);
    if (ARG(4)) MEM32(ARG(4)) = 0;
    g_eax = 0x80040154u;   /* REGDB_E_CLASSNOTREG */
    g_esp += 4 + 5 * 4;
}
/* DirectPlay: no network. #1 DirectPlayCreate(guid, out, outer), #5
 * DirectPlayLobbyCreate(sp, out, outer, data, size). */
static void shim_dplay1(void) { if (ARG(1)) MEM32(ARG(1)) = 0; g_eax = 0x80004005u; g_esp += 4 + 3 * 4; }
static void shim_dplay5(void) { if (ARG(1)) MEM32(ARG(1)) = 0; g_eax = 0x80004005u; g_esp += 4 + 5 * 4; }

/* native32's built-in DirectDrawCreate (the real ddraw) is matched before a
 * redirect, so ours go in as shims. */
static void shim_DirectDrawCreate(void) { g_eax = (uint32_t)dd_DirectDrawCreate((GUID*)(uintptr_t)ARG(0), (void**)(uintptr_t)ARG(1), NULL); g_esp += 4 + 3 * 4; }
static void shim_DirectDrawEnumerateA(void) { g_eax = (uint32_t)dd_DirectDrawEnumerateA((void*)(uintptr_t)ARG(0), (void*)(uintptr_t)ARG(1)); g_esp += 4 + 2 * 4; }

/* Once the presenter has the game's window, the game's own sizes, places
 * and styles for it are not the window's: it is the player's (MW2's). */
static HWND g_wnd;
static int g_attached;
static WNDPROC g_game_proc;
static void shim_SetWindowPos(void) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    g_eax = g_attached && h == g_wnd ? TRUE
          : SetWindowPos(h, (HWND)(uintptr_t)ARG(1), (int)ARG(2), (int)ARG(3), (int)ARG(4), (int)ARG(5), ARG(6));
    g_esp += 4 + 7 * 4;
}
static void shim_MoveWindow(void) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    g_eax = g_attached && h == g_wnd ? TRUE : MoveWindow(h, (int)ARG(1), (int)ARG(2), (int)ARG(3), (int)ARG(4), (BOOL)ARG(5));
    g_esp += 4 + 6 * 4;
}
static void shim_SetWindowLongA(void) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    int i = (int)ARG(1);
    if (g_attached && h == g_wnd && (i == GWL_STYLE || i == GWL_EXSTYLE)) g_eax = (uint32_t)GetWindowLongA(h, i);
    else if (g_attached && h == g_wnd && i == GWL_WNDPROC) {   /* under ours */
        g_eax = (uint32_t)(uintptr_t)g_game_proc;
        g_game_proc = (WNDPROC)(uintptr_t)ARG(2);
    } else g_eax = (uint32_t)SetWindowLongA(h, i, (LONG)ARG(2));
    g_esp += 4 + 3 * 4;
}

static native32_shim_t g_shims[] = {
    { "SetWindowPos", shim_SetWindowPos },
    { "MoveWindow", shim_MoveWindow },
    { "SetWindowLongA", shim_SetWindowLongA },
    { "DirectDrawCreate", shim_DirectDrawCreate },
    { "DirectDrawEnumerateA", shim_DirectDrawEnumerateA },
    { "MessageBoxA", shim_MessageBoxA },
    { "DialogBoxParamA", shim_DialogBoxParamA },
    { "ShellExecuteA", shim_ShellExecuteA },
    { "OutputDebugStringA", shim_OutputDebugStringA },
    { "GetUserNameA", shim_GetUserNameA },
    { "CoCreateInstance", shim_CoCreateInstance },
    { "dplayx.dll#1", shim_dplay1 },
    { "dplayx.dll#5", shim_dplay5 },
};

/* Bink: no movies (the registry says do_play_movie 0 as well). BinkOpen
 * failing is what a missing file looks like, and the game moves on. */
static void* __stdcall bink_open(const char* f, DWORD fl) { (void)fl; fprintf(stderr, "[bink] BinkOpen(%s): no movies\n", f); return NULL; }
static DWORD __stdcall bink0(void) { return 0; }
static DWORD __stdcall bink1(DWORD a) { (void)a; return 0; }
static DWORD __stdcall bink2(DWORD a, DWORD b) { (void)a; (void)b; return 0; }
static DWORD __stdcall bink3(DWORD a, DWORD b, DWORD c) { (void)a; (void)b; (void)c; return 0; }
static DWORD __stdcall bink4(DWORD a, DWORD b, DWORD c, DWORD d) { (void)a; (void)b; (void)c; (void)d; return 0; }
static DWORD __stdcall bink7(DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f, DWORD g) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; return 0;
}
static void bink_install(void) {
    static const struct { const char* n; void* f; } b[] = {
        { "_BinkOpen@8", (void*)bink_open }, { "_BinkBufferOpen@16", (void*)bink4 }, { "_BinkBufferClose@4", (void*)bink1 },
        { "_BinkGetSummary@8", (void*)bink2 }, { "_BinkBufferSetDDPrimary@4", (void*)bink1 },
        { "_BinkBufferLock@4", (void*)bink1 }, { "_BinkBufferUnlock@4", (void*)bink1 },
        { "_BinkBufferBlit@12", (void*)bink3 }, { "_BinkNextFrame@4", (void*)bink1 }, { "_BinkSetIOSize@4", (void*)bink1 },
        { "_BinkSetSoundSystem@8", (void*)bink2 }, { "_BinkOpenMiles@4", (void*)bink1 },
        { "_BinkBufferSetOffset@12", (void*)bink3 }, { "_BinkDoFrame@4", (void*)bink1 },
        { "_BinkCopyToBuffer@28", (void*)bink7 }, { "_BinkWait@4", (void*)bink1 }, { "_BinkClose@4", (void*)bink1 },
        { "_BinkBufferCheckWinPos@12", (void*)bink3 },
    };
    (void)bink0;
    for (int i = 0; i < (int)(sizeof b / sizeof b[0]); i++) native32_redirect(b[i].n, b[i].f);
}

/* ---- the private registry --------------------------------------------------
 * What GTA2's installer and "gta2 manager.exe" would have written, with the
 * Direct3D DLLs chosen (the shipped GTA2.REG names the 3dfx Glide ones) and
 * the intro movies off. Written once; the game's own changes are kept. */
static const char k_registry[] =
    "REGEDIT4\n\n"
    "[HKEY_LOCAL_MACHINE\\SOFTWARE\\DMA Design Ltd\\GTA2]\n\n"
    "[HKEY_LOCAL_MACHINE\\SOFTWARE\\DMA Design Ltd\\GTA2\\Screen]\n"
    "\"videoname\"=\"dmavideo.dll\"\n\"rendername\"=\"d3ddll.dll\"\n"
    "\"videodevice\"=dword:00000001\n\"renderdevice\"=dword:00000001\n\"device\"=dword:00000000\n"
    "\"curr_dll_id\"=dword:00000000\n"
    "\"full_width\"=dword:00000280\n\"full_height\"=dword:000001e0\n"
    "\"window_width\"=dword:00000280\n\"window_height\"=dword:000001e0\n"
    "\"bit_depth\"=dword:00000010\n\"start_mode\"=dword:00000000\n\"tripple_buffer\"=dword:00000000\n"
    "\"gamma\"=dword:0000000a\n\"lighting\"=dword:00000001\n\"exploding_on\"=dword:00000001\n"
    "\"max_frame_rate\"=dword:00000001\n\"min_frame_rate\"=dword:00000000\n"
    "\"special_recognition\"=dword:00000001\n\"do_play_movie\"=dword:00000000\n\n"
    "[HKEY_LOCAL_MACHINE\\SOFTWARE\\DMA Design Ltd\\GTA2\\Option]\n"
    "\"Language\"=\"e\"\n\"text_speed\"=dword:00000003\n\n"
    "[HKEY_LOCAL_MACHINE\\SOFTWARE\\DMA Design Ltd\\GTA2\\Sound]\n"
    "\"do_3d_sound\"=dword:00000000\n\"CDMusicType\"=dword:00000000\n\"CDVol\"=dword:00000040\n\"SFXVol\"=dword:00000040\n\n"
    "[HKEY_LOCAL_MACHINE\\SOFTWARE\\DMA Design Ltd\\GTA2\\Player]\n\"plyrslot\"=dword:00000000\n\n"
    "[HKEY_LOCAL_MACHINE\\SOFTWARE\\DMA Design Ltd\\GTA2\\Network]\n\"PlayerName\"=\"Player\"\n\n"
    "[HKEY_LOCAL_MACHINE\\SOFTWARE\\DMA Design Ltd\\GTA2\\Control]\n"
    "\"0\"=dword:000000c8\n\"1\"=dword:000000d0\n\"2\"=dword:000000cb\n\"3\"=dword:000000cd\n"
    "\"4\"=dword:0000001d\n\"5\"=dword:0000001c\n\"6\"=dword:00000039\n\"7\"=dword:0000002c\n"
    "\"8\"=dword:0000002d\n\"9\"=dword:0000000f\n\"10\"=dword:00000038\n\"11\"=dword:00000036\n";

/* ---- diagnostics ---------------------------------------------------------- */

void recomp_not_lifted(uint32_t va) {
    fprintf(stderr, "\n[not-lifted] sub_%08X  (called from 0x%08X)\n", va, g_cur_func);
    recomp_dump_trace("not-lifted");
    native32_dump_icalls(8);
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 2);
}



static LONG CALLBACK crash(EXCEPTION_POINTERS* ep) {
    static volatile LONG once;
    EXCEPTION_RECORD* r = ep->ExceptionRecord;
    HMODULE hm;
    if ((r->ExceptionCode & 0xF0000000u) != 0xC0000000u) return EXCEPTION_CONTINUE_SEARCH;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)r->ExceptionAddress, &hm) && hm != GetModuleHandleA(NULL))
        return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedExchange(&once, 1)) { Sleep(5000); TerminateProcess(GetCurrentProcess(), 3); }
    fprintf(stderr, "\n=== fault 0x%08lX at %p, thread %lu ===\n", r->ExceptionCode, r->ExceptionAddress,
            GetCurrentThreadId());
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
        fprintf(stderr, "  %s of 0x%08X\n", r->ExceptionInformation[0] == 0 ? "read" :
                r->ExceptionInformation[0] == 1 ? "write" : "execute", (uint32_t)r->ExceptionInformation[1]);
    fprintf(stderr, "  in lifted sub_%08X, last native call %s\n", g_cur_func, g_cur_import);
    fprintf(stderr, "  eax=%08X ecx=%08X edx=%08X ebx=%08X esp=%08X ebp=%08X esi=%08X edi=%08X\n",
            g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi);
    native32_dump_icalls(12);
    recomp_trace_flush();
    TerminateProcess(GetCurrentProcess(), 3);
    return EXCEPTION_CONTINUE_SEARCH;
}

static DWORD WINAPI watchdog(LPVOID unused) {
    (void)unused;
    Sleep(g_watchdog_s * 1000);
    fprintf(stderr, "\n[watchdog] %lu s: in sub_%08X, last native call %s, %u indirect calls, %ld frames\n",
            g_watchdog_s, g_cur_func, g_cur_import, g_icall_count, present_frames);
    native32_dump_icalls(8);
    recomp_trace_flush();
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 4);
    return 0;
}

/* ---- --shot S FILE.bmp: the frame buffer the game presents ------------------ */
static DWORD g_shot_s[32];
static char g_shot_file[32][MAX_PATH];
static int g_shots;
static volatile LONG g_shot_due = -1;
static DWORD g_t0;

static void write_bmp(const char* file, const uint8_t* bits, int w, int h, int pitch) {
    DWORD stride = (w * 3 + 3) & ~3u;
    uint8_t* out = (uint8_t*)calloc(stride, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint16_t p = ((const uint16_t*)(bits + y * pitch))[x];
            uint8_t* o = out + (h - 1 - y) * stride + x * 3;
            o[0] = (uint8_t)((p & 31) * 255 / 31), o[1] = (uint8_t)((p >> 5 & 63) * 255 / 63), o[2] = (uint8_t)((p >> 11) * 255 / 31);
        }
    BITMAPINFOHEADER bh = { sizeof bh, w, h, 1, 24, BI_RGB };
    BITMAPFILEHEADER fh = { 0x4D42, (DWORD)(sizeof fh + sizeof bh + stride * h), 0, 0, sizeof fh + sizeof bh };
    FILE* f = fopen(file, "wb");
    if (f) {
        fwrite(&fh, sizeof fh, 1, f);
        fwrite(&bh, sizeof bh, 1, f);
        fwrite(out, stride * h, 1, f);
        fclose(f);
        printf("[shot] %.1fs frame %ld %dx%d -> %s\n", (GetTickCount() - g_t0) / 1000.0, present_frames, w, h, file);
    }
    free(out);
}

/* --compare S PATH: the first 3D frame after S drawn by both renderers,
 * PATH-soft.bmp (the software rasterizer, the game's 2D over it, at the
 * game's size) and PATH-gpu.bmp (gpu3d's picture at its size). */
static DWORD g_cmp_s;
static char g_cmp_path[MAX_PATH];
static int g_fps;   /* --fps: frames a second every 5 s */

static void write_compare(const uint8_t* bits, int w, int h, int pitch, const Surf* sh) {
    char p[MAX_PATH];
    uint16_t* px = (uint16_t*)malloc((size_t)w * h * 2);
    if (!px) return;
    for (int y = 0; y < h; y++) {
        const uint16_t* f = (const uint16_t*)(bits + (size_t)y * pitch);
        const uint16_t* s = (const uint16_t*)(sh->bits + (size_t)y * sh->pitch);
        for (int x = 0; x < w; x++) px[y * w + x] = f[x] == KEY16 ? s[x] : f[x];
    }
    _snprintf(p, sizeof p - 1, "%s-soft.bmp", g_cmp_path), p[sizeof p - 1] = 0;
    write_bmp(p, (const uint8_t*)px, w, h, w * 2);
    free(px);
    _snprintf(p, sizeof p - 1, "%s-gpu.bmp", g_cmp_path), p[sizeof p - 1] = 0;
    gpu3d_shot(p);
    printf("[compare] frame %ld -> %s\n", present_frames, p);
}

static long g_hor_late;   /* frames whose HUD found Hor+ still set (no second SetAmbient) */
static void fps_line(void) {
    static DWORD t0;
    static long f0, d0, n0;
    DWORD now = GetTickCount();
    if (!t0) { t0 = now, f0 = present_frames, d0 = d3d_draws, n0 = d3d_tris; return; }
    if (now - t0 < 5000) return;
    double s = (now - t0) / 1000.0, fr = present_frames - f0;
    printf("[fps] %.1fs: %.1f frames a second (%s, %.0f draws and %.0f triangles a frame; %ld frames without a HUD reset)\n", (now - g_t0) / 1000.0, fr / s,
           video_gpu && gpu3d_ready() ? gpu3d_adapter() : "software", fr ? (d3d_draws - d0) / fr : 0, fr ? (d3d_tris - n0) / fr : 0, g_hor_late);
    t0 = now, f0 = present_frames, d0 = d3d_draws, n0 = d3d_tris;
}

/* Hor+ (the remaster). Each player's three cameras (sub_00434E30, from the
 * mode: +0x68 width, +0x6C height, +0x70/+0x74 their halves) keep the
 * world's scale at +0xA8 as width * 16384 / 640: the view is as wide in the
 * world at any shape, so a wider screen sees less above and below (Vert-).
 * Hor+ makes it height * 16384 / 480 on a screen wider than 4:3 (the same at
 * 4:3): a wider screen sees more of the city at the sides.
 *
 * The view is the camera at +0x14C (*0x0066FCE0 while a frame is drawn); the
 * game copies +0x208 into it at each tick, before the frame. The HUD is drawn
 * after the world, in the same scene, by that same camera's scale: positions
 * laid out for 640 across, times the scale. So the scale is Hor+ from the
 * scene's start (d3d.c's BeginScene, after the tick) and the game's own again
 * at the HUD, which begins with the scene's second gbh_SetAmbient (the first
 * lights the world, before any draw): the HUD keeps its right side at the
 * screen's right edge. The game's struct is *0x006778F8, players at +4 (count
 * at +0x23); camera +0x90 is left alone. --classic-view skips all of it. */
static int g_hor_plus = 1;
static long g_scene_draws = -1;   /* d3d_draws at the scene's start; -1: no Hor+ scene */
static int g_wide;                /* a camera wider than 4:3 was found */
static int set_scale(int hor) {
    static const uint32_t cams[2] = { 0x14C, 0x208 };
    uint32_t game = MEM32(0x006778F8u);
    int changed = 0;
    g_wide = 0;
    if (!g_hor_plus || !game) return 0;
    int n = MEM8(game + 0x23);
    for (int i = 0; i < n && i < 6; i++) {
        uint32_t pl = MEM32(game + 4 + 4 * i);
        if (!pl) continue;
        for (int k = 0; k < 2; k++) {
            uint32_t c = pl + cams[k];
            int32_t w = (int32_t)MEM32(c + 0x68), h = (int32_t)MEM32(c + 0x6C);
            if (h <= 0 || w * 3 <= h * 4) continue;
            g_wide = 1;
            int32_t s = (int32_t)((int64_t)(hor ? h : w) * 16384 / (hor ? 480 : 640));
            if ((int32_t)MEM32(c + 0xA8) == s) continue;
            static int logged;
            if (hor && logged++ < 2)
                printf("[hor+] camera %08X %dx%d: scale %d -> %d\n", c, w, h, (int32_t)MEM32(c + 0xA8), s);
            MEM32(c + 0xA8) = (uint32_t)s;
            changed = 1;
        }
    }
    return changed;
}
static void hor_scene(void) { set_scale(1); g_scene_draws = g_wide ? d3d_draws : -1; }
void sub_00E01D50(void);   /* d3ddll's gbh_SetAmbient */
static void hook_set_ambient(void) {
    if (g_scene_draws >= 0 && d3d_draws > g_scene_draws) set_scale(0), g_scene_draws = -1;
    sub_00E01D50();
}
recomp_func_t recomp_lookup_manual(uint32_t va) {   /* the game calls d3ddll's gbh_* through pointers */
    return va == 0x00E01D50u ? hook_set_ambient : NULL;
}

static void on_present(const uint8_t* bits, int w, int h, int pitch, long frame) {
    (void)frame;
    if (set_scale(0)) g_hor_late++;   /* a frame without the HUD's SetAmbient: the game's scale for its tick */
    g_scene_draws = -1;
    if (g_fps) fps_line();
    const Surf* sh = d3d_compare_shadow();
    if (sh) write_compare(bits, w, h, pitch, sh);
    LONG due = g_shot_due;
    if (due < 0) return;
    if (video_gpu && gpu3d_ready()) {   /* the picture as gpu3d draws it, at its size */
        gpu3d_shot(g_shot_file[due]);
        printf("[shot] %.1fs frame %ld (gpu3d) -> %s\n", (GetTickCount() - g_t0) / 1000.0, present_frames, g_shot_file[due]);
    } else write_bmp(g_shot_file[due], bits, w, h, pitch);
    InterlockedExchange(&g_shot_due, -1);
}

static DWORD WINAPI compare_thread(LPVOID unused) {
    (void)unused;
    DWORD at = g_t0 + g_cmp_s * 1000, now = GetTickCount();
    if (at > now) Sleep(at - now);
    d3d_compare();
    return 0;
}

static DWORD WINAPI shot_thread(LPVOID unused) {
    (void)unused;
    for (int i = 0; i < g_shots; i++) {
        DWORD at = g_t0 + g_shot_s[i] * 1000, now = GetTickCount();
        if (at > now) Sleep(at - now);
        InterlockedExchange(&g_shot_due, i);
        for (int k = 0; k < 150 && g_shot_due >= 0; k++) Sleep(20);
        if (InterlockedExchange(&g_shot_due, -1) >= 0) printf("[shot] no frame presented in 3 s\n");
    }
    return 0;
}

/* ---- --key DIK@S[-E]: scripted input --------------------------------------
 * DirectInput is native32's synthetic keyboard (the game polls it); the same
 * key also goes to the window as WM_KEYDOWN/UP, posted, never SendInput
 * (that would type into the user's session). Held from S to E seconds, or
 * tapped for 150 ms. */
static struct { int dik; DWORD at, until; } g_keys[256];
static int g_nkeys;

static BOOL CALLBACK find_window(HWND w, LPARAM out) {
    DWORD pid;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(w)) { *(HWND*)out = w; return FALSE; }
    return TRUE;
}

static void key(int dik, int down) {
    HWND w = NULL;
    EnumWindows(find_window, (LPARAM)&w);
    native32_input_key(dik, down);
    if (w) {
        UINT vk = MapVirtualKeyA((UINT)dik & 0x7F, MAPVK_VSC_TO_VK);
        if (dik == 0xC8) vk = VK_UP; else if (dik == 0xD0) vk = VK_DOWN;
        else if (dik == 0xCB) vk = VK_LEFT; else if (dik == 0xCD) vk = VK_RIGHT;
        LPARAM lp = 1 | ((LPARAM)(dik & 0x7F) << 16) | (dik & 0x80 ? 1 << 24 : 0);
        PostMessageA(w, down ? WM_KEYDOWN : WM_KEYUP, vk, down ? lp : lp | 0xC0000000);
    }
    printf("[key] 0x%02X %s at %.1fs\n", dik, down ? "down" : "up", (GetTickCount() - g_t0) / 1000.0);
}

static DWORD WINAPI key_thread(LPVOID unused) {
    (void)unused;
    int down[256] = { 0 };
    for (;;) {
        DWORD now = GetTickCount() - g_t0;
        int left = 0;
        for (int i = 0; i < g_nkeys; i++) {
            if (down[i] < 2) left = 1;
            if (!down[i] && now >= g_keys[i].at) key(g_keys[i].dik, 1), down[i] = 1;
            if (down[i] == 1 && now >= g_keys[i].until) key(g_keys[i].dik, 0), down[i] = 2;
        }
        if (!left) return 0;
        Sleep(10);
    }
}

static int add_key(const char* spec) {
    const char* at = strchr(spec, '@');
    if (!at || g_nkeys >= 256) return 0;
    g_keys[g_nkeys].dik = (int)strtoul(spec, NULL, 0);
    char* e;
    double s = strtod(at + 1, &e), u = *e == '-' ? strtod(e + 1, NULL) : s + 0.15;
    g_keys[g_nkeys].at = (DWORD)(s * 1000), g_keys[g_nkeys].until = (DWORD)(u * 1000);
    g_nkeys++;
    return 1;
}

/* ---- the window, the keyboard and the pad (the remaster) -------------------
 * The game's window goes to pcrecomp's presenter (present_attach): F10's
 * menu, F11 and Alt+Enter, its place and the ini. gpu3d draws into it at its
 * size. With --classic the presenter draws the software frame
 * (present_show). Under the presenter's procedure, ours: the window's new
 * size for gpu3d, and the keyboard for the game. GTA2 reads the keyboard
 * through DirectInput, which native32 answers synthetically (a hidden test
 * desktop is never in front), so the window's key messages -- the real
 * keyboard's and the pad's (controller.ini, posted as keys) -- are pressed
 * there too. Scripted runs (--key) press them themselves. */
static int g_classic, g_live_keys = 1;
static uint8_t g_held[256];
enum { ID_CLASSIC = 1 };

static LRESULT CALLBACK host_wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) InterlockedExchange(&video_resized, 1);
        break;
    case WM_ERASEBKGND:
        if (!g_classic) return 1;   /* the swap chain covers it */
        break;
    case WM_KEYDOWN: case WM_KEYUP: case WM_SYSKEYDOWN: case WM_SYSKEYUP:
        if (g_live_keys && !(m == WM_KEYDOWN || m == WM_SYSKEYDOWN ? lp & 0x40000000 : 0)) {
            int dik = (int)(lp >> 16 & 0x7F) | (lp & 0x01000000 ? 0x80 : 0);
            if (wp == VK_RSHIFT || (wp == VK_SHIFT && (lp >> 16 & 0xFF) == 0x36)) dik = 0x36;
            g_held[dik] = m == WM_KEYDOWN || m == WM_SYSKEYDOWN;
            native32_input_key(dik, g_held[dik]);
        }
        if (m == WM_SYSKEYDOWN || m == WM_SYSKEYUP) return 0;   /* Alt is a control, not the window menu */
        break;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE)   /* nothing stays held behind another window */
            for (int k = 0; k < 256; k++) if (g_held[k]) g_held[k] = 0, native32_input_key(k, 0);
        break;
    }
    return CallWindowProcA(g_game_proc, h, m, wp, lp);
}

static void gta2_menu(void* menu) {
    AppendMenuA((HMENU)menu, MF_STRING | (g_classic ? MF_CHECKED : 0), ID_CLASSIC, "Classic software renderer (next start)");
}
static void gta2_command(int id) {
    if (id == ID_CLASSIC) present_ini_set_int("gta2", "classic", !present_ini_int("gta2", "classic", 0));
}
present_hooks present_title = {
    .name = "Grand Theft Auto 2", .section = "gta2", .shape_w = 16, .shape_h = 9, .menu = gta2_menu, .command = gta2_command,
};

/* The pad presses GTA2's own controls: the keys its Control settings name
 * (HKLM\...\GTA2\Control 0-11, DirectInput codes, which the game's
 * options screen changes). controller.ini is written from them on the
 * first run; edit it, or delete it to have it written again. */
static const char* dik_name(int dik) {
    static char out[8];
    switch (dik) {
    case 0xC8: return "UPARROW"; case 0xD0: return "DOWNARROW"; case 0xCB: return "LEFTARROW"; case 0xCD: return "RIGHTARROW";
    case 0x1D: case 0x9D: return "CTRL"; case 0x2A: case 0x36: return "SHIFT"; case 0x38: case 0xB8: return "ALT";
    case 0x1C: case 0x9C: return "ENTER"; case 0x39: return "SPACE"; case 0x0F: return "TAB"; case 0x01: return "ESCAPE";
    case 0x0E: return "BACKSPACE"; case 0xD2: return "INS"; case 0xD3: return "DEL"; case 0xC7: return "HOME";
    case 0xCF: return "END"; case 0xC9: return "PGUP"; case 0xD1: return "PGDN";
    }
    UINT vk = MapVirtualKeyA((UINT)dik & 0x7F, MAPVK_VSC_TO_VK);
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) { out[0] = (char)vk, out[1] = 0; return out; }
    if (vk >= VK_F1 && vk <= VK_F12) { sprintf(out, "F%u", vk - VK_F1 + 1); return out; }
    return "NONE";
}
static int g_print_pad;   /* --pad-defaults: print controller.ini's first text and stop */
static void pad_start(const char* reg) {
    static const char* const k_pad[12] = {   /* each control: the pad's inputs for it */
        "stick_up dpad_up", "stick_down dpad_down", "stick_left dpad_left", "stick_right dpad_right",
        "x rt", "a", "b lt", "lb", "rb", "y", "right_stick", "left_stick",
    };
    static const char* const k_what[12] = {
        "forward", "backward", "left", "right", "attack", "enter/exit a car", "jump / handbrake",
        "previous weapon", "next weapon", "special 1", "special 2", "special 3",
    };
    int dik[12] = { 0xC8, 0xD0, 0xCB, 0xCD, 0x1D, 0x1C, 0x39, 0x2C, 0x2D, 0x0F, 0x38, 0x36 };
    char line[256], text[4096];
    FILE* f = fopen(reg, "r");
    int in = 0;
    while (f && fgets(line, sizeof line, f)) {   /* [..\GTA2\Control] "N"=dword:XX */
        if (line[0] == '[') in = strstr(line, "\\GTA2\\Control]") != NULL;
        unsigned n, v;
        if (in && sscanf(line, "\"%u\"=dword:%x", &n, &v) == 2 && n < 12) dik[n] = (int)v;
    }
    if (f) fclose(f);
    int k = sprintf(text, "; GTA2's controls on an Xbox pad (from the game's Control settings)\n"
                          "; inputs: a b x y lb rb lt rt start back dpad_* stick_* left_stick right_stick\n"
                          "start = ESCAPE\n");
    for (int i = 0; i < 12; i++) {
        char ins[64];
        lstrcpynA(ins, k_pad[i], sizeof ins);
        for (char* t = strtok(ins, " "); t; t = strtok(NULL, " "))
            k += sprintf(text + k, "%s = %s%s ; %s\n", t, dik_name(dik[i]), "", k_what[i]);
    }
    if (g_print_pad) { fputs(text, stdout); return; }
    present_pad_keys(text);
}

static void window_made(HWND w) {
    g_wnd = w;
    printf("[host] the game's window %p\n", (void*)w);
    if (present_headless) return;
    g_game_proc = (WNDPROC)SetWindowLongPtrA(w, GWLP_WNDPROC, (LONG_PTR)host_wndproc);
    if (g_classic) return;   /* present_show takes it at the first frame */
    /* the first client size: 16:9 at 85% of the work area's height (the
     * presenter puts it back where it last was, or fullscreen) */
    RECT wa, r;
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
    int ch = (wa.bottom - wa.top) * 85 / 100;
    if (ch * 16 / 9 > (wa.right - wa.left) * 85 / 100) ch = (wa.right - wa.left) * 85 / 100 * 9 / 16;
    SetRect(&r, 0, 0, ch * 16 / 9, ch);
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    SetWindowLongA(w, GWL_STYLE, WS_OVERLAPPEDWINDOW | (GetWindowLongA(w, GWL_STYLE) & WS_VISIBLE));
    SetWindowPos(w, HWND_NOTOPMOST, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_FRAMECHANGED);
    present_attach(w);
    g_attached = 1;
    g_gpu3d.vsync = g_present.vsync;
    GetClientRect(w, &r);
    printf("[host] the window: %dx%d (F10 settings, F11 fullscreen)\n", (int)r.right, (int)r.bottom);
}

/* --res WxH: the game's own mode (its 3D, HUD and text are drawn at it),
 * written into the private registry's Screen settings. */
static void set_mode(const char* reg, int w, int h) {
    static const char* const keys[4] = { "\"full_width\"=", "\"full_height\"=", "\"window_width\"=", "\"window_height\"=" };
    FILE* f = fopen(reg, "rb");
    if (!f) return;
    static char buf[1 << 16], out[1 << 16];
    size_t n = fread(buf, 1, sizeof buf - 1, f), o = 0;
    fclose(f);
    buf[n] = 0;
    for (char* l = buf; *l; ) {
        char* e = strchr(l, '\n');
        size_t len = e ? (size_t)(e - l + 1) : strlen(l);
        int k;
        for (k = 0; k < 4 && strncmp(l, keys[k], strlen(keys[k])); k++) ;
        if (k < 4) o += sprintf(out + o, "%sdword:%08x\n", keys[k], k & 1 ? h : w);
        else memcpy(out + o, l, len), o += len;
        l += len;
    }
    if ((f = fopen(reg, "wb"))) fwrite(out, 1, o, f), fclose(f);
    dd_extra_mode(w, h);
}

/* ---- main ----------------------------------------------------------------- */

static void copy_in(const char* from_dir, const char* from, const char* to) {
    char a[MAX_PATH], b[MAX_PATH];
    _snprintf(a, MAX_PATH - 1, "%s\\%s", from_dir, from), a[MAX_PATH - 1] = 0;
    _snprintf(b, MAX_PATH - 1, "%s\\%s", g_map_dir, to), b[MAX_PATH - 1] = 0;
    CopyFileA(a, b, FALSE);
}

static int host_main(int argc, char** argv) {
    const char* game = "original\\GTA2";
    int run = 0, sound = 0, res_w = 0, res_h = 0;
    present_load_settings();
    g_classic = present_ini_int("gta2", "classic", 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    setvbuf(stdout, NULL, _IONBF, 0);
    for (int i = 1; i < argc; i++) {
        int n = recomp_trace_arg(argc, argv, i);
        if (n) { i += n - 1; continue; }
        if (!strcmp(argv[i], "--run")) run = 1;
        else if (!strcmp(argv[i], "--sound")) sound = 1;
        else if (!strcmp(argv[i], "--headless")) present_headless = 1;
        else if (!strcmp(argv[i], "--video-log")) video_log = 1;
        else if (!strcmp(argv[i], "--game") && i + 1 < argc) game = argv[++i];
        else if (!strcmp(argv[i], "--watchdog") && i + 1 < argc) g_watchdog_s = strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--shot") && i + 2 < argc && g_shots < 32) {
            g_shot_s[g_shots] = strtoul(argv[++i], NULL, 0);
            GetFullPathNameA(argv[++i], MAX_PATH, g_shot_file[g_shots++], NULL);
        }
        else if (!strcmp(argv[i], "--key") && i + 1 < argc) { if (!add_key(argv[++i])) return 1; }
        else if (!strcmp(argv[i], "--classic")) g_classic = 1;
        else if (!strcmp(argv[i], "--gpu")) g_classic = 0;
        else if (!strcmp(argv[i], "--fps")) g_fps = 1;
        else if (!strcmp(argv[i], "--classic-view")) g_hor_plus = 0;
        else if (!strcmp(argv[i], "--pad-defaults")) g_print_pad = 1;
        else if (!strcmp(argv[i], "--res") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &res_w, &res_h);
        else if (!strcmp(argv[i], "--gpu-size") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &video_gpu_w, &video_gpu_h);
        else if (!strcmp(argv[i], "--compare") && i + 2 < argc) {
            g_cmp_s = strtoul(argv[++i], NULL, 0);
            GetFullPathNameA(argv[++i], MAX_PATH - 16, g_cmp_path, NULL);
        }
        else if (present_arg(argc, argv, &i)) ;
        else if (!strcmp(argv[i], "--native-trace")) native32_trace_native = 1;
        else if (!strcmp(argv[i], "--callbacks")) native32_trace_callbacks = 1;
        else {
            printf("usage: gta2recomp [--run] [--headless] [--sound] [--game DIR] [--watchdog S]\n"
                   "                  [--classic | --gpu] [--res WxH] [--gpu-size WxH] [--fps]\n"
                   "                  [--shot S FILE.bmp] [--compare S PATH] [--key DIK@S[-E]] [--video-log]\n"
                   "                  [--scale NAME] [--fullscreen] [--vsync 0|1] [--no-pad]\n"
                   "                  [--native-trace] [--callbacks]\n");
            recomp_trace_help();
            return argv[i][1] == 'h' || argv[i][2] == 'h' ? 0 : 1;
        }
    }
    /* Muted unless --sound: the audio session (native32) and the mixer's own
     * output (GTA_AUDIO_MUTE: it still mixes, and GTA_AUDIO_DUMP records it). */
    if (!sound) SetEnvironmentVariableA("PCRECOMP_MUTE", "1"), SetEnvironmentVariableA("GTA_AUDIO_MUTE", "1");
    if (GetEnvironmentVariableA("NATIVE32_HEADLESS", NULL, 0)) present_headless = 1;
    video_gpu = !g_classic;
    g_live_keys = g_nkeys == 0;
    video_window_hook = window_made;
    d3d_scene_hook = hor_scene;
    if (!present_headless) present_dpi_aware();

    GetFullPathNameA(game, MAX_PATH, g_game_dir, NULL);
    GetFullPathNameA("work\\map", MAX_PATH, g_map_dir, NULL);
    CreateDirectoryA(g_map_dir, NULL);
    {   /* the modules as the loader maps them: the unwrapped exe and the DLLs */
        char work[MAX_PATH];
        GetFullPathNameA("work", MAX_PATH, work, NULL);
        copy_in(work, "gta2_unpacked.exe", "gta2.exe");
        copy_in(g_game_dir, "d3ddll.dll", "d3ddll.dll");
        copy_in(g_game_dir, "Dmavideo.dll", "dmavideo.dll");
    }
    {
        char p[MAX_PATH];
        _snprintf(p, MAX_PATH - 1, "%s\\d3ddll.dll", g_map_dir), p[MAX_PATH - 1] = 0;
        native32_hold_range(0x00E00000u, 0x4D000u);
        native32_hold_range(0x01000000u, 0x13000u);
        _snprintf(p, MAX_PATH - 1, "%s\\gta2.exe", g_map_dir), p[MAX_PATH - 1] = 0;
        native32_hold_image(p, EXE_BASE);
    }

    native32_init();
    {
        char reg[MAX_PATH];
        GetFullPathNameA("work\\gta2.reg", MAX_PATH, reg, NULL);
        if (GetFileAttributesA(reg) == INVALID_FILE_ATTRIBUTES) {
            FILE* f = fopen(reg, "w");
            if (f) fputs(k_registry, f), fclose(f);
        }
        /* The game's mode: --res, else [gta2] res in the ini, else (the GPU)
         * the offscreen picture's size headless and the monitor's in a
         * window; --classic keeps the original's 640x480. */
        if (res_w < 320 || res_h < 240) {
            char v[32];
            res_w = res_h = 0;
            if (present_ini_get("gta2", "res", "", v, sizeof v)) sscanf(v, "%dx%d", &res_w, &res_h);
            if (res_w < 320 || res_h < 240) {
                if (g_classic) res_w = 640, res_h = 480;
                else if (present_headless) res_w = video_gpu_w, res_h = video_gpu_h;
                else res_w = GetSystemMetrics(SM_CXSCREEN), res_h = GetSystemMetrics(SM_CYSCREEN);
                /* At most 1080 lines: the 3D is drawn at the window's size
                 * whatever the mode, and a bigger mode only makes the 2D the
                 * CPU keys and uploads each frame bigger (4K: 16 fps). */
                if (res_h > 1080) res_w = res_w * 1080 / res_h, res_h = 1080;
            }
        }
        set_mode(reg, res_w, res_h);
        printf("[host] the game's mode in play: %dx%d\n", res_w, res_h);
        if (!native32_registry(reg)) { fprintf(stderr, "cannot read %s\n", reg); return 1; }
        if (g_print_pad) { pad_start(reg); return 0; }
        if (!present_headless && g_live_keys) pad_start(reg);
    }
    mss_install();
    bink_install();
    native32_input_synthetic(1);
    present_hook = on_present;
    AddVectoredExceptionHandler(0, crash);
    printf("GTA2 recomp host\n  lifted functions in dispatch: %u\n", recomp_dispatch_count);
    if (native32_modules_map(g_map_dir, g_game_dir, g_mods, NMODS) != 1) {
        fprintf(stderr, "cannot map the modules from %s\n", g_map_dir);
        return 1;
    }
    int missing = native32_modules_bind(g_shims, (int)(sizeof g_shims / sizeof g_shims[0]));
    if (missing) fprintf(stderr, "warning: %d imports unresolved\n", missing);
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(uintptr_t)(EXE_BASE + MEM32(EXE_BASE + 0x3C));
    uint32_t entry = EXE_BASE + nt->OptionalHeader.AddressOfEntryPoint;
    if (!run) {
        printf("\n(dry run: mapped and bound; --run enters 0x%08X)\n", entry);
        return missing ? 1 : 0;
    }
    if (!SetCurrentDirectoryA(g_game_dir)) { fprintf(stderr, "cannot enter %s\n", g_game_dir); return 1; }
    g_t0 = GetTickCount();
    if (g_watchdog_s) CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
    if (g_shots) CloseHandle(CreateThread(NULL, 0, shot_thread, NULL, 0, NULL));
    if (g_cmp_path[0]) CloseHandle(CreateThread(NULL, 0, compare_thread, NULL, 0, NULL));
    if (g_nkeys) CloseHandle(CreateThread(NULL, 0, key_thread, NULL, 0, NULL));
    if (!native32_attach_imports(EXE_BASE)) return 1;
    printf("  entering 0x%08X\n\n", entry);
    native32_call_guest(entry, 0, NULL);
    printf("\nentry returned eax=%08X after %ld frames\n", g_eax, present_frames);
    return (int)g_eax;
}

/* Lifted code nests deeply on the host's C stack: 64 MB on a thread of its
 * own. The first thread is linked with 256 KB so its stack fits below
 * 0x00400000 (native32_hold_image). */
static int g_argc;
static char** g_argv;
static DWORD WINAPI host_thread(LPVOID unused) { (void)unused; return (DWORD)host_main(g_argc, g_argv); }

int main(int argc, char** argv) {
    DWORD code = 1;
    g_argc = argc, g_argv = argv;
    /* --headless: run again on a desktop of its own that is never shown (a
     * test VM, ssh's session 0); the 3D offscreen at --gpu-size. */
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--headless")) {
            int rc = native32_headless();
            if (rc >= 0) return rc;
            break;
        }
    HANDLE t = CreateThread(NULL, 64u << 20, host_thread, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!t) return 1;
    WaitForSingleObject(t, INFINITE);
    GetExitCodeThread(t, &code);
    return (int)code;
}
