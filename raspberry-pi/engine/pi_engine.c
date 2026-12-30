#include "pi_engine.h"
#include "pi_platform.h"
#include "pi_nam_full.h"
#include "pi_link.h"
#include "pi_par.h"
#include "pi_store.h"
#include "pi_riff.h"
#include "pi_ir.h"
#include "pi_fx.h"
#include "qspi_ro.h"
#include "param_sysex.h"
#include "preset_store.h"
#include <string.h>
#include "dsp.h"
#include "hdr_adc.h"
#include "looper.h"
#include "out_route.h"

_Static_assert(PI_BLOCK == DSP_BLOCK_SIZE, "pi_engine.h and engine.mk agree");

#define SMOOTH  (1.0f / 480.0f) /* 10 ms */

static const uint8_t k_block[8] = {
    FX_GATE, FX_COMP, FX_DRIVE, FX_NAM1, FX_CAB1, FX_MOD, FX_DELAY, FX_REVERB
};
static float    g_level_now;
static uint32_t g_out_cut;     /* half dB below full scale */
static float    g_out_gain;    /* the same as a factor */
static uint32_t g_ticks;

/* Denormals to zero and default NaN, as the pedal sets its FPU. Per core: call on the DSP core. */
void pi_fpu_setup(void) {
#if defined(__aarch64__)
    uint64_t c;
    __asm__ volatile("mrs %0, fpcr" : "=r"(c));
    c |= (1u << 24) | (1u << 25);
    __asm__ volatile("msr fpcr, %0\n isb" :: "r"(c));
#endif
}

uint32_t pi_out_cut(void) { return g_out_cut; }
void pi_out_set(uint32_t cut) {
    if (cut > 120u) cut = PI_OUT_OFF;
    float g = 1.0f;
    for (uint32_t i = 0; i < cut; i++) g *= 0.944060876f; /* -0.5 dB */
    g_out_gain = cut == PI_OUT_OFF ? 0.0f : g;
    g_out_cut = cut;
}
/* Up to v0.18 the level was 0 to 16 32nds. That number is still kept next to the new one, for going back
 * to such a version, and it is what the signed network command sends. */
static uint32_t old_level(void) {
    const float v = g_out_gain * 32.0f + 0.5f;
    return v < 16.0f ? (uint32_t)v : 16u;
}
static void set_old_level(uint32_t v) {
    uint32_t cut = 0u;
    for (float g = 32.0f; g > (float)v * 1.029f && cut < 120u; cut++) g *= 0.944060876f;
    pi_out_set(v ? cut : PI_OUT_OFF);
}

/* The same capture in both sizes on presets 1 and 2, everything else equal. The capture holds its
 * own cab, so the cab block is off. Preset 3 plays the Full size through the ambient effects. */
static void test_capture_presets(void) {
    static float full[PI_LITE_WEIGHTS];
    static const char *const names[3] = { "Capture A2-Full", "Capture A2-Lite", "Capture + Ambient" };
    uint32_t crc;
    if (pi_full_store_weights(pi_capture_lite() + PI_LITE_WEIGHTS, &crc)) return;
    pi_full_handle(full, crc);
    dsp_clear_slot(1);
    for (int s = 0; s < 3; s++) {
        const float *w = (s == 1) ? pi_capture_lite() : full;
        (void)dsp_load_raw_weights_unit(s, 0, w, PI_LITE_WEIGHTS, names[s]);
        dsp_set_slot_name(s, names[s]);
        preset_store_slot(s)->base.fx[FX_CAB1].enabled = 0u;
        preset_store_slot(s)->base.volume = 0.5f;
        preset_store_slot(s)->base.route_mode = OR_NEW;
        preset_store_slot(s)->base.gain = 0.5f;
        preset_store_slot(s)->base.fx[FX_NAM1].p[0] = 64u;
    }
    (void)dsp_select_slot(0);
    for (int k = 0; k < 100000 && dsp_background_step(); k++) {}
}

/* The Pi's own settings, in the store's sector for them. Kept once they have settled for 3 seconds. */
#define OWN_MAGIC 0x31495052u /* "RPI1" */
typedef struct { uint32_t magic; uint8_t level, slot, out /* the level now, + 1; 0: only the old one */, spare; uint32_t crc; } own_t;
static own_t own_now(void) {
    own_t o = { OWN_MAGIC, (uint8_t)old_level(), dsp_state()->active_slot, (uint8_t)(g_out_cut + 1u), 0u, 0u };
    o.crc = qspi_crc32((const uint8_t *)&o, (uint32_t)offsetof(own_t, crc));
    return o;
}
static void own_restore(void) {
    own_t o;
    memcpy(&o, pi_store_sector(PI_OWN_SECTOR), sizeof o);
    if (o.magic != OWN_MAGIC || o.crc != qspi_crc32((const uint8_t *)&o, (uint32_t)offsetof(own_t, crc))) return;
    /* v0.18 and before set `out` to 0, so what they saved last counts. */
    if (o.out) pi_out_set(o.out - 1u);
    else if (o.level <= 16u) set_old_level(o.level);
    if (o.slot != dsp_state()->active_slot && dsp_slot_is_valid(o.slot)) (void)dsp_select_slot(o.slot);
}
static void own_tick(void) { /* 100 Hz */
    static own_t last;
    static uint32_t settled;
    own_t o = own_now();
    if (memcmp(&o, &last, sizeof o)) { last = o; settled = 0u; }
    else if (settled < 300u && ++settled == 300u && pi_store_on()) (void)pi_store_put(PI_OWN_SECTOR, &o, sizeof o);
}

int pi_engine_init(void *pool, size_t bytes) {
    pi_fpu_setup();
    pi_out_set(24u); /* -12 dB: a quiet start until someone turns it up */
    memset(pool, 0, bytes);
    size_t full = (pi_full_bytes() + 63u) & ~(size_t)63u;
    pi_full_init(pool);
    pi_riff_init((float *)((uint8_t *)pool + full));
    full += (PI_RIFF_BYTES + 63u) & ~63u;
    pi_ir_init((uint8_t *)pool + full);
    full += (pi_ir_bytes() + 63u) & ~(size_t)63u;
    pi_platform_init((uint8_t *)pool + full, bytes - full);
    dsp_init();    /* the pedal's own factory presets on the factory capture */
    looper_init(); /* takes the rest of the pool, so it comes last, as on the pedal */
    dsp_state_t *st = dsp_state();
    if (!dsp_slot_is_valid(0) || !st->nam1_ready) return 0;
    /* Preset 1 also plays the built-in 4x12 V30 cab the factory chain holds switched off. */
    dsp_set_fx_enable(FX_CAB1, 1u);
    dsp_save_params_to_slot(0);
    dsp_set_slot_name(0, "NAM + 4x12 V30");
    if (pi_capture_lite()) test_capture_presets();
    st->bypass = 1u; /* start dry */
    int saved = pi_main_init();
    if (pi_store_on()) own_restore();
    if (saved) { /* come up playing the last preset, as the pedal does */
        for (int k = 0; k < 100000 && dsp_background_step(); k++) {}
        if (!dsp_slot_is_valid(st->active_slot)) return 0;
        st->bypass = 0u;
    }
    pi_store_settle();
    g_level_now = g_out_gain;
    return 1;
}

/* 100 Hz, as the pedal's main loop: between two blocks, where it doesn't hold the sound up. */
static uint32_t g_tick_due;
static void tick(void) {
    g_ticks = g_tick_due = 0u;
    pi_main_tick();
    own_tick();
    pi_store_settle();
}

void pi_engine_process(const int32_t in[PI_BLOCK], int32_t out[2u * PI_BLOCK]) {
    float hot[PI_BLOCK], x[PI_BLOCK], l[PI_BLOCK], r[PI_BLOCK];
    const uint32_t c0 = board_cycles();
    pi_fx_block();
    for (unsigned i = 0; i < PI_BLOCK; i++) {
        x[i] = (float)in[i] * (1.0f / 8388608.0f);
    }
    pi_riff_block(x, PI_BLOCK);
    for (unsigned i = 0; i < PI_BLOCK; i++) {
        /* The pedal joins two converters, one HDR_ADC_GAIN hotter. Both views of one clean
         * input give exactly that input back. */
        hot[i] = x[i] * HDR_ADC_GAIN;
    }
    dsp_process_hw_block(hot, x, l, r);
    const float target = g_out_gain;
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
    if (++g_ticks >= 480u / PI_BLOCK) g_tick_due = 1u;
    if (g_ticks >= 960u / PI_BLOCK) tick(); /* there was no time between the blocks */
    dsp_pi_block_took(board_cycles() - c0);
}

int pi_engine_calm(void) {
    static uint32_t calm, slot;
    if (slot != dsp_state()->active_slot || pi_ir_making()) calm = 0u;
    else if (calm < 1000000u / PI_BLOCK_US) calm++;
    slot = dsp_state()->active_slot;
    return calm >= 1000000u / PI_BLOCK_US;
}

int pi_engine_idle(void) {
    /* A preset change in progress goes first, as on the pedal. */
    if (g_tick_due) { tick(); return 1; }
    if (dsp_background_step()) return 1;
    int r = pi_main_poll();
    pi_store_settle(); /* a message is handled whole: what it saved belongs together */
    return r;
}

void pi_engine_command(unsigned op, unsigned v) {
    dsp_state_t *st = dsp_state();
    if (op == PI_CMD_PRESET && v >= 1u && v <= DSP_NUM_SLOTS) {
        if (!dsp_slot_is_valid((int)v - 1)) return;
        pi_main_select((int)v - 1);
        if (st->bypass) pi_main_param(PARAM_BYPASS, 0u); /* choosing a preset plays it */
    }
    else if (op == PI_CMD_STEP) pi_main_step(v != 0u);
    else if (op == PI_CMD_DUAL) {
        static float w[PI_LITE_WEIGHTS];
        memcpy(w, preset_store_cap(preset_store_slot(0)->base.nam1_cap_idx)->weights, sizeof w);
        (void)dsp_load_raw_weights_unit(0, 1, w, PI_LITE_WEIGHTS, "twice");
        (void)dsp_select_slot(0);
        st->bypass = 0u;
        dsp_set_fx_enable(FX_NAM1, 1u);
        dsp_set_fx_enable(FX_NAM2, 1u);
        split_cfg_t sp = st->split;
        uint8_t lanes[FX_NUM_BLOCKS];
        memcpy(lanes, st->block_lane, sizeof lanes);
        sp.enabled = 1u; /* side by side */
        dsp_set_split_cfg(&sp, lanes);
    }
    else if (op == PI_CMD_LEVEL && v <= 16u) set_old_level(v);
    else if (op == PI_CMD_OUT) {
        if (v) pi_out_set(g_out_cut == PI_OUT_OFF ? 120u : g_out_cut > 2u ? g_out_cut - 2u : 0u);
        else pi_out_set(g_out_cut + 2u);
    }
    else if (op == PI_CMD_MIX && v <= 127u) { dsp_set_fx_param(FX_REVERB, 2u, (uint8_t)v); pi_main_blocks_changed(); }
    else if (op == PI_CMD_BYPASS && v <= 1u) pi_main_param(PARAM_BYPASS, v ? 127u : 0u);
    else if (op >= PI_CMD_GATE && op <= PI_CMD_REVERB && v <= 1u) {
        dsp_set_fx_enable(k_block[op - PI_CMD_GATE], (uint8_t)v);
        pi_main_blocks_changed();
    }
}

void pi_engine_status(pi_status_t *o) {
    const dsp_state_t *st = dsp_state();
    uint32_t c = 0u;
    for (unsigned i = 0; i < 8u; i++) if (st->fx[k_block[i]].enabled) c |= 1u << i;
    c |= (uint32_t)(st->active_slot & 3u) << 8;
    if (st->bypass) c |= 1u << 10;
    c |= old_level() << 12;
    c |= (uint32_t)(st->fx[FX_REVERB].p[2] & 127u) << 17;
    o->control = c;
    o->out_cut = g_out_cut;
    o->nam_ready = 0u;
    if (st->nam1_ready) {
        const preset_v2_t *ps = preset_store_slot(st->active_slot);
        const capture_pool_slot_t *cap = ps ? preset_store_cap(ps->base.nam1_cap_idx) : 0;
        o->nam_ready = (cap && pi_full_handle_crc(cap->weights, 0)) ? 2u : 1u;
    }
    o->slot = st->active_slot;
    const char *n = dsp_slot_name(st->active_slot);
    unsigned i = 0;
    while (n && n[i] && i + 1u < PI_NAME_BYTES) { o->name[i] = n[i]; i++; }
    while (i < PI_NAME_BYTES) o->name[i++] = 0;
}
