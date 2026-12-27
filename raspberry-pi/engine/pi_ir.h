/* Reverbs from impulse responses. Two parts:
 *
 * The library: up to 100 files, numbered, on the SD card (ir/1.rir ...) and in memory. A preset names one by
 * its number, so copying, saving and undoing presets needs nothing new. The app makes the files from WAVs.
 *
 * The convolution: the engine's core plays the first 12 ms of the response sample by sample, so nothing is
 * delayed. Everything after that is calculated ahead on a core of its own, in blocks of 256 samples and,
 * from 0.18 s on, of 4096. */
#ifndef PI_IR_H
#define PI_IR_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define PI_IR_COUNT  100u
#define PI_IR_FRAMES 480000u /* 10 s at 48 kHz */
#define PI_IR_CHUNK  512u    /* frames that share a scale */
#define PI_IR_MAGIC  0x31524952u /* "RIR1" */

/* A file: this, then for every channel its scales (one float per chunk), then for every channel its samples
 * (int16, padded with zeros to whole chunks). A sample is its int16 times its chunk's scale. */
typedef struct {
    uint32_t magic, crc;     /* the CRC covers everything after it */
    uint32_t bytes;          /* of the whole file */
    uint32_t chunks, channels; /* 1 or 2 channels */
    float    decay;          /* seconds to -60 dB */
    char     name[32];       /* ends with a zero */
    uint32_t spare[2];
} pi_ir_t;
#define PI_IR_BYTES(chunks, ch) ((uint32_t)sizeof(pi_ir_t) + (ch) * (chunks) * (4u + 2u * PI_IR_CHUNK))
#define PI_IR_CHUNKS ((PI_IR_FRAMES + PI_IR_CHUNK - 1u) / PI_IR_CHUNK)
#define PI_IR_MAX    PI_IR_BYTES(PI_IR_CHUNKS, 2u)

/* ---- core 0: keeps the library. Files are 1 to PI_IR_COUNT. */
typedef struct {
    uint32_t (*size)(int file);                                   /* 0 = there is none */
    int  (*read)(int file, uint32_t at, void *to, uint32_t n);
    int  (*write)(int file, uint32_t at, const void *from, uint32_t n); /* in order from 0, to a new file */
    int  (*finish)(int file);                                     /* the new file is whole: it takes the old one's place */
    int  (*remove)(int file);
    void *(*alloc)(uint32_t bytes);
    void (*release)(void *memory);
    int  keeps;                                                   /* 0 = there is no card */
} pi_ir_io_t;
void pi_ir_open(const pi_ir_io_t *io);
int  pi_ir_step(void);              /* one short piece of work; 0 = nothing to do */

/* ---- core 3 */
void pi_ir_worker(void);            /* never returns */

/* ---- the engine's core */
size_t pi_ir_bytes(void);
void pi_ir_init(void *mem);         /* pi_ir_bytes(), zeroed, 64-byte aligned */
void pi_ir_piece(uint32_t at, const uint8_t *d, uint32_t n); /* of an upload, in order from 0 */
/* 1 = core 0 is checking and storing it (pi_ir_result), 0 = the pieces don't make a whole file */
int  pi_ir_store(int file, uint32_t bytes, uint32_t crc);
int  pi_ir_drop(int file);          /* 1 = core 0 is removing it */
int  pi_ir_result(int *file);       /* once: 0 done, 1 no room, 2 done, but not kept, 3 damaged; -1 = nothing new */
uint32_t pi_ir_serial(void);        /* changes whenever the library does */
int  pi_ir_info(int file, char name[32], float *seconds, uint32_t *channels); /* 0 = there is none */

void pi_ir_reset(int inst);         /* forget what was played */
/* n samples (always the same, up to 48) in, the reverb alone out. decay 0..1: 1 = as recorded.
 * Returns how many samples it may still ring after the last input. */
uint32_t pi_ir_process(int inst, const float *l, const float *r, float *ol, float *or_, unsigned n,
                       int file, float decay, uint32_t predelay /* samples, up to 12000 */);
uint32_t pi_ir_late(void);          /* blocks that weren't ready in time, since the start */
int      pi_ir_making(void);        /* a response is being prepared: after a change of preset, file or Decay */
uint32_t pi_ir_busy(void);          /* microseconds core 3 has worked, wraps */
#ifdef __cplusplus
}
#endif
#endif
