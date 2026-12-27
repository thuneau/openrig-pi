/* Lush Chorus, Wide Chorus, True TZF (through-zero flanger) and Endless Flanger: copies of the guitar whose delay moves.
 *
 * Lush Chorus: up to eight voices, spread from left to right. Each has a speed of its own and drifts by a
 * random walk besides, so they never fall into step and the whole doesn't go up and down like one wave.
 * How far a voice is out of tune is limited rather than how far its delay moves: fast settings shimmer
 * and don't get seasick.
 * Wide Chorus: two delays a side that move against each other and rest at the ends, as in the studio
 * choruses of the late 1970s. What they add is mostly the difference between the sides, so the middle stays
 * clear and the sound opens up; in mono little of it is left.
 * True TZF: the copy runs up to the guitar and through it, as with two tape machines. A copy that is
 * ahead by some time makes the same comb as one that is late by it, so the delay turns around at zero and
 * the guitar needn't wait for it: no latency.
 * Endless Flanger: several copies that all sweep the same way, each fading in at one end and out at the other
 * while the next one takes over (Shepard's scale, 1964; the barber pole). It never arrives.
 * Written from those principles, and tuned by ear and against recordings of how such effects sound. */
#include "fx_sweep.h"

#define RING 4096u
#define MASK (RING - 1u)
#define VOICES 8u
#define POLES 2u /* the Endless Flanger's copies */
#define PI 3.14159265f
#define FADE 480u

typedef struct {
    float line[2][RING];
    float pole[2][POLES][RING / 4u];
    uint32_t at, seed;
    float phase[VOICES];
    float walk[VOICES], aim[VOICES];
    float d[2][VOICES]; /* delays at the end of the last block, samples */
    float g[2][POLES];
    float rate, depth, body, own, own2, tone, delay;
    float lp[2][2], hp[2], fb_hp[2][POLES], fb_lp[2][POLES];
    float in[RIG_FX_BLOCK]; /* how much of the guitar goes in: it fades in after the start, or the empty lines would click */
    uint32_t running; /* samples since the start, up to FADE */
} sweep_t;
typedef char sweep_fits[sizeof(sweep_t) <= SWEEP_BYTES ? 1 : -1];

static float clamp(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static float frac(float x) { x -= (float)(int)x; return x < 0.0f ? x + 1.0f : x; }
static float wave(float turns) { /* 1 turn of a sine that starts at -1; within 0.1 % */
    float x = frac(turns); x = x < 0.5f ? 4.0f * x - 1.0f : 3.0f - 4.0f * x; /* -1..1 triangle, then its sine */
    const float x2 = x * x;
    return x * (1.5706268f - x2 * (0.6432292f - x2 * 0.0727102f));
}
static float root(float x) { float y = x > 1.0f ? x : 1.0f; for (int i = 0; i < 12; i++) y = 0.5f * (y + x / y); return y; }
static float power2(float x) { /* 2^x, x from 0 */
    float r = 1.0f; while (x >= 1.0f) { r *= 2.0f; x -= 1.0f; }
    return r * (1.0f + x * (0.6951786f + x * (0.2276452f + x * 0.0771763f)));
}
static float noise(uint32_t *s) { *s = *s * 1664525u + 1013904223u; return (float)(int32_t)*s * (1.0f / 2147483648.0f); }
/* The line `d` samples ago, d >= 1; `now` is where the newest sample is. */
static inline float tap(const float *line, uint32_t mask, uint32_t now, float d) {
    const uint32_t i = (uint32_t)d;
    const float f = d - (float)i, a = line[(now - i + 1u) & mask], b = line[(now - i) & mask], c = line[(now - i - 1u) & mask], e = line[(now - i - 2u) & mask];
    const float c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2.0f * c - 0.5f * e, c3 = 0.5f * (e - a) + 1.5f * (b - c);
    return ((c3 * f + c2) * f + c1) * f + b;
}
static float pole(float hz) { const float w = 2.0f * PI * hz / 48000.0f; return w / (1.0f + w); }
static void follow(float *x, float to, uint32_t running) { *x = running ? *x + 0.02f * (to - *x) : to; }

static void start(void *mem) {
    sweep_t *s = (sweep_t *)mem;
    s->seed = 1u;
    for (unsigned v = 0; v < VOICES; v++) s->phase[v] = frac((float)v * 0.6180340f);
}
/* Tone 0..1: from 1.2 kHz to open, two poles. */
static void tone(sweep_t *s, float *l, float *r, unsigned n) {
    const float k = pole(1200.0f * power2(6.0f * s->tone * (0.55f + 0.45f * s->tone)));
    for (unsigned c = 0; c < 2u; c++) {
        float *x = c ? r : l, a = s->lp[c][0], b = s->lp[c][1];
        for (unsigned i = 0; i < n; i++) { a += k * (x[i] - a); b += k * (a - b); x[i] = b; }
        s->lp[c][0] = a; s->lp[c][1] = b;
    }
}
static void fade_in(sweep_t *s, unsigned n) {
    for (unsigned i = 0; i < n; i++) { const float x = s->running + i < FADE ? (float)(s->running + i) * (1.0f / FADE) : 1.0f; s->in[i] = x * x * (3.0f - 2.0f * x); }
}
static void done(sweep_t *s, unsigned n) { s->at += n; s->running = s->running + n < FADE ? s->running + n : FADE; }
static void listen(sweep_t *s, const float *l, const float *r, unsigned n) {
    fade_in(s, n);
    for (unsigned i = 0; i < n; i++) { s->line[0][(s->at + i) & MASK] = l[i] * s->in[i]; s->line[1][(s->at + i) & MASK] = r[i] * s->in[i]; }
}
static void follow_all(sweep_t *s, const float *k) {
    follow(&s->rate, k[SWEEP_RATE], s->running); follow(&s->depth, k[SWEEP_DEPTH], s->running);
    follow(&s->body, k[SWEEP_BODY], s->running); follow(&s->tone, k[SWEEP_TONE], s->running);
    follow(&s->own, k[SWEEP_OWN], s->running);   follow(&s->own2, k[SWEEP_OWN2], s->running);
}

static float whole(float x) { return (float)(int)(x + 0.5f); }

static void lush(void *mem, const float *il, const float *ir, float *ol, float *or_, unsigned n, const float knob[RIG_FX_KNOBS]) {
    static const float SPEED[VOICES] = { 1.0f, 0.83f, 1.19f, 0.71f, 1.09f, 0.91f, 1.31f, 0.77f };
    static const float PLACE[VOICES] = { -1.0f, 1.0f, -1.0f, 1.0f, 1.0f, -1.0f, 0.8f, -0.8f };
    static const float LATE[VOICES] = { 0.0f, 0.13f, 0.31f, 0.44f, 0.58f, 0.69f, 0.87f, 1.0f };
    sweep_t *s = (sweep_t *)mem;
    float k2[RIG_FX_KNOBS];
    for (unsigned i = 0; i < RIG_FX_KNOBS; i++) k2[i] = knob[i];
    k2[SWEEP_OWN] = whole(knob[SWEEP_OWN]); /* a voice comes and goes softly, but there are no parts of one */
    follow_all(s, k2); listen(s, il, ir, n);
    const float dt = (float)n / 48000.0f, voices = clamp(s->own, 2.0f, 8.0f);
    /* the delay swings by up to 6 ms, or by what makes 2 % (35 cents) of detune */
    const float hz = s->rate > 0.01f ? s->rate : 0.01f;
    const float most = 0.02f / (2.0f * PI * hz) * 48000.0f, swing = s->depth * (most < 288.0f ? most : 288.0f);
    const float near = 48.0f * (4.0f + 0.35f * s->own2), wide = 48.0f * 0.75f * s->own2;
    const float level = root(2.0f / voices);
    for (unsigned i = 0; i < n; i++) ol[i] = or_[i] = 0.0f;
    for (unsigned v = 0; v < VOICES; v++) {
        s->phase[v] = frac(s->phase[v] + hz * SPEED[v] * dt);
        if ((s->at / n + v * 97u) % 800u == 0u) s->aim[v] = noise(&s->seed); /* a new way every 0.4 s */
        s->walk[v] += 0.004f * (hz < 1.0f ? 0.3f + 0.7f * hz : 1.0f) * (s->aim[v] - s->walk[v]);
        const float to = near + swing + LATE[v] * wide + swing * (0.75f * wave(s->phase[v]) + 0.5f * s->walk[v]);
        const float from = s->running ? s->d[0][v] : to, step = (to - from) / (float)n;
        s->d[0][v] = to;
        const float in = clamp(voices - (float)v, 0.0f, 1.0f) * level;
        if (in <= 0.0f) continue;
        const float place = PLACE[v] * s->body, gl = in * root(0.5f * (1.0f - place)), gr = in * root(0.5f * (1.0f + place));
        const float *line = s->line[PLACE[v] > 0.0f];
        for (unsigned i = 0; i < n; i++) {
            const float x = tap(line, MASK, s->at + i, from + step * (float)(i + 1u));
            ol[i] += gl * x; or_[i] += gr * x;
        }
    }
    const float k = pole(45.0f);
    for (unsigned i = 0; i < n; i++) {
        s->hp[0] += k * (ol[i] - s->hp[0]); ol[i] -= s->hp[0];
        s->hp[1] += k * (or_[i] - s->hp[1]); or_[i] -= s->hp[1];
    }
    tone(s, ol, or_, n);
    done(s, n);
}

static void wide(void *mem, const float *il, const float *ir, float *ol, float *or_, unsigned n, const float knob[RIG_FX_KNOBS]) {
    sweep_t *s = (sweep_t *)mem;
    follow_all(s, knob); listen(s, il, ir, n);
    const float hz = s->rate > 0.01f ? s->rate : 0.01f;
    const float most = 0.03f / (9.0f * hz) * 48000.0f, swing = s->depth * (most < 336.0f ? most : 336.0f);
    s->phase[0] = frac(s->phase[0] + hz * (float)n / 48000.0f);
    float w[2];
    for (unsigned c = 0; c < 2u; c++) { /* the right side a quarter turn later: one side moves while the other rests */
        const float p = frac(s->phase[0] + 0.25f * (float)c), t = clamp(1.5f * (p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p), -1.0f, 1.0f);
        w[c] = swing * t * (1.5f - 0.5f * t * t); /* rests at the ends, without a corner */
    }
    const float mid = swing + 48.0f * (0.6f + s->own);
    const float to[4] = { mid + 14.0f + w[0], mid - 9.0f - w[0], mid + 9.0f + w[1], mid - 14.0f - w[1] };
    for (unsigned v = 0; v < 4u; v++) {
        const float aim = to[v] > 1.0f ? to[v] : 1.0f, from = s->running ? s->d[0][v] : aim, step = (aim - from) / (float)n;
        s->d[0][v] = aim;
        float *o = v < 2u ? ol : or_; const float *line = s->line[v >= 2u];
        if (!(v & 1u)) for (unsigned i = 0; i < n; i++) o[i] = 0.0f;
        for (unsigned i = 0; i < n; i++) o[i] += 0.72f * tap(line, MASK, s->at + i, from + step * (float)(i + 1u));
    }
    /* Width 0: mono, half: the two sides as they are, full: only their difference */
    const float side = s->body < 0.5f ? 2.0f * s->body : 1.0f + 0.8f * (s->body - 0.5f), middle = s->body < 0.5f ? 1.0f : 2.0f * (1.0f - s->body);
    for (unsigned i = 0; i < n; i++) {
        const float m = 0.5f * (ol[i] + or_[i]) * middle, d = 0.5f * (ol[i] - or_[i]) * side;
        ol[i] = m + d; or_[i] = m - d;
    }
    tone(s, ol, or_, n);
    done(s, n);
}

/* One comb with feedback: y = the copy, d samples late; the line takes the guitar and the copy again, without its
 * lowest bass (it would pile up) and a little darker each time round. */
static inline float comb(float *line, uint32_t mask, uint32_t now, float x, float d, float fb, float *hp, float *lp) {
    const float y = tap(line, mask, now, d);
    *lp += 0.72f * (y - *lp); *hp += 0.0195f * (*lp - *hp); /* 150 Hz */
    float back = (*lp - *hp) * fb;
    const float a = back < 0.0f ? -back : back;
    back = back / (1.0f + 0.08f * a * a);
    line[now & mask] = x + back;
    return y;
}

static void jet(void *mem, const float *il, const float *ir, float *ol, float *or_, unsigned n, const float knob[RIG_FX_KNOBS]) {
    sweep_t *s = (sweep_t *)mem;
    follow_all(s, knob); fade_in(s, n);
    s->phase[0] = frac(s->phase[0] + s->rate * (float)n / 48000.0f);
    const float far = 48.0f * (0.4f + 9.6f * s->depth), sign = knob[SWEEP_OWN2] >= 0.5f ? -1.0f : 1.0f;
    for (unsigned c = 0; c < 2u; c++) {
        /* from far behind the guitar to a little ahead of it and back, passing it at speed */
        const float p = frac(s->phase[0] + (c ? 0.12f * s->own : 0.0f)), q = p < 0.5f ? 2.0f * p : 2.0f - 2.0f * p;
        float v = 1.35f * q * (0.6f + q * (1.2f - 0.8f * q)) - 0.35f;
        v = v < 0.0f ? -v : v;
        const float d = far * v * (0.25f + 0.75f * v) + 1.0f;
        const float from = s->running ? s->d[c][0] : d, step = (d - from) / (float)n;
        s->d[c][0] = d;
        /* near zero the feedback would only make everything louder */
        const float fb = 0.92f * s->body * d / (d + 14.0f) * sign, level = root(1.0f - fb * fb) * sign;
        const float *x = c ? ir : il; float *o = c ? or_ : ol;
        for (unsigned i = 0; i < n; i++)
            o[i] = level * comb(s->line[c], MASK, s->at + i, x[i] * s->in[i], from + step * (float)(i + 1u), fb, &s->fb_hp[c][0], &s->fb_lp[c][0]);
    }
    tone(s, ol, or_, n);
    done(s, n);
}

static void endless(void *mem, const float *il, const float *ir, float *ol, float *or_, unsigned n, const float knob[RIG_FX_KNOBS]) {
    sweep_t *s = (sweep_t *)mem;
    follow_all(s, knob); fade_in(s, n);
    const float up = knob[SWEEP_OWN2] >= 0.5f ? -1.0f : 1.0f; /* a growing delay is a falling sweep */
    s->phase[0] = frac(s->phase[0] + up * s->rate * (float)n / 48000.0f);
    const float octaves = 0.8f + 2.8f * s->depth, fb = 0.95f * s->body, level = 1.1f * root(root(1.0f - fb * fb)); /* the singing is the point here */
    for (unsigned c = 0; c < 2u; c++) {
        const float *x = c ? ir : il; float *o = c ? or_ : ol;
        for (unsigned i = 0; i < n; i++) o[i] = 0.0f;
        for (unsigned v = 0; v < POLES; v++) {
            const float u = frac(s->phase[0] + ((float)v + (c ? 0.5f * s->own : 0.0f)) / (float)POLES);
            const float d = 0.9f * 48.0f * power2(octaves * u), w = wave(0.5f * u + 0.25f), g = w * w * level;
            const int jump = !s->running || d - s->d[c][v] > 60.0f || s->d[c][v] - d > 60.0f; /* unheard: g is 0 there */
            const float from = jump ? d : s->d[c][v], step = (d - from) / (float)n, g0 = s->g[c][v], gs = (g - g0) / (float)n;
            s->d[c][v] = d; s->g[c][v] = g;
            for (unsigned i = 0; i < n; i++)
                o[i] += (g0 + gs * (float)(i + 1u)) * comb(s->pole[c][v], RING / 4u - 1u, s->at + i, x[i] * s->in[i], from + step * (float)(i + 1u), fb, &s->fb_hp[c][v], &s->fb_lp[c][v]);
        }
    }
    tone(s, ol, or_, n);
    done(s, n);
}

#define RATE  { "Rate", 0.03f, 8.0f, 0.5f, "Hz" }
#define DEPTH { "Depth", 0.0f, 1.0f, 0.5f, "" }
const rig_fx_t fx_sweep[SWEEP_TYPES] = {
    { RIG_FX_VERSION, "Lush Chorus", sizeof(sweep_t), SWEEP_KNOBS, { RATE, DEPTH, { "Width", 0.0f, 1.0f, 1.0f, "" },
      { "Tone", 0.0f, 1.0f, 0.9f, "" }, { "Voices", 2.0f, 8.0f, 8.0f, "" }, { "Spacing", 2.0f, 40.0f, 14.0f, "ms" } }, start, lush },
    { RIG_FX_VERSION, "Wide Chorus", sizeof(sweep_t), SWEEP_KNOBS, { RATE, DEPTH, { "Width", 0.0f, 1.0f, 0.75f, "" },
      { "Tone", 0.0f, 1.0f, 0.5f, "" }, { "Delay", 0.0f, 20.0f, 3.0f, "ms" }, { "", 0.0f, 1.0f, 0.0f, "" } }, start, wide },
    { RIG_FX_VERSION, "True TZF", sizeof(sweep_t), SWEEP_KNOBS, { RATE, DEPTH, { "Feedback", 0.0f, 1.0f, 0.4f, "" },
      { "Tone", 0.0f, 1.0f, 1.0f, "" }, { "Stereo", 0.0f, 1.0f, 0.3f, "" }, { "Phase", 0.0f, 1.0f, 0.0f, "" } }, start, jet },
    { RIG_FX_VERSION, "Endless Flanger", sizeof(sweep_t), SWEEP_KNOBS, { RATE, DEPTH, { "Feedback", 0.0f, 1.0f, 0.6f, "" },
      { "Tone", 0.0f, 1.0f, 1.0f, "" }, { "Stereo", 0.0f, 1.0f, 0.5f, "" }, { "Direction", 0.0f, 1.0f, 0.0f, "" } }, start, endless },
};
