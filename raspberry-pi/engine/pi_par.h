/* A second core for the engine. The engine's core hands over one job per block and takes the result
 * back within the same block, so nothing is delayed. Which jobs: dsp.c, "shared captures". */
#ifndef PI_PAR_H
#define PI_PAR_H
#include <stdint.h>
void     pi_par_worker(void);      /* the second core, for good */
int      pi_par_on(void);          /* a worker is there and wanted */
void     pi_par_want(int on);      /* any core */
int      pi_par_wanted(void);
void     pi_par_start(void (*job)(void *), void *arg); /* engine core only, one at a time */
void     pi_par_wait(void);
uint32_t pi_par_jobs(void);        /* how many so far */
void     pi_fpu_setup(void);       /* once per core that calculates */

/* A count one core raises and the other waits for. */
static inline void pi_par_raise(uint32_t *n, uint32_t v) {
    __atomic_store_n(n, v, __ATOMIC_RELEASE);
#if defined(__aarch64__)
    __asm__ volatile("dsb ishst\n sev" ::: "memory");
#endif
}
static inline void pi_par_until(const uint32_t *n, uint32_t v) {
    while ((int32_t)(__atomic_load_n(n, __ATOMIC_ACQUIRE) - v) < 0) {
#if defined(__aarch64__)
        __asm__ volatile("wfe");
#endif
    }
}
#endif
