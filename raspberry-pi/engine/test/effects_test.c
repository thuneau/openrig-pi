/* Every effect type of the app's lists must do something to the sound: one that was left out of the
 * port passes the guitar through and nobody notices. Also: nothing explodes, and nothing is NaN. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pi_engine.h"
#include "dsp.h"
#include "freeze.h"
static double ph; static float amp; static int t;
static float str[400]; static int sp;
static uint32_t rng = 9;
static void play(int blocks, float *keep) {
    int32_t in[PI_BLOCK], out[2 * PI_BLOCK];
    for (int b = 0; b < blocks; b++) {
        for (unsigned i = 0; i < PI_BLOCK; i++, t++) { /* a plucked string, twice a second */
            if (t % 24000 == 0) for (int k = 0; k < 400; k++) { rng = rng * 1664525u + 1013904223u; str[k] = 0.4f * (float)(int32_t)rng / 2147483648.f; }
            const int q = (sp + 1) % 220; const float v = str[sp]; str[sp] = (t % 24000 < 12000 ? 0.498f : 0.45f) * (str[sp] + str[q]); sp = q;
            in[i] = (int32_t)(v * 8388607.f);
        }
        pi_engine_process(in, out);
        while (pi_engine_idle()) {}
        if (keep) for (unsigned i = 0; i < 2 * PI_BLOCK; i++) *keep++ = (float)(out[i] / 8388608.0);
    }
    (void)ph; (void)amp;
}
#define LEN 2400
static float dry[LEN * 2 * PI_BLOCK], wet[LEN * 2 * PI_BLOCK];
static void rewind_guitar(void) { t = 0; sp = 0; rng = 9; memset(str, 0, sizeof str); }
static const struct { const char *name; int cat, types; } LIST[] = {
    { "Gate", FXCAT_GATE, 3 }, { "Comp", FXCAT_COMP, 8 }, { "Drive", FXCAT_DRIVE, 7 }, { "EQ", FXCAT_EQ, 7 }, { "Filter", FXCAT_FILTER, 5 },
    { "Mod 1", FXCAT_MOD, 5 }, { "Mod 2", FXCAT_MOD2, 7 }, { "Pitch", FXCAT_PITCH, 8 }, { "Delay", FXCAT_DELAY, 8 }, { "Reverb", FXCAT_REVERB, 8 },
    { "Acoustic", FXCAT_ACOUSTIC, 6 }, { "Freeze", FXCAT_FREEZE, 4 }, { "Drive 2", FXCAT_DRIVE2, 6 }, { "Feedback", FXCAT_FEEDBACK, 8 }, { "Extended", FXCAT_EXT, 7 } };
int main(void) {
    void *pool = aligned_alloc(64, PI_POOL_BYTES);
    if (!pi_engine_init(pool, PI_POOL_BYTES)) { puts("engine did not start"); return 1; }
    dsp_state()->bypass = 0;
    for (int b = 0; b < FX_NUM_BLOCKS; b++) dsp_set_fx_enable((uint8_t)b, 0);
    play(4000, 0); rewind_guitar(); play(LEN, dry);
    double e = 0; for (int i = 0; i < LEN * 48; i++) e += dry[i] * dry[i];
    int bad = 0;
    for (unsigned c = 0; c < sizeof LIST / sizeof *LIST; c++) {
        printf("%-9s", LIST[c].name);
        for (int s = 0; s < LIST[c].types; s++) {
            dsp_set_fx_enable(FX_FILTER, 0);
            dsp_set_fx_model(FX_FILTER, (uint8_t)(LIST[c].cat << 3 | s));
            for (int k = 0; k < 4; k++) dsp_set_fx_param(FX_FILTER, (uint8_t)k, LIST[c].cat == FXCAT_GATE && k == 0 ? 127 : 95);
            if (LIST[c].cat == FXCAT_EQ && s >= 4) { /* the ones with bands of their own start flat */
                eq_ext_cfg_t q = { .level_cc = 64, .flags = 0x40 };
                for (int k = 0; k < EQ_EXT_MAX_BANDS; k++) q.bands[k] = (eq_ext_band_t){ (uint8_t)(20 + 10 * k), 100, 40 };
                dsp_set_eq_ext_block(-1, FX_FILTER, &q);
            }
            dsp_set_fx_enable(FX_FILTER, 1);
            rewind_guitar(); play(LEN / 2, 0);
            if (LIST[c].cat == FXCAT_FREEZE || LIST[c].cat == FXCAT_FEEDBACK) freeze_set_trigger(1); /* freeze, grabber and held feedback wait for their switch */
            rewind_guitar(); play(LEN, wet);
            freeze_set_trigger(0);
            double d = 0, w = 0; for (int i = 0; i < LEN * 48; i++) { if (!isfinite(wet[i])) { printf(" NOT A NUMBER"); bad++; break; } d += (wet[i] - dry[i]) * (wet[i] - dry[i]); w += wet[i] * wet[i]; }
            const double db = 10 * log10(d / e + 1e-12);
            printf(" %4.0f", db);
            const int none = LIST[c].cat == FXCAT_EXT && s == 0; /* the dynamic EQ is flat until its bands are set */
            if (db < -45 && !none) { printf(" <- NOTHING"); bad++; }
            if (10 * log10(w / e + 1e-12) > 24) { printf(" <- LOUD"); bad++; }
        }
        puts("");
    }
    dsp_set_fx_enable(FX_FILTER, 0);
    /* The same effect sounds the same in every one of the general blocks, the Pi's further ones too. */
    static const uint8_t SLOTS[] = { FX_SLOT_BLOCKS }, TYPE[] = { FXCAT_COMP << 3 | 2, FXCAT_DRIVE << 3 | 1, FXCAT_MOD2 << 3, FXCAT_DELAY << 3, FXCAT_REVERB << 3 | 5, FXCAT_EXT << 3 | 5, FXCAT_EQ << 3 | 5, FXCAT_FILTER << 3 | 1 };
    for (unsigned s = 0; s < sizeof SLOTS; s++) {
        fx_block_t clean[FX_NUM_BLOCKS]; memcpy(clean, dsp_state()->fx, sizeof clean); /* the limited types count switched off ones */
        for (unsigned k = 0; k < sizeof SLOTS; k++) dsp_set_fx_model(SLOTS[k], FXCAT_GATE << 3);
        for (unsigned ty = 0; ty < sizeof TYPE; ty++) {
            const uint8_t b = SLOTS[s];
            dsp_set_fx_model(b, TYPE[ty]); for (int k = 0; k < 4; k++) dsp_set_fx_param(b, (uint8_t)k, 80);
            dsp_set_fx_ext_p(-1, b, (const uint8_t[4]){ 20, 0, 0, 0 }); dsp_set_fx_out_vol(-1, b, 70);
            eq_ext_cfg_t q = { .level_cc = 64, .flags = 0x40 }; for (int k = 0; k < EQ_EXT_MAX_BANDS; k++) q.bands[k] = (eq_ext_band_t){ (uint8_t)(20 + 10 * k), (uint8_t)(30 + 8 * k), 40 };
            dsp_set_eq_ext_block(-1, b, &q); if (b != FX_EQ) dsp_set_eq_cut_block(-1, b, 40, 90, 0);
            rewind_guitar(); play(3 * LEN, 0); dsp_set_fx_enable(b, 1); rewind_guitar(); play(3 * LEN, 0); rewind_guitar(); play(LEN, wet); dsp_set_fx_enable(b, 0);
            dsp_set_eq_cut_block(-1, b, 0, 127, 0); dsp_set_fx_out_vol(-1, b, 64);
            static double base[sizeof TYPE]; double w = 0, d = 0; for (int i = 0; i < LEN * 48; i++) { w += wet[i] * wet[i]; d += (wet[i] - dry[i]) * (wet[i] - dry[i]); }
            w = 10 * log10(w / e + 1e-12); if (!s) base[ty] = w;
            if (d < 1e-4 * e || (fabs(w - base[ty]) > 1.5 && b != FX_EQ)) { printf("type %02x in block %u: %.1f dB, in the first block %.1f dB\n", TYPE[ty], b, w, base[ty]); bad++; }
        }
        for (unsigned k = 0; k < sizeof SLOTS; k++) dsp_set_fx_model(SLOTS[k], clean[SLOTS[k]].model);
    }
    for (int blk = FX_NAM1; blk <= FX_NAM2; blk++) for (int m = 1; m <= 16; m++) {
        dsp_set_fx_model((uint8_t)blk, (uint8_t)m); dsp_set_fx_enable((uint8_t)blk, 1); play(200, 0); rewind_guitar(); play(LEN / 4, wet);
        double d = 0; for (int i = 0; i < LEN / 4 * 48; i++) d += (wet[i] - dry[i]) * (wet[i] - dry[i]); if (d < 1e-4 * e) { printf("amp %d in block %d does nothing\n", m, blk); bad++; }
        dsp_set_fx_enable((uint8_t)blk, 0);
    }
    for (int blk = FX_CAB1; blk <= FX_CAB2; blk++) for (int m = 1; m <= 16; m++) {
        dsp_set_fx_model((uint8_t)blk, (uint8_t)m); dsp_set_fx_enable((uint8_t)blk, 1); play(200, 0); rewind_guitar(); play(LEN / 4, wet);
        double d = 0; for (int i = 0; i < LEN / 4 * 48; i++) d += (wet[i] - dry[i]) * (wet[i] - dry[i]); if (d < 1e-4 * e) { printf("cab %d in block %d does nothing\n", m, blk); bad++; }
        dsp_set_fx_enable((uint8_t)blk, 0);
    }
    printf(bad ? "effects_test: %d PROBLEMS\n" : "effects_test: passed\n", bad);
    return bad != 0;
}
