/* The pedal firmware (tonex-one/nam-a2/fw) includes this path for the Cortex-M7 A2-Lite engine. On
 * the Pi the same names run a capture as A2-Lite or A2-Full, on the vendored AArch64 engines. The
 * weights say which: nam_loader_load() (pi_platform.c) fills one kind or the other.
 *
 * dsp.c reaches into three fields when it warms an engine in slices: it points `state` at the ring
 * state, clears that state by its size, and clears `la0_hbuf` and `la0_layers[].wp`. The first two
 * are real here. The head history is cleared by nam_a2lite_set_weights(), which it calls just before,
 * and the positions live in the state, so the last two are stand-ins. */
#ifndef OPENRIG_PI_NAM_A2LITE_H
#define OPENRIG_PI_NAM_A2LITE_H
#include <stdint.h>

#define nam_a2lite_t         nam_lite_core_t
#define nam_a2lite_state_t   nam_lite_core_state_t
#define nam_a2lite_weights_t nam_lite_core_weights_t
#include "../../cortex-a76/a2lite/nam_a2lite.h"
#undef nam_a2lite_t
#undef nam_a2lite_state_t
#undef nam_a2lite_weights_t
#include "../../cortex-a76/a2full/nam_a2full.h"

#if NAM_A2LITE_PREWARM_SAMPLES != NAM_A2FULL_PREWARM_SAMPLES
#error "The firmware warms both kinds with one sample count"
#endif

typedef struct {
    union { nam_lite_core_weights_t lite; nam_a2full_weights_t full; };
    uint32_t is_full;
} nam_a2lite_weights_t;

typedef union { nam_lite_core_state_t lite; nam_a2full_state_t full; } nam_a2lite_state_t;

typedef struct {
    nam_lite_core_t lite;
    nam_a2full_t    full;
    const nam_a2lite_weights_t *weights;
    nam_a2lite_state_t         *state;
    float la0_hbuf[1];
    struct { int wp; } la0_layers[24];
} nam_a2lite_t;

void pi_nam_set_weights(nam_a2lite_t *i, const nam_a2lite_weights_t *w);
void pi_nam_init(nam_a2lite_t *i, const nam_a2lite_weights_t *w, nam_a2lite_state_t *s);
void pi_nam_prewarm(nam_a2lite_t *i);
void pi_nam_process(nam_a2lite_t *i, const float *const *in, float *const *out, int n);

#ifndef PI_NAM_IMPL /* pi_nam.c calls the A2-Lite engine itself */
#define nam_a2lite_set_weights pi_nam_set_weights
#define nam_a2lite_init        pi_nam_init
#define nam_a2lite_prewarm     pi_nam_prewarm
#define nam_a2lite_process     pi_nam_process
#endif

#endif
