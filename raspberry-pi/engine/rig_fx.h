/* An effect in a file of its own. The Pi's own effects are written to this, and so are those that are loaded while
 * the Pi runs (effects/README.md): plain C that uses nothing but this header and the memory it is given. No global
 * variables, no library calls, no allocation. */
#ifndef RIG_FX_H
#define RIG_FX_H
#include <stdint.h>
#define RIG_FX_VERSION 1u
#define RIG_FX_KNOBS   8u
#define RIG_FX_BLOCK   48u /* never more samples in one call */
#define RIG_FX_LOADED_KNOBS 6u           /* a loaded effect has up to 6 of its own; Mix comes with every block */
#define RIG_FX_LOADED_BYTES (256u * 1024u) /* and up to this much memory */
typedef struct {
    const char *name;
    float lo, hi, normal; /* what the knob's ends and its first position mean, in `unit` */
    const char *unit;     /* "Hz" on the first knob makes it follow the tempo when the player wants that */
    uint32_t even;        /* 1: the same way on the knob is the same ratio (Hz), 0: the same difference */
    const char *choices;  /* "4|6|8": a list to pick from. The knob is 0, 1, 2...; lo and hi don't count */
} rig_fx_knob_t;
typedef struct {
    uint32_t version;     /* RIG_FX_VERSION */
    const char *name;     /* up to 23 characters */
    uint32_t bytes;       /* memory for one instance, 64-byte aligned, all zero before start */
    uint32_t knobs;
    rig_fx_knob_t knob[RIG_FX_KNOBS];
    /* Sets up zeroed memory. 48 kHz. */
    void (*start)(void *memory);
    /* n samples of stereo in, the effect alone out; n is the same every time and <= RIG_FX_BLOCK. Knobs are
     * in their units and may jump. in and out never overlap. */
    void (*process)(void *memory, const float *in_l, const float *in_r, float *out_l, float *out_r,
                    unsigned n, const float knob[RIG_FX_KNOBS]);
    const char *author;   /* up to 31 characters */
    const char *about;    /* one line, up to 119 characters */
} rig_fx_t;
#endif
