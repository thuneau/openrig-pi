/* Commands (5D 07 ...), numbers in 7-bit groups, lowest first:
 *   0             stop                         1 <auto>      record; auto = wait for the first strum
 *   2             stop recording and loop      3             loop what is there
 *   4             forget it                    5 <start 4> <end 4> <tenths of dB + 120, 2>  the part to loop
 *   6 <samples 4> a riff from the app follows  7 <at 4> <7-bit groups>  a piece of it, 24-bit samples
 *   8             tell how it stands and send all of it again
 * Answers:
 *   5D 07 <mode> <samples 4> <position 4> <loading>   mode: 0 stopped, 1 armed, 2 recording, 3 looping
 *   5D 08 <at 4> <7-bit groups>                       a piece of what was recorded */
#include "pi_riff.h"
#include "pi_link.h"
#include "usb_dev.h"
#include <math.h>
#include <string.h>

enum { STOPPED, ARMED, RECORDING, LOOPING };
#define PREROLL 1200u  /* 25 ms */
#define STRUM   0.015f /* about -36 dBFS */
#define XFADE   720u   /* 15 ms */
#define FADE    (1.0f / 240.0f) /* 5 ms, so that stopping doesn't click */
#define PIECE   80u    /* samples in a message */

static float   *g_riff;
static float    g_pre[PREROLL];
static uint32_t g_pre_n;
static uint32_t g_mode, g_len, g_pos, g_start, g_end = PI_RIFF_MAX, g_sent, g_loading, g_told;
static float    g_gain = 1.0f, g_fade;

void pi_riff_init(float *m) { g_riff = m; }

static void bounds(uint32_t *a, uint32_t *b) {
    *b = g_end < g_len ? g_end : g_len;
    *a = g_start;
    if (*a + 480u > *b) *a = *b > 480u ? *b - 480u : 0u;
}
static void loop(void) {
    uint32_t a, b;
    if (g_len < 4800u) { g_mode = STOPPED; return; } /* under a tenth of a second */
    bounds(&a, &b);
    g_pos = a;
    g_fade = 0.0f;
    g_mode = LOOPING;
}
static void take(const float *x, unsigned n) {
    for (unsigned i = 0; i < n && g_len < PI_RIFF_MAX; i++) g_riff[g_len++] = x[i];
    if (g_len == PI_RIFF_MAX) loop();
}

void pi_riff_block(float *x, unsigned n) {
    if (g_mode == ARMED) {
        for (unsigned i = 0; i < n; i++) {
            if (fabsf(x[i]) >= STRUM) {
                uint32_t k = g_pre_n < PREROLL ? g_pre_n : PREROLL;
                for (uint32_t j = g_pre_n - k; j != g_pre_n; j++) g_riff[g_len++] = g_pre[j % PREROLL];
                g_mode = RECORDING;
                take(x + i, n - i);
                return;
            }
            g_pre[g_pre_n++ % PREROLL] = x[i];
            if (g_pre_n >= 2u * PREROLL) g_pre_n -= PREROLL;
        }
    } else if (g_mode == RECORDING) take(x, n);
    else if (g_len && (g_mode == LOOPING || g_fade > 0.0f)) {
        uint32_t a, b;
        bounds(&a, &b);
        const uint32_t len = b - a, xf = XFADE < len / 4u ? XFADE : len / 4u;
        if (g_pos < a || g_pos >= b) g_pos = a;
        for (unsigned i = 0; i < n; i++) {
            float s = g_riff[g_pos];
            const uint32_t rel = g_pos - a;
            if (xf && rel >= len - xf) { /* the end melts into the beginning */
                const uint32_t k = rel - (len - xf);
                const float w = (float)k / (float)xf, out = 1.0f - w * w * (3.0f - 2.0f * w);
                s = s * out + g_riff[a + k] * (1.0f - out);
            }
            g_pos = g_pos + 1u >= b ? a + xf : g_pos + 1u;
            if (g_mode == LOOPING) { if (g_fade < 1.0f) g_fade = g_fade + FADE < 1.0f ? g_fade + FADE : 1.0f; }
            else if ((g_fade -= FADE) <= 0.0f) { g_fade = 0.0f; break; }
            float v = x[i] + s * g_gain * g_fade;
            x[i] = v > 0.99f ? 0.99f : v < -0.99f ? -0.99f : v;
        }
    }
}

static uint32_t num(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 7 | (uint32_t)p[2] << 14 | (uint32_t)p[3] << 21; }
static int put(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (7 * i)) & 0x7Fu; return 4; }

void pi_riff_command(const uint8_t *p, int n) {
    if (!g_riff || n < 1) return;
    g_told = 0u;
    if (p[0] == 0u) g_mode = STOPPED;
    else if (p[0] == 1u && n >= 2) {
        g_len = g_pos = g_sent = g_loading = g_pre_n = 0u;
        g_start = 0u; g_end = PI_RIFF_MAX;
        g_fade = 0.0f;
        g_mode = p[1] ? ARMED : RECORDING;
    } else if (p[0] == 2u) {
        if (g_mode == RECORDING) loop(); else if (g_mode == ARMED) g_mode = STOPPED;
    } else if (p[0] == 3u) { if (!g_loading && g_mode != RECORDING) loop(); }
    else if (p[0] == 4u) { g_mode = STOPPED; g_len = g_sent = g_loading = 0u; g_fade = 0.0f; }
    else if (p[0] == 5u && n >= 11) {
        g_start = num(p + 1);
        g_end = num(p + 5);
        uint32_t db = (uint32_t)p[9] | (uint32_t)p[10] << 7;
        g_gain = 1.0f;
        for (uint32_t i = 120u; i < db && i < 240u; i++) g_gain *= 1.01157945f; /* 0.1 dB each */
        for (uint32_t i = db; i < 120u; i++) g_gain *= 0.98855309f;
    } else if (p[0] == 6u && n >= 5) {
        g_mode = STOPPED;
        g_fade = 0.0f;
        g_len = g_sent = 0u;
        g_start = 0u; g_end = PI_RIFF_MAX;
        g_loading = num(p + 1);
        if (g_loading > PI_RIFF_MAX) g_loading = 0u;
    } else if (p[0] == 8u) { if (!g_loading) g_sent = 0u;
    } else if (p[0] == 7u && n >= 6 && g_loading && num(p + 1) == g_len) {
        uint8_t raw[280];
        uint32_t k = 0;
        for (int i = 5; i < n;) {
            uint8_t msbs = p[i++];
            for (int b = 0; b < 7 && i < n && k < sizeof raw; b++) raw[k++] = (uint8_t)(p[i++] | (((msbs >> b) & 1u) << 7));
        }
        for (uint32_t i = 0; i + 3u <= k && g_len < g_loading; i += 3u) {
            int32_t v = (int32_t)((uint32_t)raw[i] << 8 | (uint32_t)raw[i + 1] << 16 | (uint32_t)raw[i + 2] << 24);
            g_riff[g_len++] = (float)v * (1.0f / 2147483648.0f);
        }
        g_sent = g_len; /* the app has these */
        g_told = 1u;    /* the tick says how far it is */
        if (g_len == g_loading) g_loading = g_told = 0u;
    }
}

void pi_riff_tick(int app) {
    static uint32_t t;
    if (!app) return;
    if (g_told && !((g_mode || g_loading) && ++t % 4u == 0u)) return;
    g_told = 1u;
    uint8_t m[18] = { 0xF0, 0x7D, 0x4E, 0x32, 0x5D, 7, (uint8_t)g_mode };
    int n = 7;
    n += put(m + n, g_len);
    n += put(m + n, g_mode == LOOPING ? g_pos : 0u);
    m[n++] = g_loading ? 1u : 0u;
    m[n++] = 0xF7;
    usb_midi_send_sysex(m, n);
    static uint32_t last;
    if (last != g_mode) { last = g_mode; g_told = 0u; } /* once more, with the length that goes with it */
}

int pi_riff_step(void) {
    uint32_t left = g_len - g_sent;
    if (!left || g_loading || pi_link_tx_used() > 32768u) return 0;
    if (left < PIECE && g_mode == RECORDING) return 0;
    if (left > PIECE) left = PIECE;
    uint8_t raw[3u * PIECE + 7u], m[320] = { 0xF0, 0x7D, 0x4E, 0x32, 0x5D, 8 };
    for (uint32_t i = 0; i < left; i++) {
        float s = g_riff[g_sent + i] * 8388608.0f;
        int32_t v = s > 8388607.0f ? 8388607 : s < -8388608.0f ? -8388608 : (int32_t)s;
        raw[3u * i] = (uint8_t)v; raw[3u * i + 1u] = (uint8_t)(v >> 8); raw[3u * i + 2u] = (uint8_t)(v >> 16);
    }
    int n = 6 + put(m + 6, g_sent);
    for (uint32_t i = 0; i < 3u * left; i += 7u) {
        uint32_t k = 3u * left - i < 7u ? 3u * left - i : 7u;
        uint8_t msbs = 0;
        for (uint32_t b = 0; b < k; b++) msbs |= (uint8_t)((raw[i + b] >> 7) << b);
        m[n++] = msbs;
        for (uint32_t b = 0; b < k; b++) m[n++] = raw[i + b] & 0x7Fu;
    }
    m[n++] = 0xF7;
    usb_midi_send_sysex(m, n);
    g_sent += left;
    return 1;
}

void pi_riff_session(void) {
    if (g_mode == RECORDING || g_mode == ARMED) { g_len = 0u; g_loading = 0u; }
    if (g_loading) g_loading = g_len = 0u;
    g_mode = STOPPED;
    g_sent = g_len; /* the next app asks for what is here */
    g_told = 0u;
}
