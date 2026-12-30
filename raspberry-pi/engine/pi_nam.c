/* One NAM engine slot that plays either size of an A2 capture. See the header it includes. */
#define PI_NAM_IMPL
#include <string.h>
#include "../deps/tone3000-embedded/engines/cortex-m7/a2lite/nam_a2lite.h"
#include "nam_rest.h"
#include "dsp_block.h"
#include "pi_nam_full.h"
#include "nam_loader.h"
#include "preset_store.h"
#include "pi_store.h"
#include "qspi_ro.h"

extern const uint8_t pi_capture[], pi_capture_end[]; /* default_capture.S: Lite then Full, or empty */

#define HANDLE_MAGIC 0x4C4C5546u /* "FULL" */
#define FULL_BYTES   (PI_FULL_WEIGHTS * sizeof(float))
#define FULL_POOL    ((int)PI_FULL_COUNT)

typedef struct { uint32_t used, crc; float w[PI_FULL_WEIGHTS]; } full_t;
_Static_assert(sizeof(full_t) <= PI_FULL_STRIDE * PI_SECTOR, "a Full capture fits its sectors");
static uint8_t *g_full;                /* FULL_POOL entries, in the store when there is one */
static full_t  *g_up;                  /* the upload area */
#define FULL(i) ((full_t *)(void *)(g_full + (size_t)(i) * PI_FULL_STRIDE * PI_SECTOR))
static uint32_t g_got;                 /* bytes received in order */

size_t pi_full_bytes(void) { return sizeof(full_t) + 64u + (pi_store_sector(0u) ? 0u : (size_t)FULL_POOL * PI_FULL_STRIDE * PI_SECTOR); }
void pi_full_init(void *mem) {
    memset(mem, 0, pi_full_bytes());
    g_up = (full_t *)mem;
    g_full = pi_store_sector(PI_FULL_SECTOR);
    if (!g_full) g_full = (uint8_t *)mem + ((sizeof(full_t) + 63u) & ~(size_t)63u);
}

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
    if (g_full) for (int i = 0; i < FULL_POOL; i++) if (FULL(i)->used && FULL(i)->crc == crc) return FULL(i);
    return 0;
}
int pi_full_have(uint32_t crc) { return find(crc) != 0; }

/* Is any preset's capture still this one, in memory or as last saved? */
static int in_use(uint32_t crc) {
    const capture_pool_slot_t *c = preset_store_caps_base();
    uint32_t h;
    for (int i = 0; c && i < DSP_CAP_POOL_SIZE; i++)
        if (c[i].valid && pi_full_handle_crc(c[i].weights, &h) && h == crc) return 1;
    for (uint32_t i = 0; i < DSP_CAP_POOL_SIZE; i++) {
        float w[4]; /* the handle's part that counts */
        if (qspi_ro_read(PRESET_V2_CAPS_OFF + i * PRESET_V2_CAP_STRIDE + (uint32_t)offsetof(capture_pool_slot_t, weights),
                         (uint8_t *)w, sizeof w) && pi_full_handle_crc(w, &h) && h == crc) return 1;
    }
    return 0;
}
void pi_full_piece(uint32_t off, const uint8_t *d, uint32_t n) {
    if (!g_full) return;
    if (off == 0u) g_got = 0u;
    if (off != g_got || n > FULL_BYTES - off) return; /* a gap: the CRC will tell */
    memcpy((uint8_t *)g_up->w + off, d, n);
    g_got = off + n;
}
int pi_full_store(uint32_t crc) {
    if (!g_full) return 2;
    full_t *up = g_up, *to = find(crc);
    if (g_got != FULL_BYTES || qspi_crc32((const uint8_t *)up->w, FULL_BYTES) != crc) return 1;
    for (int i = 0; i < PI_FULL_WEIGHTS; i++) if (!(up->w[i] > -1e9f && up->w[i] < 1e9f)) return 1;
    for (int i = 0; !to && i < FULL_POOL; i++) if (!FULL(i)->used) to = FULL(i);
    for (int i = 0; !to && i < FULL_POOL; i++) if (!in_use(FULL(i)->crc)) to = FULL(i);
    if (!to) return 2;
    if (to->used && to->crc == crc && memcmp(to->w, up->w, FULL_BYTES) == 0) return 0;
    pi_store_begin();
    memcpy(to->w, up->w, FULL_BYTES);
    to->crc = crc;
    to->used = 1u;
    if (pi_store_sector(0u))
        pi_store_touch(PI_FULL_SECTOR + (uint32_t)(((uint8_t *)to - g_full) / PI_SECTOR), PI_FULL_STRIDE);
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
/* The pedal's nam_rest.h works out what a capture holds after a long silence. Here it plays the silence, a
 * block at a time: there is time for it, and it is right for both sizes. `layer`: 0 clears the memory, 1 plays. */
#define REST_CLEAR 8192u
void nam_rest_begin(nam_rest_t *j) { memset(j, 0, sizeof *j); }
int nam_rest_step(nam_a2lite_t *i, nam_rest_t *j, int max_cols) {
    (void)max_cols;
    if (j->layer == 0u) {
        const size_t off = (size_t)j->col * REST_CLEAR, left = sizeof *i->state - off;
        memset((uint8_t *)i->state + off, 0, left < REST_CLEAR ? left : REST_CLEAR);
        j->col++;
        if (left <= REST_CLEAR) { j->layer = 1u; j->col = 0; }
        return 0;
    }
    float zero[DSP_BLOCK_SIZE] = { 0 }, out[DSP_BLOCK_SIZE];
    const float *in_p[1] = { zero };
    float *out_p[1] = { out };
    pi_nam_process(i, in_p, out_p, DSP_BLOCK_SIZE);
    j->col += DSP_BLOCK_SIZE;
    return j->col >= NAM_A2LITE_PREWARM_SAMPLES;
}
void pi_nam_prewarm(nam_a2lite_t *i) {
    if (i->weights->is_full) nam_a2full_prewarm(&i->full);
    else                     nam_a2lite_prewarm(&i->lite);
}
