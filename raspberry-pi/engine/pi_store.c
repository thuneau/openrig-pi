#include "pi_store.h"
#include "qspi_ro.h"
#include <string.h>

#define MAGIC   0x4F545352u /* "RSTO" */
#define VERSION 1u
#define LD(x)    __atomic_load_n(&(x), __ATOMIC_SEQ_CST)
#define ST(x, v) __atomic_store_n(&(x), (v), __ATOMIC_SEQ_CST)

typedef struct {
    uint32_t magic, version, sectors, seq;
    uint32_t crc[PI_STORE_SECTORS]; /* 0 = never used, reads as zeros */
    uint32_t check;                 /* CRC of all before it */
} head_t;
_Static_assert(sizeof(head_t) <= PI_STORE_HEAD, "store header");

static uint8_t *g_mem;
static uint8_t  g_dirty[PI_STORE_SECTORS]; /* set by the engine's core, taken by core 0 */
static uint32_t g_changing, g_on;

/* ---- the engine's core ---- */
int  pi_store_on(void) { return g_mem && LD(g_on); }
uint8_t *pi_store_sector(uint32_t s) { return g_mem ? g_mem + (size_t)s * PI_SECTOR : 0; }
void pi_store_begin(void)  { if (!g_changing) ST(g_changing, 1u); }
void pi_store_settle(void) { if (g_changing) ST(g_changing, 0u); }
void pi_store_touch(uint32_t s, uint32_t n) { while (n--) ST(g_dirty[s + n], 1u); }
int pi_store_put(uint32_t s, const void *d, uint32_t n) {
    if (!pi_store_on() || s >= PI_STORE_SECTORS || n > PI_SECTOR) return 0;
    uint8_t *to = pi_store_sector(s);
    if (memcmp(to, d, n) == 0) {
        uint32_t i = n;
        while (i < PI_SECTOR && to[i] == 0xFFu) i++;
        if (i == PI_SECTOR) return 2;
    }
    pi_store_begin();
    memcpy(to, d, n);
    memset(to + n, 0xFF, PI_SECTOR - n);
    pi_store_touch(s, 1u);
    return 1;
}

/* ---- core 0 ---- */
static pi_store_io_t g_io;
static head_t   g_head[2];
static uint8_t  g_pend[2][PI_STORE_SECTORS]; /* what each file lacks */
static uint8_t  g_buf[PI_SECTOR] __attribute__((aligned(64)));
static int      g_newest;        /* the file with the good state */
static uint32_t g_at, g_saves;
static enum { IDLE, COPY } g_do;

static uint32_t sector_crc(const uint8_t *d) { uint32_t c = qspi_crc32(d, PI_SECTOR); return c ? c : 0xFFFFFFFFu; }
static uint32_t head_check(const head_t *h) { return qspi_crc32((const uint8_t *)h, (uint32_t)offsetof(head_t, check)); }
static int head_ok(const head_t *h) {
    return h->magic == MAGIC && h->version == VERSION && h->sectors == PI_STORE_SECTORS && h->check == head_check(h);
}

void pi_store_attach(void *mem) { g_mem = (uint8_t *)mem; }
uint32_t pi_store_saves(void) { return g_saves; }

static int load(int f) {
    for (uint32_t s = 0; s < PI_STORE_SECTORS; s++) {
        uint8_t *to = pi_store_sector(s);
        if (!g_head[f].crc[s]) { memset(to, 0, PI_SECTOR); continue; }
        if (!g_io.read(f, PI_STORE_HEAD + s * PI_SECTOR, to, PI_SECTOR) || sector_crc(to) != g_head[f].crc[s]) return 0;
    }
    return 1;
}

int pi_store_open(const pi_store_io_t *io) {
    int good[2], blank = 1, order[2] = { 0, 1 }, from = -1;
    if (!g_mem) return -1;
    g_io = *io;
    for (int f = 0; f < 2; f++) {
        good[f] = g_io.read(f, 0u, &g_head[f], sizeof(head_t)) && head_ok(&g_head[f]);
        if (g_head[f].magic == MAGIC) blank = 0;
    }
    if (good[1] && (!good[0] || (int32_t)(g_head[1].seq - g_head[0].seq) > 0)) { order[0] = 1; order[1] = 0; }
    for (int i = 0; i < 2 && from < 0; i++)
        if (good[order[i]]) { if (load(order[i])) from = order[i]; else good[order[i]] = 0; }
    if (from < 0) {
        memset(g_mem, 0, PI_STORE_BYTES);
        if (!blank) return -1;
    }
    for (int f = 0; f < 2; f++) if (!good[f]) memset(&g_head[f], 0, sizeof(head_t));
    memset(g_pend, 0, sizeof g_pend);
    memset(g_dirty, 0, sizeof g_dirty);
    g_newest = from < 0 ? 1 : from;
    if (from >= 0)
        for (uint32_t s = 0; s < PI_STORE_SECTORS; s++) {
            /* The same CRC doesn't mean the same content: presets and captures end with a CRC of their
             * own, and the CRC of anything that does is always the same number. So look. */
            uint8_t diff = g_head[0].crc[s] != g_head[1].crc[s];
            if (!diff && g_head[from].crc[s])
                diff = !g_io.read(!from, PI_STORE_HEAD + s * PI_SECTOR, g_buf, PI_SECTOR) || memcmp(g_buf, pi_store_sector(s), PI_SECTOR) != 0;
            g_pend[!from][s] = diff;
        }
    g_do = IDLE;
    g_saves = 0u;
    ST(g_on, 1u);
    return from >= 0;
}

/* Moves the engine's marks into both files' lists. 1 = there were any. */
static int collect(void) {
    int any = 0;
    for (uint32_t s = 0; s < PI_STORE_SECTORS; s++)
        if (LD(g_dirty[s])) { ST(g_dirty[s], 0u); g_pend[0][s] = g_pend[1][s] = 1u; any = 1; }
    return any;
}
static int failed(void) { ST(g_on, 0u); g_do = IDLE; return -1; }

int pi_store_step(void) {
    if (!g_mem || !LD(g_on)) return g_saves || g_io.write ? -1 : 0;
    int f = !g_newest;
    head_t *h = &g_head[f];
    if (g_do == IDLE) {
        if (!collect()) return 0;
        /* From here this file is no state at all, until its new header is on the card. */
        memset(g_buf, 0, 512u);
        if (!g_io.write(f, 0u, g_buf, 512u) || !g_io.sync(f)) return failed();
        g_at = 0u;
        g_do = COPY;
        return 1;
    }
    while (g_at < PI_STORE_SECTORS && !g_pend[f][g_at]) g_at++;
    if (g_at < PI_STORE_SECTORS) {
        uint32_t s = g_at++;
        g_pend[f][s] = 0u;
        memcpy(g_buf, pi_store_sector(s), PI_SECTOR); /* changed meanwhile: marked again, copied again */
        h->crc[s] = sector_crc(g_buf);
        return g_io.write(f, PI_STORE_HEAD + s * PI_SECTOR, g_buf, PI_SECTOR) ? 1 : failed();
    }
    /* Whole only if nothing was being changed before and after nothing was found changed. */
    if (LD(g_changing)) return 1;
    if (collect()) { g_at = 0u; return 1; }
    if (LD(g_changing)) return 1;
    if (!g_io.sync(f)) return failed();
    h->magic = MAGIC;
    h->version = VERSION;
    h->sectors = PI_STORE_SECTORS;
    h->seq = g_head[g_newest].seq + 1u;
    h->check = head_check(h);
    if (!g_io.write(f, 0u, h, sizeof *h) || !g_io.sync(f)) return failed();
    g_newest = f;
    g_saves++;
    g_do = IDLE;
    return 1;
}
