#include "pi_engine.h"
#include "pi_platform.h"
#include <string.h>
#include "dsp.h"
#include "hdr_adc.h"
#include "looper.h"

#define PRESETS 4u
#define SMOOTH  (1.0f / 480.0f) /* 10 ms */

static const uint8_t k_block[8] = {
    FX_GATE, FX_COMP, FX_DRIVE, FX_NAM1, FX_CAB1, FX_MOD, FX_DELAY, FX_REVERB
};
static float    g_level_now;
static uint32_t g_level = 8u; /* of 16; 8 = quarter level, the safe start v0.1 to v0.4 used */
static uint32_t g_ticks;

/* Denormals to zero and default NaN, as the pedal sets its FPU. Per core: call on the DSP core. */
static void fpu_setup(void) {
#if defined(__aarch64__)
    uint64_t c;
    __asm__ volatile("mrs %0, fpcr" : "=r"(c));
    c |= (1u << 24) | (1u << 25);
    __asm__ volatile("msr fpcr, %0\n isb" :: "r"(c));
#endif
}

int pi_engine_init(void *pool, size_t bytes) {
    fpu_setup();
    memset(pool, 0, bytes);
    pi_platform_init(pool, bytes);
    dsp_init();    /* the pedal's own factory presets on the factory capture */
    looper_init(); /* takes the rest of the pool, so it comes last, as on the pedal */
    dsp_state_t *st = dsp_state();
    if (!dsp_slot_is_valid(0) || !st->nam1_ready) return 0;
    /* Preset 1 also plays the built-in 4x12 V30 cab the factory chain holds switched off. */
    dsp_set_fx_enable(FX_CAB1, 1u);
    dsp_save_params_to_slot(0);
    dsp_set_slot_name(0, "NAM + 4x12 V30");
    st->bypass = 1u; /* start dry */
    g_level_now = (float)g_level * (1.0f / 32.0f);
    return 1;
}

void pi_engine_process(const int32_t in[PI_BLOCK], int32_t out[2u * PI_BLOCK]) {
    float hot[PI_BLOCK], x[PI_BLOCK], l[PI_BLOCK], r[PI_BLOCK];
    for (unsigned i = 0; i < PI_BLOCK; i++) {
        x[i] = (float)in[i] * (1.0f / 8388608.0f);
        /* The pedal joins two converters, one HDR_ADC_GAIN hotter. Both views of one clean
         * input give exactly that input back. */
        hot[i] = x[i] * HDR_ADC_GAIN;
    }
    dsp_process_hw_block(hot, x, l, r);
    const float target = (float)g_level * (1.0f / 32.0f);
    for (unsigned i = 0; i < PI_BLOCK; i++) {
        float d = target - g_level_now;
        if (d > SMOOTH) d = SMOOTH; else if (d < -SMOOTH) d = -SMOOTH;
        g_level_now += d;
        float v[2] = { l[i] * g_level_now * 8388608.0f, r[i] * g_level_now * 8388608.0f };
        for (int c = 0; c < 2; c++) {
            if (!(v[c] > -8388608.0f)) v[c] = (v[c] == v[c]) ? -8388608.0f : 0.0f;
            if (v[c] > 8388607.0f) v[c] = 8388607.0f;
            out[2u * i + (unsigned)c] = (int32_t)v[c];
        }
    }
    if (++g_ticks >= 10u) { /* 100 Hz, as the pedal's main loop */
        g_ticks = 0u;
        (void)dsp_tempo_apply();
    }
}

int pi_engine_idle(void) { return dsp_background_step(); }

void pi_engine_command(unsigned op, unsigned v) {
    dsp_state_t *st = dsp_state();
    if (op == PI_CMD_PRESET && v >= 1u && v <= PRESETS) {
        (void)dsp_select_slot((int)v - 1);
        st->bypass = 0u; /* choosing a preset plays it */
    }
    else if (op == PI_CMD_LEVEL && v <= 16u) g_level = v;
    else if (op == PI_CMD_MIX && v <= 127u) dsp_set_fx_param(FX_REVERB, 2u, (uint8_t)v);
    else if (op == PI_CMD_BYPASS && v <= 1u) st->bypass = (uint8_t)v;
    else if (op >= PI_CMD_GATE && op <= PI_CMD_REVERB && v <= 1u) dsp_set_fx_enable(k_block[op - PI_CMD_GATE], (uint8_t)v);
}

void pi_engine_status(pi_status_t *o) {
    const dsp_state_t *st = dsp_state();
    uint32_t c = 0u;
    for (unsigned i = 0; i < 8u; i++) if (st->fx[k_block[i]].enabled) c |= 1u << i;
    c |= (uint32_t)(st->active_slot & 3u) << 8;
    if (st->bypass) c |= 1u << 10;
    c |= g_level << 12;
    c |= (uint32_t)(st->fx[FX_REVERB].p[2] & 127u) << 17;
    o->control = c;
    o->nam_ready = st->nam1_ready;
    const char *n = dsp_slot_name(st->active_slot);
    unsigned i = 0;
    while (n && n[i] && i + 1u < PI_NAME_BYTES) { o->name[i] = n[i]; i++; }
    while (i < PI_NAME_BYTES) o->name[i++] = 0;
}
