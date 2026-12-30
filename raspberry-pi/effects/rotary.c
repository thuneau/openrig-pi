/* Rotary Speaker: a tube amplifier, a horn that turns for the highs and a drum that turns for the lows, two microphones.
 *
 * What turns comes nearer and goes away again: the pitch sways, the loudness too, and the treble most of all, since a
 * horn throws it straight ahead. The walls send some of it back a little later, from another side. Horn and drum weigh
 * differently, so on the way from slow to fast each takes its own time. All of the sound goes through it: beside a
 * straight signal it would only warble. */
#include <string.h>
#include "maths.h"
#define DELAY 1024u
#define PATHS 3 /* straight from the horn, and by way of two walls */
enum { FAST, DRIVE, HORN, MICS, RUNUP, TOP, KNOBS };
typedef struct { float delay, front, level; } way_t; /* of one path at the end of the last block */
typedef struct {
    rig_fx_show_t show;
    float horn, drum, horn_hz, drum_hz; /* where they stand, 0 to 1, and turns a second */
    float drive, tilt, mics, out;
    float up[4], upx[4], dn[4], dnx[4]; /* twice the sample rate for the tubes */
    float dc, deep;
    float lp[4], hp[4];                 /* the crossover: twice a second-order filter */
    float box[2], back[2][PATHS];
    float h[DELAY], d[DELAY];
    way_t hw[2][PATHS], dw[2];
    uint32_t at;
    int   running;
} rotary_t;

static void start(void *memory) { rotary_t *z = (rotary_t *)memory; z->horn = 0.1f; z->drum = 0.6f; }

/* Half of a half-band filter: two all-passes. x: their memories */
static float half(float v, float *x, float *y, float a, float b) {
    const float p = x[0] + a * (v - y[0]); x[0] = v; y[0] = p;
    const float q = x[1] + b * (p - y[1]); x[1] = p; y[1] = q;
    return q;
}
/* Tubes: soft, and sooner on one side than on the other */
static float tube(float x) { x += 0.22f; return x / root(1.0f + x * x) - 0.21486f; }
/* Second-order low-pass and high-pass at the same frequency, k = tan(PI f / FS), Butterworth */
static float split(float x, float *s, float k, float *high) {
    const float g = 1.0f / (1.0f + k * (k + 1.4142136f)), h = (x - (k + 1.4142136f) * s[0] - s[1]) * g, b = k * h + s[0], l = k * b + s[1];
    s[0] = b + k * h; s[1] = l + k * b;
    *high = h;
    return l;
}
static float tap(const float *line, uint32_t at, float d) {
    const uint32_t j = (uint32_t)d; const float f = d - (float)j;
    #define L(k) line[(at - j - (k)) & (DELAY - 1u)]
    const float a = L(0xffffffffu), b = L(0u), c = L(1u), e = L(2u);
    return b + f * (0.5f * (c - a) + f * (a - 2.5f * b + 2.0f * c - 0.5f * e + f * (0.5f * (e - a) + 1.5f * (b - c))));
}
/* From something at angle `turn` on a circle of radius r (metres) to a microphone at `far` metres: how late, how loud,
 * and how much it points there (1 = straight at it, 0 = away) */
static way_t way(float turn, float r, float far, float later) {
    const float c = sine(turn + 0.25f), dist = root(far * far + r * r - 2.0f * far * r * c);
    return (way_t){ 3.0f + later + (dist - far + r) * (FS / 343.0f), most(0.5f + 0.5f * c, 0.0f), (far - 0.6f * r) / dist };
}

static void process(void *memory, const float *in_l, const float *in_r, float *out_l, float *out_r, unsigned n, const float *knob) {
    rotary_t *z = (rotary_t *)memory;
    const float step = 1.0f / (float)n, slow = glide(20.0f, n), sec = (float)n / FS;
    /* ---- the motors. Belts: the light horn is there in a second, the heavy drum takes five */
    const int fast = knob[FAST] > 0.5f;
    /* a faster horn takes the drum along, but only half the way: the lows would flutter */
    const float hg = fast ? knob[TOP] : 0.8f, dg = fast ? 5.8f * root(knob[TOP] * (1.0f / 6.8f)) : 0.67f, run = 0.01f * most(knob[RUNUP], 1.0f);
    if (!z->running) { z->horn_hz = hg; z->drum_hz = dg; }
    z->horn_hz += least(sec / ((hg > z->horn_hz ? 0.35f : 0.55f) * run), 1.0f) * (hg - z->horn_hz);
    z->drum_hz += least(sec / ((dg > z->drum_hz ? 1.7f : 1.4f) * run), 1.0f) * (dg - z->drum_hz);
    z->horn += z->horn_hz * sec; if (z->horn >= 1.0f) z->horn -= 1.0f;
    z->drum -= z->drum_hz * sec; if (z->drum < 0.0f) z->drum += 1.0f; /* the other way round */
    /* ---- where the sound comes from now. The microphones stand a third of a circle apart */
    z->mics += slow * (0.01f * knob[MICS] - z->mics);
    const float far = 1.3f - 0.95f * z->mics;
    static const float wall[PATHS] = { 0.0f, 0.37f, 0.71f }, later[PATHS] = { 0.0f, 118.0f, 223.0f }, loud[PATHS] = { 1.0f, 0.27f, 0.17f };
    way_t hw[2][PATHS], dw[2];
    for (int m = 0; m < 2; m++) {
        const float side = m ? 0.17f : -0.17f;
        for (int p = 0; p < PATHS; p++) {
            hw[m][p] = way(z->horn + side + wall[p], 0.19f, far + (p ? 0.5f : 0.0f), later[p] + (m ? 9.0f * (float)p : 0.0f));
            const float f = hw[m][p].front; hw[m][p].front = 0.24f + 0.76f * f * root(f); /* treble */
            hw[m][p].level *= loud[p] * (0.62f + 0.38f * f);
        }
        dw[m] = way(z->drum + side, 0.09f, far, 14.0f);
        dw[m].level *= 0.70f + 0.30f * dw[m].front;
    }
    if (!z->running) { memcpy(z->hw, hw, sizeof hw); memcpy(z->dw, dw, sizeof dw); z->drive = 0.01f * knob[DRIVE]; z->tilt = 0.01f * knob[HORN]; z->mics = 0.01f * knob[MICS]; z->running = 1; }
    /* ---- the amplifier, twice as fast, so that its overtones don't fold back */
    const float g0 = 2.2f * power2(5.0f * z->drive), o0 = z->out > 0.0f ? z->out : 0.0f, t0 = z->tilt;
    z->drive += slow * (0.01f * knob[DRIVE] - z->drive); z->tilt += slow * (0.01f * knob[HORN] - z->tilt);
    const float g1 = 2.2f * power2(5.0f * z->drive);
    z->out = 0.56f * power2(0.32f - z->drive * (5.3f - 1.9f * z->drive)); /* as loud at every drive */
    float in = 1e-9f;
    for (unsigned i = 0; i < n; i++) {
        const float t = (float)i * step, g = g0 + (g1 - g0) * t, x = 0.5f * (in_l[i] + in_r[i]);
        in = most(in, __builtin_fabsf(x) * g);
        /* the amplifier leaves out the lowest: it would only make mud */
        z->deep += 0.0055f * (x - z->deep);
        const float v = (x - z->deep) * g + 1e-18f;
        const float a = tube(half(v, z->upx, z->up, 0.07986642623635751f, 0.5453536510711322f));
        const float b = tube(half(v, z->upx + 2, z->up + 2, 0.28382934487410993f, 0.8344118914807379f));
        /* back again: the second one is half a sample later */
        const float e = half(b, z->dnx, z->dn, 0.07986642623635751f, 0.5453536510711322f), f = half(a, z->dnx + 2, z->dn + 2, 0.28382934487410993f, 0.8344118914807379f);
        float y = 0.5f * (e + f);
        z->dc += 0.002f * (y - z->dc); y -= z->dc;
        /* ---- 800 Hz: below it the drum, above it the horn, together as if there was nothing */
        float hi, no; const float k = 0.0524f;
        const float l1 = split(y, z->lp, k, &hi), lo = split(l1, z->lp + 2, k, &no);
        float h2; split(hi, z->hp, k, &h2);
        /* the horn's throat ends at 7 kHz */
        z->box[0] += 0.68f * (h2 - z->box[0]); z->box[1] += 0.68f * (z->box[0] - z->box[1]);
        const float o = o0 + (z->out - o0) * t, bal = t0 + (z->tilt - t0) * t;
        z->h[z->at & (DELAY - 1u)] = o * 2.0f * bal * 1.35f * z->box[1];
        z->d[z->at & (DELAY - 1u)] = o * 2.0f * (1.0f - bal) * lo;
        /* ---- and the two microphones */
        for (int m = 0; m < 2; m++) {
            float s = 0.0f;
            for (int p = 0; p < PATHS; p++) {
                const way_t *u = &z->hw[m][p], *w = &hw[m][p];
                const float r = tap(z->h, z->at, u->delay + (w->delay - u->delay) * t);
                float *lp = &z->back[m][p]; *lp += 0.20f * (r - *lp); /* from behind only what is below 1.8 kHz comes round */
                s += (u->level + (w->level - u->level) * t) * (*lp + (u->front + (w->front - u->front) * t) * (r - *lp));
            }
            const way_t *u = &z->dw[m], *w = &dw[m];
            s += (u->level + (w->level - u->level) * t) * tap(z->d, z->at, u->delay + (w->delay - u->delay) * t);
            (m ? out_r : out_l)[i] = s;
        }
        z->at++;
    }
    memcpy(z->hw, hw, sizeof hw); memcpy(z->dw, dw, sizeof dw);
    /* ---- what the app shows: how hard the tubes work. From the mark on you hear it */
    float top = 1e-9f;
    for (unsigned i = 0; i < n; i++) top = most(top, most(__builtin_fabsf(out_l[i]), __builtin_fabsf(out_r[i])));
    z->show.bar[0] = limit(most(6.0206f * log2_of(in) - 12.0f, z->show.bar[0] - 0.04f), -60.0f, 0.0f); z->show.mark[0] = -18.0f;
    z->show.bar[1] = limit(most(6.0206f * log2_of(top), z->show.bar[1] - 0.02f), -60.0f, 0.0f);
}

const rig_fx_t rig_fx = {
    .version = RIG_FX_VERSION, .name = "Rotary Speaker", .bytes = sizeof(rotary_t), .knobs = KNOBS,
    .knob = {
        [FAST]  = { "Fast", 0, 1, 0, 0, 0, "Off|On" },
        [DRIVE] = { "Drive", 0.0f, 100.0f, 35.0f, "%", 0, 0 },
        [HORN]  = { "Drum to horn", 0.0f, 100.0f, 50.0f, "%", 0, 0 },
        [MICS]  = { "Mics close", 0.0f, 100.0f, 55.0f, "%", 0, 0 },
        [RUNUP] = { "Run-up time", 25.0f, 300.0f, 100.0f, "%", 1, 0 },
        [TOP]   = { "Top speed", 5.0f, 12.0f, 6.8f, "turns/s", 1, 0 },
    },
    .start = start, .process = process, .author = "OpenRig Pi",
    .about = "A tube amp with a turning horn and drum. Best with clean sounds, and Mix on Effect only", .shows = "Tubes|Output",
};
