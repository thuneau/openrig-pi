/* The lush reverbs in the engine: chosen by a block's extra setting, one or two at a time, with
 * type changes, preset changes and their tails. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pi_engine.h"
#include "dsp.h"
#include "fx_lush.h"
#define CHECK(c, ...) do { if (!(c)) { printf("lush_test: "); printf(__VA_ARGS__); puts(""); exit(1); } } while (0)
static uint32_t seed = 7;
static float peak_step;
/* Plays `blocks` (0.5 ms each) of a short noise burst or silence; the RMS of the output in dBFS. */
static float play(int blocks, int loud) {
    int32_t in[PI_BLOCK], out[2 * PI_BLOCK]; double e = 0; static float last;
    peak_step = 0;
    for (int b = 0; b < blocks; b++) {
        for (unsigned i = 0; i < PI_BLOCK; i++) { seed = seed * 1664525u + 1013904223u; in[i] = loud ? (int32_t)seed / 4096 : 0; }
        pi_engine_process(in, out);
        for (int k = 0; k < 3000 && pi_engine_idle(); k++) {}
        for (unsigned i = 0; i < 2 * PI_BLOCK; i++) { double v = out[i] / 8388608.0; CHECK(isfinite(v), "not a number"); e += v * v; }
        for (unsigned i = 0; i < PI_BLOCK; i++) { float v = (float)(out[2 * i] / 8388608.0), d = fabsf(v - last); last = v; if (d > peak_step) peak_step = d; }
    }
    return 10.0f * log10f((float)(e / (blocks * 2.0 * PI_BLOCK)) + 1e-14f);
}
static void reverb(int blk, int type, int alg, int decay) {
    const uint8_t e[4] = { 0, 0, (uint8_t)alg, 0 };
    dsp_set_fx_model((uint8_t)blk, (uint8_t)type);
    dsp_set_fx_ext_p(-1, (uint8_t)blk, e);
    dsp_set_fx_param((uint8_t)blk, 0, (uint8_t)decay); dsp_set_fx_param((uint8_t)blk, 1, 40);
    dsp_set_fx_param((uint8_t)blk, 2, 127); dsp_set_fx_param((uint8_t)blk, 3, alg == LUSH_SKY ? 0 : 127);
    dsp_set_fx_enable((uint8_t)blk, 1);
}
/* Seconds until the tail is 40 dB down. */
static float tail(void) {
    play(1000, 0); play(1000, 1);
    const float top = play(40, 0);
    for (int i = 1; i < 600; i++) if (play(40, 0) < top - 40.0f) return (float)i * 0.02f;
    return 99.0f;
}
int main(void) {
    __asm__ volatile("" ::: "memory");
    void *pool = aligned_alloc(64, PI_POOL_BYTES);
    CHECK(pi_engine_init(pool, PI_POOL_BYTES), "engine did not start");
    dsp_state_t *st = dsp_state();
    st->bypass = 0;
    for (int b = 0; b < FX_NUM_BLOCKS; b++) dsp_set_fx_enable((uint8_t)b, 0);
    play(200, 0);
    static const int type[LUSH_TYPES] = { 0, 5, 3, 6, 4, 7 };
    float t[LUSH_TYPES];
    for (int a = 1; a <= LUSH_TYPES; a++) {
        reverb(FX_REVERB, type[a - 1], a, 64);
        t[a - 1] = tail();
        const float want = fx_lush_decay(a, 64.0f / 127.0f) * 40.0f / 60.0f;
        printf("%-10s 40 dB in %.2f s (asked for %.2f)\n", fx_lush[a - 1].name, t[a - 1], want);
        CHECK(t[a - 1] > 0.45f * want && t[a - 1] < 1.4f * want + (a == LUSH_BLOOM ? 0.7f : 0.0f), "decay");
    }
    /* a setting meant for another type does nothing */
    reverb(FX_REVERB, 1, 1, 64); const float plain = tail(); reverb(FX_REVERB, 1, 0, 64); CHECK(fabsf(tail() - plain) < 0.05f, "Plate is not Lush Hall");
    /* hall and room together, the room in the filter's place */
    reverb(FX_REVERB, 0, 1, 64);
    reverb(FX_FILTER, (FXCAT_REVERB << 3) | 3, 3, 64);
    const float both = tail(); printf("hall and room together: 40 dB in %.2f s\n", both); CHECK(both > 0.8f * t[0] && both < 1.5f * t[0], "two at once");
    dsp_set_fx_enable(FX_FILTER, 0);
    /* turned off, the tail rings on; nothing jumps */
    play(1000, 1); const float before = play(20, 1); dsp_set_fx_enable(FX_REVERB, 0); const float ring = play(100, 0);
    CHECK(ring > before - 25.0f, "the tail rings on: %.1f after %.1f", ring, before);
    { /* Sky, everything up, for each interval: climbs, and still ends */
        for (int iv = 0; iv < 4; iv++) { reverb(FX_REVERB, 7, LUSH_SKY, 64); dsp_set_fx_param(FX_REVERB, 3, 127); dsp_set_rev_ext(-1, (uint8_t)iv); play(2000, 1); const float a = play(200, 1); CHECK(a < 6.0f, "sky is loud: %.1f", a); play(16000, 0); const float z = play(200, 0); CHECK(z < a - 25.0f, "sky doesn't end: %.1f after %.1f", z, a); }
    }
    /* every type after every other, in the middle of the sound */
    for (int i = 0; i < 400; i++) { const int a = rand() % (LUSH_TYPES + 1); reverb(FX_REVERB, a ? type[a - 1] : rand() % 8, a, rand() % 128); const float l = play(1 + rand() % 60, rand() % 2); CHECK(l < 6.0f, "loud: %.1f", l); }
    /* presets with and without it */
    reverb(FX_REVERB, 0, 1, 100); dsp_save_params_to_slot(0); reverb(FX_REVERB, 5, 2, 40); dsp_save_params_to_slot(1);
    for (int i = 0; i < 60; i++) { dsp_select_slot(i % 4); play(1 + rand() % 200, 1); }
    dsp_select_slot(0); play(2000, 1);
    CHECK(st->fx_ext_p[FX_REVERB][2] == 1, "the preset remembers it");
    dsp_set_fx_enable(FX_REVERB, 0); play(30000, 0); const float quiet = play(1000, 0); printf("silence afterwards: %.0f dBFS\n", quiet);
    puts("lush_test: passed");
    return 0;
}
