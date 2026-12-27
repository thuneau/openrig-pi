#ifndef FX_SWEEP_H
#define FX_SWEEP_H
#include "rig_fx.h"
enum { SWEEP_LUSH = 1, SWEEP_WIDE, SWEEP_JET, SWEEP_ENDLESS, SWEEP_TYPES = 4 };
/* The last three are the type's own: tone; voices, delay or stereo; delay, phase or direction. */
enum { SWEEP_RATE, SWEEP_DEPTH, SWEEP_BODY /* width or feedback */, SWEEP_TONE, SWEEP_OWN, SWEEP_OWN2, SWEEP_KNOBS };
#define SWEEP_BYTES (72u * 1024u)
extern const rig_fx_t fx_sweep[SWEEP_TYPES]; /* [type - 1] */
#endif
