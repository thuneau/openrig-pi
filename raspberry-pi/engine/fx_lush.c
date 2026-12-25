/* Lush Hall, Lush Plate and Lush Room: a stereo reverb at the full 48 kHz, in the spirit of the
 * studio reverbs of the 1980s, whose tail never stands still.
 *
 * The guitar goes through a pre-delay and four allpass filters a side, which turn a pick into a
 * soft cloud, into 16 delay lines that all feed each other (a feedback delay network; Stautner and
 * Puckette 1982, Jot 1991) through a Hadamard matrix, which loses nothing. Each line loses just as
 * much per trip as its length asks for, separately for bass, middle and treble, so the whole tail
 * dies away evenly. Every line's length drifts by itself, on a slow wave of its own speed plus a
 * random walk: that is the movement, and it keeps single tones from ringing.
 * Written from those papers. No code or measurements of any product were used. */
#include "fx_lush.h"

#define LINES 16u
#define RING  8192u
#define PRE   16384u
#define DIFF  1024u
#define N     RIG_FX_BLOCK
#define SHIFT 528u /* the lines write at different places, or they would push each other out of the cache */
typedef float v4 __attribute__((vector_size(16)));
typedef int32_t i4 __attribute__((vector_size(16)));

typedef struct {
    uint16_t line[LINES];
    uint16_t diff[2][4];
    float g;                    /* how much the allpasses smear */
    float direct;               /* the smeared guitar itself in the output: a plate answers at once */
    float early;                /* a room's first reflections */
    float swing;                /* samples the lines drift at Modulation 100 % */
    float level;
} shape_t;
static const shape_t SHAPE[LUSH_TYPES] = {
    { { 1777, 1949, 2113, 2281, 2437, 2609, 2767, 2953, 3121, 3307, 3461, 3631, 3803, 3967, 4153, 4337 },
      { { 211, 367, 571, 857 }, { 223, 353, 587, 829 } }, 0.62f, 0.07f, 0.00f, 26.0f, 10.5f },
    { { 631, 743, 839, 947, 1051, 1153, 1259, 1361, 1459, 1567, 1669, 1777, 1873, 1979, 2081, 2203 },
      { { 113, 181, 293, 431 }, { 127, 173, 307, 419 } }, 0.70f, 0.20f, 0.00f, 14.0f, 10.5f },
    { { 337, 389, 443, 499, 557, 607, 661, 719, 773, 829, 883, 941, 997, 1051, 1109, 1163 },
      { { 89, 149, 241, 367 }, { 97, 139, 251, 359 } }, 0.60f, 0.00f, 1.10f, 8.0f, 7.0f },
};
/* First reflections of a room of some 6 x 5 x 3 m, in samples, left and right, and how loud. */
static const uint16_t WALL[2][6] = { { 197, 341, 463, 701, 907, 1193 }, { 233, 311, 521, 643, 977, 1129 } };
static const float WALL_G[6] = { 0.80f, -0.66f, 0.58f, 0.46f, -0.38f, 0.30f };

typedef struct {
    float ring[LINES][RING];
    float pre[2][PRE];
    float diff[2][4][DIFF];
    v4 lp[4], bass[4];          /* the lines' filters */
    v4 g[4], p[4], b[4];        /* gain, treble and bass loss, as they are now */
    v4 tg[4], tp[4], tb[4];     /* and where they are going */
    float at[LINES];            /* how far each line is off its length */
    float walk[LINES];
    uint32_t phase[LINES], step[LINES], random;
    uint32_t w;
    float in_lp[2], in_hp[2], bw, tbw;
    float swing;
    uint32_t tap, next_tap;     /* pre-delay: changes fade over */
    float fade;
    float level, tlevel;
    float seen[5];
    int started;
} lush_t;
typedef char lush_fits[sizeof(lush_t) <= LUSH_BYTES ? 1 : -1];

static float clip01(float x) { return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x; }
/* 2^x, within 0.01 %, x in -126..127 */
static float pow2(float x) {
    int i = (int)x;
    if (x < (float)i) i--;
    const float f = x - (float)i;
    union { uint32_t u; float f; } e = { (uint32_t)(i + 127) << 23 };
    return e.f * (1.0f + f * (0.693147f + f * (0.240227f + f * (0.0558f + f * 0.010826f))));
}
/* The Decay knob, 0..1, in seconds: every step sounds equally big. */
float fx_lush_decay(int type, float knob) {
    static const float FROM[LUSH_TYPES] = { 0.6f, 0.4f, 0.15f }, OCTAVES[LUSH_TYPES] = { 4.90689f, 4.32193f, 3.80735f };
    return FROM[type - 1] * pow2(OCTAVES[type - 1] * clip01(knob));
}
static float root(float x) { /* square root of 0..big */
    union { float f; uint32_t u; } e = { x };
    if (!(x > 1e-12f)) return 0.0f;
    e.u = (e.u >> 1) + 0x1FBD1DF5u;
    e.f = 0.5f * (e.f + x / e.f);
    return 0.5f * (e.f + x / e.f);
}
static float clip(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }

static void start(void *memory) {
    lush_t *s = (lush_t *)memory;
    s->random = 0x2F6E2B1u;
    for (uint32_t i = 0; i < LINES; i++) { /* 0.13 to 0.61 Hz, no two alike */
        s->phase[i] = i * 0x9E3779B9u;
        s->step[i] = (uint32_t)((0.13f + 0.032f * (float)((i * 7u) % LINES)) * (4294967296.0f / 48000.0f));
    }
}

/* Decay in seconds, damping 0..1 and bass times the decay, as each line's loss per trip. */
static void set(lush_t *s, const shape_t *k, const float *knob) {
    const float t = clip(knob[LUSH_DECAY], 0.1f, 30.0f);
    const float damp = clip(knob[LUSH_DAMP], 0.0f, 1.0f);
    const float bass = clip(knob[LUSH_BASS], 0.25f, 4.0f);
    const float tb = clip(t * bass, 0.05f, 40.0f);
    /* the treble's decay as a part of the middle's: 0.8 down to 0.05 */
    const float a = 0.8f * pow2(-4.0f * damp), a2 = 1.0f - 1.0f / (a * a);
    float lost = 0.0f;
    for (uint32_t i = 0; i < LINES; i++) {
        const float trip = (float)k->line[i] * (1.0f / 48000.0f);
        const float g = pow2(-9.965784f * trip / t);        /* 60 dB in t */
        const float gb = pow2(-9.965784f * trip / tb);
        /* Jot's one-pole: right at 0 Hz and at the top */
        const float p = clip(0.575646f * (-3.0f * trip / t) * a2, 0.0f, 0.97f);
        s->tg[i / 4u][i % 4u] = g;
        s->tp[i / 4u][i % 4u] = 1.0f - p;
        s->tb[i / 4u][i % 4u] = gb / g - 1.0f;
        lost += 1.0f - g * g;
    }
    /* A long tail piles up: part of that is taken back, so that Decay doesn't act as a volume. */
    const float e = root(lost * (1.0f / (float)LINES));
    s->tlevel = k->level * root(e * root(e)); /* loss to the power of 3/8 */
    s->tbw = 0.92f - 0.62f * damp;
    if (!s->started) {
        for (int i = 0; i < 4; i++) { s->g[i] = s->tg[i]; s->p[i] = s->tp[i]; s->b[i] = s->tb[i]; }
        s->level = s->tlevel;
        s->bw = s->tbw;
        s->swing = k->swing * clip(knob[LUSH_MOD], 0.0f, 1.0f);
    }
}

static inline v4 splat(float x) { return (v4){ x, x, x, x }; }
/* 4 x 4 numbers mixed along and across: every one of the 16 goes to all 16 at the same strength. */
static inline void mix(v4 x[4]) {
    for (int turn = 0; turn < 2; turn++) {
        const v4 a = x[0] + x[1], b = x[0] - x[1], c = x[2] + x[3], d = x[2] - x[3];
        const v4 p = a + c, q = b + d, r = a - c, t = b - d;
        const v4 pq = __builtin_shuffle(p, q, (i4){ 0, 4, 1, 5 }), pq2 = __builtin_shuffle(p, q, (i4){ 2, 6, 3, 7 });
        const v4 rt = __builtin_shuffle(r, t, (i4){ 0, 4, 1, 5 }), rt2 = __builtin_shuffle(r, t, (i4){ 2, 6, 3, 7 });
        x[0] = __builtin_shuffle(pq, rt, (i4){ 0, 1, 4, 5 });
        x[1] = __builtin_shuffle(pq, rt, (i4){ 2, 3, 6, 7 });
        x[2] = __builtin_shuffle(pq2, rt2, (i4){ 0, 1, 4, 5 });
        x[3] = __builtin_shuffle(pq2, rt2, (i4){ 2, 3, 6, 7 });
    }
    for (int i = 0; i < 4; i++) x[i] *= 0.25f;
}

static inline __attribute__((always_inline)) void run(void *memory, const shape_t *k, const float *in_l,
        const float *in_r, float *out_l, float *out_r, unsigned n, const float *knob) {
    lush_t *s = (lush_t *)memory;
    int changed = !s->started;
    for (int i = 0; i < 5; i++) if (s->seen[i] != knob[i]) { s->seen[i] = knob[i]; changed = 1; }
    const uint32_t want = (uint32_t)(clip(knob[LUSH_PRE], 0.0f, 320.0f) * 48.0f);
    if (changed) set(s, k, knob);
    if (!s->started) { s->tap = s->next_tap = want; s->fade = 0.0f; s->started = 1; }
    if (s->tap == s->next_tap && want != s->tap) { s->next_tap = want; s->fade = 0.0f; }

    /* everything a knob moves glides there within some 20 ms */
    const float step = 0.04f / (float)n;
    v4 g[4], tr[4], bs[4], dg[4], dt[4], db[4];
    for (int i = 0; i < 4; i++) {
        g[i] = s->g[i]; tr[i] = s->p[i]; bs[i] = s->b[i];
        dg[i] = step * (s->tg[i] - g[i]); dt[i] = step * (s->tp[i] - tr[i]); db[i] = step * (s->tb[i] - bs[i]);
    }
    float lev = s->level;
    const float dl = step * (s->tlevel - lev);
    s->bw += 0.04f * (s->tbw - s->bw);
    s->swing += 0.02f * (k->swing * clip(knob[LUSH_MOD], 0.0f, 1.0f) - s->swing);

    const uint32_t w = s->w, tap = s->tap;
    const float fade0 = s->fade;
    float x[2][N];
    const float *in[2] = { in_l, in_r };
    float early[2][N];
    for (int c = 0; c < 2; c++) {
        float *pre = s->pre[c], lp = s->in_lp[c], hp = s->in_hp[c], fade = s->fade;
        for (unsigned i = 0; i < n; i++) pre[(w + i) & (PRE - 1u)] = in[c][i];
        for (unsigned i = 0; i < n; i++) {
            const float a = pre[(w + i - tap) & (PRE - 1u)], b = pre[(w + i - s->next_tap) & (PRE - 1u)];
            float v = a + fade * (b - a);
            if (tap != s->next_tap) fade = fade < 0.999f ? fade + 0.001f : 1.0f;
            hp += 0.0052f * (v - hp); /* nothing under 40 Hz: rumble isn't music */
            lp += s->bw * (v - hp - lp);
            x[c][i] = lp;
        }
        s->in_lp[c] = lp; s->in_hp[c] = hp;
        if (c == 1 && s->tap != s->next_tap) { s->fade = fade; if (fade >= 1.0f) s->tap = s->next_tap; }
        if (k->early > 0.0f) for (unsigned i = 0; i < n; i++) {
            float a = 0.0f, b = 0.0f;
            for (int j = 0; j < 6; j++) {
                const float *side = s->pre[c ^ (j & 1)];
                a += WALL_G[j] * side[(w + i - tap - WALL[c][j]) & (PRE - 1u)];
                b += WALL_G[j] * side[(w + i - s->next_tap - WALL[c][j]) & (PRE - 1u)];
            }
            const float f = fade0 + 0.001f * (float)i;
            early[c][i] = tap == s->next_tap ? a : a + (f < 1.0f ? f : 1.0f) * (b - a);
        }
        for (int a = 0; a < 4; a++) {
            float *m = s->diff[c][a];
            const uint32_t d = k->diff[c][a];
            for (unsigned i = 0; i < n; i++) {
                const float old = m[(w + i - d) & (DIFF - 1u)], y = x[c][i] + k->g * old;
                m[(w + i) & (DIFF - 1u)] = y;
                x[c][i] = old - k->g * y;
            }
        }
    }

    /* read the lines, each at its own drifting place, between samples with a cubic curve */
    v4 z[N][4];
    for (uint32_t l = 0; l < LINES; l++) {
        s->phase[l] += s->step[l] * n;
        const float ph = (float)(int32_t)s->phase[l] * (1.0f / 2147483648.0f);
        const float wave = 4.0f * ph * (1.0f - (ph < 0.0f ? -ph : ph));
        s->random = s->random * 1664525u + 1013904223u;
        s->walk[l] += 0.0025f * ((float)(int32_t)s->random * (1.0f / 2147483648.0f) * 9.0f - s->walk[l]);
        const float to = s->swing * clip(0.7f * wave + s->walk[l], -1.0f, 1.0f);
        float at = s->at[l] + (float)k->line[l];
        /* never faster than a drift of 1 in 400: about 4 cents */
        const float slope = clip((to - s->at[l]) / (float)n, -0.0025f, 0.0025f);
        const float *r = s->ring[l];
        for (unsigned i = 0; i < n; i++) {
            const uint32_t d = (uint32_t)at;
            const float f = at - (float)d;
            const uint32_t q = w + l * SHIFT + i - d;
            const float a = r[(q + 1u) & (RING - 1u)], b = r[q & (RING - 1u)], c = r[(q - 1u) & (RING - 1u)], e = r[(q - 2u) & (RING - 1u)];
            const float c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2.0f * c - 0.5f * e, c3 = 0.5f * (e - a) + 1.5f * (b - c);
            ((float *)z[i])[l] = b + f * (c1 + f * (c2 + f * c3));
            at += slope;
        }
        s->at[l] = at - (float)k->line[l];
    }

    static const v4 INTO_L[4] = { { 1, 0, -1, 0 }, { 1, 0, 1, 0 }, { -1, 0, 1, 0 }, { 1, 0, -1, 0 } };
    static const v4 INTO_R[4] = { { 0, 1, 0, 1 }, { 0, -1, 0, 1 }, { 0, 1, 0, -1 }, { 0, 1, 0, 1 } };
    static const v4 OUT_L[4] = { { 1, 1, 1, -1 }, { 1, -1, 1, 1 }, { 1, 1, -1, 1 }, { -1, 1, 1, 1 } };
    static const v4 OUT_R[4] = { { 1, -1, 1, 1 }, { 1, 1, 1, -1 }, { -1, 1, 1, 1 }, { 1, 1, -1, 1 } };
    v4 lp[4], ba[4];
    for (int i = 0; i < 4; i++) { lp[i] = s->lp[i]; ba[i] = s->bass[i]; }
    for (unsigned i = 0; i < n; i++) {
        v4 l = splat(0.0f), r = splat(0.0f), y[4];
        const v4 xl = splat(x[0][i] * 0.35355f), xr = splat(x[1][i] * 0.35355f);
        for (int j = 0; j < 4; j++) {
            l += OUT_L[j] * z[i][j];
            r += OUT_R[j] * z[i][j];
            g[j] += dg[j]; tr[j] += dt[j]; bs[j] += db[j];
            lp[j] += tr[j] * (z[i][j] - lp[j]);       /* the treble goes first */
            ba[j] += 0.032f * (lp[j] - ba[j]);          /* below some 250 Hz */
            y[j] = g[j] * (lp[j] + bs[j] * ba[j]);
        }
        mix(y);
        for (int j = 0; j < 4; j++) z[i][j] = y[j] + INTO_L[j] * xl + INTO_R[j] * xr;
        lev += dl;
        out_l[i] = lev * (0.25f * (l[0] + l[1] + l[2] + l[3]) + k->direct * x[0][i]) + (k->early > 0.0f ? k->early * early[0][i] : 0.0f);
        out_r[i] = lev * (0.25f * (r[0] + r[1] + r[2] + r[3]) + k->direct * x[1][i]) + (k->early > 0.0f ? k->early * early[1][i] : 0.0f);
    }
    for (int i = 0; i < 4; i++) { s->lp[i] = lp[i]; s->bass[i] = ba[i]; s->g[i] = g[i]; s->p[i] = tr[i]; s->b[i] = bs[i]; }
    s->level = lev;
    for (uint32_t l = 0; l < LINES; l++) {
        float *r = s->ring[l];
        for (unsigned i = 0; i < n; i++) r[(w + l * SHIFT + i) & (RING - 1u)] = clip(((float *)z[i])[l], -8.0f, 8.0f);
    }
    s->w = w + n;
}

#define TYPE(name, i) static void name(void *m, const float *a, const float *b, float *c, float *d, unsigned n, \
    const float *k) { run(m, &SHAPE[i], a, b, c, d, n, k); }
TYPE(hall, 0) TYPE(plate, 1) TYPE(room, 2)

#define KNOBS(lo, hi, normal, pre, bass) 5u, { { "Decay", lo, hi, normal, "s" }, { "Damping", 0, 1, 0.4f, "" }, \
    { "Modulation", 0, 1, 0.45f, "" }, { "Pre-delay", 0, 250, pre, "ms" }, { "Bass decay", 0.4f, 2.5f, bass, "x" } }
const rig_fx_t fx_lush[LUSH_TYPES] = {
    { RIG_FX_VERSION, "Lush Hall",  LUSH_BYTES, KNOBS(0.6f, 18.0f, 3.3f, 24, 1.25f), start, hall },
    { RIG_FX_VERSION, "Lush Plate", LUSH_BYTES, KNOBS(0.4f, 8.0f, 1.8f, 6, 0.9f), start, plate },
    { RIG_FX_VERSION, "Lush Room",  LUSH_BYTES, KNOBS(0.15f, 2.1f, 0.56f, 3, 0.8f), start, room },
};
