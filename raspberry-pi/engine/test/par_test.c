/* The same music on one core and on two must give the same samples, bit for bit.
 * Usage: par_test <0 one core, 1 two> <out.raw>; run.sh compares the two files. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pi_engine.h"
#include "pi_nam_full.h"
#include "pi_par.h"
#include "preset_store.h"
#include "dsp.h"

/* A preset change does as much between two blocks as there is time for: here the clock stands still, so that both
 * runs do the same (linked with --wrap=board_cycles). */
uint32_t __wrap_board_cycles(void) { return 0u; }
static void *worker(void *p) { (void)p; pi_par_worker(); return 0; }
static uint32_t rng = 7u;
static uint32_t rnd(uint32_t n) { rng = rng * 1664525u + 1013904223u; return (rng >> 8) % n; }
static FILE *f;
static float ph, amp;
static void run(int blocks) {
    int32_t in[PI_BLOCK], out[2 * PI_BLOCK];
    for (int b = 0; b < blocks; b++) {
        for (int i = 0; i < (int)PI_BLOCK; i++) {
            static int t;
            if (t++ % 9000 == 0) amp = 0.4f;
            amp *= 0.9997f; ph += 0.011f; if (ph > 1.f) ph -= 2.f;
            in[i] = (int32_t)(ph * amp * 8388607.f);
        }
        pi_engine_process(in, out);
        for (int k = 0; k < 4 && pi_engine_idle(); k++) {}
        fwrite(out, 4, 2 * PI_BLOCK, f);
    }
}
static int shared(const char *what, int blocks) { /* how much of it went to the other core */
    uint32_t j = pi_par_jobs();
    run(blocks);
    j = pi_par_jobs() - j;
    fprintf(stderr, "  %-34s %3u%% of the blocks shared\n", what, (unsigned)(100u * j / (unsigned)blocks));
    return (int)j;
}
int main(int argc, char **argv) {
    int two = argc > 2 && argv[1][0] == '1', bad = 0;
    f = fopen(argv[2], "wb");
    void *pool = aligned_alloc(64, PI_POOL_BYTES);
    if (!pi_engine_init(pool, PI_POOL_BYTES)) return 1;
    if (two) { pthread_t t; pthread_create(&t, 0, worker, 0); while (!pi_par_on()) {} }

    /* Preset 1 gets a second capture: Full and Full with a capture built in, else Lite. */
    static float w[PI_LITE_WEIGHTS];
    memcpy(w, preset_store_cap(preset_store_slot(0)->base.nam1_cap_idx)->weights, sizeof w);
    dsp_load_raw_weights_unit(0, 1, w, PI_LITE_WEIGHTS, "second");
    pi_engine_command(PI_CMD_PRESET, 1);
    pi_engine_command(PI_CMD_LEVEL, 16);
    dsp_set_fx_enable(FX_NAM1, 1); dsp_set_fx_enable(FX_NAM2, 1);
    dsp_set_fx_param(FX_NAM2, 1, 40);
    run(400); /* warm */
#define NEED(x, n) do { if (two ? (x) < (n) : (x) != 0) { bad = 1; fprintf(stderr, "FAIL: not shared as it should be\n"); } } while (0)
    shared("in a row (one core)", 200);
    dsp_set_fx_out_vol(-1, FX_NAM2, 90); 
    dsp_set_fx_out_vol(-1, FX_NAM2, 64); run(100);
    dsp_set_fx_param(FX_NAM2, 2, 70); 
    dsp_set_fx_param(FX_NAM2, 3, 20); run(100);
    dsp_set_fx_param(FX_NAM2, 3, 0); run(200);

    split_cfg_t sp = dsp_state()->split;
    uint8_t lanes[FX_NUM_BLOCKS];
    memcpy(lanes, dsp_state()->block_lane, sizeof lanes);
    sp.enabled = 1;
    dsp_set_split_cfg(&sp, lanes); run(100);
    NEED(shared("split", 500), 490);
    sp.split_type = 1; lanes[FX_DELAY] = LANE_B; lanes[FX_DRIVE] = LANE_A; lanes[FX_EQ] = LANE_B;
    dsp_set_split_cfg(&sp, lanes);
    dsp_set_fx_enable(FX_DELAY, 1); dsp_set_fx_enable(FX_DRIVE, 1); dsp_set_fx_enable(FX_REVERB, 1);
    NEED(shared("split by pitch, more effects", 500), 480);
    dsp_set_fx_enable(FX_NAM1, 0); shared("capture in one path only", 200);
    dsp_set_fx_enable(FX_NAM1, 1);
    lanes[FX_NAM1] = LANE_B; dsp_set_split_cfg(&sp, lanes); shared("both captures in one path", 300);

    for (int k = 0; k < 400; k++) { /* anything goes */
        uint32_t v = rnd(128u), op = rnd(12u);
        uint8_t blk = (uint8_t)rnd(FX_NUM_BLOCKS);
        if (op < 3u) dsp_set_fx_enable(blk, (uint8_t)(v & 1u));
        else if (op < 6u) dsp_set_fx_param(blk, (uint8_t)rnd(4u), (uint8_t)v);
        else if (op == 6u) dsp_set_fx_out_vol(-1, blk, (uint8_t)v);
        else if (op == 7u) { sp.enabled = (uint8_t)(v & 1u); sp.split_type = (uint8_t)((v >> 1) & 1u); lanes[blk] = (uint8_t)rnd(4u); dsp_set_split_cfg(&sp, lanes); }
        else if (op == 8u) { uint8_t o[FX_NUM_BLOCKS]; memcpy(o, dsp_state()->chain_order, sizeof o);
                             uint8_t j = (uint8_t)rnd(FX_NUM_BLOCKS), t = o[blk]; o[blk] = o[j]; o[j] = t; dsp_set_chain_order(o); }
        else if (op == 9u) pi_engine_command(PI_CMD_PRESET, 1u + (v & 1u));
        else if (op == 10u) pi_engine_command(PI_CMD_BYPASS, v & 1u);
        else { if (two) pi_par_want((int)(v & 1u)); /* switched while it plays */
               dsp_set_fx_enable(FX_NAM1, 1); dsp_set_fx_enable(FX_NAM2, 1); }
        run(1 + (int)rnd(20u));
        rng = 7u + (uint32_t)k * 7919u; /* the same course either way */
    }
    fclose(f);
    fprintf(stderr, "  %u jobs in all\n", (unsigned)pi_par_jobs());
    return bad;
}
