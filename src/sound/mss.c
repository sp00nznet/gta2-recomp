/*
 * mss32.dll for GTA2: the 55 _AIL_*@N imports, as stdcall functions over
 * GTA1's Miles shim (miles_shim.c) and its waveOut mixer (mixer.c).
 *
 * GTA2 also asks for Miles' 3D providers. A 3D sample here is a 2D one: it
 * plays at its volume, with no position or distance. ponytail: pan and
 * attenuate from AIL_set_3D_position against the listener when it matters.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include "miles_shim.h"
#include "mixer.h"

void native32_redirect(const char* name, void* fn);

void AIL_stream_ms_position(HSTREAM s, s32* total, s32* cur);
void AIL_set_stream_ms_position(HSTREAM s, s32 ms);
s32  AIL_stream_playback_rate(HSTREAM s);
void AIL_set_stream_playback_rate(HSTREAM s, s32 rate);
s32  AIL_stream_volume(HSTREAM s);

#define W __stdcall
typedef void* P;

static u32  W m_startup(void) { return AIL_startup(); }
static void W m_shutdown(void) { AIL_shutdown(); }
static s32  W m_waveOutOpen(P* d, P w, s32 id, P f) { return AIL_waveOutOpen(d, w, id, f); }
static void W m_waveOutClose(P d) { AIL_waveOutClose(d); }
static void W m_set_digital_master_volume(P d, s32 v) { AIL_set_digital_master_volume(d, v); }
static s32  W m_digital_handle_release(P d) { (void)d; return 1; }
static s32  W m_digital_handle_reacquire(P d) { (void)d; return 1; }
static s32  W m_set_preference(u32 n, s32 v) { (void)n; (void)v; return 0; }
static void W m_delay(s32 ticks) { Sleep((DWORD)(ticks * 1000 / 60)); }
static P    W m_mem_alloc_lock(u32 n) { return AIL_mem_alloc_lock(n); }
static void W m_mem_free_lock(P p) { AIL_mem_free_lock(p); }

static P    W m_allocate_sample_handle(P d) { return AIL_allocate_sample_handle(d); }
static void W m_release_sample_handle(P s) { AIL_release_sample_handle(s); }
static void W m_init_sample(P s) { AIL_init_sample(s); }
static void W m_set_sample_type(P s, s32 f, u32 fl) { AIL_set_sample_type(s, f, fl); }
static void W m_set_sample_address(P s, P a, u32 n) { AIL_set_sample_address(s, a, n); }
static void W m_set_sample_volume(P s, s32 v) { AIL_set_sample_volume(s, v); }
static void W m_set_sample_pan(P s, s32 v) { AIL_set_sample_pan(s, v); }
static void W m_set_sample_playback_rate(P s, s32 v) { AIL_set_sample_playback_rate(s, v); }
static void W m_set_sample_loop_count(P s, s32 v) { AIL_set_sample_loop_count(s, v); }
static void W m_set_sample_loop_block(P s, s32 a, s32 b) { (void)s; (void)a; (void)b; }
static void W m_start_sample(P s) { AIL_start_sample(s); }
static void W m_end_sample(P s) { AIL_end_sample(s); }
static u32  W m_sample_status(P s) { return (u32)AIL_sample_status(s); }

static P    W m_open_stream(P d, const char* f, s32 m) { return AIL_open_stream(d, f, m); }
static void W m_close_stream(P s) { AIL_close_stream(s); }
static void W m_start_stream(P s) { AIL_start_stream(s); }
static s32  W m_stream_status(P s) { return AIL_stream_status(s); }
static void W m_set_stream_loop_count(P s, s32 n) { AIL_set_stream_loop_count(s, n); }
static void W m_set_stream_volume(P s, s32 v) { AIL_set_stream_volume(s, v); }
static s32  W m_stream_volume(P s) { return AIL_stream_volume(s); }
static void W m_stream_ms_position(P s, s32* t, s32* c) { AIL_stream_ms_position(s, t, c); }
static void W m_set_stream_ms_position(P s, s32 ms) { AIL_set_stream_ms_position(s, ms); }
static s32  W m_stream_playback_rate(P s) { return AIL_stream_playback_rate(s); }
static void W m_set_stream_playback_rate(P s, s32 r) { AIL_set_stream_playback_rate(s, r); }

/* 3D: no providers, so the game takes its 2D path; the 3D calls still work
 * on 2D samples in case it does not. */
static u32  W m_enumerate_3D_providers(P* next, P* dest, char** name) { (void)next; (void)dest; (void)name; return 0; }
static s32  W m_open_3D_provider(P p) { (void)p; return 1; }   /* M3D_NOERR is 0 */
static void W m_close_3D_provider(P p) { (void)p; }
static void W m_set_3D_provider_preference(P p, const char* n, P v) { (void)p; (void)n; (void)v; }
static void W m_3D_provider_attribute(P p, const char* n, P v) { (void)p; (void)n; if (v) *(u32*)v = 0; }
static P    W m_allocate_3D_sample_handle(P p) { (void)p; return AIL_allocate_sample_handle(NULL); }
static void W m_release_3D_sample_handle(P s) { AIL_release_sample_handle(s); }
typedef struct { s32 format; P data; u32 len, rate; s32 bits, channels; u32 samples, block; P initial; } SoundInfo;
static u32  W m_set_3D_sample_info(P s, SoundInfo* i) {
    AIL_init_sample(s);
    AIL_set_sample_type(s, (i->bits == 16 ? 1 : 0) | (i->channels == 2 ? 2 : 0), i->bits == 16 ? 1 : 0);
    AIL_set_sample_address(s, i->data, i->len);
    AIL_set_sample_playback_rate(s, (s32)i->rate);
    return 1;
}
static void W m_start_3D_sample(P s) { AIL_start_sample(s); }
static void W m_end_3D_sample(P s) { AIL_end_sample(s); }
static u32  W m_3D_sample_status(P s) { return (u32)AIL_sample_status(s); }
static void W m_set_3D_sample_volume(P s, s32 v) { AIL_set_sample_volume(s, v); }
static void W m_set_3D_sample_loop_count(P s, u32 n) { AIL_set_sample_loop_count(s, (s32)n); }
static void W m_set_3D_sample_loop_block(P s, s32 a, s32 b) { (void)s; (void)a; (void)b; }
static void W m_set_3D_sample_playback_rate(P s, s32 r) { AIL_set_sample_playback_rate(s, r); }
static void W m_set_3D_sample_float_distances(P s, float a, float b, float c, float d) { (void)s; (void)a; (void)b; (void)c; (void)d; }
static void W m_set_3D_position(P o, float x, float y, float z) { (void)o; (void)x; (void)y; (void)z; }

#define R(n, f) native32_redirect(n, (void*)f)
void mss_install(void) {
    R("_AIL_startup@0", m_startup); R("_AIL_shutdown@0", m_shutdown);
    R("_AIL_waveOutOpen@16", m_waveOutOpen); R("_AIL_waveOutClose@4", m_waveOutClose);
    R("_AIL_set_digital_master_volume@8", m_set_digital_master_volume);
    R("_AIL_digital_handle_release@4", m_digital_handle_release);
    R("_AIL_digital_handle_reacquire@4", m_digital_handle_reacquire);
    R("_AIL_set_preference@8", m_set_preference); R("_AIL_delay@4", m_delay);
    R("_AIL_mem_alloc_lock@4", m_mem_alloc_lock); R("_AIL_mem_free_lock@4", m_mem_free_lock);
    R("_AIL_allocate_sample_handle@4", m_allocate_sample_handle);
    R("_AIL_release_sample_handle@4", m_release_sample_handle); R("_AIL_init_sample@4", m_init_sample);
    R("_AIL_set_sample_type@12", m_set_sample_type); R("_AIL_set_sample_address@12", m_set_sample_address);
    R("_AIL_set_sample_volume@8", m_set_sample_volume); R("_AIL_set_sample_pan@8", m_set_sample_pan);
    R("_AIL_set_sample_playback_rate@8", m_set_sample_playback_rate);
    R("_AIL_set_sample_loop_count@8", m_set_sample_loop_count);
    R("_AIL_set_sample_loop_block@12", m_set_sample_loop_block);
    R("_AIL_start_sample@4", m_start_sample); R("_AIL_end_sample@4", m_end_sample);
    R("_AIL_sample_status@4", m_sample_status);
    R("_AIL_open_stream@12", m_open_stream); R("_AIL_close_stream@4", m_close_stream);
    R("_AIL_start_stream@4", m_start_stream); R("_AIL_stream_status@4", m_stream_status);
    R("_AIL_set_stream_loop_count@8", m_set_stream_loop_count);
    R("_AIL_set_stream_volume@8", m_set_stream_volume); R("_AIL_stream_volume@4", m_stream_volume);
    R("_AIL_stream_ms_position@12", m_stream_ms_position);
    R("_AIL_set_stream_ms_position@8", m_set_stream_ms_position);
    R("_AIL_stream_playback_rate@4", m_stream_playback_rate);
    R("_AIL_set_stream_playback_rate@8", m_set_stream_playback_rate);
    R("_AIL_enumerate_3D_providers@12", m_enumerate_3D_providers);
    R("_AIL_open_3D_provider@4", m_open_3D_provider); R("_AIL_close_3D_provider@4", m_close_3D_provider);
    R("_AIL_set_3D_provider_preference@12", m_set_3D_provider_preference);
    R("_AIL_3D_provider_attribute@12", m_3D_provider_attribute);
    R("_AIL_allocate_3D_sample_handle@4", m_allocate_3D_sample_handle);
    R("_AIL_release_3D_sample_handle@4", m_release_3D_sample_handle);
    R("_AIL_set_3D_sample_info@8", m_set_3D_sample_info);
    R("_AIL_start_3D_sample@4", m_start_3D_sample); R("_AIL_end_3D_sample@4", m_end_3D_sample);
    R("_AIL_3D_sample_status@4", m_3D_sample_status);
    R("_AIL_set_3D_sample_volume@8", m_set_3D_sample_volume);
    R("_AIL_set_3D_sample_loop_count@8", m_set_3D_sample_loop_count);
    R("_AIL_set_3D_sample_loop_block@12", m_set_3D_sample_loop_block);
    R("_AIL_set_3D_sample_playback_rate@8", m_set_3D_sample_playback_rate);
    R("_AIL_set_3D_sample_float_distances@20", m_set_3D_sample_float_distances);
    R("_AIL_set_3D_position@16", m_set_3D_position);
}
