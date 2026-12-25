#ifndef FX_LUSH_H
#define FX_LUSH_H
#include "rig_fx.h"
enum { LUSH_HALL = 1, LUSH_PLATE = 2, LUSH_ROOM = 3, LUSH_TYPES = 3 };
enum { LUSH_DECAY, LUSH_DAMP, LUSH_MOD, LUSH_PRE, LUSH_BASS };
#define LUSH_BYTES (720u * 1024u)
float fx_lush_decay(int type, float knob);
extern const rig_fx_t fx_lush[LUSH_TYPES]; /* [type - 1] */
#endif
