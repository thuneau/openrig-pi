/* Every way from one of seven presets to another while a note plays: no gap, no click. Compare two engines by
 * running it with each. Usage: switch_test [slices of background work between blocks] */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pi_engine.h"
#include "pi_nam_full.h"
#include "pi_fx.h"
#include "preset_store.h"
#include "dsp.h"
#include "fx.h"
extern const rig_fx_t rig_fx; extern void pi_fx_native(int, const rig_fx_t *);
static int slices = 1, bad; static float keep[1200 * 24]; static double t;
static void play(int blocks) {
    int32_t in[PI_BLOCK], out[2 * PI_BLOCK];
    for (int b = 0; b < blocks; b++) {
        for (unsigned i = 0; i < PI_BLOCK; i++, t++) in[i] = (int32_t)((sin(t * 0.0144) + 0.3 * sin(t * 0.0288)) * 0.08 * 8388607.);
        pi_engine_process(in, out);
        for (int k = 0; k < slices; k++) if (!pi_engine_idle()) break;
        for (unsigned i = 0; i < PI_BLOCK; i++) if (b < 1200) { const float v = (float)(out[2 * i] / 8388608.0); if (!isfinite(v)) { puts("not a number"); exit(1); } keep[b * (int)PI_BLOCK + (int)i] = v; }
    }
}
static double rms(int a, int n) { double e = 0; for (int i = a * 24; i < (a + n) * 24; i++) e += (double)keep[i] * keep[i]; return sqrt(e / (n * 24)); }
static double kink(int from, int to) { double m = 0; for (int i = from * 24 + 2; i < to * 24; i++) m = fmax(m, fabs(keep[i] - 2.0 * keep[i - 1] + keep[i - 2])); return m; }
#define SET(s, b, m, ...) (preset_store_slot(s)->base.fx[b] = (fx_block_t){ 1, m, { __VA_ARGS__ } })
#define N 7
int main(int argc, char **argv) {
    static const char *name[N] = { "amp+chorus", "amp+delay+lush", "other amp", "drive last", "loaded effect", "split", "nam pedal" };
    if (argc > 1) slices = atoi(argv[1]);
    void *pool = aligned_alloc(64, PI_POOL_BYTES); if (!pi_engine_init(pool, PI_POOL_BYTES)) return 1;
    pi_fx_native(1, &rig_fx);
    static float a[PI_LITE_WEIGHTS], b[PI_LITE_WEIGHTS];
    memcpy(a, preset_store_cap(preset_store_slot(1)->base.nam1_cap_idx)->weights, sizeof a);
    if (pi_full_handle_crc(a, 0) && pi_capture_lite()) memcpy(a, pi_capture_lite(), sizeof a);
    memcpy(b, a, sizeof b); b[PI_LITE_WEIGHTS - 1] *= 0.7f;
    for (int s = 0; s < N; s++) {
        if (s) dsp_clone_slot(0, s);
        dsp_load_raw_weights_unit(s, 0, s == 2 ? b : a, PI_LITE_WEIGHTS, "amp");
        if (s == 5) dsp_load_raw_weights_unit(s, 1, b, PI_LITE_WEIGHTS, "second");
        if (s == 6) dsp_load_raw_weights_unit(s, 2, b, PI_LITE_WEIGHTS, "pedal");
        preset_v2_t *p = preset_store_slot(s);
        for (int k = 0; k < FX_NUM_BLOCKS; k++) p->base.fx[k].enabled = 0;
        if (s != 4) SET(s, FX_NAM1, 0, 64, 64, 127, 0);
    }
    SET(0, FX_MOD, 0, 40, 60, 60, 60); SET(0, FX_REVERB, 0, 60, 60, 30, 100);
    SET(1, FX_DELAY, 0, 60, 40, 40, 60); SET(1, FX_REVERB, 0, 60, 60, 40, 100); preset_store_slot(1)->fx_ext_p[FX_REVERB][2] = 1;
    SET(2, FX_REVERB, 0, 60, 60, 30, 100);
    SET(3, FX_REVERB, 0, 60, 60, 30, 100); SET(3, FX_X1, FXCAT_DRIVE << 3, 30, 64, 64, 0);
    SET(4, FX_X2, (FXCAT_EXT << 3) | FXEXT_LOADED, 60, 80, 127, 60); preset_store_slot(4)->fx_ext_p[FX_X2][2] = FX_EXT_LOADED + 1;
    SET(5, FX_NAM2, 0, 64, 64, 127, 0); preset_store_slot(5)->base.split.enabled = 1; preset_store_slot(5)->base.block_lane[FX_NAM1] = LANE_A; preset_store_slot(5)->base.block_lane[FX_NAM2] = LANE_B;
    SET(6, FX_DRIVE, FXCAT_DRIVE << 3, 64, 64, 64, 0); preset_store_slot(6)->fx_ext_p[FX_DRIVE][2] = FX_EXT_PED;
    pi_engine_command(PI_CMD_BYPASS, 0);
    for (int trails = 1; trails >= 0; trails--) {
        dsp_state()->trails_en = (uint8_t)trails;
        double calm[N], level[N];
        for (int s = 0; s < N; s++) { pi_engine_command(PI_CMD_PRESET, (unsigned)s + 1u); play(1200); play(1200); calm[s] = kink(600, 1200); level[s] = rms(600, 600); }
        double worst = 0; int gap = 0;
        for (int x = 0; x < N; x++) for (int y = 0; y < N; y++) if (x != y) {
            pi_engine_command(PI_CMD_PRESET, (unsigned)x + 1u); play(1200); play(1200);
            pi_engine_command(PI_CMD_PRESET, (unsigned)y + 1u); play(1200);
            const double r = kink(0, 1200) / fmax(calm[x], calm[y]); int run = 0, silent = 0;
            for (int k = 0; k + 6 <= 1200; k += 2) { run = rms(k, 6) < 0.05 * fmin(level[x], level[y]) ? run + 2 : 0; if (run > silent) silent = run; }
            if (r > worst) worst = r;
            if (silent > gap) gap = silent;
            if (r > 3.0 || silent > 60) printf("trails %d  %-15s -> %-15s corner %4.1f x, silent %3.0f ms\n", trails, name[x], name[y], r, silent * 0.5);
        }
        printf("trails %d: sharpest corner %.1f times that of playing on, longest silence %.0f ms\n", trails, worst, gap * 0.5);
        if (worst > 6 || gap > 120) bad = 1;
    }
    puts(bad ? "switch_test FAILED" : "switch_test: all good");
    return bad;
}
