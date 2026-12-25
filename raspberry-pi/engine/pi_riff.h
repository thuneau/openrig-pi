/* The riff recorder: keeps up to 30 s of the dry guitar and plays it in a loop in the guitar's place,
 * so that a sound can be adjusted with both hands free. The app shows it and holds a copy.
 * Core 1 only, like everything that touches the engine. */
#ifndef PI_RIFF_H
#define PI_RIFF_H
#include <stdint.h>
#define PI_RIFF_MAX   (30u * 48000u)
#define PI_RIFF_BYTES (PI_RIFF_MAX * 4u)
void pi_riff_init(float *memory);          /* PI_RIFF_BYTES */
void pi_riff_block(float *x, unsigned n);  /* the input, in place: records it or adds the loop */
void pi_riff_command(const uint8_t *p, int n); /* the bytes after 5D 07 */
void pi_riff_tick(int app);                /* 100 Hz; app = an app is there to show it */
int  pi_riff_step(void);                   /* sends one piece of the riff; 1 = did */
void pi_riff_session(void);                /* the app came or went: nothing keeps looping without one */
#endif
