/* The few pedal hardware services the engine calls, provided by the Pi. */
#include <string.h>
#include "pi_platform.h"
#include "board.h"
#include "cold.h"
#include "codec.h"
#include "qspi_ro.h"
#include "sdram.h"
#include "usb_dev.h"

/* ---- memory: one bump pool, like the pedal's external RAM ---- */
static uint8_t *g_bump, *g_end;

void pi_platform_init(void *pool, size_t bytes) {
    g_bump = (uint8_t *)pool;
    g_end  = g_bump ? g_bump + bytes : g_bump;
}
int sdram_ok(void) { return g_bump != 0; }
size_t sdram_bytes_free(void) { return (size_t)(g_end - g_bump); }
void *sdram_alloc(size_t bytes) {
    bytes = (bytes + 63u) & ~(size_t)63u;
    if (!g_bump || bytes > (size_t)(g_end - g_bump)) return 0;
    void *p = g_bump;
    g_bump += bytes;
    return p;
}

/* The pedal loads part of its code into external RAM and checks it. Here it is always present. */
int g_ext_itcm = 1;
int cold_code_ready(void) { return g_bump != 0; }

/* ---- time: the ARM system counter in the pedal's 600 MHz units, so its budgets stay in real time ---- */
#ifdef PI_USER_TEST /* off the Pi: a fixed step per reading, so every run gives the same audio */
uint32_t board_cycles(void) { static uint32_t t; return t += 2000u; }
#elif !defined(__aarch64__) /* test/pi_host.c */
#include <time.h>
uint32_t board_cycles(void) {
    struct timespec n;
    clock_gettime(CLOCK_MONOTONIC, &n);
    return (uint32_t)((uint64_t)n.tv_sec * 600000000u + (uint64_t)n.tv_nsec * 6u / 10u);
}
#else
uint32_t board_cycles(void) {
    uint64_t t, f;
    __asm__ volatile("isb\n mrs %0, cntpct_el0" : "=r"(t));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    uint32_t mhz = (uint32_t)(f / 1000000u);
    if (mhz == 54u) return (uint32_t)(t * 100u / 9u); /* Pi 4 */
    return (uint32_t)(t / (mhz ? mhz : 1u) * 600u);
}
#endif

/* ---- no pedal lights, converter or USB sound port ---- */
void board_led_color_idx(int led, uint8_t color_idx) { (void)led; (void)color_idx; }
int  codec_set_input_pad(uint8_t pad) { (void)pad; return 1; }

/* ---- storage: presets live in RAM until the SD card store replaces this ---- */
int qspi_is_openrig_installed(void) { return 0; }
int qspi_ro_read(uint32_t offset, uint8_t *dst, uint32_t len) { (void)offset; (void)dst; (void)len; return 0; }
int qspi_write_sector_verified(uint32_t offset, const uint8_t *data, uint32_t len) {
    (void)offset; (void)data; (void)len;
    return 0;
}
uint32_t qspi_crc32_update(uint32_t s, const uint8_t *d, uint32_t len) {
    static uint32_t tab[256]; /* a Full capture is 48 KB: bit by bit it would hold up the audio */
    if (!tab[1])
        for (uint32_t i = 256u; i--;) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
            tab[i] = c;
        }
    while (len--) s = (s >> 8) ^ tab[(s ^ *d++) & 0xFFu];
    return s;
}
uint32_t qspi_crc32(const uint8_t *d, uint32_t len) { return ~qspi_crc32_update(0xFFFFFFFFu, d, len); }
