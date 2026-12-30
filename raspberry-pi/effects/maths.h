/* Small sums for effects, which have no C library: roots, powers, waves, angles. */
#ifndef MATHS_H
#define MATHS_H
#include "rig_fx.h"
#pragma GCC diagnostic ignored "-Wunused-function" /* no effect needs them all */
#define FS     48000.0f
#define PI     3.14159265f
static float least(float a, float b) { return a < b ? a : b; }
static float most(float a, float b) { return a > b ? a : b; }
static float limit(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static float root(float x) { return __builtin_sqrtf(x); }
static float power2(float x) {
    x = limit(x, -120.0f, 120.0f);
    int i = (int)x; if ((float)i > x) i--;
    const float f = x - (float)i;
    union { uint32_t u; float f; } v = { (uint32_t)(i + 127) << 23 };
    return v.f * (1.0f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * (0.0096181f + f * 0.0013333f)))));
}
static float log2_of(float x) {
    union { float f; uint32_t u; } v = { most(x, 1e-30f) };
    const float e = (float)(int)(v.u >> 23) - 127.0f;
    v.u = (v.u & 0x7FFFFFu) | 0x3F800000u;
    const float t = (v.f - 1.0f) / (v.f + 1.0f), t2 = t * t;
    return e + 2.8853901f * t * (1.0f + t2 * (0.3333333f + t2 * (0.2f + t2 * (0.1428571f + t2 * 0.1111111f))));
}
static float sine(float turns) { /* 1 = once round */
    float x = turns - (float)(int)turns; if (x < 0.0f) x += 1.0f;
    x = x > 0.75f ? x - 1.0f : x > 0.25f ? 0.5f - x : x;
    x *= 2.0f * PI; const float y = x * x;
    return x * (1.0f + y * (-0.16666667f + y * (0.0083333310f + y * (-0.00019840874f + y * 2.7525562e-6f))));
}
static float angle(float re, float im) { /* of re + i im, -PI to PI */
    const float a = __builtin_fabsf(re), b = __builtin_fabsf(im), hi = most(a, b);
    if (hi < 1e-30f) return 0.0f;
    const float t = least(a, b) / hi, s = t * t;
    float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * t + t;
    if (b > a) r = 0.5f * PI - r;
    if (re < 0.0f) r = PI - r;
    return im < 0.0f ? -r : r;
}
/* How much of a step to its goal a value makes per block of n samples, to be there in about `ms`. */
static float glide(float ms, unsigned n) { return 1.0f - power2(-1.4427f * (float)n / (0.001f * ms * FS)); }
#endif
