/* The pedal firmware (tonex-one/nam-a2/fw) includes this path for the Cortex-M7 NAM engine. On the
 * Pi the same functions run on the vendored AArch64 NEON engine; this header adapts the one
 * difference the firmware can see. It clears `la0_layers[].wp` when it warms an engine in slices.
 * The NEON engine keeps those positions in its state, which the firmware clears as well, so the
 * field here is only a stand-in. */
#ifndef OPENRIG_PI_NAM_A2LITE_H
#define OPENRIG_PI_NAM_A2LITE_H

#define nam_a2lite_t nam_a2lite_core_t
#include "../../cortex-a76/a2lite/nam_a2lite.h"
#undef nam_a2lite_t

typedef struct nam_a2lite_t {
    union {
        nam_a2lite_core_t core;
        struct {
            float la0_hbuf[3 * (15 + NAM_A2LITE_MAX_BUFFER_SIZE)] __attribute__((aligned(32)));
            float la0_hout[NAM_A2LITE_MAX_BUFFER_SIZE];
            const nam_a2lite_weights_t *weights;
            nam_a2lite_state_t *state;
        };
    };
    struct { int wp; } la0_layers[24];
} nam_a2lite_t;

_Static_assert(__builtin_offsetof(nam_a2lite_t, state) == __builtin_offsetof(nam_a2lite_core_t, state),
               "NAM engine layout changed");

#define nam_a2lite_init(i, w, s)        (nam_a2lite_init)(&(i)->core, w, s)
#define nam_a2lite_set_weights(i, w)    (nam_a2lite_set_weights)(&(i)->core, w)
#define nam_a2lite_prewarm(i)           (nam_a2lite_prewarm)(&(i)->core)
#define nam_a2lite_process(i, a, b, n)  (nam_a2lite_process)(&(i)->core, a, b, n)

#endif
