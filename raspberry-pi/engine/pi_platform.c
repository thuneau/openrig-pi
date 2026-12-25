/* The few pedal hardware services the engine calls, provided by the Pi. */
#include <string.h>
#include "pi_platform.h"
#include "pi_store.h"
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

/* ---- the boot flash: memory that core 0 copies to the SD card (pi_store.h) ---- */
int qspi_is_openrig_installed(void) { return pi_store_on(); }
int qspi_ro_read(uint32_t offset, uint8_t *dst, uint32_t len) {
    const uint8_t *m = pi_store_sector(0u);
    if (!m || offset < PI_FLASH_FROM || offset - PI_FLASH_FROM > PI_FLASH_SECTORS * PI_SECTOR ||
        len > PI_FLASH_SECTORS * PI_SECTOR - (offset - PI_FLASH_FROM)) return 0;
    memcpy(dst, m + (offset - PI_FLASH_FROM), len);
    return 1;
}
int qspi_write_sector_verified(uint32_t offset, const uint8_t *data, uint32_t len) {
    if (offset < PI_FLASH_FROM || (offset & (PI_SECTOR - 1u)) || (offset - PI_FLASH_FROM) / PI_SECTOR >= PI_FLASH_SECTORS) return 0;
    int r = pi_store_put((offset - PI_FLASH_FROM) / PI_SECTOR, data, len);
    return r == 2 ? 2 : r; /* 2 = the same already, as on the pedal */
}

/* Saving checks every stored preset, so this has to be quick: it runs between audio blocks. */
#if defined(__aarch64__)
__attribute__((target("+crc"))) uint32_t qspi_crc32_update(uint32_t s, const uint8_t *d, uint32_t len) {
    while (len >= 8u) {
        uint64_t v;
        memcpy(&v, d, 8u);
        __asm__("crc32x %w0, %w0, %1" : "+r"(s) : "r"(v));
        d += 8; len -= 8u;
    }
    while (len--) { uint32_t b = *d++; __asm__("crc32b %w0, %w0, %w1" : "+r"(s) : "r"(b)); }
    return s;
}
#else
uint32_t qspi_crc32_update(uint32_t s, const uint8_t *d, uint32_t len) {
    static uint32_t t[8][256];
    if (!t[7][255]) {
        for (uint32_t i = 0; i < 256u; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
            t[0][i] = c;
        }
        for (uint32_t i = 0; i < 256u; i++) for (int k = 1; k < 8; k++) t[k][i] = (t[k - 1][i] >> 8) ^ t[0][t[k - 1][i] & 255u];
    }
    while (len >= 8u) {
        uint32_t a, b;
        memcpy(&a, d, 4u); memcpy(&b, d + 4, 4u);
        a ^= s;
        s = t[7][a & 255u] ^ t[6][(a >> 8) & 255u] ^ t[5][(a >> 16) & 255u] ^ t[4][a >> 24] ^
            t[3][b & 255u] ^ t[2][(b >> 8) & 255u] ^ t[1][(b >> 16) & 255u] ^ t[0][b >> 24];
        d += 8; len -= 8u;
    }
    while (len--) s = (s >> 8) ^ t[0][(s ^ *d++) & 255u];
    return s;
}
#endif
uint32_t qspi_crc32(const uint8_t *d, uint32_t len) { return ~qspi_crc32_update(0xFFFFFFFFu, d, len); }
