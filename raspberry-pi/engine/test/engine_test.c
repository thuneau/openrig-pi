/* Runs the engine as the Pi's DSP core does and checks it. With a file name, also writes each
 * preset's stereo output (float32) so two builds can be compared. Usage: engine_test [out.raw] */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pi_engine.h"
#include "pi_nam_full.h"
#include "preset_store.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL " __VA_ARGS__); printf("\n"); } } while (0)
#define MS (48 / (int)PI_BLOCK)
#define SEC(s) ((int)((s) * 1000 * MS))

static uint32_t rng = 1u;
static float noise(void) { rng = rng * 1664525u + 1013904223u; return (float)(int32_t)rng / 2147483648.0f; }

/* A plucked string, like a clean guitar at input 1. */
static float line[600]; static int pos, len = 436;
static void pluck(int period, float amp) { len = period; for (int i = 0; i < len; i++) line[i] = amp * noise(); pos = 0; }
static float string_step(void) {
    int n = (pos + 1) % len;
    float y = line[pos];
    line[pos] = 0.4985f * (line[pos] + line[n]);
    pos = n;
    return y;
}
static long frame;
static void guitar(int32_t in[PI_BLOCK]) {
    static const int notes[4] = { 436, 291, 218, 327 };
    for (int i = 0; i < (int)PI_BLOCK; i++, frame++) {
        if (frame % 24000 == 0) pluck(notes[(frame / 24000) & 3], 0.25f);
        in[i] = (int32_t)(string_step() * 8388607.0f);
    }
}
static void idle(void) { for (int k = 0; k < 4 && pi_engine_idle(); k++) {} }

typedef struct { double sum; float peak, step; int clipped; } stats_t;
static float prev_l;
static void run(int blocks, int silent, stats_t *s, FILE *f) {
    int32_t in[PI_BLOCK], out[2 * PI_BLOCK];
    memset(s, 0, sizeof *s);
    for (int b = 0; b < blocks; b++) {
        if (silent) memset(in, 0, sizeof in); else guitar(in);
        pi_engine_process(in, out);
        idle();
        for (int i = 0; i < 2 * (int)PI_BLOCK; i++) {
            float v = (float)out[i] / 8388608.0f;
            if (fabsf(v) > s->peak) s->peak = fabsf(v);
            if (out[i] >= 8388607 || out[i] <= -8388608) s->clipped++;
            s->sum += (double)v * v;
            if (!(i & 1)) { float d = fabsf(v - prev_l); if (d > s->step) s->step = d; prev_l = v; }
            if (f) fwrite(&v, 4, 1, f);
        }
    }
    s->sum = 10.0 * log10(s->sum / (2.0 * PI_BLOCK * blocks) + 1e-20);
}

int main(int argc, char **argv) {
    FILE *f = argc > 1 ? fopen(argv[1], "wb") : NULL;
    void *pool = aligned_alloc(64, PI_POOL_BYTES);
    CHECK(pi_engine_init(pool, PI_POOL_BYTES) == 1, "engine did not start");
    pi_status_t st; stats_t s;
    pi_engine_status(&st);
    CHECK(st.nam_ready != 0, "NAM capture not loaded");
    CHECK((st.control & (1u << 10)) != 0, "must start in bypass");

    if (pi_capture_lite()) { /* presets 1 and 2: equal but for the capture and the name */
        preset_v2_t a = *preset_store_slot(0), b = *preset_store_slot(1);
        CHECK(!memcmp(a.base.fx, b.base.fx, sizeof a.base.fx) && !memcmp(a.base.chain_order, b.base.chain_order, sizeof a.base.chain_order) &&
              a.base.gain == b.base.gain && a.base.volume == b.base.volume && a.base.bass == b.base.bass && a.base.mid == b.base.mid &&
              a.base.treble == b.base.treble && a.base.route_mode == b.base.route_mode && !memcmp(&a.fx_tone, &b.fx_tone,
              offsetof(preset_v2_t, crc32) - offsetof(preset_v2_t, fx_tone)), "presets 1 and 2 are not set up alike");
        CHECK(!a.base.fx[FX_CAB1].enabled && !a.base.fx[FX_CAB2].enabled, "cab block on");
    }

    /* Bypass at full output level is the dry input, on both sides. */
    int32_t in[PI_BLOCK], out[2 * PI_BLOCK];
    pi_out_set(0);
    run(100 * MS, 0, &s, NULL);
    double err = 0;
    for (int b = 0; b < 200 * MS; b++) {
        guitar(in); pi_engine_process(in, out); idle();
        for (int i = 0; i < (int)PI_BLOCK; i++) for (int c = 0; c < 2; c++) {
            double e = fabs(out[2 * i + c] - in[i]); if (e > err) err = e;
        }
    }
    printf("bypass: largest error %.1f of 8388608\n", err);
    CHECK(err <= 2.0, "bypass is not transparent");
    pi_out_set(24);

    for (unsigned p = 1; p <= 4; p++) {
        pi_engine_command(PI_CMD_PRESET, p);
        run(SEC(0.3), 0, &s, NULL);
        CHECK(s.step < 0.2f, "preset %u: jump of %.3f while switching", p, s.step);
        run(SEC(3), 0, &s, f);
        pi_engine_status(&st);
        printf("preset %u  %-19s  %s  rms %6.1f dBFS  peak %.3f  blocks %02x\n", p, st.name, st.nam_ready == 2 ? "Full" : "Lite", s.sum, s.peak, st.control & 0xffu);
        if (pi_capture_lite()) CHECK(st.nam_ready == (p == 1 || p == 3 ? 2u : 1u), "preset %u plays the wrong size", p);
        CHECK(((st.control >> 8) & 3u) == p - 1u, "preset %u not active", p);
        CHECK(!(st.control & (1u << 10)), "preset %u still bypassed", p);
        CHECK(s.sum > -60.0 && s.sum < -8.0, "preset %u level %.1f", p, s.sum);
        CHECK(!s.clipped, "preset %u clipped", p);
        /* Off and on again: NAM and cab must change the sound, and nothing may jump. */
        for (unsigned op = PI_CMD_GATE; op <= PI_CMD_REVERB; op++) {
            pi_engine_command(op, 0); run(40 * MS, 0, &s, NULL);
            CHECK(s.step < 0.25f, "preset %u block %u off: jump %.3f", p, op, s.step);
            pi_engine_command(op, 1); run(40 * MS, 0, &s, NULL);
            CHECK(s.step < 0.25f, "preset %u block %u on: jump %.3f", p, op, s.step);
        }
        run(SEC(2), 0, &s, NULL);
        CHECK(!s.clipped && s.sum > -60.0, "preset %u all blocks on: %.1f dB", p, s.sum);
    }

    /* Random changes, faster than anyone could play them. */
    for (int k = 0; k < 1500; k++) {
        rng = rng * 1664525u + 1013904223u;
        unsigned op = (rng >> 8) % 12u, v = rng >> 20;
        v = op == PI_CMD_PRESET ? 1u + v % 4u : op == PI_CMD_LEVEL ? v % 17u : op == PI_CMD_MIX ? v % 128u : v & 1u;
        pi_engine_command(op, v);
        run(1 + (int)(v % 9u), 0, &s, NULL);
        CHECK(s.peak <= 0.51f, "random change %d: peak %.3f", k, s.peak);
    }
    pi_engine_command(PI_CMD_LEVEL, 8); pi_engine_command(PI_CMD_PRESET, 1);
    run(SEC(12), 1, &s, NULL);
    run(SEC(1), 1, &s, NULL);
    printf("silence after playing: rms %.1f dBFS\n", s.sum);
    CHECK(s.sum < -70.0, "noise with no input: %.1f dBFS", s.sum);
    if (f) fclose(f);
    printf(fails ? "engine_test: %d FAILED\n" : "engine_test: all passed\n", fails);
    return fails != 0;
}
