/* An effect in a file of its own. This is meant to become the format for effects loaded while the Pi
 * runs, so an effect uses nothing but this header, plain C and the memory it is given: no global
 * variables, no library calls, no allocation. */
#ifndef RIG_FX_H
#define RIG_FX_H
#include <stdint.h>
#define RIG_FX_VERSION 1u
#define RIG_FX_KNOBS   8u
#define RIG_FX_BLOCK   48u /* never more samples in one call */
typedef struct {
    const char *name;
    float lo, hi, normal; /* what the knob's ends and its first position mean, in `unit` */
    const char *unit;
} rig_fx_knob_t;
typedef struct {
    uint32_t version;     /* RIG_FX_VERSION */
    const char *name;
    uint32_t bytes;       /* memory for one instance, 64-byte aligned, all zero before start */
    uint32_t knobs;
    rig_fx_knob_t knob[RIG_FX_KNOBS];
    /* Sets up zeroed memory. 48 kHz. */
    void (*start)(void *memory);
    /* n samples of stereo in, the effect alone out; n is the same every time and <= RIG_FX_BLOCK. Knobs are
     * in their units and may jump. */
    void (*process)(void *memory, const float *in_l, const float *in_r, float *out_l, float *out_r,
                    unsigned n, const float knob[RIG_FX_KNOBS]);
} rig_fx_t;
#endif
