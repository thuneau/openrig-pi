/* The riff recorder alone: records, loops, trims, takes a riff back from the app. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pi_riff.h"
#define CHECK(c, ...) do { if (!(c)) { printf("riff_test: "); printf(__VA_ARGS__); puts(""); return 1; } } while (0)
static float *copy; static uint32_t copied, len, pos, mode, loading, used;
uint32_t pi_link_tx_used(void) { return used; }
static uint32_t num(const uint8_t *p) { return p[0] | p[1] << 7 | p[2] << 14 | (uint32_t)p[3] << 21; }
void usb_midi_send_sysex(const uint8_t *m, int n) {
    for (int i = 1; i < n - 1; i++) if (m[i] > 127) { puts("not a message"); exit(1); }
    if (m[5] == 7) { mode = m[6]; len = num(m + 7); pos = num(m + 11); loading = m[15]; return; }
    uint8_t raw[300]; int k = 0; uint32_t at = num(m + 6);
    for (int i = 10; i < n - 1;) { uint8_t b7 = m[i++]; for (int b = 0; b < 7 && i < n - 1; b++) raw[k++] = (uint8_t)(m[i++] | ((b7 >> b & 1) << 7)); }
    if (at != copied) { printf("piece at %u, not %u\n", at, copied); exit(1); }
    for (int i = 0; i + 3 <= k; i += 3) copy[copied++] = (float)((int32_t)((uint32_t)raw[i] << 8 | (uint32_t)raw[i + 1] << 16 | (uint32_t)raw[i + 2] << 24) / 2147483648.0);
}
static uint32_t t;
static float guitar(uint32_t i) { return i < 3000 ? 0.001f : 0.5f * sinf((float)i * 0.0137f) * cosf((float)i * 0.00031f); }
static void play(uint32_t blocks, float (*in)(uint32_t), float *out) {
    for (uint32_t b = 0; b < blocks; b++) {
        float x[24];
        for (int i = 0; i < 24; i++) x[i] = in ? in(t++) : 0.0f;
        pi_riff_block(x, 24);
        if (out) { memcpy(out, x, sizeof x); out += 24; }
        if (b % 20 == 19) pi_riff_tick(1);
        while (pi_riff_step()) {}
    }
    pi_riff_tick(1); pi_riff_tick(1);
}
static void cmd(const uint8_t *p, int n) { pi_riff_command(p, n); }
#define C(...) do { const uint8_t c[] = { __VA_ARGS__ }; cmd(c, (int)sizeof c); } while (0)
#define N4(v) (uint8_t)((v) & 127), (uint8_t)((v) >> 7 & 127), (uint8_t)((v) >> 14 & 127), (uint8_t)((v) >> 21 & 127)
int main(void) {
    float *mem = malloc(PI_RIFF_BYTES + 400); copy = calloc(PI_RIFF_MAX + 99, 4);
    float *out = malloc(48000 * 8 * 4);
    for (int i = 0; i < 100; i++) mem[PI_RIFF_MAX + i] = 7.0f;
    pi_riff_init(mem); pi_riff_session();
    /* waits for the strum, keeps the 25 ms before it */
    C(1, 1); play(100, guitar, 0); CHECK(mode == 1 && len == 0, "armed %u %u", mode, len);
    play(2000, guitar, 0); CHECK(mode == 2, "records");
    C(2); play(1, 0, 0);
    CHECK(mode == 3 && len > 46000 && len == copied, "loops %u samples, app has %u, mode %u", len, copied, mode);
    uint32_t first = 0; while (fabsf(guitar(first)) < 0.015f) first++;
    for (uint32_t i = 0; i < len; i++) CHECK(fabsf(copy[i] - guitar(first - 1200 + i)) < 2e-7f, "sample %u", i);
    /* one time round and more, with no step at the seam */
    play(4100, 0, out);
    float worst = 0, most = 0; for (int i = 1; i < 4100 * 24; i++) { worst = fmaxf(worst, fabsf(out[i] - out[i - 1])); most = fmaxf(most, fabsf(out[i])); }
    float own = 0; for (uint32_t i = 1; i < len; i++) own = fmaxf(own, fabsf(copy[i] - copy[i - 1]));
    CHECK(most > 0.4f && worst < own + 0.001f, "seam: step %.4f, level %.3f", worst, most);
    /* only the part chosen, 6 dB down */
    C(5, N4(10000u), N4(20000u), 60, 0); C(3); play(1000, 0, out);
    for (int i = 1000; i < 9000; i++) CHECK(fabsf(out[i] - 0.501187f * copy[10000 + i]) < 1e-5f, "part %d", i);
    CHECK(pos >= 10000 && pos < 20000, "position %u", pos);
    C(0); play(20, 0, out); CHECK(mode == 0 && out[479] == 0.0f && fabsf(out[0] - out[23]) < 0.2f, "stops");
    /* the full 30 s: loops by itself, writes nothing past the end */
    copied = 0; C(1, 0); play(61000, guitar, 0);
    CHECK(mode == 3 && len == PI_RIFF_MAX && copied == len, "30 s: %u %u mode %u", len, copied, mode);
    for (int i = 0; i < 100; i++) CHECK(mem[PI_RIFF_MAX + i] == 7.0f, "wrote past the end");
    /* back from the app, and a piece in the wrong place is refused */
    C(6, N4(9600u)); 
    for (uint32_t at = 0; at < 9600; at += 80) {
        uint8_t m[300] = { 7, N4(at) }; int n = 5; uint8_t raw[240];
        for (int i = 0; i < 80; i++) { int32_t v = (int32_t)(copy[at + 5000 + (uint32_t)i] * 8388608.f); raw[3 * i] = (uint8_t)v; raw[3 * i + 1] = (uint8_t)(v >> 8); raw[3 * i + 2] = (uint8_t)(v >> 16); }
        for (int i = 0; i < 240; i += 7) { int k = 240 - i < 7 ? 240 - i : 7; uint8_t b7 = 0; for (int b = 0; b < k; b++) b7 |= (uint8_t)(raw[i + b] >> 7 << b); m[n++] = b7; for (int b = 0; b < k; b++) m[n++] = raw[i + b] & 127; }
        if (at == 4000) { m[1] ^= 1; cmd(m, n); m[1] ^= 1; C(3); }
        cmd(m, n);
    }
    copied = 0; play(1, 0, 0); CHECK(!loading && len == 9600 && mode == 0 && copied == 0, "loaded %u", len);
    C(5, N4(0u), N4(9600u), 120, 0); C(3); play(300, 0, out);
    for (int i = 300; i < 7000; i++) CHECK(fabsf(out[i] - copy[5000 + i]) < 1e-6f, "loaded sample %d", i);
    /* the app goes away: silence */
    pi_riff_session(); play(20, 0, out); play(5, 0, out); CHECK(out[50] == 0.0f && mode == 0, "loops without an app");
    C(8); copied = 0; play(20, 0, 0); CHECK(copied == 9600, "sends it again: %u", copied);
    /* nonsense must not hurt */
    srand(1); for (int i = 0; i < 300000; i++) { uint8_t r[20]; for (int k = 0; k < 20; k++) r[k] = (uint8_t)(rand() & 127); r[0] = (uint8_t)(rand() % 10); copied = 0; 
        cmd(r, 1 + rand() % 19); float x[24] = { 0.1f }; pi_riff_block(x, 24); for (int k = 0; k < 24; k++) CHECK(fabsf(x[k]) <= 1.0f, "level"); }
    puts("riff_test: passed"); return 0;
}
