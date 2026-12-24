/* One NAM engine slot that plays either size of an A2 capture. See the header it includes. */
#define PI_NAM_IMPL
#include <string.h>
#include "../deps/tone3000-embedded/engines/cortex-m7/a2lite/nam_a2lite.h"
#include "pi_nam_full.h"
#include "nam_loader.h"

extern const uint8_t pi_capture[], pi_capture_end[]; /* default_capture.S: Lite then Full, or empty */

#define HANDLE_MAGIC 0x4C4C5546u /* "FULL" */

const float *pi_capture_lite(void) {
    return (size_t)(pi_capture_end - pi_capture) == (PI_LITE_WEIGHTS + PI_FULL_WEIGHTS) * sizeof(float)
        ? (const float *)pi_capture : 0;
}
static const float *full_weights(void) {
    const float *l = pi_capture_lite();
    return l ? l + PI_LITE_WEIGHTS : 0;
}

void pi_full_handle(float w[PI_LITE_WEIGHTS]) {
    const uint32_t magic = HANDLE_MAGIC;
    memset(w, 0, PI_LITE_WEIGHTS * sizeof(float));
    memcpy(&w[0], &magic, 4);
    w[1] = 1.0f;
}
int pi_is_full_handle(const float *w) {
    uint32_t m;
    memcpy(&m, &w[0], 4);
    return m == HANDLE_MAGIC && w[1] == 1.0f && w[2] == 0.0f && w[3] == 0.0f;
}

int nam_loader_load(nam_a2lite_weights_t *dst, const float *w, int n) {
    if (n != PI_LITE_WEIGHTS) return -1;
    if (pi_is_full_handle(w)) {
        if (!full_weights()) return -1;
        dst->is_full = 1u;
        return nam_a2full_load_weights(&dst->full, full_weights(), PI_FULL_WEIGHTS);
    }
    dst->is_full = 0u;
    return nam_a2lite_load_weights(&dst->lite, w, n);
}

static void bind(nam_a2lite_t *i) {
    if (i->weights->is_full) { i->full.weights = &i->weights->full; i->full.state = &i->state->full; }
    else                     { i->lite.weights = &i->weights->lite; i->lite.state = &i->state->lite; }
}
void pi_nam_set_weights(nam_a2lite_t *i, const nam_a2lite_weights_t *w) {
    i->weights = w;
    bind(i);
    memset(i->lite.la0_hbuf, 0, sizeof i->lite.la0_hbuf);
    memset(i->full.la0_hbuf, 0, sizeof i->full.la0_hbuf);
}
void pi_nam_init(nam_a2lite_t *i, const nam_a2lite_weights_t *w, nam_a2lite_state_t *s) {
    i->state = s;
    memset(s, 0, sizeof *s);
    pi_nam_set_weights(i, w);
}
void pi_nam_process(nam_a2lite_t *i, const float *const *in, float *const *out, int n) {
    if (i->weights->is_full) nam_a2full_process(&i->full, in, out, n);
    else                     nam_a2lite_process(&i->lite, in, out, n);
}
void pi_nam_prewarm(nam_a2lite_t *i) {
    if (i->weights->is_full) nam_a2full_prewarm(&i->full);
    else                     nam_a2lite_prewarm(&i->lite);
}
