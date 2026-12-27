/* The Pi's engine and network link as a Linux program: the app can connect to it like to a Pi.
 * Usage: pi_host [port] [seconds] [folder]: with a folder, two files there are the SD card.
 * Plays a test guitar through the engine at real-time speed. */
#include <arpa/inet.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "pi_engine.h"
#include "pi_link.h"
#include "pi_store.h"
#include "pi_ir.h"
#include "pi_fx.h"
#include <sys/stat.h>

#ifndef PI_HOST_SLOW
#define PI_HOST_SLOW 250
#endif
static int port;
static void *net(void *a) {
    (void)a;
    int l = socket(AF_INET, SOCK_STREAM, 0), one = 1, c = -1;
    struct sockaddr_in ad = { .sin_family = AF_INET, .sin_port = htons((unsigned short)port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(l, (void *)&ad, sizeof ad) || listen(l, 1)) { perror("port"); exit(1); }
    fcntl(l, F_SETFL, O_NONBLOCK);
    static uint8_t b[4096];
    for (;;) {
        int n = accept(l, 0, 0);
        if (n >= 0) { if (c >= 0) close(c); c = n; fcntl(c, F_SETFL, O_NONBLOCK); setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one); pi_link_open(); puts("connected"); fflush(stdout); }
        if (c >= 0) {
            uint32_t room = pi_link_rx_room(); if (room > 1024) room = 1024;
            ssize_t k = room ? recv(c, b, room, 0) : -1;
            if (k > 0) pi_link_rx_put(b, (uint32_t)k);
            if (k == 0) { close(c); c = -1; pi_link_close(); puts("closed"); fflush(stdout); continue; }
            uint32_t t = pi_link_tx_take(b, 1400);
            if (t) { fcntl(c, F_SETFL, 0); if (send(c, b, t, MSG_NOSIGNAL) < 0) { close(c); c = -1; pi_link_close(); } else fcntl(c, F_SETFL, O_NONBLOCK); }
        }
        usleep(500);
    }
}
static int g_fd[2] = { -1, -1 };
static int rd(int f, uint32_t at, void *d, uint32_t n) { memset(d, 0, n); return pread(g_fd[f], d, n, at) >= 0; }
static int wr(int f, uint32_t at, const void *d, uint32_t n) { return pwrite(g_fd[f], d, n, at) == (ssize_t)n; }
static int sy(int f) { return fsync(g_fd[f]) == 0; }
static void *card(void *a) { (void)a; uint32_t n = 0; for (;;) { int r = pi_store_step(); if (pi_store_saves() != n) { n = pi_store_saves(); printf("card: state %u saved\n", n); fflush(stdout); } usleep(r > 0 ? 200 : 20000); } return 0; }

/* The reverbs' files, in the same folder. */
static const char *g_dir;
static FILE *g_new;
static const char *irn(int n) { static char p[500]; snprintf(p, sizeof p, n ? "%s/ir%d.rir" : "%s/ir.tmp", g_dir, n); return p; }
static uint32_t irsize(int n) { struct stat s; return stat(irn(n), &s) ? 0u : (uint32_t)s.st_size; }
static int irread(int n, uint32_t at, void *d, uint32_t k) { int f = open(irn(n), O_RDONLY); int ok = pread(f, d, k, at) == (ssize_t)k; close(f); return ok; }
static int irwrite(int n, uint32_t at, const void *d, uint32_t k) { (void)n; if (!at) g_new = fopen(irn(0), "w"); return fwrite(d, 1, k, g_new) == k; }
static int irfinish(int n) { char p[500]; fclose(g_new); strcpy(p, irn(0)); return rename(p, irn(n)) == 0; }
static int irremove(int n) { return unlink(irn(n)) == 0; }
static void *iralloc(uint32_t n) { return aligned_alloc(64, (n + 63u) & ~63u); }
static void *library(void *a) { (void)a; for (;;) usleep(pi_ir_step() ? 200 : 20000); return 0; }
static uint32_t seconds(void) { return (uint32_t)time(0); }
static void *effects(void *a) { (void)a; for (;;) { pi_fx_step(); usleep(5000); } return 0; }
static void *core3(void *a) { (void)a; pi_ir_worker(); return 0; }

/* PI_HOST_MIDI names a pipe that stands for a controller on the Pi's USB ports: "name <text>" plugs
 * it in ("name" unplugs), "b0 50 7f" sends a message. */
static void *controller(void *path) {
    static char name[2][64]; int k = 0;
    for (;;) {
        FILE *f = fopen(path, "r"); char l[100];
        while (f && fgets(l, sizeof l, f)) {
            unsigned a, b, c = 0; l[strcspn(l, "\n")] = 0;
            if (!strncmp(l, "name", 4)) { k ^= 1; snprintf(name[k], 64, "%s", l[4] ? l + 5 : ""); pi_controller_name(name[k]); }
            else if (sscanf(l, "%x %x %x", &a, &b, &c) >= 2) { uint8_t m[3] = { (uint8_t)a, (uint8_t)b, (uint8_t)c }; pi_controller_put(m, 3); }
            printf("controller: %s\n", l); fflush(stdout);
        }
        if (f) fclose(f);
    }
    return 0;
}

#define MS (48 / (int)PI_BLOCK) /* blocks per millisecond */
int main(int argc, char **argv) {
#ifdef __x86_64__
    __builtin_ia32_ldmxcsr(0x9FC0); /* tiny numbers count as zero, as on the Pi */
#endif
    port = argc > 1 ? atoi(argv[1]) : (int)PI_LINK_PORT;
    double secs = argc > 2 ? atof(argv[2]) : 1e9;
    void *pool = aligned_alloc(64, PI_POOL_BYTES);
    pi_set_serial(0x10000000u, 0x12345678u); pi_set_celsius(41);
    if (argc > 3) {
        static const pi_store_io_t io = { rd, wr, sy };
        for (int f = 0; f < 2; f++) { char p[500]; snprintf(p, sizeof p, "%s/store%d.bin", argv[3], f); g_fd[f] = open(p, O_RDWR | O_CREAT, 0600); }
        void *m = aligned_alloc(64, PI_STORE_BYTES); memset(m, 0, PI_STORE_BYTES); pi_store_attach(m);
        printf("card: open %d\n", pi_store_open(&io));
        pthread_t c; pthread_create(&c, 0, card, 0);
    }
    if (!pi_engine_init(pool, PI_POOL_BYTES)) { puts("engine did not start"); return 1; }
    g_dir = argc > 3 ? argv[3] : "";
    const pi_ir_io_t irio = { irsize, irread, irwrite, irfinish, irremove, iralloc, free, argc > 3 };
    pi_ir_open(&irio);
#ifdef PI_HOST_PHASER /* effects/phaser.c compiled in: an effect's file needs a Pi */
    { extern const rig_fx_t rig_fx; extern void pi_fx_native(int, const rig_fx_t *); pi_fx_native(1, &rig_fx); }
#endif
    static const pi_fx_io_t fxio = { .seconds = seconds };
    pi_fx_open(&fxio);
    { pthread_t c; pthread_create(&c, 0, effects, 0); }
    { pthread_t c; pthread_create(&c, 0, library, 0); }
    if (getenv("PI_HOST_CORE3")) { pthread_t c; pthread_create(&c, 0, core3, 0); }
    pthread_t t; pthread_create(&t, 0, net, 0);
    if (getenv("PI_HOST_MIDI")) { pthread_t c; pthread_create(&c, 0, controller, getenv("PI_HOST_MIDI")); }
    const long slow = getenv("PI_HOST_SLOWMO") ? atol(getenv("PI_HOST_SLOWMO")) : 1; /* for builds with checks in them */
    puts("ready"); fflush(stdout);
    int32_t in[PI_BLOCK], out[2 * PI_BLOCK]; float line[300] = { 0 }; int p = 0; unsigned r = 1; long f = 0;
    struct timespec a; clock_gettime(CLOCK_MONOTONIC, &a);
    pi_status_t last = { .slot = 999 };
    for (long b = 0; b < (long)(secs * 1000) * MS; b++) {
        const long ms = b / MS;
        for (int i = 0; i < (int)PI_BLOCK; i++, f++) {
            if (f % 48000 == 0) for (int k = 0; k < 300; k++) { r = r * 1664525u + 1013904223u; line[k] = 0.2f * (float)(int)r / 2147483648.f; }
            int q = (p + 1) % 300; in[i] = (int32_t)(line[p] * 8388607.f); line[p] = 0.499f * (line[p] + line[q]); p = q;
        }
        struct timespec u, v; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &u);
        pi_engine_process(in, out);
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &v);
        static double cost, peak; cost += (double)(v.tv_sec - u.tv_sec) * 1e6 + (double)(v.tv_nsec - u.tv_nsec) / 1e3;
        for (int i = 0; i < 2 * (int)PI_BLOCK; i++) if (fabs(out[i] / 8388608.0) > peak) peak = fabs(out[i] / 8388608.0);
        if (b % (2000 * MS) == 2000 * MS - 1) { printf("t=%ld DSP %.1f%% output peak %.3f\n", ms, cost / 20000.0, peak); fflush(stdout); cost = peak = 0; }
        for (;;) {
            struct timespec n; clock_gettime(CLOCK_MONOTONIC, &n);
            if ((n.tv_sec - a.tv_sec) * 1000 + (n.tv_nsec - a.tv_nsec) / 1000000 > ms * slow) break;
            struct timespec x, y; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &x);
            int did = pi_engine_idle();
            clock_gettime(CLOCK_THREAD_CPUTIME_ID, &y);
            long us = (y.tv_sec - x.tv_sec) * 1000000 + (y.tv_nsec - x.tv_nsec) / 1000;
            if (us > (long)PI_HOST_SLOW) { printf("t=%ld one idle slice took %ld us\n", ms, us); fflush(stdout); } /* audio waits for it */
            if (!did) usleep(100);
        }
        { extern uint32_t dsp_pi_plays(int); static uint32_t was[3]; uint32_t now[3] = { dsp_pi_plays(0), dsp_pi_plays(1), dsp_pi_plays(2) };
          if (memcmp(now, was, sizeof now)) { printf("t=%ld plays [%08x %08x %08x]\n", ms, now[0], now[1], now[2]); fflush(stdout); memcpy(was, now, sizeof was); } }
        pi_status_t s; pi_engine_status(&s);
        if (s.slot != last.slot || s.nam_ready != last.nam_ready || strcmp(s.name, last.name) || (s.control & 0x4FFu) != (last.control & 0x4FFu)) {
            printf("t=%ld slot %u \"%s\" nam %u control %05x\n", ms, s.slot, s.name, s.nam_ready, s.control); fflush(stdout); last = s;
        }
    }
    return 0;
}
