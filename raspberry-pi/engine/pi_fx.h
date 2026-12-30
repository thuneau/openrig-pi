/* Effects that are loaded while the Pi runs. A file (effects/build.py) holds an effect's code; the Pi keeps up to
 * PI_FX_COUNT of them, numbered, as fx/1.rfx ... on the card. A preset names one by its number.
 *
 * It is real code and can do anything the Pi can, so only a paired app may install one (remote.h). What goes wrong by
 * mistake is caught: an effect that crashes or takes too long is stopped and its block passes the signal on, and one
 * that hangs the Pi is left out at the next start. */
#ifndef PI_FX_H
#define PI_FX_H
#include <stddef.h>
#include <stdint.h>
#include "rig_fx.h"
#ifdef __cplusplus
extern "C" {
#endif
#define PI_FX_COUNT 50
#define PI_FX_MAX   (256u * 1024u) /* bytes of a file */
enum { PI_FX_NONE, PI_FX_READY /* never played since the start */, PI_FX_ASKS /* wants to */, PI_FX_PLAYS,
       PI_FX_CRASHED, PI_FX_SLOW, PI_FX_ASIDE /* the Pi hung while it was new */ };

/* ---- core 0 */
typedef struct {
    uint32_t (*size)(int file);                                 /* 0 = there is none */
    int  (*read)(int file, void *to, uint32_t n);
    void *(*alloc)(uint32_t bytes);                             /* whole pages that can be made executable */
    void (*release)(void *memory);
    void (*ready)(void *memory, uint32_t bytes);                /* now it is code */
    int  (*mark)(const uint8_t *files, unsigned n);             /* remembers over a restart what is being tried; none = forget */
    int  (*marked)(uint8_t *files, unsigned most);              /* what was being tried when the Pi stopped */
    uint32_t (*seconds)(void);
    void (*hung)(int file);                                     /* the engine's core is stuck in it, and it is marked: restart */
    int  keeps;
} pi_fx_io_t;
void pi_fx_open(const pi_fx_io_t *io);
int  pi_fx_step(void);                      /* one piece of work; 0 = nothing to do */
const char *pi_fx_wrong(const uint8_t *file, uint32_t bytes); /* 0 = a sound file */
int  pi_fx_put(int file, const uint8_t *d, uint32_t bytes);   /* in the place of what was there; 0 bytes = none. 1 = done */
int  pi_fx_again(int file);                 /* after CRASHED, SLOW or ASIDE */

/* ---- the engine's core */
void pi_fx_init(void *mem, unsigned slots); /* slots * (RIG_FX_LOADED_BYTES + RIG_FX_LOADED_MORE), 64-byte aligned */
void pi_fx_block(void);                     /* once per block */
void pi_fx_clear(int slot);                 /* starts anew when it plays next */
/* The effect alone; knob: its own knobs' positions, 0 to 127. hz: the first knob's value when it follows the tempo, else 0.
 * 0 = it doesn't play: not there, stopped or still starting. */
int  pi_fx_play(int slot, int file, const float *l, const float *r, float *ol, float *or_, unsigned n, const uint8_t knob[RIG_FX_LOADED_KNOBS], float hz, float bpm, float beat);
uint32_t pi_fx_serial(void);
int  pi_fx_state(int file);
const rig_fx_t *pi_fx_get(int file);        /* valid until the next block */
const char *pi_fx_shows(int file);          /* its meters' names, 0 = none */
int  pi_fx_show(int slot, rig_fx_show_t *to); /* what the effect in this slot shows; 0 = nothing */
/* fn(arg), but a crash in it ends only that: 1 = it crashed. Not nested. */
int  pi_guard_call(void (*fn)(void *), void *arg);
void pi_guard_init(void);                   /* on the core that uses it */
#ifdef __cplusplus
}
#endif
#endif
