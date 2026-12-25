#include "pi_par.h"
static void (*g_job)(void *);
static void    *g_arg;
static uint32_t g_given __attribute__((aligned(64)));  /* jobs handed over */
static uint32_t g_done  __attribute__((aligned(64)));  /* jobs finished */
static uint32_t g_there __attribute__((aligned(64))), g_want = 1u;

void pi_par_worker(void) {
    pi_fpu_setup();
    pi_par_raise(&g_there, 1u);
    for (uint32_t n = 1u;; n++) {
        pi_par_until(&g_given, n);
        g_job(g_arg);
        pi_par_raise(&g_done, n);
    }
}
int  pi_par_on(void) { return __atomic_load_n(&g_there, __ATOMIC_ACQUIRE) && __atomic_load_n(&g_want, __ATOMIC_RELAXED); }
void pi_par_want(int on) { __atomic_store_n(&g_want, on ? 1u : 0u, __ATOMIC_RELAXED); }
int  pi_par_wanted(void) { return (int)__atomic_load_n(&g_want, __ATOMIC_RELAXED); }
void pi_par_start(void (*job)(void *), void *arg) {
    g_job = job;
    g_arg = arg;
    pi_par_raise(&g_given, g_given + 1u);
}
void pi_par_wait(void) { pi_par_until(&g_done, g_given); }
uint32_t pi_par_jobs(void) { return __atomic_load_n(&g_given, __ATOMIC_RELAXED); }
