/* Stage Phaser: 4 to 12 all-pass stages in stereo. The sweep moves in octaves, and the stages lie a little apart, as
 * the parts of an old pedal do, so the notches never line up like a comb. */
#include "rig_fx.h"
#define STAGES 12u
#define PI 3.14159265f
enum { RATE, DEPTH, FEEDBACK, COUNT, STEREO, SHAPE };
typedef struct {
    float z[2][STAGES], a[2][STAGES], back[2], low[2];
    float phase, rate, depth, fb, part[2], count_now, count_was, fade, wander, aim, v[2], jump[2];
    uint32_t seed, running, shape;
} phaser_t;

static float frac(float x) { x -= (float)(int)x; return x < 0.0f ? x + 1.0f : x; }
static float wave(float p) { /* a sine from 0 to 1 and back in one turn, starting at the bottom */
    p = 2.0f * frac(p) - 1.0f;
    const float s = p < 0.0f ? -p : p; /* 1 0 1 */
    const float x = s * s * (3.0f - 2.0f * s), y = s * s * s * (10.0f + s * (6.0f * s - 15.0f));
    return 1.0f - (0.63f * x + 0.37f * y); /* within 0.4 % */
}
static float power2(float x) {
    int i = (int)x; if ((float)i > x) i--;
    const float f = x - (float)i;
    union { uint32_t u; float f; } v = { (uint32_t)(i + 127) << 23 };
    return v.f * (1.0f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * 0.0096181f))));
}
static void start(void *mem) {
    phaser_t *s = (phaser_t *)mem;
    s->seed = 1u;
    s->fade = 1.0f;
}
static float sweep(phaser_t *s, float p, unsigned shape) {
    const float t = frac(p), tri = t < 0.5f ? 2.0f * t : 2.0f - 2.0f * t;
    switch (shape) {
    case 1: return tri;
    case 2: return tri * tri * (0.35f + 0.65f * tri);  /* hangs low and hurries over the top, like a lamp and cells */
    case 3: return s->wander;
    default: return wave(t);
    }
}
static float chain(float x, float *z, const float *a, unsigned n) {
    for (unsigned k = 0; k < n; k++) {
        const float y = z[k] - a[k] * x;
        z[k] = x + a[k] * y;
        x = y;
    }
    return x;
}
static void process(void *mem, const float *il, const float *ir, float *ol, float *or_, unsigned n, const float knob[RIG_FX_KNOBS]) {
    phaser_t *s = (phaser_t *)mem;
    static const float APART[STAGES] = { 0.0f, 0.11f, -0.09f, 0.16f, -0.14f, 0.05f, -0.04f, 0.19f, -0.18f, 0.08f, -0.12f, 0.14f }; /* octaves */
    static const float WIDE[5] = { 1.0f, 0.86f, 0.76f, 0.68f, 0.62f }; /* more stages reach further by themselves */
    const float dt = (float)n / 48000.0f, slow = s->running ? 0.01f : 1.0f;
    s->rate  += (s->running ? 0.05f : 1.0f) * (knob[RATE] - s->rate);
    s->depth += slow * (0.01f * knob[DEPTH] - s->depth);
    s->fb    += slow * (0.0094f * knob[FEEDBACK] - s->fb);
    s->part[1] += slow * ((1.0f / 360.0f) * knob[STEREO] - s->part[1]);
    s->phase = frac(s->phase + s->rate * dt);
    { /* Drift: a new aim now and then, taken softly */
        s->seed = s->seed * 1664525u + 1013904223u;
        if ((float)(s->seed >> 8) * (1.0f / 16777216.0f) < 2.0f * s->rate * dt) {
            s->seed = s->seed * 1664525u + 1013904223u;
            s->aim = (float)(s->seed >> 8) * (1.0f / 16777216.0f);
        }
        const float g = 6.0f * s->rate * dt, soft = g < 1.0f ? g : 1.0f;
        s->part[0] += soft * (s->aim - s->part[0]);
        s->wander  += soft * (s->part[0] - s->wander);
    }
    /* another number of stages: the old one fades out, the new one in */
    const float choice = knob[COUNT] < 0.0f ? 0.0f : knob[COUNT] > 4.0f ? 4.0f : knob[COUNT];
    if (!s->running) s->count_now = s->count_was = choice;
    if (s->fade >= 1.0f && choice != s->count_now) { s->count_was = s->count_now; s->count_now = choice; s->fade = 0.0f; }
    const unsigned now = 4u + 2u * (unsigned)(int)(s->count_now + 0.5f), was = 4u + 2u * (unsigned)(int)(s->count_was + 0.5f);
    const unsigned most = s->fade < 1.0f && was > now ? was : now, shape = (unsigned)(int)(knob[SHAPE] + 0.5f);
    const float wide = WIDE[(now - 4u) / 2u], one = 1.0f / (float)n;
    const float f0 = s->fade, f1 = f0 + 24.0f / 960.0f * (float)n / 24.0f > 1.0f ? 1.0f : f0 + (float)n / 960.0f; /* 20 ms */
    for (unsigned c = 0; c < 2u; c++) {
        const float *in = c ? ir : il; float *out = c ? or_ : ol;
        float v = sweep(s, s->phase + (c ? s->part[1] : 0.0f), shape);
        if (shape == 3u && c) v += (1.0f - 2.0f * v) * s->part[1] * 2.0f; /* Drift, stereo: the other way round */
        /* another shape starts from where the last one was */
        if (s->running && shape != s->shape) s->jump[c] = s->v[c] - v;
        v += s->jump[c];
        s->jump[c] *= 1.0f - 12.0f * dt;
        s->v[c] = v;
        const float centre = 8.55f + 0.25f * (1.0f - wide), octaves = 4.6f * wide * s->depth; /* 375 Hz */
        float a[STAGES] = { 0 }, step[STAGES];
        for (unsigned k = 0; k < most; k++) {
            float f = power2(centre + octaves * (v - 0.4f) + APART[k]);
            if (f > 12000.0f) f = 12000.0f;
            const float w = f * (PI / 48000.0f), w2 = w * w, t = w * (1.0f + w2 * (1.0f / 3.0f + w2 * (2.0f / 15.0f + w2 * 0.054f)));
            const float to = (1.0f - t) / (1.0f + t);
            a[k] = s->running ? s->a[c][k] : to;
            step[k] = (to - a[k]) * one;
        }
        /* stages that weren't used until now have nothing in them */
        const float level = 1.0f - 0.38f * s->fb * s->fb;
        float back = s->back[c], low = s->low[c];
        for (unsigned i = 0; i < n; i++) {
            for (unsigned k = 0; k < most; k++) a[k] += step[k];
            low += 0.0105f * (back - low);              /* the lowest bass doesn't go round: it would only boom */
            float r = (back - low) * s->fb;
            const float m = r < 0.0f ? -r : r;
            r = r / (1.0f + 0.12f * m * m);             /* never runs away */
            const float x = in[i] - r;
            const unsigned few = now < was ? now : was;
            float y = chain(x, s->z[c], a, s->fade < 1.0f ? few : now);
            if (s->fade < 1.0f) {
                const float more = chain(y, s->z[c] + few, a + few, most - few), g = f0 + (f1 - f0) * (float)(i + 1u) * one;
                y = now > was ? y + g * (more - y) : more + g * (y - more);
            }
            back = y;
            out[i] = level * y;
        }
        s->back[c] = back; s->low[c] = low;
        for (unsigned k = 0; k < most; k++) s->a[c][k] = a[k];
        for (unsigned k = most; k < STAGES; k++) { s->a[c][k] = a[0]; s->z[c][k] = 0.0f; }
    }
    s->fade = f1;
    s->shape = shape;
    s->running = 1u;
}

const rig_fx_t rig_fx = {
    RIG_FX_VERSION, "Stage Phaser", sizeof(phaser_t), 6,
    { { "Rate", 0.02f, 10.0f, 0.4f, "Hz", 1, 0 },
      { "Depth", 0.0f, 100.0f, 75.0f, "%", 0, 0 },
      { "Feedback", 0.0f, 100.0f, 35.0f, "%", 0, 0 },
      { "Stages", 0, 0, 1.0f, "", 0, "4|6|8|10|12" },
      { "Stereo", 0.0f, 180.0f, 60.0f, "deg", 0, 0 },
      { "Shape", 0, 0, 0.0f, "", 0, "Sine|Triangle|Vintage|Drift" } },
    start, process, "OpenRig Pi", "4 to 12 stages in stereo, from a gentle swirl to a deep jet", 0, 0
};
