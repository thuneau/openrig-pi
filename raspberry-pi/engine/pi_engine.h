/* The OpenRig pedal engine (tonex-one/nam-a2/fw) on the Pi 4.
 *
 * One core owns the engine: pi_engine_init, _process, _idle and _command are never called from
 * two cores. Other cores ask through the kernel's command queue and read pi_status_t copies. */
#ifndef PI_ENGINE_H
#define PI_ENGINE_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

#define PI_BLOCK        24u /* samples per block, half a millisecond: engine.mk builds the firmware for it */
#define PI_BLOCK_US     500u
#define PI_POOL_BYTES   (168u * 1024u * 1024u) /* 48 MB for reverbs from files (pi_ir.h), 6 MB for the riff recorder, 68 for loaded effects, some 8 MB for the Pi's own effects, the rest stands in for the pedal's external RAM */
#define PI_NAME_BYTES   20u

/* Same numbers as the signed network commands (rig.cjs). */
enum {
    PI_CMD_PRESET = 0, PI_CMD_LEVEL = 1, PI_CMD_MIX = 2, PI_CMD_BYPASS = 3,
    PI_CMD_GATE = 4, PI_CMD_COMP, PI_CMD_DRIVE, PI_CMD_AMP, PI_CMD_CAB, PI_CMD_CHORUS,
    PI_CMD_DELAY, PI_CMD_REVERB, PI_CMD_STEP, /* keyboard only */
    PI_CMD_OUT, /* keyboard only: output level 1 = a dB up, 0 = a dB down */
    PI_CMD_DUAL /* self-test only: preset 1 with its capture twice, side by side */
};

typedef struct {
    uint32_t control;             /* bits 0-7 blocks, 8-9 preset (low bits), 10 bypass, 12-16 output level (32nds, what versions up to 0.18 had), 17-23 reverb mix */
    uint32_t nam_ready;           /* NAM 1: 0 = no capture, 1 = A2-Lite, 2 = A2-Full */
    uint32_t slot;                /* 0-149 */
    uint32_t out_cut;             /* output level, half dB below full scale; PI_OUT_OFF = silent */
    char     name[PI_NAME_BYTES]; /* the preset's own name */
} pi_status_t;

/* `pool` is PI_POOL_BYTES, 64-byte aligned. Returns 1 when presets and the NAM capture loaded.
 * Presets are kept when pi_store_attach and pi_store_open came first (pi_store.h). */
int  pi_engine_init(void *pool, size_t bytes);
void pi_engine_process(const int32_t in[PI_BLOCK], int32_t out[2u * PI_BLOCK]); /* signed 24-bit */

/* The level of everything that goes out, after the output limiter: half dB below full scale, 0 to 120. */
#define PI_OUT_OFF 127u
uint32_t pi_out_cut(void);
void     pi_out_set(uint32_t cut);

/* Nothing has changed for a second: no new preset, no reverb being prepared. Once per block. */
int  pi_engine_calm(void);
void dsp_pi_block_took(uint32_t cycles);
int  dsp_pi_long_block(int which, uint32_t v[8], uint16_t us[20]); /* dsp.c */
int  pi_engine_idle(void);  /* one short slice of background work between blocks; 0 = nothing to do */
void pi_engine_command(unsigned op, unsigned value);
void pi_engine_status(pi_status_t *out);

/* A second core plays one of two captures (pi_par.h). */
void     pi_par_worker(void); /* that core's work, never returns */
void     pi_par_want(int on);
int      pi_par_wanted(void);
uint32_t pi_par_jobs(void);
/* A third one calculates the later part of reverbs from files. */
void     pi_ir_worker(void); /* that core's work, never returns */

#ifdef __cplusplus
}
#endif
#endif
