#include "pi_fx.h"
#include "board.h"
#include "qspi_ro.h"
#include <string.h>
#define LD(x)    __atomic_load_n(&(x), __ATOMIC_SEQ_CST)
#define ST(x, v) __atomic_store_n(&(x), (v), __ATOMIC_SEQ_CST)
#define MAGIC  0x31584652u /* "RFX1" */
#define FORMAT 1u
#define V1_BYTES 440u      /* rig_fx_t of version 1 */
#define V2_BYTES 448u
#define SLOT_BYTES ((size_t)RIG_FX_LOADED_BYTES + RIG_FX_LOADED_MORE)
#define TRIAL  5u          /* seconds a new effect has to survive */

typedef struct { uint32_t magic, crc, format, code, entry, places, spare[10]; } head_t; /* build.py */
_Static_assert(sizeof(head_t) == 64, "effect file");
typedef struct { const rig_fx_t *fx; void *code; uint32_t state, no; } entry_t;
static entry_t  g_fx[PI_FX_COUNT + 1];
static uint32_t g_serial, g_blocks, g_no;
static uint32_t g_inside;  /* the effect the engine's core is in right now */

/* ---- core 0 ---- */
static pi_fx_io_t g_io;
static int      g_scan;
static uint8_t  g_aside[PI_FX_COUNT + 1], g_trying[PI_FX_COUNT + 1];
static unsigned g_tries;
static uint32_t g_since;

const char *pi_fx_wrong(const uint8_t *d, uint32_t bytes) {
    const head_t *h = (const head_t *)(const void *)d;
    if (bytes < sizeof *h || bytes > PI_FX_MAX || h->magic != MAGIC) return "not an effect";
    if (h->format != FORMAT) return "made for another version";
    if (h->code > PI_FX_MAX || h->places > 4096u || bytes != sizeof *h + h->code + 4u * h->places) return "incomplete";
    if (qspi_crc32(d + 8, bytes - 8u) != h->crc) return "damaged";
    if (h->entry % 8u || h->entry + V1_BYTES > h->code) return "damaged";
    const uint32_t *place = (const uint32_t *)(const void *)(d + sizeof *h + h->code);
    for (uint32_t i = 0; i < h->places; i++) {
        uint64_t v;
        if (place[i] % 8u || place[i] + 8u > h->code) return "damaged";
        memcpy(&v, d + sizeof *h + place[i], 8);
        if (v >= h->code) return "damaged";
    }
    return 0;
}
static int text_ok(const char *s, const uint8_t *code, uint32_t bytes, uint32_t most) {
    const uint8_t *p = (const uint8_t *)s;
    if (!p) return 1;
    if (p < code || p >= code + bytes) return 0;
    for (uint32_t i = 0; i <= most && p + i < code + bytes; i++) if (!p[i]) return 1;
    return 0;
}
static int fx_ok(const rig_fx_t *f, const uint8_t *c, uint32_t n) {
    const uint8_t *s = (const uint8_t *)(uintptr_t)f->start, *p = (const uint8_t *)(uintptr_t)f->process;
    if (f->version < 1u || f->version > RIG_FX_VERSION) return 0;
    if (f->version >= 2u && ((const uint8_t *)f + V2_BYTES > c + n || f->more > RIG_FX_LOADED_MORE)) return 0;
    if (f->version >= 3u && ((const uint8_t *)f + sizeof *f > c + n || !text_ok(f->shows, c, n, 40u) || (f->shows && f->bytes < sizeof(rig_fx_show_t)))) return 0;
    if (f->bytes > RIG_FX_LOADED_BYTES || f->knobs > RIG_FX_LOADED_KNOBS) return 0;
    if (s < c || s >= c + n || p < c || p >= c + n || !f->name || !text_ok(f->name, c, n, 23u) || !text_ok(f->author, c, n, 31u) || !text_ok(f->about, c, n, 119u)) return 0;
    for (uint32_t k = 0; k < f->knobs; k++) {
        const rig_fx_knob_t *q = &f->knob[k];
        if (!q->name || !text_ok(q->name, c, n, 15u) || !text_ok(q->unit, c, n, 7u) || !text_ok(q->choices, c, n, 79u)) return 0;
        if (q->even && !(q->lo > 0.0f && q->hi > q->lo)) return 0;
    }
    return 1;
}
/* Takes an effect away from the engine's core and waits until it has let go of it. */
static void take_away(int n) {
    entry_t *e = &g_fx[n];
    void *code = e->code;
    ST(e->fx, (const rig_fx_t *)0);
    ST(e->state, PI_FX_NONE);
    ST(g_serial, g_serial + 1u);
    if (!code) return;
    const uint32_t from = LD(g_blocks);
    const uint32_t t = board_cycles();
    while (LD(g_blocks) - from < 2u && board_cycles() - t < 12000000u) {} /* 1 ms; 20 at most */
    e->code = 0;
    g_io.release(code);
}
int pi_fx_put(int n, const uint8_t *d, uint32_t bytes) {
    if (n < 1 || n > PI_FX_COUNT) return 0;
    if (!bytes) { take_away(n); return 1; }
    if (pi_fx_wrong(d, bytes)) return 0;
    const head_t *h = (const head_t *)(const void *)d;
    uint8_t *code = (uint8_t *)g_io.alloc(h->code);
    if (!code) return 0;
    memcpy(code, d + sizeof *h, h->code);
    const uint32_t *place = (const uint32_t *)(const void *)(d + sizeof *h + h->code);
    for (uint32_t i = 0; i < h->places; i++) {
        uint64_t v;
        memcpy(&v, code + place[i], 8);
        v += (uint64_t)(uintptr_t)code;
        memcpy(code + place[i], &v, 8);
    }
    const rig_fx_t *f = (const rig_fx_t *)(const void *)(code + h->entry);
    if (!fx_ok(f, code, h->code)) { g_io.release(code); return 0; }
    g_io.ready(code, h->code);
    take_away(n);
    entry_t *e = &g_fx[n];
    e->code = code;
    ST(e->no, ++g_no);
    ST(e->state, g_aside[n] ? PI_FX_ASIDE : PI_FX_READY);
    ST(e->fx, f);
    ST(g_serial, g_serial + 1u);
    return 1;
}
int pi_fx_again(int n) {
    if (n < 1 || n > PI_FX_COUNT || !g_fx[n].fx) return 0;
    g_aside[n] = 0u;
    ST(g_fx[n].no, ++g_no);
    ST(g_fx[n].state, PI_FX_READY);
    ST(g_serial, g_serial + 1u);
    return 1;
}
void pi_fx_open(const pi_fx_io_t *io) {
    g_io = *io;
    g_scan = 1;
    uint8_t was[PI_FX_COUNT];
    const int n = g_io.keeps ? g_io.marked(was, sizeof was) : 0;
    for (int i = 0; i < n; i++) if (was[i] >= 1u && was[i] <= PI_FX_COUNT) g_aside[was[i]] = 1u;
    if (n > 0) (void)g_io.mark(was, 0u);
}
int pi_fx_step(void) {
    if (!g_scan) return 0;
    /* The engine's core stuck in an effect? This one still runs. */
    static uint32_t blocks, since, told;
    const uint32_t in = LD(g_inside), at = LD(g_blocks), now = g_io.seconds();
    if (!in || at != blocks) { blocks = at; since = now; }
    else if (now - since >= 2u && !told) {
        const uint8_t n = (uint8_t)in;
        told = 1u;
        if (g_io.keeps) (void)g_io.mark(&n, 1u);
        if (g_io.hung) g_io.hung((int)in);
        return 1;
    }
    if (g_scan <= PI_FX_COUNT) {
        const int n = g_scan++;
        const uint32_t bytes = g_io.keeps ? g_io.size(n) : 0u;
        if (bytes < sizeof(head_t) || bytes > PI_FX_MAX) return 1;
        void *d = g_io.alloc(bytes);
        if (d && g_io.read(n, d, bytes)) (void)pi_fx_put(n, (const uint8_t *)d, bytes);
        if (d) g_io.release(d);
        return 1;
    }
    /* Before an effect plays for the first time its number goes to the card. Still there at the next start: it hung. */
    int new_ones = 0;
    for (int n = 1; n <= PI_FX_COUNT; n++) if (LD(g_fx[n].state) == PI_FX_ASKS) { g_trying[g_tries++] = (uint8_t)n; new_ones++; if (g_tries >= PI_FX_COUNT) break; }
    if (new_ones) {
        if (g_io.keeps) (void)g_io.mark(g_trying, g_tries);
        g_since = g_io.seconds();
        for (unsigned i = g_tries - (unsigned)new_ones; i < g_tries; i++) ST(g_fx[g_trying[i]].state, PI_FX_PLAYS);
        return 1;
    }
    if (g_tries && !told && g_io.seconds() - g_since > TRIAL) {
        if (g_io.keeps) (void)g_io.mark(g_trying, 0u);
        g_tries = 0u;
        return 1;
    }
    return 0;
}

/* ---- the engine's core ---- */
#define SLOTS 16
static uint8_t *g_mem;
static struct { uint32_t no, cleared; uint8_t file; } g_slot[SLOTS];
static struct { rig_fx_show_t is; uint32_t at; uint8_t file; } g_show[SLOTS];
static struct { uint32_t calls, slow; } g_time[PI_FX_COUNT + 1];
typedef struct { const rig_fx_t *fx; void *mem; const float *l, *r; float *ol, *or_; const float *knob; unsigned n; } job_t;

void pi_fx_init(void *mem, unsigned slots) { g_mem = slots <= SLOTS ? (uint8_t *)mem : 0; pi_guard_init(); }
void pi_fx_block(void) { ST(g_blocks, g_blocks + 1u); }
void pi_fx_clear(int slot) { if (slot >= 0 && slot < SLOTS) g_slot[slot].no = 0u; }
const char *pi_fx_shows(int n) { const rig_fx_t *f = pi_fx_get(n); return f && f->version >= 3u ? f->shows : 0; }
int pi_fx_show(int slot, rig_fx_show_t *to) {
    if (slot < 0 || slot >= SLOTS || !g_show[slot].file || g_blocks - g_show[slot].at > 4u) return 0;
    *to = g_show[slot].is;
    return 1;
}
uint32_t pi_fx_serial(void) { return LD(g_serial); }
int pi_fx_state(int n) { return n >= 1 && n <= PI_FX_COUNT ? (int)LD(g_fx[n].state) : PI_FX_NONE; }
const rig_fx_t *pi_fx_get(int n) { return n >= 1 && n <= PI_FX_COUNT ? LD(g_fx[n].fx) : 0; }

static float log2_of(float x) {
    union { float f; uint32_t u; } v = { x };
    const float e = (float)(int)(v.u >> 23) - 127.0f;
    v.u = (v.u & 0x7FFFFFu) | 0x3F800000u;
    const float t = (v.f - 1.0f) / (v.f + 1.0f), t2 = t * t;
    return e + 2.8853901f * t * (1.0f + t2 * (0.3333333f + t2 * (0.2f + t2 * (0.1428571f + t2 * 0.1111111f))));
}
static float power2(float x) {
    int i = (int)x;
    if ((float)i > x) i--;
    const float f = x - (float)i;
    union { uint32_t u; float f; } v = { (uint32_t)(i + 127) << 23 };
    return v.f * (1.0f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * (0.0096181f + f * 0.0013333f)))));
}
static float value(const rig_fx_knob_t *q, uint8_t v) {
    const float t = (float)(v & 127u) * (1.0f / 127.0f);
    if (q->choices) {
        unsigned n = 1u;
        for (const char *c = q->choices; *c; c++) if (*c == '|') n++;
        return (float)(int)(t * (float)(n - 1u) + 0.5f);
    }
    if (q->even) return q->lo * power2(t * log2_of(q->hi / q->lo));
    return q->lo + t * (q->hi - q->lo);
}
static void start_it(void *a) { const job_t *j = (const job_t *)a; j->fx->start(j->mem); }
static void play_it(void *a) { const job_t *j = (const job_t *)a; j->fx->process(j->mem, j->l, j->r, j->ol, j->or_, j->n, j->knob); }
static int stop(int n, uint32_t why) {
    ST(g_fx[n].state, why);
    ST(g_serial, g_serial + 1u);
    return 0;
}
int pi_fx_play(int slot, int n, const float *l, const float *r, float *ol, float *or_, unsigned samples, const uint8_t knob[RIG_FX_LOADED_KNOBS], float hz, float bpm, float beat) {
    if (!g_mem || slot < 0 || slot >= SLOTS || n < 1 || n > PI_FX_COUNT) return 0;
    entry_t *e = &g_fx[n];
    const rig_fx_t *fx = LD(e->fx);
    if (!fx) { g_slot[slot].no = 0u; return 0; }
    if (LD(e->state) != PI_FX_PLAYS) {
        uint32_t ready = PI_FX_READY;
        (void)__atomic_compare_exchange_n(&e->state, &ready, PI_FX_ASKS, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        g_slot[slot].no = 0u;
        return 0;
    }
    float k[RIG_FX_KNOBS] = { 0 };
    job_t j = { fx, g_mem + (size_t)slot * SLOT_BYTES, l, r, ol, or_, k, samples };
    const uint32_t no = LD(e->no);
    if (g_slot[slot].no != no || g_slot[slot].file != n) { g_slot[slot].no = no; g_slot[slot].file = (uint8_t)n; g_slot[slot].cleared = 0u; }
    if (g_slot[slot].cleared <= fx->bytes) { /* 64 KB in every block */
        const uint32_t at = g_slot[slot].cleared, left = fx->bytes - at, m = left < 65536u ? left : 65536u;
        memset((uint8_t *)j.mem + at, 0, m);
        g_slot[slot].cleared = at + m;
        if (at + m < fx->bytes) return 0;
        g_slot[slot].cleared = RIG_FX_LOADED_BYTES + 1u;
        g_time[n].calls = g_time[n].slow = 0u;
        ST(g_inside, (uint32_t)n);
        const int bad = pi_guard_call(start_it, &j);
        ST(g_inside, 0u);
        if (bad) return stop(n, PI_FX_CRASHED);
    }
    for (uint32_t i = 0; i < fx->knobs; i++) k[i] = value(&fx->knob[i], knob[i]);
    if (hz > 0.0f) k[0] = hz;
    k[RIG_FX_BPM] = bpm; k[RIG_FX_BEAT] = beat;
    const uint32_t t = board_cycles();
    ST(g_inside, (uint32_t)n);
    const int bad = pi_guard_call(play_it, &j);
    ST(g_inside, 0u);
    if (bad) return stop(n, PI_FX_CRASHED);
    if (board_cycles() - t > 250u * 600u) g_time[n].slow++; /* half of the time there is */
    if (++g_time[n].calls >= 200u) {
        if (g_time[n].slow > 100u) return stop(n, PI_FX_SLOW);
        g_time[n].calls = g_time[n].slow = 0u;
    }
    for (unsigned i = 0; i < samples; i++) /* not a number, or far too loud */
        if (!(ol[i] > -1000.0f && ol[i] < 1000.0f && or_[i] > -1000.0f && or_[i] < 1000.0f)) return stop(n, PI_FX_CRASHED);
    g_show[slot].file = 0u;
    if (fx->version >= 3u && fx->shows) { memcpy(&g_show[slot].is, j.mem, sizeof(rig_fx_show_t)); g_show[slot].at = g_blocks; g_show[slot].file = (uint8_t)n; }
    return 1;
}
#if !defined(__aarch64__) || defined(PI_USER_TEST)
void pi_guard_init(void) {}
int pi_guard_call(void (*fn)(void *), void *arg) { fn(arg); return 0; }
/* Off the Pi: an effect that was compiled in. */
void pi_fx_native(int n, const rig_fx_t *fx) { ST(g_fx[n].no, ++g_no); ST(g_fx[n].state, PI_FX_READY); ST(g_fx[n].fx, fx); ST(g_serial, g_serial + 1u); }
#endif
