/* One NAM engine slot that plays either size of an A2 capture. See the header it includes. */
#define PI_NAM_IMPL
#include <string.h>
#include "../deps/tone3000-embedded/engines/cortex-m7/a2lite/nam_a2lite.h"
#include "pi_nam_full.h"
#include "nam_loader.h"
#include "preset_store.h"
#include "qspi_ro.h"

extern const uint8_t pi_capture[], pi_capture_end[]; /* default_capture.S: Lite then Full, or empty */

#define HANDLE_MAGIC 0x4C4C5546u /* "FULL" */
#define FULL_BYTES   (PI_FULL_WEIGHTS * sizeof(float))
#define FULL_POOL    168 /* one for every capture the preset pool can hold, and a few spare */

typedef struct { uint32_t used, crc; float w[PI_FULL_WEIGHTS]; } full_t;
static full_t *g_full;                 /* FULL_POOL entries, then the upload area */
static uint32_t g_got;                 /* bytes received in order */

size_t pi_full_bytes(void) { return (FULL_POOL + 1u) * sizeof(full_t); }
void pi_full_init(void *mem) { g_full = (full_t *)mem; memset(mem, 0, pi_full_bytes()); }

const float *pi_capture_lite(void) {
    return (size_t)(pi_capture_end - pi_capture) == (PI_LITE_WEIGHTS + PI_FULL_WEIGHTS) * sizeof(float)
        ? (const float *)pi_capture : 0;
}

/* A handle is 1871 floats like any A2-Lite capture: the mark, the CRC in two halves, the size. */
void pi_full_handle(float w[PI_LITE_WEIGHTS], uint32_t crc) {
    const uint32_t magic = HANDLE_MAGIC;
    memset(w, 0, PI_LITE_WEIGHTS * sizeof(float));
    memcpy(&w[0], &magic, 4);
    w[1] = (float)(crc >> 16);
    w[2] = (float)(crc & 0xFFFFu);
    w[3] = (float)PI_FULL_WEIGHTS;
}
int pi_full_handle_crc(const float *w, uint32_t *crc) {
    uint32_t m;
    memcpy(&m, &w[0], 4);
    if (m != HANDLE_MAGIC || w[3] != (float)PI_FULL_WEIGHTS || !(w[1] >= 0.f && w[1] < 65536.f && w[2] >= 0.f && w[2] < 65536.f)) return 0;
    if (crc) *crc = ((uint32_t)w[1] << 16) | (uint32_t)w[2];
    return 1;
}
static full_t *find(uint32_t crc) {
    if (g_full) for (int i = 0; i < FULL_POOL; i++) if (g_full[i].used && g_full[i].crc == crc) return &g_full[i];
    return 0;
}
int pi_full_have(uint32_t crc) { return find(crc) != 0; }

/* Is any preset's capture still this one? */
static int in_use(uint32_t crc) {
    const capture_pool_slot_t *c = preset_store_caps_base();
    uint32_t h;
    for (int i = 0; c && i < DSP_CAP_POOL_SIZE; i++)
        if (c[i].valid && pi_full_handle_crc(c[i].weights, &h) && h == crc) return 1;
    return 0;
}
void pi_full_piece(uint32_t off, const uint8_t *d, uint32_t n) {
    if (!g_full) return;
    if (off == 0u) g_got = 0u;
    if (off != g_got || n > FULL_BYTES - off) return; /* a gap: the CRC will tell */
    memcpy((uint8_t *)g_full[FULL_POOL].w + off, d, n);
    g_got = off + n;
}
int pi_full_store(uint32_t crc) {
    if (!g_full) return 2;
    full_t *up = &g_full[FULL_POOL], *to = find(crc);
    if (g_got != FULL_BYTES || qspi_crc32((const uint8_t *)up->w, FULL_BYTES) != crc) return 1;
    for (int i = 0; i < PI_FULL_WEIGHTS; i++) if (!(up->w[i] > -1e9f && up->w[i] < 1e9f)) return 1;
    for (int i = 0; !to && i < FULL_POOL; i++) if (!g_full[i].used) to = &g_full[i];
    for (int i = 0; !to && i < FULL_POOL; i++) if (!in_use(g_full[i].crc)) to = &g_full[i];
    if (!to) return 2;
    memcpy(to->w, up->w, FULL_BYTES);
    to->crc = crc;
    to->used = 1u;
    return 0;
}
int pi_full_store_weights(const float *w, uint32_t *crc) {
    pi_full_piece(0u, (const uint8_t *)w, FULL_BYTES);
    *crc = qspi_crc32((const uint8_t *)w, FULL_BYTES);
    return pi_full_store(*crc);
}

int nam_loader_load(nam_a2lite_weights_t *dst, const float *w, int n) {
    uint32_t crc;
    if (n != PI_LITE_WEIGHTS) return -1;
    if (pi_full_handle_crc(w, &crc)) {
        const full_t *f = find(crc);
        if (!f) return -1;
        dst->is_full = 1u;
        return nam_a2full_load_weights(&dst->full, f->w, PI_FULL_WEIGHTS);
    }
    dst->is_full = 0u;
    return nam_a2lite_load_weights(&dst->lite, w, n);
}

static void bind(nam_a2lite_t *i) {
    if (i->weights->is_full) { i->full.weights = &i->weights->full; i->full.state = &i->state->full; }
    else                     { i->lite.weights = &i->weights->lite; i->lite.state = &i->state->lite; }
}
void pi_nam_set_weights(nam_a2lite_t *i, const nam_a2lite_weights_t *w) {
    i->weights = w;
    bind(i);
    memset(i->lite.la0_hbuf, 0, sizeof i->lite.la0_hbuf);
    memset(i->full.la0_hbuf, 0, sizeof i->full.la0_hbuf);
}
void pi_nam_init(nam_a2lite_t *i, const nam_a2lite_weights_t *w, nam_a2lite_state_t *s) {
    i->state = s;
    memset(s, 0, sizeof *s);
    pi_nam_set_weights(i, w);
}
void pi_nam_process(nam_a2lite_t *i, const float *const *in, float *const *out, int n) {
    if (i->weights->is_full) nam_a2full_process(&i->full, in, out, n);
    else                     nam_a2lite_process(&i->lite, in, out, n);
}
void pi_nam_prewarm(nam_a2lite_t *i) {
    if (i->weights->is_full) nam_a2full_prewarm(&i->full);
    else                     nam_a2lite_prewarm(&i->lite);
}
