/* The Pi's stand-in for the pedal's USB-MIDI cable: one byte stream each way between the network
 * task (core 0) and the engine (core 1). Each ring has one writer and one reader.
 *
 * The bytes are the MIDI messages themselves, one after another. The app talks to a Pi exactly as
 * it talks to a pedal; see tonex-one/nam-a2/docs/sysex-protocol.md. */
#ifndef PI_LINK_H
#define PI_LINK_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define PI_LINK_PORT 5504u

/* Core 0. Opening starts a new session: the engine forgets the last one's role and streams. */
void     pi_link_open(void);
void     pi_link_close(void);
/* A MIDI controller on the Pi's own USB ports. Its channel messages run the MIDI map, and go to the app
 * too, so that it can learn. One caller at a time (the USB interrupt). */
void     pi_controller_put(const uint8_t *message, uint32_t bytes);
void     pi_controller_name(const char *name);  /* "" = none. The text must stay. */
uint32_t pi_link_rx_room(void);
void     pi_link_rx_put(const uint8_t *d, uint32_t n);  /* n <= room */
uint32_t pi_link_tx_take(uint8_t *d, uint32_t max);

/* Core 1. */
uint32_t pi_link_tx_used(void);     /* bytes that wait for the network */
int      pi_main_poll(void);        /* handles at most one message; 1 = did something */
void     pi_main_tick(void);        /* 100 Hz, as the pedal's main loop */
int      pi_main_init(void);        /* after dsp_init; 1 = saved presets loaded */
void     pi_main_select(int slot);  /* preset change made on the Pi: the app hears of it */
void     pi_main_step(int forward); /* the next or previous preset that holds something */
void     pi_main_param(uint8_t param, uint8_t value);
void     pi_main_blocks_changed(void);
void     pi_set_serial(uint32_t hi, uint32_t lo);
void     pi_set_celsius(uint32_t c);
#ifdef __cplusplus
}
#endif
#endif
