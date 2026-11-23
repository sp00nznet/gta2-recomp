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

static native32_shim_t g_shims[] = {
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

recomp_func_t recomp_lookup_manual(uint32_t va) { (void)va; return NULL; }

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

static void on_present(const uint8_t* bits, int w, int h, int pitch, long frame) {
    (void)frame;
    LONG due = g_shot_due;
    if (due < 0) return;
    write_bmp(g_shot_file[due], bits, w, h, pitch);
    InterlockedExchange(&g_shot_due, -1);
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

/* ---- main ----------------------------------------------------------------- */

static void copy_in(const char* from_dir, const char* from, const char* to) {
    char a[MAX_PATH], b[MAX_PATH];
    _snprintf(a, MAX_PATH - 1, "%s\\%s", from_dir, from), a[MAX_PATH - 1] = 0;
    _snprintf(b, MAX_PATH - 1, "%s\\%s", g_map_dir, to), b[MAX_PATH - 1] = 0;
    CopyFileA(a, b, FALSE);
}

static int host_main(int argc, char** argv) {
    const char* game = "original\\GTA2";
    int run = 0, sound = 0;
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
        else if (!strcmp(argv[i], "--native-trace")) native32_trace_native = 1;
        else if (!strcmp(argv[i], "--callbacks")) native32_trace_callbacks = 1;
        else {
            printf("usage: gta2recomp [--run] [--headless] [--sound] [--game DIR] [--watchdog S]\n"
                   "                  [--shot S FILE.bmp] [--key DIK@S[-E]] [--video-log]\n"
                   "                  [--native-trace] [--callbacks]\n");
            recomp_trace_help();
            return argv[i][1] == 'h' || argv[i][2] == 'h' ? 0 : 1;
        }
    }
    /* Muted unless --sound: the audio session (native32) and the mixer's own
     * output (GTA_AUDIO_MUTE: it still mixes, and GTA_AUDIO_DUMP records it). */
    if (!sound) SetEnvironmentVariableA("PCRECOMP_MUTE", "1"), SetEnvironmentVariableA("GTA_AUDIO_MUTE", "1");
    if (GetEnvironmentVariableA("NATIVE32_HEADLESS", NULL, 0)) present_headless = 1;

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
        if (!native32_registry(reg)) { fprintf(stderr, "cannot read %s\n", reg); return 1; }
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
    HANDLE t = CreateThread(NULL, 64u << 20, host_thread, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!t) return 1;
    WaitForSingleObject(t, INFINITE);
    GetExitCodeThread(t, &code);
    return (int)code;
}
