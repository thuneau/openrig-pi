/* The NAM pedal: it plays its capture like a NAM amp does, changes presets without a gap or a click, keeps
 * its capture apart from the amps', and nothing breaks when everything happens at once. Also the output level. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pi_engine.h"
#include "pi_nam_full.h"
#include "preset_store.h"
#include "dsp.h"
static int bad, t, slices;
#define CHECK(c, ...) do { if (!(c)) { bad++; printf("FAIL: " __VA_ARGS__); putchar('\n'); } } while (0)
static uint32_t rng = 7u;
static uint32_t rnd(uint32_t n) { rng = rng * 1664525u + 1013904223u; return (rng >> 8) % n; }
static float keep[2000 * PI_BLOCK];
static float amp = 0.1f;
static void play(int blocks) { /* a low sine; the left output is kept */
    int32_t in[PI_BLOCK], out[2 * PI_BLOCK];
    for (int b = 0; b < blocks; b++) {
        for (unsigned i = 0; i < PI_BLOCK; i++, t++) in[i] = (int32_t)(sin(t * 0.0144) * amp * 8388607.);
        pi_engine_process(in, out);
        for (int k = 0; k < slices; k++) if (!pi_engine_idle()) break;
        for (unsigned i = 0; i < PI_BLOCK; i++) if (b < 2000) keep[b * (int)PI_BLOCK + (int)i] = (float)(out[2 * i] / 8388608.0);
    }
}
static double rms(int from, int blocks) {
    double e = 0; const int a = from * (int)PI_BLOCK, n = blocks * (int)PI_BLOCK;
    for (int i = 0; i < n; i++) e += (double)keep[a + i] * keep[a + i];
    return sqrt(e / n);
}
static double kink(int blocks) { /* the sharpest corner: a click shows here */
    double m = 0; for (int i = 2; i < blocks * (int)PI_BLOCK; i++) m = fmax(m, fabs(keep[i] - 2.0 * keep[i - 1] + keep[i - 2]));
    return m;
}
static void quiet(int slot) { /* a preset with nothing on */
    preset_v2_t *p = preset_store_slot(slot);
    for (int b = 0; b < FX_NUM_BLOCKS; b++) p->base.fx[b].enabled = 0;
}
static void pedal(int slot, uint8_t blk, int on) {
    preset_v2_t *p = preset_store_slot(slot);
    p->base.fx[blk] = (fx_block_t){ (uint8_t)on, FXCAT_DRIVE << 3, { 64, 64, 64, 0 } };
    p->fx_ext_p[blk][2] = FX_EXT_PED;
}
static void go(int slot) { pi_engine_command(PI_CMD_PRESET, (unsigned)slot + 1u); }

int main(int argc, char **argv) {
    const int rounds = argc > 1 ? atoi(argv[1]) : 600; /* how long "anything goes" goes on */
    void *pool = aligned_alloc(64, PI_POOL_BYTES);
    if (!pi_engine_init(pool, PI_POOL_BYTES)) { puts("engine did not start"); return 1; }
    static float a[PI_LITE_WEIGHTS], b[PI_LITE_WEIGHTS];
    memcpy(a, preset_store_cap(preset_store_slot(1)->base.nam1_cap_idx)->weights, sizeof a);
    if (pi_full_handle_crc(a, 0) && pi_capture_lite()) memcpy(a, pi_capture_lite(), sizeof a);
    memcpy(b, a, sizeof b);
    b[PI_LITE_WEIGHTS - 1] *= 0.5f; /* the same at half the level */
    slices = 100000;
    pi_out_set(0);
    for (int s = 0; s < 6; s++) { if (s) dsp_clone_slot(0, s); quiet(s); }
    for (int s = 0; s < 6; s++) dsp_load_raw_weights_unit(s, 0, a, PI_LITE_WEIGHTS, "amp");
    for (int s = 0; s < 6; s++) quiet(s);
    /* 1: capture on the amp. 2: on the pedal. 3: the other one on the pedal, another block. 4: both. */
    preset_store_slot(0)->base.fx[FX_NAM1] = (fx_block_t){ 1, 0, { 64, 64, 127, 0 } };
    CHECK(dsp_load_raw_weights_unit(1, 2, a, PI_LITE_WEIGHTS, "pedal a"), "pedal capture not taken");
    CHECK(dsp_load_raw_weights_unit(2, 2, b, PI_LITE_WEIGHTS, "pedal b"), "pedal capture not taken");
    CHECK(dsp_load_raw_weights_unit(3, 2, b, PI_LITE_WEIGHTS, "pedal b"), "pedal capture not taken");
    pedal(1, FX_DRIVE, 1); pedal(2, FX_X2, 1); pedal(3, FX_DRIVE, 1);
    preset_store_slot(3)->base.fx[FX_NAM1] = preset_store_slot(0)->base.fx[FX_NAM1];
    pi_engine_command(PI_CMD_BYPASS, 0);

    go(5); play(1000); go(0); play(1000); double amp1 = rms(800, 200);
    go(1); play(1000); double ped1 = rms(800, 200);
    printf("as an amp %.5f, as a pedal %.5f\n", amp1, ped1);
    CHECK(fabs(ped1 / amp1 * 1.00787 - 1.0) < 0.02, "the pedal doesn't sound like its capture"); /* the amp's 64 is +0.07 dB */
    play(400); double calm = kink(400);
    slices = 1; /* as slowly as the Pi's worst case */
    const char *what[] = { "a to b", "b to a", "a to a pedal and an amp", "back to a" };
    const int to[] = { 2, 1, 3, 1 };
    for (int i = 0; i < 4; i++) {
        go(to[i]); play(2000);
        int silent = 0, run = 0;
        for (int k = 0; k + 6 < 2000; k += 6) { run = rms(k, 6) < 0.02 * ped1 ? run + 6 : 0; if (run > silent) silent = run; }
        CHECK(silent <= 40, "a gap");
        const double k = kink(2000); play(400); calm = fmax(calm, kink(400)); /* the new preset may be the sharper sound */
        printf("%-26s silent %.0f ms, sharpest corner %.6f (playing on: %.6f)\n", what[i], silent * 0.5, k, calm);
        CHECK(k < calm * 3.0 + 2e-4, "a click");
    }
    /* on, off, another type and back, with no jump */
    static const uint8_t other[4] = { 0 }, ped[4] = { 0, 0, FX_EXT_PED, 0 };
    dsp_set_fx_enable(FX_DRIVE, 0); play(60); CHECK(kink(60) < calm * 6 + 1e-3, "a click when it goes off: %f", kink(60));
    play(400); CHECK(fabs(rms(200, 200) / (0.1 / sqrt(2)) - 1) < 0.2, "off isn't the plain guitar: %f", rms(200, 200));
    dsp_set_fx_enable(FX_DRIVE, 1); play(60); CHECK(kink(60) < calm * 6 + 1e-3, "a click when it comes on: %f", kink(60));
    play(400); CHECK(fabs(rms(200, 200) / ped1 - 1) < 0.03, "not back: %f", rms(200, 200));
    dsp_set_fx_ext_p(-1, FX_DRIVE, other); play(400); CHECK(fabs(rms(200, 200) / ped1 - 1) > 0.03, "still the capture");
    dsp_set_fx_ext_p(-1, FX_DRIVE, ped); play(400); CHECK(fabs(rms(200, 200) / ped1 - 1) < 0.03, "not the capture again");
    /* knobs */
    dsp_set_fx_param(FX_DRIVE, 3, 127); play(600); CHECK(fabs(rms(400, 200) / (0.1 / sqrt(2)) - 1) < 0.02, "all clean isn't the guitar: %f", rms(400, 200));
    dsp_set_fx_param(FX_DRIVE, 3, 0); dsp_set_fx_param(FX_DRIVE, 2, 0); play(600); CHECK(rms(400, 200) < 1e-5, "level 0 isn't silent");
    dsp_set_fx_param(FX_DRIVE, 2, 64);
    /* another capture while it plays, then none */
    CHECK(dsp_load_raw_weights_unit(1, 2, b, PI_LITE_WEIGHTS, "new"), "not taken"); dsp_reload_live_nam_unit(2);
    play(2000); CHECK(fabs(rms(1800, 200) / ped1 - 0.5) < 0.02, "the new capture isn't playing: %f", rms(1800, 200) / ped1);
    dsp_clear_ped(1); play(2000); CHECK(fabs(rms(1800, 200) / (0.1 / sqrt(2)) - 1) < 0.02, "without a capture it isn't the guitar");
    CHECK(preset_store_slot(1)->ped_cap1 == 0 && preset_store_slot(2)->ped_cap1 != 0, "cleared the wrong one");
    /* copies keep all three apart */
    CHECK(dsp_load_raw_weights_unit(3, 1, a, PI_LITE_WEIGHTS, "second amp"), "not taken");
    CHECK(dsp_clone_slot(3, 9), "no copy");
    const preset_v2_t *c = preset_store_slot(9);
    const int i1 = c->base.nam1_cap_idx, i2 = c->base.nam2_cap_idx, i3 = c->ped_cap1 - 1;
    CHECK(i1 != i2 && i1 != i3 && i2 != i3 && i3 >= 0, "two units on one capture: %d %d %d", i1, i2, i3);
    CHECK(!memcmp(preset_store_cap(i3)->weights, b, sizeof b) && !memcmp(preset_store_cap(i2)->weights, a, sizeof a), "wrong capture in the copy");
    preset_store_gc(); CHECK(preset_store_cap(i3)->valid, "tidied away while in use");

    /* output level: each step is half a dB, 0 is full scale */
    go(0); slices = 100; amp = 0.02f; play(1500); const double full = rms(1200, 200);
    pi_out_set(24); play(600); printf("output level -12 dB: %.2f dB\n", 20 * log10(rms(400, 200) / full));
    CHECK(fabs(20 * log10(rms(400, 200) / full) + 12) < 0.05, "the level is off");
    pi_out_set(PI_OUT_OFF); play(600); CHECK(rms(400, 200) == 0, "off isn't silent");
    for (unsigned v = 1; v <= 16; v++) { /* the number older versions know */
        pi_status_t st; pi_engine_command(PI_CMD_LEVEL, v); pi_engine_status(&st);
        CHECK(((st.control >> 12) & 31u) == v && fabs(20 * log10(v / 32.) + st.out_cut * 0.5) < 0.3, "old level %u is %u, %u half dB", v, (st.control >> 12) & 31u, st.out_cut);
    }

    /* anything goes */
    amp = 0.2f;
    for (int k = 0; k < rounds; k++) {
        const uint32_t op = rnd(14u); const int s = (int)rnd(10u);
        slices = 1 + (int)rnd(4u);
        if (op < 5u) go(s);
        else if (op == 5u) { dsp_load_raw_weights_unit(s, (int)rnd(3u), rnd(2u) ? a : b, PI_LITE_WEIGHTS, "x"); dsp_reload_live_nam_unit((int)rnd(3u)); }
        else if (op == 6u) dsp_clear_ped(s);
        else if (op == 7u) dsp_clone_slot(s, (int)rnd(10u));
        else if (op == 8u) dsp_set_fx_enable((uint8_t)rnd(FX_NUM_BLOCKS), (uint8_t)rnd(2u));
        else if (op == 9u) { const uint8_t d = rnd(2u) ? FX_DRIVE : FX_X2; dsp_set_fx_model(d, FXCAT_DRIVE << 3); dsp_set_fx_ext_p(-1, d, rnd(3u) ? ped : other); }
        else if (op == 10u) dsp_set_fx_param(FX_DRIVE, (uint8_t)rnd(4u), (uint8_t)rnd(128u));
        else if (op == 11u) dsp_clear_slot(s);
        else if (op == 12u) dsp_save_params_to_slot(dsp_state()->active_slot);
        const int n = (int)rnd(300u);
        play(n);
        for (int i = 0; i < n * (int)PI_BLOCK; i++) if (!isfinite(keep[i])) { CHECK(0, "not a number"); break; }
        for (int q = 0; q < 10; q++) {
            const preset_v2_t *p = preset_store_slot(q);
            const uint8_t x = p->base.nam1_cap_idx, y = p->base.nam2_cap_idx, z = preset_ped_cap(p->ped_cap1);
            if (z != DSP_CAP_NONE && (z == x || z == y || !preset_store_cap(z)->valid)) { CHECK(0, "preset %d shares the pedal's capture", q); k = rounds; break; }
        }
    }
    puts(bad ? "ped_test FAILED" : "ped_test: all good");
    return bad != 0;
}
