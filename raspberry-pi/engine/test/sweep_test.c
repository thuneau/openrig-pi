/* The Pi's own modulation effects in the engine: chosen by a block's extra setting, beside the ordinary types,
 * several at a time, with type and preset changes that don't click. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pi_engine.h"
#include "dsp.h"
#include "fx_sweep.h"
static int bad, t;
#define CHECK(c, ...) do { if (!(c)) { bad++; printf("FAIL: " __VA_ARGS__); putchar('\n'); } } while (0)
static float out_l[8000 * PI_BLOCK], out_r[8000 * PI_BLOCK];
static void play(int blocks) { /* two tones */
    int32_t in[PI_BLOCK], out[2 * PI_BLOCK];
    for (int b = 0; b < blocks; b++) {
        for (unsigned i = 0; i < PI_BLOCK; i++, t++) in[i] = (int32_t)((sin(t * 0.0288) + 0.5 * sin(t * 0.101)) * 0.06 * 8388607.);
        pi_engine_process(in, out);
        for (int k = 0; k < 3000 && pi_engine_idle(); k++) {}
        for (unsigned i = 0; i < PI_BLOCK; i++) { const int k = b * (int)PI_BLOCK + (int)i; out_l[k] = (float)out[2 * i] / 8388608.0f; out_r[k] = (float)out[2 * i + 1] / 8388608.0f; if (!isfinite(out_l[k])) { CHECK(0, "not a number"); exit(1); } }
    }
}
static double rms(const float *x, int blocks) { double e = 0; for (int i = 0; i < blocks * (int)PI_BLOCK; i++) e += (double)x[i] * x[i]; return sqrt(e / (blocks * (int)PI_BLOCK)); }
static double kink(int blocks) { double m = 0; for (int i = 2; i < blocks * (int)PI_BLOCK; i++) m = fmax(m, fabs(out_l[i] - 2.0 * out_l[i - 1] + out_l[i - 2])); return m; }
static double apart(int blocks) { double e = 0; for (int i = 0; i < blocks * (int)PI_BLOCK; i++) e += pow(out_l[i] - out_r[i], 2); return sqrt(e / (blocks * (int)PI_BLOCK)); }
static const uint8_t TYPE[5] = { 0, 1, 0, 3, 2 };
static void mod(uint8_t blk, int kind, int type) {
    const uint8_t e[4] = { 0, 0, (uint8_t)kind, 0 };
    dsp_set_fx_model(blk, (uint8_t)(blk == FX_MOD ? type : (FXCAT_MOD << 3 | type)));
    dsp_set_fx_ext_p(-1, blk, e);
    dsp_set_fx_param(blk, 0, 70); dsp_set_fx_param(blk, 1, 70); dsp_set_fx_param(blk, 2, 64); dsp_set_fx_param(blk, 3, 80);
    dsp_set_fx_enable(blk, 1);
}
int main(void) {
    void *pool = aligned_alloc(64, PI_POOL_BYTES);
    if (!pi_engine_init(pool, PI_POOL_BYTES)) { puts("engine did not start"); return 1; }
    pi_out_set(0); pi_engine_command(PI_CMD_BYPASS, 0);
    for (int b = 0; b < FX_NUM_BLOCKS; b++) dsp_set_fx_enable((uint8_t)b, 0);
    play(1000); play(1000); const double plain = rms(out_l, 1000), calm = kink(1000);
    double own[5], ord[5];
    for (int k = 1; k <= SWEEP_TYPES; k++) {
        mod(FX_MOD, 0, TYPE[k]); play(1000); play(8000); ord[k] = rms(out_l, 8000); const double oa = apart(8000);
        mod(FX_MOD, k, TYPE[k]); play(400); CHECK(kink(400) < calm * 5 + 2e-4, "%s: a click when chosen: %f", fx_sweep[k - 1].name, kink(400));
        play(600); play(8000); own[k] = rms(out_l, 8000); const double sharp = kink(8000), wide = apart(8000);
        printf("%-16s level %+.1f dB, sides differ %.1f dB, sharpest corner %.6f (plain %.6f); ordinary type: %+.1f, %.1f\n", fx_sweep[k - 1].name,
               20 * log10(own[k] / plain), 20 * log10(wide / own[k]), sharp, calm, 20 * log10(ord[k] / plain), 20 * log10(oa / ord[k] + 1e-9));
        CHECK(fabs(20 * log10(own[k] / plain)) < (k == SWEEP_ENDLESS ? 8.0 : 3.0), /* two tones can lie between its peaks */ "%s changes the level", fx_sweep[k - 1].name);
        CHECK(fabs(wide - oa) > 0.01 * plain, "%s sounds like the ordinary type", fx_sweep[k - 1].name);
        CHECK(sharp < calm * 5 + 1e-4, "%s clicks: %f", fx_sweep[k - 1].name, sharp);
        dsp_set_fx_param(FX_MOD, 2, 0); play(800); play(200); CHECK(fabs(rms(out_l, 200) / plain - 1.0) < 0.05 && apart(200) < 1e-6, "%s at Mix 0 isn't the guitar", fx_sweep[k - 1].name);
        dsp_set_fx_enable(FX_MOD, 0); play(200); CHECK(kink(200) < calm * 5 + 2e-4, "a click when it goes off");
    }
    mod(FX_MOD, 1, 0); play(1000); play(4000); CHECK(fabs(rms(out_l, 4000) / ord[2] - 1.0) < 0.1, "a setting for another type changes this one");
    /* its own knobs, everything at its ends */
    for (int k = 1; k <= SWEEP_TYPES; k++) for (int m = 0; m < 64; m++) {
        const uint8_t e[4] = { m & 1 ? 127 : 1, m & 2 ? 127 : 1, (uint8_t)k, m & 4 ? 127 : 1 };
        mod(FX_MOD, k, TYPE[k]); dsp_set_fx_ext_p(-1, FX_MOD, e); dsp_set_fx_param(FX_MOD, 0, m & 8 ? 127 : 0); dsp_set_fx_param(FX_MOD, 1, m & 16 ? 127 : 0); dsp_set_fx_param(FX_MOD, 3, m & 32 ? 127 : 0); dsp_set_fx_param(FX_MOD, 2, 127);
        play(500); CHECK(rms(out_l, 500) < plain * 4.0, "%s is loud at %d: %f", fx_sweep[k - 1].name, m, rms(out_l, 500) / plain);
    }
    /* all four in a row, and a preset keeps them */
    static const uint8_t at[4] = { FX_MOD, FX_X1, FX_X2, FX_FILTER };
    for (int k = 1; k <= 4; k++) mod(at[k - 1], k, TYPE[k]);
    play(1000); CHECK(rms(out_l, 1000) < plain * 4.0, "four in a row are loud"); dsp_save_params_to_slot(2);
    for (int k = 1; k <= 4; k++) dsp_set_fx_enable(at[k - 1], 0);
    dsp_save_params_to_slot(3); play(500); dsp_select_slot(2); play(1500);
    for (int k = 1; k <= 4; k++) CHECK(dsp_state()->fx_ext_p[at[k - 1]][2] == k, "the preset forgot %d", k);
    for (int i = 0; i < 8; i++) { dsp_select_slot(2 + i % 2); play(700); CHECK(kink(700) < calm * 8 + 1e-3, "a preset change clicks: %f", kink(700)); }
    for (int i = 0; i < 600; i++) {
        const int k = rand() % 5; if (rand() % 4) mod(at[rand() % 4], k, k ? TYPE[k] : rand() % 5); else dsp_select_slot(rand() % 4);
        play(1 + rand() % 60); CHECK(rms(out_l, 1) < 1.0, "loud");
    }
    puts(bad ? "sweep_test FAILED" : "sweep_test: passed");
    return bad != 0;
}
