/* Both sizes of the test capture against TONE3000's double-precision reference, through the same
 * functions the firmware uses, in the block sizes it uses. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../deps/tone3000-embedded/engines/cortex-m7/a2lite/nam_a2lite.h"
#include "nam_loader.h"
#include "pi_nam_full.h"
#include A2_REF

enum { N = 96000 };
static float in[N], out[2][N]; static double ref[N];
static nam_a2lite_weights_t w[2]; static nam_a2lite_state_t st; static nam_a2lite_t inst;

int main(void) {
    int bad = 0;
    const float *lite = pi_capture_lite();
    if (!lite) { puts("nam_test: no capture in this build"); return 0; }
    float line[218] = { 0 }; unsigned rng = 7; int p = 0;
    for (int i = 0; i < N; i++) {
        if (i % 24000 == 0) for (int k = 0; k < 218; k++) { rng = rng * 1664525u + 1013904223u; line[k] = 0.6f * (float)(int)rng / 2147483648.0f; }
        int q = (p + 1) % 218; in[i] = line[p]; line[p] = 0.4985f * (line[p] + line[q]); p = q;
    }
    static float handle[PI_LITE_WEIGHTS]; uint32_t crc;
    pi_full_init(malloc(pi_full_bytes()));
    if (pi_full_store_weights(lite + PI_LITE_WEIGHTS, &crc)) { puts("store failed"); return 1; }
    pi_full_handle(handle, crc);
    for (int full = 0; full < 2; full++) {
        const float *rw = full ? lite + PI_LITE_WEIGHTS : lite;
        int cnt = full ? PI_FULL_WEIGHTS : PI_LITE_WEIGHTS;
        if (nam_loader_load(&w[full], full ? handle : lite, PI_LITE_WEIGHTS)) { puts("load failed"); return 1; }
        nam_a2lite_init(&inst, &w[full], &st); /* same slot for both: the switch must leave nothing behind */
        nam_a2lite_prewarm(&inst);
        a2_ref_t *r = a2_ref_create(full ? 8 : 3, rw, cnt); a2_ref_prewarm(r); a2_ref_process(r, in, ref, N);
        static const int sizes[] = { 48, 24, 48, 8, 17, 48 };
        for (int i = 0, k = 0; i < N; k++) {
            int n = sizes[k % 6]; if (n > N - i) n = N - i;
            const float *ip[1] = { in + i }; float *op[1] = { out[full] + i };
            nam_a2lite_process(&inst, ip, op, n); i += n;
        }
        double e = 0, s = 0; for (int i = 0; i < N; i++) { double d = out[full][i] - ref[i]; e += d * d; s += ref[i] * ref[i]; }
        double db = 10 * log10(e / s + 1e-30);
        printf("A2-%s against the reference: %.1f dB   level %.1f dBFS\n", full ? "Full" : "Lite", db, 10 * log10(s / N));
        if (db > -90) bad = 1;
        a2_ref_destroy(r);
    }
    double e = 0, s = 0; for (int i = 0; i < N; i++) { double d = out[0][i] - out[1][i]; e += d * d; s += (double)out[1][i] * out[1][i]; }
    printf("Lite differs from Full by %.1f dB\n", 10 * log10(e / s));
    puts(bad ? "nam_test: FAILED" : "nam_test: passed");
    return bad;
}
