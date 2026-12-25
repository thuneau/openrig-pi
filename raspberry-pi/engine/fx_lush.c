/* Lush Hall, Plate, Room, Bloom, Choir and Sky: a stereo reverb at the full 48 kHz, in the spirit of the
 * studio reverbs of the 1980s, whose tail never stands still.
 *
 * The guitar goes through a pre-delay and four allpass filters a side, which turn a pick into a
 * soft cloud, into 16 delay lines that all feed each other (a feedback delay network; Stautner and
 * Puckette 1982, Jot 1991) through a Hadamard matrix, which loses nothing. Each line loses just as
 * much per trip as its length asks for, separately for bass, middle and treble, so the whole tail
 * dies away evenly. Every line's length drifts by itself, on a slow wave of its own speed plus a
 * random walk: that is the movement, and it keeps single tones from ringing.
 * Bloom sends the guitar in little by little, in scattered echoes that grow over the swell. Choir lets the
 * tail out through the resonances of a singing voice, which wander between vowels. Sky feeds part of the
 * tail back an interval higher (or lower), so that it climbs while it dies away.
 * Written from those papers. No code or measurements of any product were used. */
#include "fx_lush.h"

#define LINES 16u
#define RING  8192u
#define PRE   131072u /* 2.7 s: the pre-delay and Bloom's swell */
#define TAPS  28u
#define SHIFTER 16384u
#define SMEAR 4096u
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
    float dry_in;               /* 0: Bloom, whose guitar comes in through the swell only */
    float swing;                /* samples the lines drift at Modulation 100 % */
    float level;
    float damp;                 /* what Damping 100 % is, of the most the filters can do */
} shape_t;
static const shape_t SHAPE[LUSH_TYPES] = {
    { { 1777, 1949, 2113, 2281, 2437, 2609, 2767, 2953, 3121, 3307, 3461, 3631, 3803, 3967, 4153, 4337 },
      { { 211, 367, 571, 857 }, { 223, 353, 587, 829 } }, 0.62f, 0.07f, 0.00f, 1.0f, 26.0f, 10.5f, 0.50f },
    { { 631, 743, 839, 947, 1051, 1153, 1259, 1361, 1459, 1567, 1669, 1777, 1873, 1979, 2081, 2203 },
      { { 113, 181, 293, 431 }, { 127, 173, 307, 419 } }, 0.70f, 0.20f, 0.00f, 1.0f, 14.0f, 10.5f, 0.60f },
    { { 337, 389, 443, 499, 557, 607, 661, 719, 773, 829, 883, 941, 997, 1051, 1109, 1163 },
      { { 89, 149, 241, 367 }, { 97, 139, 251, 359 } }, 0.60f, 0.00f, 1.10f, 1.0f, 8.0f, 7.0f, 0.55f },
    { { 1777, 1949, 2113, 2281, 2437, 2609, 2767, 2953, 3121, 3307, 3461, 3631, 3803, 3967, 4153, 4337 },
      { { 311, 467, 701, 1009 }, { 337, 443, 733, 983 } }, 0.68f, 0.00f, 0.00f, 0.0f, 28.0f, 10.5f, 0.75f },
    { { 1777, 1949, 2113, 2281, 2437, 2609, 2767, 2953, 3121, 3307, 3461, 3631, 3803, 3967, 4153, 4337 },
      { { 211, 367, 571, 857 }, { 223, 353, 587, 829 } }, 0.66f, 0.05f, 0.00f, 1.0f, 30.0f, 10.5f, 0.65f },
    { { 1777, 1949, 2113, 2281, 2437, 2609, 2767, 2953, 3121, 3307, 3461, 3631, 3803, 3967, 4153, 4337 },
      { { 211, 367, 571, 857 }, { 223, 353, 587, 829 } }, 0.68f, 0.05f, 0.00f, 1.0f, 26.0f, 10.5f, 0.70f },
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
    /* Bloom */
    float tap_at[2][TAPS], tap_g[2][TAPS];
    float len, next_len;
    /* Choir: four resonances in a register, a register a side */
    v4 z1[2], z2[2], f, amp;
    /* Sky */
    float shift[2][SHIFTER], smear[2][2][SMEAR], sh_lp[2][2], sh_hp[2][2], sh_out[2][N], amount;
    uint32_t grain[2];
    float place[2][2], alike[2]; /* where each reader was set down, and how well the two agree (-1..1) */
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
    static const float FROM[LUSH_TYPES] = { 0.6f, 0.4f, 0.15f, 1.0f, 0.8f, 1.0f },
                       OCTAVES[LUSH_TYPES] = { 4.90689f, 4.32193f, 3.80735f, 4.64386f, 4.49185f, 4.32193f };
    return FROM[type - 1] * pow2(OCTAVES[type - 1] * clip01(knob));
}
static float root(float x) { /* square root of 0..big */
    union { float f; uint32_t u; } e = { x };
    if (!(x > 1e-12f)) return 0.0f;
    e.u = (e.u >> 1) + 0x1FBD1DF5u;
    e.f = 0.5f * (e.f + x / e.f);
    return 0.5f * (e.f + x / e.f);
}
static inline v4 splat(float x) { return (v4){ x, x, x, x }; }
static float clip(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }

static void start(void *memory) {
    lush_t *s = (lush_t *)memory;
    s->random = 0x2F6E2B1u;
    for (uint32_t i = 0; i < LINES; i++) { /* 0.13 to 0.61 Hz, no two alike */
        s->phase[i] = i * 0x9E3779B9u;
        s->step[i] = (uint32_t)((0.13f + 0.032f * (float)((i * 7u) % LINES)) * (4294967296.0f / 48000.0f));
    }
    for (int c = 0; c < 2; c++) { /* scattered, growing, half of them upside down */
        float e = 0.0f;
        for (uint32_t j = 0; j < TAPS; j++) {
            s->random = s->random * 1664525u + 1013904223u;
            const float t = ((float)j + (float)(s->random >> 8) * (1.0f / 16777216.0f)) * (1.0f / (float)TAPS);
            float g = 0.04f + t * root(t);
            if (t > 0.88f) g *= (1.0f - t) * 8.33f;
            e += g * g;
            s->tap_at[c][j] = t;
            s->tap_g[c][j] = s->random & 128u ? g : -g;
        }
        for (uint32_t j = 0; j < TAPS; j++) s->tap_g[c][j] /= root(e);
    }
    s->grain[1] = 0x40000000u;
}

/* Decay in seconds, damping 0..1 and bass times the decay, as each line's loss per trip. */
static void set(lush_t *s, const shape_t *k, const float *knob) {
    const float t = clip(knob[LUSH_DECAY], 0.1f, 30.0f);
    const float damp = k->damp * clip(knob[LUSH_DAMP], 0.0f, 1.0f);
    const float bass = k->dry_in > 0.0f && k != &SHAPE[LUSH_CHOIR - 1] ? clip(knob[LUSH_OWN], 0.25f, 4.0f) : 1.0f;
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

/* The resonances of a voice that make oo, oh, ah, eh and ee: where they are and how strong. */
static const float VOWEL[5][4] = { { 340, 720, 2500, 3300 }, { 460, 860, 2700, 3400 }, { 780, 1180, 2850, 3500 }, { 520, 1720, 2600, 3500 }, { 320, 2100, 2850, 3600 } };
static const float LOUD[5][4] = { { 1.0f, 0.50f, 0.16f, 0.12f }, { 1.0f, 0.62f, 0.20f, 0.14f }, { 1.0f, 0.80f, 0.34f, 0.22f }, { 1.0f, 0.55f, 0.40f, 0.24f }, { 1.0f, 0.48f, 0.46f, 0.28f } };
static void sing(lush_t *s, float *l, float *r, unsigned n, float vowel, float mod) {
    const float at = clip(4.0f * vowel + mod * 1.1f * clip(s->walk[3] * 1.6f, -1.0f, 1.0f), 0.0f, 3.999f);
    const int v = (int)at;
    const float t = at - (float)v;
    v4 f, amp;
    for (int i = 0; i < 4; i++) {
        f[i] = VOWEL[v][i] + t * (VOWEL[v + 1][i] - VOWEL[v][i]);
        amp[i] = LOUD[v][i] + t * (LOUD[v + 1][i] - LOUD[v][i]);
    }
    if (s->f[0] == 0.0f) { s->f = f; s->amp = amp; }
    s->f += splat(0.01f) * (f - s->f);
    s->amp += splat(0.01f) * (amp - s->amp);
    float *out[2] = { l, r };
    for (int c = 0; c < 2; c++) {
        const v4 x = s->f * splat((c ? 1.018f : 0.982f) * 3.14159265f / 48000.0f);
        const v4 g = x + x * x * x * splat(0.333f), k = (v4){ 0.115f, 0.085f, 0.062f, 0.062f };
        const v4 a1 = splat(1.0f) / (splat(1.0f) + g * (g + k)), a2 = g * a1, a3 = g * a2, out_g = s->amp * k * splat(3.4f);
        v4 z1 = s->z1[c], z2 = s->z2[c];
        for (unsigned i = 0; i < n; i++) {
            const v4 v3 = splat(out[c][i]) - z2, v1 = a1 * z1 + a2 * v3, v2 = z2 + a2 * z1 + a3 * v3;
            z1 = v1 + v1 - z1;
            z2 = v2 + v2 - z2;
            const v4 y = v1 * out_g;
            out[c][i] = 0.12f * out[c][i] + y[0] + y[1] + y[2] + y[3];
        }
        s->z1[c] = z1; s->z2[c] = z2;
    }
}

/* Where to set a reader down so that it continues what the other one plays: tries every place in a
 * 25 ms stretch behind `from`, compares the last 20 ms of both. Returns the steps behind `from`. */
#define LOOK  80u /* points compared, every 12th sample */
#define TRIES 100u
static float match(const float *m, uint32_t w, float other, float from, float *alike) {
    const uint32_t o = w - (uint32_t)other, f = w - (uint32_t)from;
    float a[LOOK], b[LOOK + TRIES];
    float ea = 1e-9f, best = 0.0f;
    for (uint32_t i = 0; i < LOOK; i++) { a[i] = m[(o - 12u * i) & (SHIFTER - 1u)]; ea += a[i] * a[i]; }
    for (uint32_t i = 0; i < LOOK + TRIES; i++) b[i] = m[(f - 12u * i) & (SHIFTER - 1u)];
    uint32_t at = 0;
    for (uint32_t k = 0; k < TRIES; k++) {
        float c = 0.0f, e = 1e-9f;
        for (uint32_t i = 0; i < LOOK; i++) { c += a[i] * b[k + i]; e += b[k + i] * b[k + i]; }
        if (c > 0.0f && c * c > best * e) { best = c * c / e; at = 12u * k; }
    }
    /* then to the sample, first every third */
    for (uint32_t step = 3u; step; step = step == 3u ? 1u : 0u) {
        const uint32_t reach = step == 3u ? 9u : 2u, low = at > reach ? at - reach : 0u, high = at + reach;
        best = 0.0f;
        for (uint32_t k = low; k <= high; k += step) {
            float c = 0.0f, e = 1e-9f;
            for (uint32_t i = 0; i < LOOK; i++) { const float v = m[(f - k - 12u * i) & (SHIFTER - 1u)]; c += a[i] * v; e += v * v; }
            if (c > 0.0f && c * c > best * e) { best = c * c / e; at = k; }
        }
    }
    *alike = clip(root(best / ea), 0.0f, 1.0f);
    return (float)at;
}

/* Part of the tail, an interval up or down, for the next block's input. Two readers of a short ring move
 * through it faster or slower than the writer; each fades out where it has to jump back, and is set down
 * again where its sound fits the other's, so that the level holds still. Two allpasses blur what is left. */
static void climb(lush_t *s, float raw[2][N], unsigned n, float amount, int interval) {
    static const float RATIO[4][2] = { { 2.0f, 2.0f }, { 1.4983071f, 1.4983071f }, { 2.0f, 1.4983071f }, { 0.5f, 0.5f } };
    static const float GRAIN[2] = { 9600.0f, 10320.0f };
    static const uint32_t BLUR[2][2] = { { 1231, 2459 }, { 1327, 2311 } };
    const float to = 0.95f * amount, da = 0.04f * (to - s->amount) / (float)n;
    float a = s->amount;
    for (int c = 0; c < 2; c++) {
        float *m = s->shift[c], *lp = s->sh_lp[c], *hp = s->sh_hp[c];
        const float grain = GRAIN[c];
        const uint32_t inc = (uint32_t)(int32_t)((1.0f - RATIO[interval][c]) * (4294967296.0f / grain));
        const int up = (int32_t)inc < 0;
        a = s->amount;
        for (unsigned i = 0; i < n; i++) {
            const uint32_t w = s->w + i;
            lp[0] += 0.50f * (raw[c][i] - lp[0]);   /* what would land above 20 kHz stays out */
            lp[1] += 0.50f * (lp[0] - lp[1]);
            hp[0] += 0.019f * (lp[1] - hp[0]);      /* and what would pile up under 150 Hz */
            const float x = lp[1] - hp[0];
            hp[1] += 0.019f * (x - hp[1]);
            m[w & (SHIFTER - 1u)] = x - hp[1];
            const uint32_t now = s->grain[c];
            float y = 0.0f, g[2];
            for (uint32_t j = 0; j < 2; j++) {
                const uint32_t p = now + j * 0x80000000u, was = p - inc;
                if (up ? was < p : was > p) { /* this one is silent now, and jumps */
                    const float at = 1.0f + (float)p * (grain / 4294967296.0f);
                    const float other = 1.0f + (float)(p + 0x80000000u) * (grain / 4294967296.0f) + s->place[c][j ^ 1u];
                    s->place[c][j] = match(m, w, other, at, &s->alike[c]);
                }
                const float d = 1.0f + (float)p * (grain / 4294967296.0f) + s->place[c][j];
                const uint32_t q = (uint32_t)d;
                const float f = d - (float)q, u = (float)p * (1.0f / 4294967296.0f), v = u < 0.5f ? 2.0f * u : 2.0f - 2.0f * u;
                g[j] = v * v * (3.0f - 2.0f * v);   /* the two always add up to 1 */
                const float r0 = m[(w - q + 1u) & (SHIFTER - 1u)], r1 = m[(w - q) & (SHIFTER - 1u)], r2 = m[(w - q - 1u) & (SHIFTER - 1u)], r3 = m[(w - q - 2u) & (SHIFTER - 1u)];
                const float c1 = 0.5f * (r2 - r0), c2 = r0 - 2.5f * r1 + 2.0f * r2 - 0.5f * r3, c3 = 0.5f * (r3 - r0) + 1.5f * (r1 - r2);
                y += g[j] * (r1 + f * (c1 + f * (c2 + f * c3)));
            }
            /* readers that don't quite agree would dip halfway: that much is given back */
            y /= root(g[0] * g[0] + g[1] * g[1] + 2.0f * s->alike[c] * g[0] * g[1]);
            for (int j = 0; j < 2; j++) {
                float *b = s->smear[c][j];
                const float old = b[(w - BLUR[c][j]) & (SMEAR - 1u)], z = y + 0.6f * old;
                b[w & (SMEAR - 1u)] = z;
                y = old - 0.6f * z;
            }
            s->grain[c] = now + inc;
            a += da;
            s->sh_out[c][i] = a * y;
        }
    }
    s->amount = a;
}

static inline __attribute__((always_inline)) void run(void *memory, const shape_t *k, const float *in_l,
        const float *in_r, float *out_l, float *out_r, unsigned n, const float *knob) {
    lush_t *s = (lush_t *)memory;
    int changed = !s->started;
    for (int i = 0; i < 5; i++) if (s->seen[i] != knob[i]) { s->seen[i] = knob[i]; changed = 1; }
    const uint32_t want = (uint32_t)(clip(knob[LUSH_PRE], 0.0f, 320.0f) * 48.0f);
    if (changed) set(s, k, knob);
    const int bloom = k->dry_in == 0.0f, choir = k == &SHAPE[LUSH_CHOIR - 1], sky = k == &SHAPE[LUSH_SKY - 1];
    const float len = bloom ? clip(knob[LUSH_OWN], 0.1f, 2.0f) * 48000.0f : 0.0f;
    if (!s->started) { s->tap = s->next_tap = want; s->len = s->next_len = len; s->fade = 0.0f; s->started = 1; }
    if (s->tap == s->next_tap && s->len == s->next_len && (want != s->tap || len != s->len)) { s->next_tap = want; s->next_len = len; s->fade = 0.0f; }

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
    const int moving = tap != s->next_tap || s->len != s->next_len;
    const float fade0 = s->fade;
    float x[2][N];
    const float *in[2] = { in_l, in_r };
    float early[2][N], swell[2][N];
    for (int c = 0; c < 2; c++) {
        float *pre = s->pre[c], lp = s->in_lp[c], hp = s->in_hp[c], fade = s->fade;
        for (unsigned i = 0; i < n; i++) pre[(w + i) & (PRE - 1u)] = in[c][i];
        if (bloom) {
            for (unsigned i = 0; i < n; i++) swell[c][i] = 0.0f;
            for (int to = 0; to <= moving; to++) {
                const float l0 = to ? s->next_len : s->len;
                const uint32_t p0 = to ? s->next_tap : tap;
                for (uint32_t j = 0; j < TAPS; j++) {
                    const uint32_t d = p0 + (uint32_t)(s->tap_at[c][j] * l0);
                    const float g = s->tap_g[c][j];
                    for (unsigned i = 0; i < n; i++) {
                        float f = fade0 + 0.001f * (float)i;
                        if (f > 1.0f) f = 1.0f;
                        swell[c][i] += g * (moving ? to ? f : 1.0f - f : 1.0f) * pre[(w + i - d) & (PRE - 1u)];
                    }
                }
            }
        }
        for (unsigned i = 0; i < n; i++) {
            float v;
            if (bloom) v = swell[c][i];
            else {
                const float a = pre[(w + i - tap) & (PRE - 1u)], b = pre[(w + i - s->next_tap) & (PRE - 1u)];
                v = a + fade * (b - a);
            }
            if (moving) fade = fade < 0.999f ? fade + 0.001f : 1.0f;
            if (sky) v += s->sh_out[c][i];
            hp += 0.0052f * (v - hp); /* nothing under 40 Hz: rumble isn't music */
            lp += s->bw * (v - hp - lp);
            x[c][i] = lp;
        }
        s->in_lp[c] = lp; s->in_hp[c] = hp;
        if (c == 1 && moving) { s->fade = fade; if (fade >= 1.0f) { s->tap = s->next_tap; s->len = s->next_len; } }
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
    float raw[2][N];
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
        raw[0][i] = 0.25f * (l[0] + l[1] + l[2] + l[3]);
        raw[1][i] = 0.25f * (r[0] + r[1] + r[2] + r[3]);
        out_l[i] = lev * (raw[0][i] + k->direct * x[0][i]) + (k->early > 0.0f ? k->early * early[0][i] : 0.0f);
        out_r[i] = lev * (raw[1][i] + k->direct * x[1][i]) + (k->early > 0.0f ? k->early * early[1][i] : 0.0f);
    }
    if (choir) sing(s, out_l, out_r, n, clip01(knob[LUSH_OWN]), clip01(knob[LUSH_MOD]));
    if (sky) climb(s, raw, n, clip01(knob[LUSH_SHIMMER]), (int)knob[LUSH_INTERVAL] & 3);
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
TYPE(hall, 0) TYPE(plate, 1) TYPE(room, 2) TYPE(bloom, 3) TYPE(choir, 4) TYPE(sky, 5)

#define COMMA ,
#define BASS "Bass decay", 0.4f, 2.5f
#define KNOBS(lo, hi, normal, pre, own, first, unit) 7u, { { "Decay", lo, hi, normal, "s" }, { "Damping", 0, 1, 0.4f, "" }, \
    { "Modulation", 0, 1, 0.45f, "" }, { "Pre-delay", 0, 250, pre, "ms" }, { own, first, unit }, \
    { "Shimmer", 0, 1, 0.5f, "" }, { "Interval", 0, 3, 0, "" } }
const rig_fx_t fx_lush[LUSH_TYPES] = {
    { RIG_FX_VERSION, "Lush Hall",  LUSH_BYTES, KNOBS(0.6f, 18.0f, 3.3f, 24, BASS, 1.25f, "x"), start, hall },
    { RIG_FX_VERSION, "Lush Plate", LUSH_BYTES, KNOBS(0.4f, 8.0f, 1.8f, 6, BASS, 0.9f, "x"), start, plate },
    { RIG_FX_VERSION, "Lush Room",  LUSH_BYTES, KNOBS(0.15f, 2.1f, 0.56f, 3, BASS, 0.8f, "x"), start, room },
    { RIG_FX_VERSION, "Lush Bloom", LUSH_BYTES, KNOBS(1.0f, 25.0f, 5.0f, 0, "Swell" COMMA 0.1f COMMA 2.0f, 0.7f, "s"), start, bloom },
    { RIG_FX_VERSION, "Lush Choir", LUSH_BYTES, KNOBS(0.8f, 18.0f, 3.8f, 24, "Vowel" COMMA 0 COMMA 1, 0.5f, ""), start, choir },
    { RIG_FX_VERSION, "Lush Sky",   LUSH_BYTES, KNOBS(1.0f, 20.0f, 4.5f, 24, BASS, 1.0f, "x"), start, sky },
};
