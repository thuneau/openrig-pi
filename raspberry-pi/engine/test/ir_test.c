/* The convolution against a plain one, its library, resets and changes. Off the Pi: a thread plays core 3. */
#include "../pi_ir.c"
#include <math.h>
#include <pthread.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
void pi_fpu_setup(void) {}
#ifdef OPENRIG_PI
uint32_t board_cycles(void) { return 0u; }
#endif
uint32_t qspi_crc32(const uint8_t *d, uint32_t n) { uint32_t c = ~0u; while (n--) { c ^= *d++; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); } return ~c; }
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
uint32_t qspi_crc32_update(uint32_t c, const uint8_t *d, uint32_t n) { while (n--) { c ^= *d++; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); } return c; }
static float rnd(void) { static uint32_t s = 1u; s = s * 1664525u + 1013904223u; return (float)(int32_t)s * (1.0f / 2147483648.0f); }
static uint8_t *g_card[PI_IR_COUNT + 1], *g_part; static uint32_t g_len[PI_IR_COUNT + 1], g_part_len;
static int g_allocs, g_full;
static uint32_t csize(int f) { return g_len[f]; }
static int cread(int f, uint32_t at, void *to, uint32_t n) { memcpy(to, g_card[f] + at, n); return 1; }
static int cwrite(int f, uint32_t at, const void *d, uint32_t n) { (void)f; if (g_full) return 0; if (!g_part) g_part = malloc(PI_IR_MAX); memcpy(g_part + at, d, n); g_part_len = at + n; return 1; }
static int cfinish(int f) { free(g_card[f]); g_card[f] = g_part; g_len[f] = g_part_len; g_part = 0; return 1; }
static int cremove(int f) { g_len[f] = 0; return 1; }
static void *cal(uint32_t n) { g_allocs++; return aligned_alloc(64, (n + 63u) & ~63u); }
static void cfree(void *p) { g_allocs--; memset(p, 0x7F, 64); free(p); }
static uint8_t *file_of(const float *h, uint32_t frames, uint32_t ch, float decay, const char *name, uint32_t *bytes) {
    const uint32_t chunks = (frames + PI_IR_CHUNK - 1) / PI_IR_CHUNK;
    *bytes = PI_IR_BYTES(chunks, ch);
    pi_ir_t *f = calloc(1, *bytes);
    *f = (pi_ir_t){ PI_IR_MAGIC, 0, *bytes, chunks, ch, decay, "", { 0 } };
    strncpy(f->name, name, 31);
    float *sc = (float *)(f + 1); int16_t *p = (int16_t *)(sc + ch * chunks);
    for (uint32_t c = 0; c < ch; c++) for (uint32_t k = 0; k < chunks; k++) {
        float pk = 1e-9f;
        for (uint32_t i = 0; i < PI_IR_CHUNK && k * PI_IR_CHUNK + i < frames; i++) pk = fmaxf(pk, fabsf(h[c * frames + k * PI_IR_CHUNK + i]));
        sc[c * chunks + k] = pk / 32767.0f;
        for (uint32_t i = 0; i < PI_IR_CHUNK && k * PI_IR_CHUNK + i < frames; i++) p[(c * chunks + k) * PI_IR_CHUNK + i] = (int16_t)lrintf(h[c * frames + k * PI_IR_CHUNK + i] / pk * 32767.0f);
    }
    f->crc = qspi_crc32((uint8_t *)f + 8, *bytes - 8);
    return (uint8_t *)f;
}
static int load(int n, uint8_t *f, uint32_t bytes) {
    for (uint32_t a = 0; a < bytes; a += 168) pi_ir_piece(a, f + a, bytes - a < 168 ? bytes - a : 168);
    if (!pi_ir_store(n, bytes, ((pi_ir_t *)f)->crc)) return -1;
    int which = 0, r;
    for (int i = 0; (r = pi_ir_result(&which)) < 0 && i < 100000; i++) if (!pi_ir_step()) usleep(100);
    CHECK(which == n);
    return r;
}
#include <time.h>
static void pace(void) { static struct timespec o; struct timespec n; do clock_gettime(CLOCK_MONOTONIC, &n); while ((n.tv_sec - o.tv_sec) * 1000000000L + n.tv_nsec - o.tv_nsec < 250000L); o = n; }
enum { N = 24 };
static float ol[N], or_[N];
static void silence(int blocks, int file, float d) { float z[N] = { 0 }; for (int i = 0; i < blocks; i++) { if (LD(g_worker)) pace(); pi_ir_process(0, z, z, ol, or_, N, file, d, 0); } }
static void *core3(void *x) { (void)x; ST(g_worker, 1u); for (;;) if (!work()) sched_yield(); return 0; }
int main(void) {
    void *mem = aligned_alloc(64, (pi_ir_bytes() + 63) & ~(size_t)63);
    memset(mem, 0, pi_ir_bytes());
    pi_ir_init(mem);
    printf("memory %.1f MB\n", (double)pi_ir_bytes() / 1048576.0);
    /* FFT there and back */
    for (unsigned b = B1; b <= B2; b *= B2 / B1) {
        static float a[2 * B2], s[2 * B2], y[2 * B2];
        for (unsigned i = 0; i < 2 * b; i++) a[i] = rnd();
        split(a, 2 * b, s, b);
        real_fft(s, g_t, b);
        double re = 0, im = 0; const unsigned k = 7;
        for (unsigned i = 0; i < 2 * b; i++) { re += a[i] * cos(M_PI * k * i / b); im -= a[i] * sin(M_PI * k * i / b); }
        CHECK(fabs(re - s[k]) < 2e-3 && fabs(im - s[b + k]) < 2e-3);
        real_ifft(s, g_t, b);
        for (unsigned i = 0; i < b; i++) { y[2 * i] = s[i]; y[2 * i + 1] = s[b + i]; }
        float worst = 0; for (unsigned i = 0; i < 2 * b; i++) worst = fmaxf(worst, fabsf(y[i] / (float)b - a[i]));
        CHECK(worst < 2e-6f);
    }
    const pi_ir_io_t io = { csize, cread, cwrite, cfinish, cremove, cal, cfree, 1 };
    pi_ir_open(&io);
    while (pi_ir_step()) {}
    /* against a plain convolution: 1.5 s, stereo, not simple */
    const uint32_t F = 72000;
    float *h = malloc(2 * F * sizeof *h);
    for (uint32_t c = 0; c < 2; c++) for (uint32_t i = 0; i < F; i++) h[c * F + i] = rnd() * expf(-4.0f * i / F) * 0.05f;
    uint32_t bytes; uint8_t *f = file_of(h, F, 2, 0.8f, "Test", &bytes);
    CHECK(load(3, f, bytes) == 0);
    f[2000] ^= 1; CHECK(load(4, f, bytes) == 3); f[2000] ^= 1; /* damaged on the way */
    char name[32]; float sec; uint32_t ch;
    CHECK(pi_ir_info(3, name, &sec, &ch) && !strcmp(name, "Test") && ch == 2 && sec > 1.49f && !pi_ir_info(4, name, &sec, &ch));
    for (int threaded = 0; threaded < 2; threaded++) {
        if (threaded) { pthread_t t; pthread_create(&t, 0, core3, 0); }
        pi_ir_reset(0);
        do { silence(4, 3, 1.0f); sched_yield(); } while (g_conv[0].waits);
        pi_ir_reset(0);
        silence(4, 3, 1.0f);
        CHECK(!g_conv[0].waits);
        const int L = 24 * 6000;
        float *x = calloc(2 * L, sizeof *x), *y = calloc(2 * L, sizeof *y);
        for (int i = 0; i < L; i++) if (i % 9000 < 400 || i < 200) { x[i] = rnd(); x[L + i] = rnd(); }
        const uint32_t late = pi_ir_late();
        for (int i = 0; i < L; i += N) {
            pi_ir_process(0, x + i, x + L + i, y + i, y + L + i, N, 3, 1.0f, 0);
            if (threaded) pace();
        }
        double err = 0, all = 0;
        for (int c = 0; c < 2; c++) for (int i = 0; i < L; i += 37) {
            double s = 0;
            for (int j = 0; j < (int)F && j <= i; j++) s += (double)h[c * F + j] * x[c * L + i - j];
            err += (s - y[c * L + i]) * (s - y[c * L + i]); all += s * s;
        }
        printf("%s: error %.1f dB, late %u\n", threaded ? "own thread" : "one thread", 10 * log10(err / all), pi_ir_late() - late);
        if (pi_ir_late() == late) CHECK(10 * log10(err / all) < -65); /* the spectra are 16-bit floats */
        /* a reset forgets everything at once */
        pi_ir_reset(0);
        silence(1, 3, 1.0f);
        for (int b = 0; b < 4000; b++) { silence(1, 3, 1.0f); for (int i = 0; i < N; i++) CHECK(ol[i] == 0.0f && or_[i] == 0.0f); }
        /* turning Decay and changing the file while a tone plays: no clicks */
        uint8_t *g; uint32_t gb;
        for (uint32_t i = 0; i < 2 * F; i++) h[i] = (i % F) < 30000 ? rnd() * 0.02f : 0.0f;
        g = file_of(h, F, 1, 0.5f, "Other", &gb);
        if (!threaded) CHECK(load(9, g, gb) == 0);
        const uint32_t before = pi_ir_late();
        float last = 0, last2 = 0, corner = 0, calm = 0; double ph = 0;
        for (int b = 0; b < 40000; b++) {
            float in[N]; for (int i = 0; i < N; i++) { in[i] = 0.3f * (float)sin(ph); ph += 2 * M_PI * 110 / 48000; }
            const int moving = b > 8000;
            pi_ir_process(0, in, in, ol, or_, N, moving && (b / 6000) % 2 ? 9 : 3, moving ? 0.5f + 0.5f * sinf(b * 0.002f) : 1.0f, moving ? (uint32_t)(b % 5000) : 0);
            if (threaded) pace();
            for (int i = 0; i < N; i++) { const float d = fabsf(ol[i] - 2 * last + last2); last2 = last; last = ol[i]; if (b > 6000) { if (moving) corner = fmaxf(corner, d); else calm = fmaxf(calm, d); } }
        }
        printf("sharpest corner %.6f while turning, %.6f in peace\n", corner, calm);
        printf("late in all: %u\n", pi_ir_late());
        if (pi_ir_late() == before) CHECK(corner < 0.005f);
        for (uint32_t c = 0; c < 2; c++) for (uint32_t i = 0; i < F; i++) h[c * F + i] = 0; /* (h is made anew below) */
        free(g); free(x); free(y);
        /* the same responses again for the second round */
        for (uint32_t i = 0; i < 2 * F; i++) h[i] = 0;
        const pi_ir_t *q = g_lib[3]; const float *sc = (const float *)(q + 1); const int16_t *p = (const int16_t *)(sc + 2 * q->chunks);
        for (uint32_t c = 0; c < 2; c++) for (uint32_t i = 0; i < F; i++) h[c * F + i] = p[c * q->chunks * PI_IR_CHUNK + i] * sc[c * q->chunks + i / PI_IR_CHUNK];
    }
    /* replaced and removed while it plays; a full card; a new start */
    for (int i = 0; i < 6; i++) { CHECK(load(3, f, bytes) == 0); silence(400, 3, 1.0f); }
    g_full = 1; CHECK(load(5, f, bytes) == 1 && !g_lib[5]); g_full = 0;
    CHECK(pi_ir_drop(3)); { int w, r; while ((r = pi_ir_result(&w)) < 0) { pi_ir_step(); silence(1, 3, 1.0f); } CHECK(r == 0 && !g_lib[3]); }
    for (int i = 0; i < 20000; i++) { pi_ir_step(); silence(1, 3, 1.0f); }
    CHECK(ol[0] == 0.0f);
    CHECK(g_allocs == 1); /* only number 9 is left */
    memset(g_lib, 0, sizeof g_lib); memset(g_lib_no, 0, sizeof g_lib_no);
    pi_ir_open(&io); while (pi_ir_step()) {}
    CHECK(g_lib[9] && !strcmp(g_lib[9]->name, "Other") && !g_lib[3]);
    puts("ir_test: passed");
    return 0;
}
