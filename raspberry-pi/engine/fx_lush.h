#ifndef FX_LUSH_H
#define FX_LUSH_H
#include "rig_fx.h"
enum { LUSH_HALL = 1, LUSH_PLATE, LUSH_ROOM, LUSH_BLOOM, LUSH_CHOIR, LUSH_SKY, LUSH_TYPES = 6 };
/* The fifth knob is the type's own: how long the bass rings, Bloom's swell or the Choir's vowel. */
enum { LUSH_DECAY, LUSH_DAMP, LUSH_MOD, LUSH_PRE, LUSH_OWN, LUSH_SHIMMER, LUSH_INTERVAL, LUSH_KNOBS };
#define LUSH_BYTES (1712u * 1024u)
float fx_lush_decay(int type, float knob);
extern const rig_fx_t fx_lush[LUSH_TYPES]; /* [type - 1] */
#endif
