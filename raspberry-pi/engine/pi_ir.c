#include "pi_ir.h"
#include "pi_par.h"
#include "board.h"
#include "qspi_ro.h"
#include <string.h>

#define LD(x)    __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define ST(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELEASE)
#define ALIGNED  __attribute__((aligned(64)))
#define HEAD  576u               /* 12 ms, on the engine's core */
#define B1    256u
#define P1    32u
#define B2    4096u
#define FROM2 (HEAD + P1 * B1)   /* where the big blocks take over */
#define P2    ((PI_IR_CHUNKS * PI_IR_CHUNK - FROM2 + B2 - 1u) / B2)
#define RING  16384u             /* input; two big blocks and as much time to fetch them */
#define OUT1  8u                 /* finished blocks kept */
#define OUT2  4u
#define FADE  240u               /* 5 ms, a multiple of the block */
#define NOBODY 99u
#define QUIET 4e-4f              /* a frequency of a response this small is not heard: some 76 dB down */

/* Spectra are kept in 16-bit floats. The cores share one megabyte of cache with the amps' captures, so what
 * counts here is how much memory goes through it, and that it goes evenly: see big_block. */
#if defined(__aarch64__)
#include <arm_neon.h>
typedef __fp16 half;
#else
typedef _Float16 half;
#endif

/* ---- FFT: Stockham, radix 2, real parts and imaginary parts apart ---- */
static float *g_cos, *g_sin; /* B2 each, of 2 pi k / (2 B2) */
static void fft_init(void) {
    double c = -1.0, s = 0.0; /* half a turn, halved again and again */
    g_cos[0] = 1.0f; g_sin[0] = 0.0f;
    double cs[B2 > 4096u ? 1 : 13][2];
    unsigned m = 0;
    for (unsigned k = B2; k > 0u; k >>= 1, m++) {
        cs[m][0] = c; cs[m][1] = s; /* k steps of the table */
        const double h = (1.0 + c) * 0.5, g = (1.0 - c) * 0.5;
        c = __builtin_sqrt(h); s = __builtin_sqrt(g);
    }
    for (unsigned k = 1; k < B2; k++) {
        double x = 1.0, y = 0.0;
        for (unsigned i = 0, bit = B2; bit; i++, bit >>= 1) if (k & bit) {
            const double a = x * cs[i][0] - y * cs[i][1];
            y = x * cs[i][1] + y * cs[i][0];
            x = a;
        }
        g_cos[k] = (float)x; g_sin[k] = (float)y;
    }
}
/* n complex points, in place, with t as scratch. Forward: e^-i. */
static void fft(float *restrict re, float *restrict im, float *restrict t, unsigned n) {
    float *ar = re, *ai = im, *br = t, *bi = t + n;
    const unsigned step = 2u * B2 / n;
    for (unsigned half = n / 2u, s = 1u; half; half >>= 1, s <<= 1) {
        for (unsigned p = 0; p < half; p++) {
            const float c = g_cos[p * s * step], d = -g_sin[p * s * step];
            const float *restrict xr = ar + s * p, *restrict xi = ai + s * p;
            const float *restrict yr = ar + s * (p + half), *restrict yi = ai + s * (p + half);
            float *restrict ur = br + 2u * s * p, *restrict ui = bi + 2u * s * p;
            float *restrict vr = ur + s, *restrict vi = ui + s;
            for (unsigned q = 0; q < s; q++) {
                const float r = xr[q] - yr[q], i = xi[q] - yi[q];
                ur[q] = xr[q] + yr[q];
                ui[q] = xi[q] + yi[q];
                vr[q] = r * c - i * d;
                vi[q] = r * d + i * c;
            }
        }
        float *x = ar; ar = br; br = x;
        x = ai; ai = bi; bi = x;
    }
    if (ar != re) { memcpy(re, ar, n * sizeof(float)); memcpy(im, ai, n * sizeof(float)); }
}
/* 2b real samples, the even ones first (split), -> b bins, the last (real) one kept as the first one's imaginary part. */
static void real_fft(float *restrict out, float *restrict t, unsigned b) {
    float *restrict re = out, *restrict im = out + b;
    fft(re, im, t, b);
    const float dc = re[0];
    re[0] = dc + im[0];
    im[0] = dc - im[0];
    const unsigned step = B2 / b;
    for (unsigned k = 1; k <= b / 2u; k++) {
        const unsigned j = b - k;
        const float ar = 0.5f * (re[k] + re[j]), ai = 0.5f * (im[k] - im[j]);
        const float br = 0.5f * (im[k] + im[j]), bi = -0.5f * (re[k] - re[j]);
        const float c = g_cos[k * step], s = -g_sin[k * step];
        const float wr = br * c - bi * s, wi = br * s + bi * c;
        re[k] = ar + wr; im[k] = ai + wi;
        re[j] = ar - wr; im[j] = wi - ai;
    }
}
/* n samples and zeros after them, split. */
static void split(const float *restrict x, unsigned n, float *restrict out, unsigned b) {
    for (unsigned i = 0; i < n / 2u; i++) { out[i] = x[2u * i]; out[b + i] = x[2u * i + 1u]; }
    for (unsigned i = n / 2u; i < b; i++) out[i] = out[b + i] = 0.0f;
}
/* The other way, in place, without the factor: the result is b times too big. */
static void real_ifft(float *restrict in, float *restrict t, unsigned b) {
    float *restrict re = in, *restrict im = in + b;
    const float dc = re[0], last = im[0];
    re[0] = 0.5f * (dc + last);
    im[0] = 0.5f * (dc - last);
    const unsigned step = B2 / b;
    for (unsigned k = 1; k <= b / 2u; k++) {
        const unsigned j = b - k;
        const float ar = 0.5f * (re[k] + re[j]), ai = 0.5f * (im[k] - im[j]);
        const float wr = 0.5f * (re[k] - re[j]), wi = 0.5f * (im[k] + im[j]);
        const float c = g_cos[k * step], s = g_sin[k * step];
        const float br = wr * c - wi * s, bi = wr * s + wi * c;
        re[k] = ar - bi; im[k] = ai + br;
        re[j] = ar + bi; im[j] = br - ai;
    }
    fft(im, re, t, b); /* swapped: backwards */
}
static void to_half(const float *restrict x, half *restrict y, unsigned n) {
#if defined(__aarch64__)
    for (unsigned i = 0; i < n; i += 4u) vst1_f16(y + i, vcvt_f16_f32(vld1q_f32(x + i)));
#else
    for (unsigned i = 0; i < n; i++) y[i] = (half)x[i];
#endif
}
/* The first m of b bins, m a multiple of 8. */
static void add_product(float *restrict y, const half *restrict x, const half *restrict h, unsigned b, unsigned m) {
    if (!m) return;
    const float r0 = y[0] + (float)x[0] * (float)h[0], i0 = y[b] + (float)x[b] * (float)h[b];
#if defined(__aarch64__)
    for (unsigned k = 0; k < m; k += 4u) {
        const float32x4_t xr = vcvt_f32_f16(vld1_f16(x + k)), xi = vcvt_f32_f16(vld1_f16(x + b + k));
        const float32x4_t hr = vcvt_f32_f16(vld1_f16(h + k)), hi = vcvt_f32_f16(vld1_f16(h + b + k));
        vst1q_f32(y + k,     vfmsq_f32(vfmaq_f32(vld1q_f32(y + k), xr, hr), xi, hi));
        vst1q_f32(y + b + k, vfmaq_f32(vfmaq_f32(vld1q_f32(y + b + k), xr, hi), xi, hr));
    }
#else
    for (unsigned k = 0; k < m; k++) {
        const float xr = x[k], xi = x[b + k], hr = h[k], hi = h[b + k];
        y[k]     += xr * hr - xi * hi;
        y[b + k] += xr * hi + xi * hr;
    }
#endif
    y[0] = r0; y[b] = i0;
}
/* How many bins of a response are worth calculating. */
static uint16_t bins_of(const float *h, unsigned b) {
    unsigned m = b;
    while (m && h[m - 1u] * h[m - 1u] + h[b + m - 1u] * h[b + m - 1u] < QUIET * QUIET) m--;
    if (!m && h[b] * h[b] >= QUIET * QUIET) m = b; /* b itself sits in the first one */
    return (uint16_t)((m + 7u) & ~7u);
}

/* ---- the library ---- */
static const pi_ir_t *g_lib[PI_IR_COUNT + 1u];
static uint32_t g_lib_no[PI_IR_COUNT + 1u]; /* which of all files ever this is */
static uint32_t g_serial;
static const pi_ir_t *g_reading;            /* core 3 is reading this one */
static uint8_t *g_up;                       /* the upload */
static uint32_t g_got;
/* What core 1 wants from core 0: 0 nothing, 1 store, 2 remove, 3 done. */
static uint32_t g_job, g_job_file, g_job_bytes, g_job_result;

static int sound(const pi_ir_t *f, uint32_t bytes) { /* but for its checksum */
    return bytes >= sizeof *f && f->magic == PI_IR_MAGIC && f->bytes == bytes && f->chunks >= 1u && f->chunks <= PI_IR_CHUNKS &&
           (f->channels == 1u || f->channels == 2u) && PI_IR_BYTES(f->chunks, f->channels) == bytes && !f->name[31] &&
           f->decay > 0.01f && f->decay < 100.0f;
}

/* core 0 */
static pi_ir_io_t g_io;
static uint32_t g_scan;             /* the next file to load; 0 = not open yet */
static uint8_t *g_new;              /* the one being loaded or stored */
static uint32_t g_new_file, g_new_bytes, g_new_at, g_new_crc;
static const pi_ir_t *g_old;        /* out of the library, maybe still being read */
static uint32_t g_files, g_copied;

void pi_ir_open(const pi_ir_io_t *io) { g_io = *io; g_scan = io->keeps ? 1u : PI_IR_COUNT + 1u; }
static void put(uint32_t file, const pi_ir_t *f) {
    g_old = g_lib[file];
    __atomic_store_n(&g_lib[file], f, __ATOMIC_SEQ_CST);
    __atomic_store_n(&g_lib_no[file], ++g_files, __ATOMIC_SEQ_CST);
    ST(g_serial, g_serial + 1u);
}
static int finish(uint32_t result) {
    ST(g_job_result, result);
    ST(g_job, 3u);
    return 1;
}
/* The checksum of the next piece; it leaves out the header's first 8 bytes, which hold it. */
static void check(uint32_t at, uint32_t n) {
    if (!at) { g_new_crc = 0xFFFFFFFFu; at = 8u; n -= 8u; }
    g_new_crc = qspi_crc32_update(g_new_crc, g_new + at, n);
}
/* In small pieces, with pauses in between (library.h): a whole file at once would push the amps' captures out of the
 * cache the cores share. */
int pi_ir_step(void) {
    enum { PIECE = 8192 };
    if (!g_scan) return 0;
    if (g_old) {
        if (__atomic_load_n(&g_reading, __ATOMIC_SEQ_CST) == g_old) return 0; /* soon */
        g_io.release((void *)(uintptr_t)g_old);
        g_old = 0;
        return 1;
    }
    if (g_scan <= PI_IR_COUNT) { /* from the card, after the start */
        if (!g_new) {
            g_new_bytes = g_io.size((int)g_scan);
            g_new = g_new_bytes >= sizeof(pi_ir_t) && g_new_bytes <= PI_IR_MAX ? (uint8_t *)g_io.alloc(g_new_bytes) : 0;
            g_new_at = 0u;
            if (!g_new) g_scan++;
            return 1;
        }
        const uint32_t n = g_new_bytes - g_new_at < PIECE ? g_new_bytes - g_new_at : PIECE;
        int ok = g_io.read((int)g_scan, g_new_at, g_new + g_new_at, n);
        check(g_new_at, n);
        g_new_at += n;
        if (ok && g_new_at < g_new_bytes) return 1;
        const pi_ir_t *f = (const pi_ir_t *)(void *)g_new;
        if (ok && sound(f, g_new_bytes) && ~g_new_crc == f->crc) put(g_scan, (const pi_ir_t *)(void *)g_new);
        else g_io.release(g_new);
        g_new = 0;
        g_scan++;
        return 1;
    }
    const uint32_t job = LD(g_job);
    if (job == 2u) {
        if (g_io.keeps && g_io.size((int)g_job_file) && !g_io.remove((int)g_job_file)) return finish(1u);
        if (g_lib[g_job_file]) put(g_job_file, 0);
        return finish(0u);
    }
    if (job != 1u) return 0;
    if (!g_new) {
        if (!sound((const pi_ir_t *)(void *)g_up, g_job_bytes)) return finish(3u);
        g_new_file = g_job_file;
        g_new_bytes = g_job_bytes;
        g_new = (uint8_t *)g_io.alloc(g_new_bytes);
        if (!g_new) return finish(1u);
        g_new_at = g_copied = 0u;
        return 1;
    }
    if (g_copied < g_new_bytes) {
        const uint32_t n = g_new_bytes - g_copied < PIECE ? g_new_bytes - g_copied : PIECE;
        memcpy(g_new + g_copied, g_up + g_copied, n);
        check(g_copied, n);
        g_copied += n;
        if (g_copied == g_new_bytes && ~g_new_crc != ((const pi_ir_t *)(void *)g_new)->crc) {
            g_io.release(g_new);
            g_new = 0;
            return finish(3u);
        }
        return 1;
    }
    if (g_io.keeps) {
        const uint32_t n = g_new_bytes - g_new_at < PIECE ? g_new_bytes - g_new_at : PIECE;
        int ok = g_io.write((int)g_new_file, g_new_at, g_new + g_new_at, n);
        g_new_at += n;
        if (ok && g_new_at < g_new_bytes) return 1;
        if (!ok || !g_io.finish((int)g_new_file)) {
            g_io.release(g_new);
            g_new = 0;
            return finish(1u);
        }
    }
    put(g_new_file, (const pi_ir_t *)(void *)g_new);
    g_new = 0;
    return finish(g_io.keeps ? 0u : 2u);
}

/* the engine's core */
void pi_ir_piece(uint32_t at, const uint8_t *d, uint32_t n) {
    if (!g_up || LD(g_job) == 1u) return;
    if (at == 0u) g_got = 0u;
    if (at != g_got || n > PI_IR_MAX - at) return; /* a gap: the CRC will tell */
    memcpy(g_up + at, d, n);
    g_got = at + n;
}
int pi_ir_store(int file, uint32_t bytes, uint32_t crc) {
    const pi_ir_t *f = (const pi_ir_t *)(void *)g_up;
    if (!f || LD(g_job) || file < 1 || file > (int)PI_IR_COUNT || g_got != bytes || bytes < sizeof *f || f->crc != crc) return 0;
    g_job_file = (uint32_t)file;
    g_job_bytes = bytes;
    ST(g_job, 1u);
    return 1;
}
int pi_ir_drop(int file) {
    if (LD(g_job) || file < 1 || file > (int)PI_IR_COUNT) return 0;
    g_job_file = (uint32_t)file;
    ST(g_job, 2u);
    return 1;
}
int pi_ir_result(int *file) {
    if (LD(g_job) != 3u) return -1;
    const int r = (int)g_job_result;
    *file = (int)g_job_file;
    ST(g_job, 0u);
    return r;
}
uint32_t pi_ir_serial(void) { return LD(g_serial); }
/* Reads a file's header from the engine's core. Core 0 may take the file away meanwhile, so it copies them. */
static struct { char name[32]; float seconds; uint32_t channels, no; } g_known[PI_IR_COUNT + 1u];
int pi_ir_info(int file, char name[32], float *seconds, uint32_t *channels) {
    if (file < 1 || file > (int)PI_IR_COUNT) return 0;
    const pi_ir_t *f = __atomic_load_n(&g_lib[file], __ATOMIC_SEQ_CST);
    if (!f) return 0;
    if (g_known[file].no != LD(g_lib_no[file])) {
        g_known[file].no = LD(g_lib_no[file]);
        memcpy(g_known[file].name, f->name, 32u);
        g_known[file].name[31] = 0;
        g_known[file].seconds = (float)(f->chunks * PI_IR_CHUNK) * (1.0f / 48000.0f);
        g_known[file].channels = f->channels;
    }
    memcpy(name, g_known[file].name, 32u);
    *seconds = g_known[file].seconds;
    *channels = g_known[file].channels;
    return 1;
}

/* ---- the convolution ---- */
typedef struct {
    float head[2][HEAD] ALIGNED;            /* last sample first */
    half s1[2][P1][2u * B1] ALIGNED;
    half s2[2][P2][2u * B2] ALIGNED;
    uint16_t m1[2][P1], m2[2][P2];          /* bins_of each */
    uint32_t n1, n2, all2, /* blocks; of the big ones, all2 are to come */ frames, channels, want, no; /* no: g_lib_no of its file */
} bank_t;
typedef struct {
    /* written by the engine's core */
    float in[2][RING] ALIGNED;
    float pre[2][RING] ALIGNED;
    uint64_t at ALIGNED;                    /* samples so far */
    uint64_t from;                          /* nothing before this counts */
    uint32_t epoch, want, holds;            /* holds: the bank its head uses, NOBODY */
    /* ...and for itself */
    uint64_t now;
    uint32_t cur, old, fade, waits, pre_now, pre_old, pre_fade, told;
    /* written by core 3 */
    float o1[2][OUT1 * B1] ALIGNED;
    float o2[2][OUT2 * B2] ALIGNED;
    uint64_t of1[OUT1], of2[OUT2];          /* block number + 1 */
    uint32_t ep1[OUT1], ep2[OUT2];
    uint64_t done1, done2;
    uint32_t latest;                        /* the bank to play, NOBODY at first */
    /* ...and for itself */
    half x1[2][P1][2u * B1] ALIGNED;
    half x2[2][P2][2u * B2] ALIGNED;
    float sum[2][2u * B2] ALIGNED;          /* of the new response, and of an old one that fades */
    uint64_t next1, next2, job_k, job_first, job_from, job_at, made_at, gap1, gap2;
    uint32_t cur1, cur2, seen1, seen2, job, job_steps, job_all, job_ch, job_ep, job_old, job_new, job_p;
    uint32_t making, make_at;               /* the bank under construction */
    const pi_ir_t *make_from;
    bank_t bank[2];
} conv_t;
static conv_t *g_conv; /* two */
static float *g_x, *g_t, *g_f; /* 2 B2 each, core 3's */
static float g_s[2u * B1] ALIGNED, g_s_old[2u * B1] ALIGNED;
static uint32_t g_worker, g_late, g_busy;

size_t pi_ir_bytes(void) { return 2u * sizeof(conv_t) + 8u * B2 * sizeof(float) + ((PI_IR_MAX + 63u) & ~63u); }
void pi_ir_init(void *mem) {
    conv_t *two = (conv_t *)mem;
    g_x = (float *)(two + 2);
    g_t = g_x + 2u * B2;
    g_f = g_t + 2u * B2;
    g_cos = g_f + 2u * B2;
    g_sin = g_cos + B2;
    g_up = (uint8_t *)(g_sin + B2);
    fft_init();
    for (int i = 0; i < 2; i++) {
        conv_t *c = &two[i];
        c->latest = c->cur1 = c->cur2 = c->making = c->holds = c->cur = c->old = NOBODY;
        c->waits = 1u;
    }
    ST(g_conv, two); /* last: core 3 may be waiting for it */
}
uint32_t pi_ir_late(void) { return LD(g_late); }
int pi_ir_making(void) { return g_conv && (LD(g_conv[0].making) != NOBODY || LD(g_conv[1].making) != NOBODY); }
uint32_t pi_ir_busy(void) { return LD(g_busy); }

/* e^-x, x >= 0 */
static float decay_of(float x) {
    x *= 1.0f / 256.0f;
    float y = 1.0f - x * (1.0f - x * (0.5f - x * (1.0f / 6.0f - x * (1.0f / 24.0f))));
    if (x > 0.35f) return 0.0f;
    for (int i = 0; i < 8; i++) y *= y;
    return y;
}
static uint32_t samples_of(uint32_t want, const pi_ir_t *f, float *rate) {
    const float d = (float)((want >> 8) & 127u) * (1.0f / 127.0f);
    const float part = 0.08f + 0.92f * d * d; /* how much of its decay time is left */
    const uint32_t all = f->chunks * PI_IR_CHUNK;
    *rate = part < 0.9999f ? 6.907755f / f->decay * (1.0f / part - 1.0f) * (1.0f / 48000.0f) : 0.0f; /* per sample */
    const float n = *rate > 0.0f ? 9.5f / *rate : 1e9f; /* 82 dB less than it was */
    return n < (float)all ? (uint32_t)n : all;
}
/* Samples at..at+n of a channel, with the shorter decay, zeros after the end. */
static void fetch(const pi_ir_t *f, uint32_t want, unsigned ch, uint32_t at, float *to, uint32_t n) {
    float rate;
    const uint32_t len = samples_of(want, f, &rate);
    const float *scale = (const float *)(const void *)(f + 1);
    const int16_t *pcm = (const int16_t *)(const void *)(scale + f->channels * f->chunks);
    if (ch >= f->channels) ch = 0u;
    scale += ch * f->chunks;
    pcm += ch * f->chunks * PI_IR_CHUNK;
    const float step = decay_of(rate);
    const uint32_t soft = len < f->chunks * PI_IR_CHUNK ? 4096u : 0u; /* a cut end fades out */
    float g = decay_of(rate * (float)at);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t k = at + i;
        if (k >= len) { to[i] = 0.0f; continue; }
        if (!(k & 63u)) g = decay_of(rate * (float)k);
        float e = g;
        if (len - k < soft) e *= (float)(len - k) * (1.0f / 4096.0f);
        to[i] = (float)pcm[k] * scale[k / PI_IR_CHUNK] * e;
        g *= step;
    }
}
static uint32_t blocks(uint32_t len, uint32_t from, uint32_t b, uint32_t most) {
    const uint32_t n = len > from ? (len - from + b - 1u) / b : 0u;
    return n < most ? n : most;
}

/* core 3: a small piece of a new bank. 1 = did something */
static int make(conv_t *c) {
    /* One piece for every block of the engine. The big ones go through a lot of memory (see big_block), so they take
     * their time: 1.5 ms each, or 4 when the reverb plays already and they are not needed for long. */
    const uint64_t now = LD(c->at);
    const int big = c->making != NOBODY && c->make_at > 2u * (1u + c->bank[c->making].n1);
    if (now - c->made_at < (!big ? 1u : c->latest == c->making ? 192u : 72u)) return 0;
    if (c->making == NOBODY) {
        const uint32_t want = LD(c->want), file = want & 127u, latest = c->latest;
        const uint32_t no = file && file <= PI_IR_COUNT ? __atomic_load_n(&g_lib_no[file], __ATOMIC_SEQ_CST) : 0u;
        if (latest != NOBODY) {
            if (c->bank[latest].want == want && c->bank[latest].no == no) return 0;
            /* The other bank has to be free: everyone plays the latest. */
            const uint32_t h = LD(c->holds);
            if ((h != latest && h != NOBODY) || (c->cur1 != latest && c->cur1 != NOBODY) || (c->cur2 != latest && c->cur2 != NOBODY) || c->job) return 0;
        }
        const uint32_t b = latest == NOBODY ? 0u : latest ^ 1u;
        const pi_ir_t *f = 0;
        if (no) {
            f = __atomic_load_n(&g_lib[file], __ATOMIC_SEQ_CST);
            __atomic_store_n(&g_reading, f, __ATOMIC_SEQ_CST);
            if (__atomic_load_n(&g_lib[file], __ATOMIC_SEQ_CST) != f) { __atomic_store_n(&g_reading, (const pi_ir_t *)0, __ATOMIC_SEQ_CST); return 1; }
        }
        bank_t *k = &c->bank[b];
        float rate;
        k->want = want;
        k->no = no;
        k->frames = f ? samples_of(want, f, &rate) : 0u;
        k->channels = f ? f->channels : 1u;
        k->n1 = blocks(k->frames, HEAD, B1, P1);
        k->n2 = blocks(k->frames, FROM2, B2, P2);
        memset(k->head, 0, sizeof k->head);
        c->make_from = f;
        k->all2 = k->n2;
        k->n2 = 0u;
        c->make_at = 0u;
        c->making = b;
        return 1;
    }
    bank_t *k = &c->bank[c->making];
    const pi_ir_t *f = c->make_from;
    const uint32_t step = c->make_at++, ch = step & 1u, p = step >> 1;
    c->made_at = now;
    /* If nothing of the reverb is heard yet, it can start: the big blocks come long before they are needed. */
    if (p == 1u + k->n1 && !ch && LD(c->waits)) ST(c->latest, c->making);
    if (f && p == 0u) {
        fetch(f, k->want, ch, 0u, g_x, HEAD);
        for (unsigned i = 0; i < HEAD; i++) k->head[ch][HEAD - 1u - i] = g_x[i];
        return 1;
    }
    if (f && p - 1u < k->n1) {
        fetch(f, k->want, ch, HEAD + (p - 1u) * B1, g_x, B1);
        split(g_x, B1, g_f, B1);
        real_fft(g_f, g_t, B1);
        k->m1[ch][p - 1u] = bins_of(g_f, B1);
        to_half(g_f, k->s1[ch][p - 1u], 2u * B1);
        return 1;
    }
    if (f && p - 1u - k->n1 < k->all2) {
        const uint32_t j = p - 1u - k->n1;
        fetch(f, k->want, ch, FROM2 + j * B2, g_x, B2);
        split(g_x, B2, g_f, B2);
        real_fft(g_f, g_t, B2);
        k->m2[ch][j] = bins_of(g_f, B2);
        to_half(g_f, k->s2[ch][j], 2u * B2);
        if (ch) k->n2 = j + 1u;
        return 1;
    }
    __atomic_store_n(&g_reading, (const pi_ir_t *)0, __ATOMIC_SEQ_CST);
    ST(c->latest, c->making);
    c->making = NOBODY;
    return 1;
}
/* The last two blocks of input, up to the end of block k. */
static void window(const conv_t *c, unsigned ch, uint64_t k, unsigned b, uint64_t from) {
    const uint64_t at = k * b - b; /* block 0 is never asked for */
    const float *in = c->in[ch];
    for (unsigned i = 0; i < b; i++) {
        const uint64_t t = at + 2u * i;
        g_f[i]     = t >= from      ? in[t & (RING - 1u)] : 0.0f;
        g_f[b + i] = t + 1u >= from ? in[(t + 1u) & (RING - 1u)] : 0.0f;
    }
}
/* The second half of what comes back is the result. With an old response as well, from that one to the new. */
static void deliver(float *sum, float *sum_old, float *out, unsigned b) {
    const float g = 1.0f / (float)b;
    real_ifft(sum, g_t, b);
    if (sum_old) real_ifft(sum_old, g_t, b);
    for (unsigned i = 0; i < b; i++) {
        const unsigned j = b / 2u + i / 2u + (i & 1u) * b;
        const float w = ((float)i + 0.5f) * g;
        out[i] = g * (sum_old ? w * sum[j] + (1.0f - w) * sum_old[j] : sum[j]);
    }
}
static int small_block(conv_t *c) {
    const uint64_t at = LD(c->at);
    if (at < (c->next1 + 1u) * B1) return 0;
    if (at > (c->next1 + 4u) * B1) c->next1 = c->gap1 = at / B1 - 1u; /* hopelessly late: go on from here, what was skipped is silence */
    /* The mark before the start it stands for: then a block with the new mark never has the old start. */
    const uint32_t ep = LD(c->epoch), was = ep == c->seen1 ? c->cur1 : NOBODY, is = LD(c->latest); /* after a reset nothing old fades out */
    const uint64_t k = c->next1++, from = LD(c->from), first = from / B1 > c->gap1 ? from / B1 : c->gap1;
    const unsigned slot = (unsigned)(k % OUT1);
    c->cur1 = is;
    c->seen1 = ep;
    for (unsigned ch = 0; ch < 2u; ch++) {
        window(c, ch, k, B1, from);
        real_fft(g_f, g_t, B1);
        to_half(g_f, c->x1[ch][k % P1], 2u * B1);
        const int two = was != NOBODY && was != is;
        memset(g_s, 0, sizeof g_s);
        if (two) memset(g_s_old, 0, sizeof g_s_old);
        for (unsigned p = 0; p < P1 && k - p >= first && p <= k; p++) {
            const half *x = c->x1[ch][(k - p) % P1];
            if (is != NOBODY && p < c->bank[is].n1) add_product(g_s, x, c->bank[is].s1[ch][p], B1, c->bank[is].m1[ch][p]);
            if (two && p < c->bank[was].n1) add_product(g_s_old, x, c->bank[was].s1[ch][p], B1, c->bank[was].m1[ch][p]);
        }
        deliver(g_s, two ? g_s_old : 0, &c->o1[ch][slot * B1], B1);
    }
    c->of1[slot] = k + 1u;
    c->ep1[slot] = ep;
    ST(c->done1, k + 1u);
    return 1;
}
/* In pieces, spread over 75 of the 85 ms there are. All at once they would push the amps' captures out of the cache
 * the cores share, and those would be late; and a small block may be due any time. */
static int big_block(conv_t *c) {
    const uint64_t at = LD(c->at);
    if (!c->job) {
        if (at < (c->next2 + 1u) * B2) return 0;
        if (at > (c->next2 + 2u) * B2 + B2 / 2u) c->next2 = c->gap2 = at / B2 - 1u;
        c->job_k = c->next2++;
        c->job_at = at;
        c->job_ep = LD(c->epoch);
        c->job_from = LD(c->from);
        c->job_first = c->job_from / B2 > c->gap2 ? c->job_from / B2 : c->gap2;
        c->job_old = c->job_ep == c->seen2 ? c->cur2 : NOBODY;
        c->seen2 = c->job_ep;
        c->job_new = c->cur2 = LD(c->latest);
        if (c->job_old == c->job_new) c->job_old = NOBODY;
        uint32_t n = c->job_new == NOBODY ? 0u : c->bank[c->job_new].all2;
        if (c->job_old != NOBODY && c->bank[c->job_old].all2 > n) n = c->bank[c->job_old].all2;
        c->job_all = 2u * (n + 3u);
        c->job_steps = c->job_ch = 0u;
        c->job = 1u;
        return 1;
    }
    if ((uint64_t)c->job_steps * 3600u > (at - c->job_at) * c->job_all) return 0;
    c->job_steps++;
    const uint64_t k = c->job_k;
    const uint32_t is = c->job_new, was = c->job_old, ch = c->job_ch;
    const unsigned slot = (unsigned)(k % OUT2);
    if (c->job == 1u) {
        window(c, ch, k, B2, c->job_from);
        real_fft(g_f, g_t, B2);
        to_half(g_f, c->x2[ch][k % P2], 2u * B2);
        memset(c->sum[0], 0, sizeof c->sum[0]);
        if (was != NOBODY) memset(c->sum[1], 0, sizeof c->sum[1]);
        c->job_p = 0u;
        c->job = 2u;
        return 1;
    }
    if (c->job == 2u) {
        const uint32_t p = c->job_p++;
        const uint32_t n = is == NOBODY ? 0u : c->bank[is].n2, m = was == NOBODY ? 0u : c->bank[was].n2;
        if ((p >= n && p >= m) || p > k || k - p < c->job_first) { c->job = 3u; return 1; }
        const half *x = c->x2[ch][(k - p) % P2];
        if (p < n) add_product(c->sum[0], x, c->bank[is].s2[ch][p], B2, c->bank[is].m2[ch][p]);
        if (p < m) add_product(c->sum[1], x, c->bank[was].s2[ch][p], B2, c->bank[was].m2[ch][p]);
        return 1;
    }
    deliver(c->sum[0], was != NOBODY ? c->sum[1] : 0, &c->o2[ch][slot * B2], B2);
    if (ch == 0u) { c->job_ch = 1u; c->job = 1u; return 1; }
    c->of2[slot] = k + 1u;
    c->ep2[slot] = c->job_ep;
    ST(c->done2, k + 1u);
    c->job = 0u;
    return 1;
}
static int work_step(void) {
    if (small_block(&g_conv[0]) || small_block(&g_conv[1])) return 1;
    if (big_block(&g_conv[0]) || big_block(&g_conv[1])) return 1;
    /* One at a time: g_reading is one. */
    if (g_conv[1].making != NOBODY) return make(&g_conv[1]);
    if (make(&g_conv[0])) return 1;
    return make(&g_conv[1]);
}
/* One at a time, also in the moment when core 3 takes over. */
static int work(void) {
    static uint32_t busy;
    if (!LD(g_conv) || __atomic_exchange_n(&busy, 1u, __ATOMIC_ACQUIRE)) return 0;
    const int r = work_step();
    ST(busy, 0u);
    return r;
}
void pi_ir_worker(void) {
    pi_fpu_setup();
    ST(g_worker, 1u);
    for (uint32_t part = 0u;;) {
        const uint32_t t = board_cycles();
        if (work()) {
            part += board_cycles() - t; /* 600 a microsecond */
            ST(g_busy, g_busy + part / 600u);
            part %= 600u;
            continue;
        }
#if defined(__aarch64__)
        __asm__ volatile("wfe");
#else
        extern int usleep(unsigned);
        usleep(200);
#endif
    }
}

/* ---- the engine's core ---- */
void pi_ir_reset(int inst) {
    if (!g_conv) return;
    conv_t *c = &g_conv[inst & 1];
    ST(c->from, c->now);
    ST(c->epoch, c->epoch + 1u);
    c->waits = 1u;
    c->fade = c->pre_fade = 0u;
    ST(c->holds, NOBODY);
}
typedef float v4 __attribute__((vector_size(16), aligned(4)));
/* y[i] = sum of head[j] * x[i + j]: four samples at a time, six fours side by side */
static void head_fir(const float *restrict h, const float *restrict x, float *restrict y, unsigned n, float g, float g_step) {
    for (unsigned o = 0; o < n; o += 24u) {
        v4 a[6] = { { 0 } };
        for (unsigned j = 0; j < HEAD; j++) {
            const v4 k = { h[j], h[j], h[j], h[j] };
            const v4 *p = (const v4 *)(const void *)(x + o + j);
            a[0] += k * p[0]; a[1] += k * p[1]; a[2] += k * p[2]; a[3] += k * p[3]; a[4] += k * p[4]; a[5] += k * p[5];
        }
        for (unsigned i = 0; i < 24u && o + i < n; i++) y[o + i] += (g + g_step * (float)(o + i)) * a[i / 4u][i % 4u];
    }
}
static void tail(conv_t *c, float *ol, float *or_, unsigned n, unsigned b, uint32_t from, unsigned keep, float (*o)[1], const uint64_t *of, const uint32_t *ep, const uint64_t *done) {
    /* o: two channels of keep * b samples, one after the other */
    const float *left = (const float *)o, *right = left + keep * b;
    const uint64_t start = c->from + from; /* nothing can sound earlier */
    const uint64_t ready = LD(*done);
    for (unsigned i = 0; i < n;) {
        const uint64_t t = c->now + i;
        if (t < start) { i++; continue; }
        const uint64_t u = t - from, k = u / b;
        const unsigned at = (unsigned)(u % b), room = b - at, run = n - i < room ? n - i : room, slot = (unsigned)(k % keep);
        if (ready > k && of[slot] == k + 1u && ep[slot] == c->epoch) {
            for (unsigned j = 0; j < run; j++) { ol[i + j] += left[slot * b + at + j]; or_[i + j] += right[slot * b + at + j]; }
        } else if (at < n || t < start + n) ST(g_late, g_late + 1u);
        i += run;
    }
}
uint32_t pi_ir_process(int inst, const float *l, const float *r, float *ol, float *or_, unsigned n, int file, float decay, uint32_t predelay) {
    for (unsigned i = 0; i < n; i++) ol[i] = or_[i] = 0.0f;
    if (!g_conv) return 0u;
    conv_t *c = &g_conv[inst & 1];
    const uint32_t want = (uint32_t)(file & 127) | (uint32_t)(decay * 127.0f + 0.5f) << 8;
    if (c->want != want) ST(c->want, want);
    const uint32_t latest = LD(c->latest);
    if (c->waits) { /* silent until the right response is there */
        const uint32_t no = file >= 1 && file <= (int)PI_IR_COUNT ? __atomic_load_n(&g_lib_no[file], __ATOMIC_SEQ_CST) : 0u;
        if (latest != NOBODY && c->bank[latest].want == want && c->bank[latest].no == no) {
            c->waits = 0u;
            c->cur = latest;
            ST(c->holds, latest);
            c->pre_now = predelay;
        }
    } else if (latest != c->cur && !c->fade) {
        c->old = c->cur;
        c->cur = latest;
        c->fade = FADE;
    }
    if (predelay > 12000u) predelay = 12000u;
    if (predelay != c->pre_now && !c->pre_fade) { c->pre_old = c->pre_now; c->pre_now = predelay; c->pre_fade = FADE; }
    /* in, through the pre-delay */
    for (unsigned i = 0; i < n; i++) {
        const uint64_t t = c->now + i;
        c->pre[0][t & (RING - 1u)] = c->waits ? 0.0f : l[i];
        c->pre[1][t & (RING - 1u)] = c->waits ? 0.0f : r[i];
        const uint64_t f = t >= c->pre_now ? t - c->pre_now : 0u, g = t >= c->pre_old ? t - c->pre_old : 0u;
        const float w = c->pre_fade ? (float)(c->pre_fade - i) * (1.0f / (float)FADE) : 0.0f;
        for (unsigned ch = 0; ch < 2u; ch++) {
            const float a = f >= c->from ? c->pre[ch][f & (RING - 1u)] : 0.0f, b = g >= c->from ? c->pre[ch][g & (RING - 1u)] : 0.0f;
            c->in[ch][t & (RING - 1u)] = a + w * (b - a);
        }
    }
    if (c->pre_fade) c->pre_fade -= n;
    if (!c->waits) {
        float x[2][HEAD + 64u];
        for (unsigned ch = 0; ch < 2u; ch++) for (unsigned i = 0; i < HEAD + n - 1u; i++) {
            const uint64_t t = c->now + i;
            x[ch][i] = t >= c->from + HEAD - 1u ? c->in[ch][(t - HEAD + 1u) & (RING - 1u)] : 0.0f;
        }
        memset(&x[0][HEAD + n - 1u], 0, 16u);
        memset(&x[1][HEAD + n - 1u], 0, 16u);
        const float w = (float)c->fade * (1.0f / (float)FADE), s = c->fade ? 1.0f / (float)FADE : 0.0f;
        head_fir(c->bank[c->cur].head[0], x[0], ol, n, 1.0f - w, s);
        head_fir(c->bank[c->cur].head[1], x[1], or_, n, 1.0f - w, s);
        if (c->fade) {
            head_fir(c->bank[c->old].head[0], x[0], ol, n, w, -s);
            head_fir(c->bank[c->old].head[1], x[1], or_, n, w, -s);
            c->fade -= n;
        }
        ST(c->holds, c->fade ? c->old : c->cur);
        tail(c, ol, or_, n, B1, HEAD, OUT1, (float (*)[1])(void *)c->o1, c->of1, c->ep1, &c->done1);
        tail(c, ol, or_, n, B2, FROM2, OUT2, (float (*)[1])(void *)c->o2, c->of2, c->ep2, &c->done2);
    }
    c->now += n;
    ST(c->at, c->now);
#if defined(__aarch64__)
    __asm__ volatile("dsb ishst\n sev" ::: "memory");
#endif
    if (!LD(g_worker)) while (work()) {} /* no core for it: off the Pi */
    return (c->waits ? 0u : c->bank[c->cur].frames) + predelay;
}
