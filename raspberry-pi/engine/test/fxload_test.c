/* A real effect file through the loader, on the Pi's instruction set (qemu-aarch64): against the same effect compiled
 * in, damaged files, a preset of v0.22 and a stop. Usage: fxload_test phaser.rfx */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "pi_engine.h"
#include "pi_fx.h"
#include "dsp.h"
#include "fx.h"
#define CHECK(c, ...) do { if (!(c)) { printf("fxload_test: "); printf(__VA_ARGS__); puts(""); exit(1); } } while (0)
extern const rig_fx_t rig_fx; /* effects/phaser.c */
extern void pi_fx_native(int, const rig_fx_t *);
static void *take(uint32_t n) { void *p = mmap(0, PI_FX_MAX, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); (void)n; return p; }
static void give(void *p) { munmap(p, PI_FX_MAX); }
static void ready(void *p, uint32_t n) { __builtin___clear_cache((char *)p, (char *)p + n); }
static uint32_t now, seed = 7; static uint32_t seconds(void) { return now; }
static float play(int blocks, float *keep) {
    int32_t in[PI_BLOCK], out[2 * PI_BLOCK]; double e = 0;
    for (int b = 0; b < blocks; b++) {
        for (unsigned i = 0; i < PI_BLOCK; i++) { seed = seed * 1664525u + 1013904223u; in[i] = (int32_t)seed / 4096; }
        pi_engine_process(in, out); for (int k = 0; k < 3000 && pi_engine_idle(); k++) {} pi_fx_step();
        for (unsigned i = 0; i < 2 * PI_BLOCK; i++) { const double v = out[i] / 8388608.0; e += v * v; if (keep) keep[b * 2 * (int)PI_BLOCK + (int)i] = (float)v; }
    }
    return 10.0f * log10f((float)(e / (blocks * 2.0 * PI_BLOCK)) + 1e-14f);
}
static uint8_t model = (FXCAT_EXT << 3) | FXEXT_LOADED;
static void choose(int n) {
    const uint8_t e[4] = { 32, 42, (uint8_t)(FX_EXT_LOADED + n), 0 };
    dsp_set_fx_model(FX_MOD, model); dsp_set_fx_ext_p(-1, FX_MOD, e);
    dsp_set_fx_param(FX_MOD, 0, 90); dsp_set_fx_param(FX_MOD, 1, 95); dsp_set_fx_param(FX_MOD, 2, 127); dsp_set_fx_param(FX_MOD, 3, 60);
    dsp_set_fx_enable(FX_MOD, 1);
}
int main(int argc, char **argv) {
    static uint8_t f[PI_FX_MAX]; static float a[24000], b[24000], c[24000];
    FILE *q = argc > 1 ? fopen(argv[1], "rb") : 0; CHECK(q, "no file");
    const uint32_t n = (uint32_t)fread(f, 1, sizeof f, q); fclose(q);
    void *pool = aligned_alloc(64, PI_POOL_BYTES); CHECK(pi_engine_init(pool, PI_POOL_BYTES), "engine did not start");
    const pi_fx_io_t io = { .alloc = take, .release = give, .ready = ready, .seconds = seconds }; pi_fx_open(&io); while (pi_fx_step()) {}
    dsp_state()->bypass = 0; for (int k = 0; k < FX_NUM_BLOCKS; k++) dsp_set_fx_enable((uint8_t)k, 0);
    CHECK(!pi_fx_wrong(f, n) && pi_fx_put(1, f, n), "the file: %s", pi_fx_wrong(f, n));
    for (uint32_t i = 0; i < 200; i++) { const uint32_t at = (uint32_t)rand() % n; f[at] ^= 16; CHECK(pi_fx_wrong(f, n), "damage at %u isn't seen", at); f[at] ^= 16; }
    CHECK(pi_fx_wrong(f, n - 4) && pi_fx_wrong(f, 10), "too short");
    const rig_fx_t *x = pi_fx_get(1); CHECK(x && !strcmp(x->name, rig_fx.name) && !strcmp(x->knob[5].choices, rig_fx.knob[5].choices), "its text");
    pi_fx_native(2, &rig_fx);
    const float dry = play(400, 0);
    float *out[2] = { a, b };
    for (int k = 0; k < 2; k++) { choose(k + 1); play(3000, 0); CHECK(pi_fx_state(k + 1) == PI_FX_PLAYS, "it plays"); dsp_set_fx_enable(FX_MOD, 0); play(400, 0); seed = 99; dsp_set_fx_enable(FX_MOD, 1); play(1000, 0); play(500, out[k]); dsp_set_fx_enable(FX_MOD, 0); play(400, 0); }
    double d = 0, e = 0; for (int i = 0; i < 24000; i++) { d += (a[i] - b[i]) * (a[i] - b[i]); e += a[i] * a[i]; }
    printf("loaded against compiled in: %.1f dB; %.1f dB against %.1f without\n", 10 * log10(d / e + 1e-20), 10 * log10(e / 24000), dry);
    CHECK(d < e * 1e-6, "the same sound");
    seed = 99; play(1000, 0); play(500, c); d = 0; for (int i = 0; i < 24000; i++) d += (a[i] - c[i]) * (a[i] - c[i]);
    CHECK(d > 0.3 * e, "it does nothing: %.1f dB", 10 * log10(d / e + 1e-20));
    choose(1); play(2000, 0); CHECK(pi_fx_put(1, f, n), "replaced while it plays"); play(2000, 0); CHECK(pi_fx_state(1) == PI_FX_PLAYS, "the new one plays");
    { /* as v0.22 had it: a Stereo Chorus */
        static float o[24000]; double g = 0;
        dsp_set_fx_enable(FX_MOD, 0); play(400, 0); model = 0; choose(1); dsp_set_fx_enable(FX_MOD, 0); play(400, 0); seed = 99; dsp_set_fx_enable(FX_MOD, 1); play(1000, 0); play(500, o);
        for (int i = 0; i < 24000; i++) g += (a[i] - o[i]) * (a[i] - o[i]);
        printf("as in v0.22: %.1f dB\n", 10 * log10(g / e + 1e-20)); CHECK(g < e * 1e-6, "a preset of v0.22 sounds different");
        dsp_set_fx_enable(FX_MOD, 0); play(400, 0); model = (FXCAT_EXT << 3) | FXEXT_LOADED; choose(1);
    }
    CHECK(pi_fx_put(1, 0, 0), "removed"); play(400, 0); const float gone = play(400, 0); CHECK(fabsf(gone - dry) < 0.5f, "without it the signal passes: %.1f, %.1f", gone, dry);
    puts("fxload_test: passed");
    return 0;
}
