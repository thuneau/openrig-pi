/* Three effects with a fault each, for the tests: BAD 1 crashes after a second, 2 takes far too long, 3 never returns.
 * build.py takes no -D: the tests write BAD in front. */
#include "rig_fx.h"
typedef struct { unsigned n; float x; } state_t;
static void start(void *m) { (void)m; }
static void process(void *m, const float *il, const float *ir, float *ol, float *or_, unsigned n, const float *knob) {
    state_t *s = (state_t *)m;
    (void)knob;
    for (unsigned i = 0; i < n; i++) { ol[i] = il[i]; or_[i] = ir[i]; }
    if (++s->n < 2000u) return;
#if BAD == 1
    s->x = *(volatile float *)0x7F00000000000ull; /* nothing there */
#elif BAD == 2
    for (volatile unsigned i = 0; i < 300000u; i++) {}
#else
    for (;;) __asm__ volatile("");
#endif
}
const rig_fx_t rig_fx = { RIG_FX_VERSION, BAD == 1 ? "Crash" : BAD == 2 ? "Slow" : "Hang", sizeof(state_t), 0, { { 0 } }, start, process, "test", "" };
