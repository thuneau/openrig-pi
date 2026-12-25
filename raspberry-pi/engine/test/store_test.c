/* The card files under power cuts: random changes and saves, the power fails at a random write (which
 * may be half done, with unsynced writes lost or kept at random), and the state read back must be
 * exactly one that was whole, never older than the last save that finished.
 * Build: gcc -I.. -I../../../tonex-one/nam-a2/fw store_test.c ../pi_store.c (see run.sh) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pi_store.h"
#include "qspi_ro.h"
uint32_t qspi_crc32_update(uint32_t s, const uint8_t *d, uint32_t n) {
    static uint32_t t[256];
    if (!t[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); t[i] = c; }
    while (n--) s = (s >> 8) ^ t[(s ^ *d++) & 255u];
    return s;
}
uint32_t qspi_crc32(const uint8_t *d, uint32_t n) { return ~qspi_crc32_update(~0u, d, n); }

static uint8_t *disk[2];                    /* what survives */
typedef struct { int f; uint32_t at, n; uint8_t *d; } w_t;
static w_t w[20000]; static int nw;         /* written, not synced */
static long left;                           /* writes until the power fails; < 0 = never */
static int dead;
static unsigned rs = 1;
static unsigned rnd(unsigned n) { rs = rs * 1664525u + 1013904223u; return (rs >> 8) % n; }
static void put(const w_t *x, uint32_t n) { memcpy(disk[x->f] + x->at, x->d, n); }
static void cut(void) { /* any subset arrives, in 512-byte pieces */
    for (int i = 0; i < nw; i++) for (uint32_t p = 0; p < w[i].n; p += 512) if (rnd(2)) {
        uint32_t n = w[i].n - p < 512 ? w[i].n - p : 512; memcpy(disk[w[i].f] + w[i].at + p, w[i].d + p, n); }
    dead = 1;
}
static int rd(int f, uint32_t at, void *to, uint32_t n) { memcpy(to, disk[f] + at, n); return 1; }
static int wr(int f, uint32_t at, const void *d, uint32_t n) {
    if (dead) return 0;
    w[nw] = (w_t){ f, at, n, malloc(n) }; memcpy(w[nw++].d, d, n);
    if (left >= 0 && left-- == 0) { cut(); return 0; }
    return 1;
}
static int sy(int f) {
    int k = 0;
    if (dead) return 0;
    for (int i = 0; i < nw; i++) if (w[i].f == f) { put(&w[i], w[i].n); free(w[i].d); } else w[k++] = w[i];
    nw = k;
    return 1;
}
int main(void) {
    static const pi_store_io_t io = { rd, wr, sy };
    uint8_t *mem = aligned_alloc(64, PI_STORE_BYTES), *hist[64]; int nh, bad = 0, cuts = 0;
    disk[0] = calloc(1, PI_STORE_FILE); disk[1] = calloc(1, PI_STORE_FILE);
    for (int i = 0; i < 64; i++) hist[i] = malloc(PI_STORE_BYTES);
    memset(mem, 0, PI_STORE_BYTES); pi_store_attach(mem);
    if (pi_store_open(&io) != 0) { puts("blank card not seen as blank"); return 1; }
    for (int round = 0; round < 400 && !bad; round++) {
        nh = 0; memcpy(hist[nh++], mem, PI_STORE_BYTES);
        int done = 0, back = 0; /* hist index of the last finished save */
        const int calm = (int)rnd(2); /* saves, and is switched off much later */
        left = calm ? -1 : 3 + (long)rnd(120); dead = 0;
        while (!dead && nh < (calm ? 4 : 60)) {
            /* one message's worth of changes, the copier running in between */
            int k = 1 + (int)rnd(12);
            for (int i = 0; i < k; i++) {
                uint8_t d[4096]; uint32_t n = rnd(3) ? 4096 : 1 + rnd(4096); memset(d, (int)rnd(256), n); d[0] = (uint8_t)rnd(256);
                if (rnd(2)) { n = 4096; uint32_t c = qspi_crc32(d, 4092); memcpy(d + 4092, &c, 4); } /* as presets are: every such sector has the same CRC */
                if (!pi_store_put(rnd(3) ? rnd(40) : rnd(PI_STORE_SECTORS), d, n)) break;
                if (!rnd(3)) (void)pi_store_step();
            }
            if (dead) { memcpy(hist[nh++], mem, PI_STORE_BYTES); break; }
            pi_store_settle();
            memcpy(hist[nh++], mem, PI_STORE_BYTES);
            for (int m = (int)rnd(40); m-- && !dead;) {
                uint32_t s0 = pi_store_saves(); (void)pi_store_step();
                if (pi_store_saves() != s0) done = nh - 1;
            }
        }
        if (calm) { while (pi_store_step() > 0) {} done = nh - 1; }
        for (int i = 0; i < nw; i++) free(w[i].d);
        nw = 0; cuts += !calm; left = -1; dead = 0;
        pi_store_settle();
        memset(mem, 0xA5, PI_STORE_BYTES);
        int r = pi_store_open(&io);
        if (r < 0 || (r == 0 && done)) { printf("round %d: nothing usable (%d)\n", round, r); bad = 1; break; }
        for (back = nh - 1; back >= 0 && memcmp(hist[back], mem, PI_STORE_BYTES); back--) {}
        if (back < done) { printf("round %d: state %d, but %d was saved\n", round, back, done); bad = 1; }
    }
    /* damage: one flipped bit in the newer file must fall back to the older, both damaged = -1 */
    if (!bad) {
        uint8_t d[8] = { 1, 2, 3 }; left = -1;
        for (int i = 0; i < 2; i++) { d[0]++; pi_store_put(5, d, 8); pi_store_settle(); while (pi_store_step() > 0) {} }
        uint8_t now = mem[5 * 4096];
        disk[0][PI_STORE_HEAD + 5 * 4096] ^= 1; int r = pi_store_open(&io); uint8_t v = mem[5 * 4096];
        disk[1][PI_STORE_HEAD + 5 * 4096] ^= 1; int r2 = pi_store_open(&io);
        if (r != 1 || (v != now && v != (uint8_t)(now - 1)) || r2 != -1) { printf("damage: %d %d\n", r, r2); bad = 1; }
    }
    printf("store_test: %s, %d power cuts\n", bad ? "FAILED" : "passed", cuts);
    return bad;
}
