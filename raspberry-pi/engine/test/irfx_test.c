/* Reverbs from files in the whole engine: as loud as the others, two at once, decay, cuts, pre-delay, tails,
 * preset changes, a file that goes away. No core of its own here: the engine does all of it. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pi_engine.h"
#include "pi_ir.h"
#include "qspi_ro.h"
#include "dsp.h"
#define CHECK(c, ...) do { if (!(c)) { printf("irfx_test: "); printf(__VA_ARGS__); puts(""); exit(1); } } while (0)
static uint32_t seed = 7;
static uint32_t rnd(void) { return seed = seed * 1664525u + 1013904223u; }
static float corner, first; /* the sharpest corner, and when anything is heard first, in blocks */
static float play(int blocks, int loud) {
    int32_t in[PI_BLOCK], out[2 * PI_BLOCK]; double e = 0; static float a, b2;
    corner = 0; first = -1; static double ph;
    for (int b = 0; b < blocks; b++) {
        for (unsigned i = 0; i < PI_BLOCK; i++) { in[i] = loud == 1 ? (int32_t)rnd() / 4096 : loud == 2 ? (int32_t)(500000 * sin(ph)) : 0; ph += 2 * M_PI * 220 / 48000; }
        pi_engine_process(in, out);
        for (int k = 0; k < 3000 && pi_engine_idle(); k++) {}
        pi_ir_step();
        for (unsigned i = 0; i < 2 * PI_BLOCK; i++) { double v = out[i] / 8388608.0; CHECK(isfinite(v), "not a number"); e += v * v; if (first < 0 && fabs(v) > 1e-4) first = (float)b; }
        for (unsigned i = 0; i < PI_BLOCK; i++) { float v = (float)(out[2 * i] / 8388608.0), d = fabsf(v - 2 * a + b2); b2 = a; a = v; if (d > corner) corner = d; }
    }
    return 10.0f * log10f((float)(e / (blocks * 2.0 * PI_BLOCK)) + 1e-14f);
}
static void reverb(int blk, int type, int alg, int own, int decay, int cut, int low, int pre) {
    const uint8_t e[4] = { (uint8_t)low, (uint8_t)pre, (uint8_t)alg, (uint8_t)own };
    dsp_set_fx_model((uint8_t)blk, (uint8_t)type);
    dsp_set_fx_ext_p(-1, (uint8_t)blk, e);
    dsp_set_fx_param((uint8_t)blk, 0, (uint8_t)decay); dsp_set_fx_param((uint8_t)blk, 1, (uint8_t)cut);
    dsp_set_fx_param((uint8_t)blk, 2, 127); dsp_set_fx_param((uint8_t)blk, 3, 127);
    dsp_set_fx_enable((uint8_t)blk, 1);
}
static void add(int n, float secs, float decay, const char *name) { /* noise, as loud as the app makes a file (LEVEL in pi_ir.rs) */
    const uint32_t frames = (uint32_t)(secs * 48000), chunks = (frames + PI_IR_CHUNK - 1) / PI_IR_CHUNK, bytes = PI_IR_BYTES(chunks, 2);
    pi_ir_t *f = calloc(1, bytes);
    *f = (pi_ir_t){ PI_IR_MAGIC, 0, bytes, chunks, 2, decay, "", { 0 } }; strcpy(f->name, name);
    float *s = (float *)(f + 1); int16_t *p = (int16_t *)(s + 2 * chunks); double e = 0;
    for (uint32_t i = 0; i < 2 * chunks * PI_IR_CHUNK; i++) p[i] = (int16_t)((int32_t)rnd() / 65536);
    for (uint32_t k = 0; k < 2 * chunks; k++) { s[k] = powf(10.0f, -3.0f * (float)(k % chunks) * PI_IR_CHUNK / 48000.0f / decay); for (uint32_t i = 0; i < PI_IR_CHUNK; i++) e += pow(p[k * PI_IR_CHUNK + i] * s[k], 2); }
    for (uint32_t k = 0; k < 2 * chunks; k++) s[k] *= (float)(2.5 / sqrt(e / 2));
    f->crc = qspi_crc32((uint8_t *)f + 8, bytes - 8);
    for (uint32_t a = 0; a < bytes; a += 252) pi_ir_piece(a, (uint8_t *)f + a, bytes - a < 252 ? bytes - a : 252);
    CHECK(pi_ir_store(n, bytes, f->crc), "upload"); for (int i = 0; i < 2000; i++) pi_ir_step(); int w; CHECK(pi_ir_result(&w) == 2 && w == n, "store"); free(f);
}
static void *take(uint32_t n) { return aligned_alloc(64, (n + 63) & ~63u); }
int main(void) {
    void *pool = aligned_alloc(64, PI_POOL_BYTES);
    CHECK(pi_engine_init(pool, PI_POOL_BYTES), "engine did not start");
    const pi_ir_io_t io = { .alloc = take, .release = free }; pi_ir_open(&io);
    dsp_state_t *st = dsp_state(); st->bypass = 0;
    for (int b = 0; b < FX_NUM_BLOCKS; b++) dsp_set_fx_enable((uint8_t)b, 0);
    add(1, 2.5f, 2.0f, "Hall"); add(2, 9.9f, 8.0f, "Church"); add(3, 0.3f, 0.3f, "Room");
    play(200, 0);
    float sum = 0;
    static const int type[6] = { 0, 5, 3, 6, 4, 7 };
    for (int a = 1; a <= 6; a++) { reverb(FX_REVERB, type[a - 1], a, 0, 64, 40, 0, 0); play(6000, 1); const float l = play(2000, 1); if (a < 6) sum += l / 5; printf("lush %d: %.1f dB\n", a, l); }
    for (int n = 1; n < 4; n++) { reverb(FX_REVERB, 0, 7, n, 127, 127, 0, 0); play(20000, 1); const float l = play(4000, 1); printf("file %d: %.1f dB\n", n, l); CHECK(fabsf(l - sum) < 5.0f, "loudness: %.1f, the others %.1f", l, sum); }
    /* decay: 0.4 of a second to -12 dB as recorded (2 s), quicker turned down; the tail ends */
    reverb(FX_REVERB, 0, 7, 1, 127, 127, 0, 0); play(4000, 1); float top = play(40, 0); play(760, 0); float later = play(40, 0); printf("0.4 s later: %.1f dB\n", later - top); CHECK(later - top < -9 && later - top > -16, "decay");
    reverb(FX_REVERB, 0, 7, 1, 64, 127, 0, 0); play(4000, 1); top = play(40, 0); play(760, 0); later = play(40, 0); printf("Decay at half: %.1f dB\n", later - top); CHECK(later - top < -25, "decay turned down");
    reverb(FX_REVERB, 0, 7, 1, 127, 127, 0, 0); play(8000, 0); CHECK(play(400, 0) < -110, "it ends");
    /* pre-delay: 100 ms = 200 blocks */
    reverb(FX_REVERB, 0, 7, 1, 127, 127, 0, 1 + 50); play(1000, 0); play(400, 1); CHECK(fabsf(first - 200) < 6, "pre-delay: %.0f", first);
    play(8000, 0);
    /* cuts */
    reverb(FX_REVERB, 0, 7, 1, 127, 127, 0, 0); play(6000, 1); const float open = play(1000, 1), sharp = corner;
    reverb(FX_REVERB, 0, 7, 1, 127, 10, 127, 0); play(6000, 1); const float cut = play(1000, 1); printf("cuts: %.1f dB, corners %.4f of %.4f\n", cut - open, corner, sharp); CHECK(cut < open - 8 && corner < sharp / 5, "cuts");
    /* switched off with trails, it rings on; switched on and off and changed while a tone plays: no clicks */
    reverb(FX_REVERB, 0, 7, 1, 127, 127, 0, 0); play(4000, 2); const float on = play(20, 2), calm = corner; dsp_set_fx_enable(FX_REVERB, 0); play(200, 0); const float ring = play(100, 0); printf("rings on: %.1f after %.1f\n", ring, on); CHECK(ring > on - 20, "trails");
    float worst = 0; reverb(FX_REVERB, 0, 7, 1, 127, 127, 0, 0); play(3000, 2);
    for (int i = 0; i < 40; i++) { reverb(FX_REVERB, 0, 7, 1 + i % 3, 40 + i * 2, 127, 0, i % 5 * 20); play(100 + (int)(rnd() % 300u), 2); worst = fmaxf(worst, corner); }
    printf("sharpest corner %.5f, playing on %.5f\n", worst, calm); CHECK(worst < 0.004f, "clicks");
    /* two at once, and every other type in between */
    reverb(FX_FILTER, (FXCAT_REVERB << 3) | 0, 7, 3, 127, 127, 0, 0); CHECK(play(4000, 1) < 6, "two at once"); dsp_set_fx_enable(FX_FILTER, 0);
    for (int i = 0; i < 300; i++) { const int a = (int)(rnd() >> 8) % 8; if (a == 7) reverb(FX_REVERB, 0, 7, (int)(rnd() >> 8) % 5, rnd() >> 25, rnd() >> 25, rnd() >> 25, rnd() >> 25); else reverb(FX_REVERB, a ? type[a - 1] : 1, a, 0, 64, 40, 0, 0); CHECK(play(1 + (int)(rnd() % 80u), rnd() & 1) < 6, "loud"); }
    /* presets: kept, and nothing of the old one in the new one */
    reverb(FX_REVERB, 0, 7, 2, 100, 127, 0, 0); dsp_save_params_to_slot(0); reverb(FX_REVERB, 0, 7, 3, 127, 127, 0, 0); dsp_save_params_to_slot(1);
    for (int i = 0; i < 60; i++) { dsp_select_slot(i % 4); play(1 + (int)(rnd() % 200u), 1); }
    dsp_select_slot(0); play(2000, 1); CHECK(st->fx_ext_p[FX_REVERB][3] == 2, "the preset remembers its file");
    /* the file goes away while it plays, and comes back */
    CHECK(pi_ir_drop(2), "remove"); play(4000, 1); char nm[32]; float sec; uint32_t ch; CHECK(!pi_ir_info(2, nm, &sec, &ch) && play(400, 0) < -100, "removed: silent"); add(2, 1.0f, 1.0f, "New"); play(4000, 1); CHECK(play(400, 1) > -60, "back");
    puts("irfx_test: passed");
    return 0;
}
