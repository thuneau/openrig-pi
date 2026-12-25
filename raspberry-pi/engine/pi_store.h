/* What the Pi keeps over power-off. The pedal's firmware saves to its boot flash; here a piece of
 * memory stands in for that flash (instant, on the engine's core), and core 0 copies what changed to
 * two files on the SD card.
 *
 * Memory: the flash from PI_FLASH_FROM on (the firmware's own layout, preset_store.h), one sector of
 * the Pi's own settings, then the A2-Full captures. All in 4 KB sectors.
 *
 * Files: each holds a whole state and is written in turn: the newer one is never touched. A file
 * counts only with a valid header, written last, and every sector is checked by its CRC. So a power
 * cut at any moment costs at most the save that was under way. */
#ifndef PI_STORE_H
#define PI_STORE_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define PI_SECTOR          4096u
#define PI_FLASH_FROM      0x00100000u
#define PI_FLASH_SECTORS   0x335u          /* to the end of the per-type memory */
#define PI_FULL_COUNT      168u            /* every capture the preset pool can hold, and a few spare */
#define PI_FULL_STRIDE     12u             /* sectors per A2-Full capture */
#define PI_OWN_SECTOR      PI_FLASH_SECTORS
#define PI_FULL_SECTOR     (PI_OWN_SECTOR + 1u)
#define PI_STORE_SECTORS   (PI_FULL_SECTOR + PI_FULL_COUNT * PI_FULL_STRIDE)
#define PI_STORE_BYTES     (PI_STORE_SECTORS * PI_SECTOR)
#define PI_STORE_HEAD      16384u          /* header at the start of each file */
#define PI_STORE_FILE      (PI_STORE_HEAD + PI_STORE_BYTES)

/* Files 0 and 1. All return 1 when done, 0 on failure. */
typedef struct {
    int (*read)(int file, uint32_t at, void *to, uint32_t n);
    int (*write)(int file, uint32_t at, const void *from, uint32_t n);
    int (*sync)(int file);
} pi_store_io_t;

/* ---- core 0. `mem` is PI_STORE_BYTES, zeroed, 64-byte aligned. */
void pi_store_attach(void *mem);           /* before pi_engine_init; without it nothing is kept */
/* Reads the newer good file. 1 = loaded, 0 = both files are blank, -1 = there was something but
 * nothing usable. From then on changes are written (pi_store_step). */
int  pi_store_open(const pi_store_io_t *io);
/* One short piece of work. 1 = more to do, 0 = everything is on the card, -1 = the card failed: from
 * then on nothing is saved, and the engine tells the app so. */
int  pi_store_step(void);
uint32_t pi_store_saves(void);             /* states completed since start */

/* ---- the engine's core */
int  pi_store_on(void);                    /* saving works */
uint8_t *pi_store_sector(uint32_t sector);
int  pi_store_put(uint32_t sector, const void *d, uint32_t n); /* 0 failed, 1 changed, 2 same */
void pi_store_touch(uint32_t sector, uint32_t count);          /* the caller changed these in place */
void pi_store_begin(void);                 /* before changing sectors in place */
void pi_store_settle(void);                /* the state is whole again: called between messages */
#ifdef __cplusplus
}
#endif
#endif
