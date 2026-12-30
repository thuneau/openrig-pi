/* The pedal's control program on the Pi. main.c holds everything the OpenRig app and MIDI
 * controllers talk to: this file includes it whole and gives it a network cable for USB, a clock
 * for its main loop, and "no" for hardware that isn't there. */
#include "pi_link.h"
#include "pi_nam_full.h"
#include "pi_store.h"
#include "pi_riff.h"
#include "pi_ir.h"
#include "pi_fx.h"
#include "pi_engine.h"
#include <string.h>
/* Reads the pedal's boot flash at its fixed address. Must stay unused: see pi_main_init. */
/* Its linker names, which a Linux test program has too. Only that unused code reads them. */
#define __data_start pi_no_data_start
#define __data_end   pi_no_data_end
#define __data_lma   pi_no_data_lma
#define __bss_start  pi_no_bss_start
#define __bss_end    pi_no_bss_end
#include "main.c"

uint32_t pi_no_register[16];

/* ---- rings ---- */
#define RX_SIZE 65536u
#define TX_SIZE 262144u
static uint8_t  g_rx[RX_SIZE], g_tx[TX_SIZE];
static uint32_t g_rx_w, g_rx_r, g_tx_w, g_tx_r;
static uint32_t g_open, g_sessions, g_seen_session;
#define LD(x)    __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define ST(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELEASE)

/* The reader drops what is left of the old session itself, so nobody moves another's index. */
static uint32_t g_tx_session, g_tx_mark;
void pi_link_open(void)  { ST(g_sessions, LD(g_sessions) + 1u); ST(g_open, 1u); }
void pi_link_close(void) { ST(g_open, 0u); }
uint32_t pi_link_rx_room(void) { return RX_SIZE - (LD(g_rx_w) - LD(g_rx_r)); }
void pi_link_rx_put(const uint8_t *d, uint32_t n) {
    uint32_t w = g_rx_w;
    for (uint32_t i = 0; i < n; i++) g_rx[(w + i) % RX_SIZE] = d[i];
    ST(g_rx_w, w + n);
}
uint32_t pi_link_tx_take(uint8_t *d, uint32_t max) {
    if (LD(g_tx_session) != LD(g_sessions)) return 0u; /* the engine hasn't started this session yet */
    uint32_t r = g_tx_r, mark = g_tx_mark;
    if ((int32_t)(mark - r) > 0) r = mark;
    uint32_t n = LD(g_tx_w) - r;
    if (n > max) n = max;
    for (uint32_t i = 0; i < n; i++) d[i] = g_tx[(r + i) % TX_SIZE];
    ST(g_tx_r, r + n);
    return n;
}

uint32_t pi_link_tx_used(void) { return g_tx_w - LD(g_tx_r); }

/* ---- usb_dev.h, for main.c ---- */
static usb_stats_t g_stats;
const usb_stats_t *usb_dev_stats(void) { return &g_stats; }
void usb_midi_send_sysex(const uint8_t *d, int len) {
    if (!g_stats.configured || len <= 0) return;
    uint32_t w = g_tx_w;
    if (TX_SIZE - (w - LD(g_tx_r)) < (uint32_t)len) return; /* whole messages only */
    for (int i = 0; i < len; i++) g_tx[(w + (uint32_t)i) % TX_SIZE] = d[i];
    ST(g_tx_w, w + (uint32_t)len);
}
int usb_midi_send(uint8_t cin, uint8_t b0, uint8_t b1, uint8_t b2) {
    const uint8_t m[3] = { b0, b1, b2 };
    usb_midi_send_sysex(m, (cin == 0x0Cu || cin == 0x0Du) ? 2 : (cin == 0x05u || cin == 0x0Fu) ? 1 : 3);
    return 1;
}
int  usb_midi_tx_idle(void) { return LD(g_tx_r) == g_tx_w || (int32_t)(g_tx_mark - LD(g_tx_r)) >= 0; }
void usb_midi_flush_tx(uint32_t ms) { (void)ms; }
void usb_midi_tx_service(void) {}
int  usb_midi_wait_room(int len, uint32_t ms) { (void)ms; return TX_SIZE - (g_tx_w - LD(g_tx_r)) >= (uint32_t)len; }
void usb_dev_stop(void) {}
void usb_dev_restart(void) {}
void usb_dev_set_audio_mode(uint8_t m) { (void)m; }
uint8_t usb_dev_audio_mode(void) { return USB_AUDIO_UAC2; }
int  usb_dev_uac2_available(void) { return 0; }
int  usb_role_is_host(void) { return 0; }

/* ---- the board ---- */
static uint32_t g_serial[2] = { 0u, 1u }, g_celsius = TEMPMON_UNAVAILABLE;
void pi_set_serial(uint32_t hi, uint32_t lo) { g_serial[0] = hi; g_serial[1] = lo; }
void pi_set_celsius(uint32_t c) { ST(g_celsius, c < 127u ? c : 126u); }
void chip_uid_hex(char out[CHIP_UID_HEX_LEN + 1u]) { chip_uid_hex_from(g_serial[0], g_serial[1], out); }
uint8_t tempmon_temp_c(void) { return (uint8_t)LD(g_celsius); }
void tempmon_tick(uint32_t t) { (void)t; }
const board_info_t *board_info(void) {
    static const board_info_t b = { BOARD_ID_RASPBERRY_PI, 1u, "OpenRig Pi", "OPENRIG-PI" };
    return &b;
}

/* Hardware the Pi doesn't have. Its commands are refused below; these keep main.c linking. */
uint32_t __cold_start, __cold_end, __cold_lma, __ext_itcm_start, __ext_itcm_end, __ext_itcm_lma;
uint32_t __data_start, __data_end, __data_lma;
void board_led_set_dc(int l, int r, int g, int b) { (void)l; (void)r; (void)g; (void)b; }
void board_led_pwm_tick(void) {}
void board_led_set_order(int l, uint8_t o) { (void)l; (void)o; }
uint8_t board_led_get_order(int l) { (void)l; return 0u; }
void board_reboot_to_sdp(void) {}
void pedal_ui_flash_led(int l, uint8_t t) { (void)l; (void)t; }
void pedal_ui_flash_all(uint8_t t) { (void)t; }
int  pedal_ui_alt_held(void) { return 0; }
void pedal_ui_mark_alt_learned(void) {}
void board_read_controls(board_controls_t *c) { memset(c, 0, sizeof *c); }
int  codec_board_confirmed(void) { return 0; }
uint8_t codec_board_variant(void) { return 0u; }
int  codec_i2c_read(uint8_t r, uint8_t *v) { (void)r; (void)v; return 0; }
int  codec_i2c_write(uint8_t r, uint8_t v) { (void)r; (void)v; return 0; }
void codec_pause_for_flash(void) {}
void codec_resume_after_flash(void) {}
void codec_restore_i2c_pins(void) {}
void codec_reset_adc_peaks(void) {}
void codec_set_hp_boost_steps(uint8_t s) { (void)s; }
void codec_set_test_tone(uint8_t m) { (void)m; }
const codec_stats_t *codec_stats(void) { static const codec_stats_t none; return &none; }
uint32_t codec_tx_buffered(void) { return 2u * DSP_BLOCK_SIZE; } /* dsp.c: a block that starts on time */
uint32_t codec_rx_available(void) { return 0u; }
void codec_read_48(float l[DSP_BLOCK_SIZE], float r[DSP_BLOCK_SIZE]) { (void)l; (void)r; }
void codec_write_48(const float l[DSP_BLOCK_SIZE], const float r[DSP_BLOCK_SIZE]) { (void)l; (void)r; }
int  cold_exec_ping(uint32_t *t) { (void)t; return 0; }
int  hw_report_words(uint32_t w[HW_REPORT_WORDS]) { (void)w; return 0; }
const usb_host_info_t *usb_host_info(void) { static const usb_host_info_t none; return &none; }
int  usb_host_midi_send(uint8_t c, uint8_t a, uint8_t b, uint8_t d) { (void)c; (void)a; (void)b; (void)d; return 0; }
uint32_t usb_host_midi_generation(void) { return 0u; }
const qspi_ro_info_t *qspi_ro_get_info(void) {
    static qspi_ro_info_t i;
    i.ready = i.openrig_installed = (uint8_t)pi_store_on();
    return &i;
}
int  qspi_ro_init(qspi_ro_info_t *i) { (void)i; return pi_store_on(); }
uint8_t qspi_ro_get_mode(void) { return 0u; }
int  qspi_ro_set_mode(uint8_t m) { (void)m; return 0; }
void qspi_ro_get_sr(uint8_t o[3]) { memset(o, 0, 3); }
const uint8_t *qspi_get_fcb_512(void) { static const uint8_t none[512]; return none; }
void qspi_ro_pack_diag(uint8_t o[32], uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t e, uint32_t f, uint32_t g, uint32_t h) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; memset(o, 0, 32);
}
void qspi_ro_pause_us(uint32_t us) { (void)us; }
int  qspi_ro_quick_probe(uint32_t *a, uint32_t *b, uint32_t *c, void (*k)(void)) { (void)a; (void)b; (void)c; (void)k; return 0; }
int  qspi_ro_read_alt(uint32_t o, uint8_t *d, uint32_t n, uint8_t a) { (void)o; (void)d; (void)n; (void)a; return 0; }
void qspi_ro_reclaim_pins(void) {}
int  qspi_ro_sha256_all(uint8_t o[32], void (*k)(void)) { (void)o; (void)k; return 0; }
int  qspi_ro_sha256_all_stable(uint8_t o[32], void (*k)(void), uint32_t *a, uint32_t *b, uint32_t *c) {
    (void)o; (void)k; (void)a; (void)b; (void)c; return 0;
}
int  qspi_sha256_range(uint32_t s, uint32_t n, uint8_t o[32], void (*k)(void)) { (void)s; (void)n; (void)o; (void)k; return 0; }
uint32_t sdram_march(uint32_t o, uint32_t n) { (void)o; (void)n; return 0xFFFFFFFFu; }

/* Commands about the pedal's chips, lights, boot flash and restarts. Some reach for fixed hardware
 * addresses, which on a Pi is ordinary memory or nothing at all: none may ever run. */
static int pedal_only(uint8_t c) {
    return (c >= 0x02u && c <= 0x0Au) || c == 0x0Eu || c == 0x2Eu || c == 0x2Fu ||
           (c >= 0x40u && c <= 0x4Au) || c == 0x51u || c == 0x7Fu;
}

/* ---- a controller on the Pi's USB ports ---- */
static uint8_t  g_ctl[256][3];
static uint32_t g_ctl_w, g_ctl_r;
static const char *g_ctl_name = "";
static uint32_t g_ctl_named;     /* times the name changed... */
static uint32_t g_ctl_told = ~0u; /* ...and what the app knows */
static uint32_t g_ctl_learn;     /* the app is learning: 100 Hz ticks left in which nothing runs */

void pi_controller_put(const uint8_t *m, uint32_t n) {
    uint32_t w = g_ctl_w;
    if (n < 2u || n > 3u || m[0] < 0x80u || m[0] >= 0xF0u || w - LD(g_ctl_r) >= 256u) return;
    g_ctl[w % 256u][0] = m[0];
    g_ctl[w % 256u][1] = m[1] & 0x7Fu;
    g_ctl[w % 256u][2] = n > 2u ? m[2] & 0x7Fu : 0u;
    ST(g_ctl_w, w + 1u);
}
void pi_controller_name(const char *name) {
    __atomic_store_n(&g_ctl_name, name, __ATOMIC_RELEASE);
    ST(g_ctl_named, LD(g_ctl_named) + 1u);
}
/* 5D 04 <status, bit 7 left out> <data 1> <data 2>: what the controller sent.
 * 5D 05 <name>: which controllers there are, "" for none. */
static int controller_step(void) {
    const int app = g_stats.configured && g_proto.role == PROTO_ROLE_EDITOR;
    if (app && g_ctl_told != LD(g_ctl_named)) {
        g_ctl_told = LD(g_ctl_named);
        const char *name = __atomic_load_n(&g_ctl_name, __ATOMIC_ACQUIRE);
        uint8_t m[72] = { 0xF0, 0x7D, 0x4E, 0x32, 0x5D, 5 };
        int n = 6;
        while (*name && n < 70) m[n++] = (uint8_t)*name++ & 0x7Fu;
        m[n++] = 0xF7;
        usb_midi_send_sysex(m, n);
    }
    uint32_t r = g_ctl_r;
    if (r == LD(g_ctl_w)) return 0;
    const uint8_t b0 = g_ctl[r % 256u][0], b1 = g_ctl[r % 256u][1], b2 = g_ctl[r % 256u][2];
    ST(g_ctl_r, r + 1u);
    if (app) {
        const uint8_t m[10] = { 0xF0, 0x7D, 0x4E, 0x32, 0x5D, 4, (uint8_t)(b0 & 0x7Fu), b1, b2, 0xF7 };
        usb_midi_send_sysex(m, 10);
    }
    if (!(app && g_ctl_learn)) on_controller_midi((uint8_t)(b0 >> 4), b0, b1, b2);
    return 1;
}

/* ---- messages in ---- */
/* Commands only a Pi knows, under 0x5D (free in proto_gate, so a pedal answers "unknown"):
 *   5D 00                                   what this Pi can do -> 5D 00 <version> <blocks> <per-type> <flags>
 *   5D 01 <offset 3x7 bits> <7-bit groups>  a piece of A2-Full weights
 *   5D 02 <crc32 5x7 bits>                  the pieces make this capture -> 5D 02 <0 stored, 1 bad, 2 no room>
 *   5D 03 <crc32 5x7 bits>                  is it here already? -> 5D 03 <0 yes, 1 no>
 *   5D 06 <1 or 0>                          the app is learning a control: what it plays must not run
 *   5D 09 <preset 2x7 bits, 7F 7F = playing> the NAM pedal's capture? -> 5D 09 <preset 2x7> <there> <name>
 *   5D 0A <preset 2x7 bits>                 take that capture out -> as 09
 *   5D 0B [half dB below full, 7F = off]    output level -> 5D 0B <level>, sent by itself when it changes
 *   5D 0C <offset 4x7> <7-bit groups>      a piece of a reverb's file (pi_ir.h)
 *   5D 0D <number> <bytes 4x7> <crc 5x7>    the pieces make this file -> 5D 0D <number> <0 stored, 1 no room,
 *                                           2 stored, but there is no card to keep it, 3 damaged, 4 busy>
 *   5D 0E                                   which files are there? -> one 5D 0E <number> <tenths of a second 2x7>
 *                                           <channels> <name> each, then 5D 0E 0. Also sent when that changes.
 *   5D 0F <number>                          remove that file -> 5D 0D as above, 0 = removed
 *   5D 10                                   which effects are loaded? -> for each 5D 10 <number> <state> <knobs>
 *                                           <name 01 author 01 about>, one 5D 11 <number> <knob> <lo, hi, normal:
 *                                           5x7 bits each> <even> <name 01 unit 01 choices> per knob, then 5D 10 0.
 *                                           Also sent when that changes. Installing: remote.h
 *   5D 07 ...                               the riff recorder (pi_riff.c)
 * An A2-Full capture is stored first, then loaded like any other: the app sends its handle
 * (pi_nam_full.h) through the ordinary upload. */
#define PI_CMD 0x5Du
static uint8_t g_msg[320];
static uint32_t g_msg_len, g_msg_over;

static void pi_reply(uint8_t sub, const uint8_t *p, int n) { /* n up to 32 */
    uint8_t m[40] = { 0xF0, 0x7D, 0x4E, 0x32, PI_CMD, sub };
    memcpy(m + 6, p, (size_t)n);
    m[6 + n] = 0xF7;
    usb_midi_send_sysex(m, 7 + n);
}
static uint32_t g_out_told = ~0u; /* the output level the app knows */
static void out_report(void) {
    const uint8_t v = (uint8_t)pi_out_cut();
    g_out_told = v;
    pi_reply(11u, &v, 1);
}
/* 5D 09 <preset, 2x7 bits> <1 present, 0 not> <name> */
static void ped_report(int slot) {
    uint8_t r[32] = { (uint8_t)(slot & 0x7F), (uint8_t)(slot >> 7) }, flags = 0u;
    char name[24];
    int n = 3;
    if (dsp_get_slot_asset_info(slot, DSP_ASSET_PED, &flags, 0, 0, name)) {
        r[2] = 1u;
        for (int i = 0; i < 23 && name[i]; i++) r[n++] = (uint8_t)name[i] & 0x7Fu;
    }
    pi_reply(9u, r, n);
}
static int g_ir_list;                    /* the next file to tell the app about, 0 = none */
static uint32_t g_ir_told = ~0u;         /* the library the app knows */
static void ir_reply(int file, int result) {
    const uint8_t r[2] = { (uint8_t)file, (uint8_t)result };
    pi_reply(13u, r, 2);
}
static int ir_step(void) { /* 1 = did something */
    const int app = g_stats.configured && g_proto.role == PROTO_ROLE_EDITOR;
    int file;
    const int r = pi_ir_result(&file);
    if (r >= 0) { if (app) ir_reply(file, r); return 1; }
    if (!app) return 0;
    if (g_ir_told != pi_ir_serial() && !g_ir_list) { g_ir_told = pi_ir_serial(); g_ir_list = 1; }
    if (!g_ir_list || pi_link_tx_used() > 2048u) return 0;
    uint8_t m[48] = { 0xF0, 0x7D, 0x4E, 0x32, PI_CMD, 14u, 0u };
    int n = 7;
    char name[32];
    float seconds;
    uint32_t channels;
    while (g_ir_list <= (int)PI_IR_COUNT && !pi_ir_info(g_ir_list, name, &seconds, &channels)) g_ir_list++;
    if (g_ir_list <= (int)PI_IR_COUNT) {
        const uint32_t t = (uint32_t)(seconds * 10.0f + 0.5f);
        m[6] = (uint8_t)g_ir_list++;
        m[n++] = (uint8_t)(t & 127u); m[n++] = (uint8_t)(t >> 7); m[n++] = (uint8_t)channels;
        for (int i = 0; i < 31 && name[i]; i++) m[n++] = (uint8_t)name[i] & 0x7Fu;
    } else g_ir_list = 0;
    m[n++] = 0xF7;
    usb_midi_send_sysex(m, n);
    return 1;
}
static int g_fx_list, g_fx_knob;         /* the next effect to tell the app about, 0 = none, and its next knob */
static uint32_t g_fx_told = ~0u;
static int put_text(uint8_t *m, int n, const char *s, int most) {
    for (int i = 0; s && i < most && s[i]; i++) m[n++] = (uint8_t)s[i] >= 32u && (uint8_t)s[i] < 127u ? (uint8_t)s[i] : (uint8_t)'?';
    return n;
}
static int put_float(uint8_t *m, int n, float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    for (int i = 0; i < 5; i++) m[n++] = (uint8_t)(u >> (7 * i)) & 0x7Fu;
    return n;
}
static int fx_step(void) { /* 1 = did something */
    if (!g_stats.configured || g_proto.role != PROTO_ROLE_EDITOR) return 0;
    if (g_fx_told != pi_fx_serial()) { g_fx_told = pi_fx_serial(); g_fx_list = 1; g_fx_knob = 0; }
    static uint32_t show_at; static int show_slot;
    if (!g_fx_list && pi_link_tx_used() < 1024u && board_cycles() - show_at > 600000u * 25u) { /* 25 ms: a block's meters and notes */
        static const uint8_t blk[FX_ASSIGNABLE_SLOTS] = { FX_SLOT_BLOCKS };
        show_at = board_cycles();
        for (int k = 0; k < FX_ASSIGNABLE_SLOTS; k++) {
            rig_fx_show_t s;
            show_slot = (show_slot + 1) % FX_ASSIGNABLE_SLOTS;
            if (!pi_fx_show(show_slot, &s)) continue;
            uint8_t w[32] = { 0xF0, 0x7D, 0x4E, 0x32, PI_CMD, 18u, blk[show_slot] };
            int c = 7;
            for (int i = 0; i < 4; i++) for (int j = 0; j < 2; j++) { /* 0 to 120 = -60 to 0 dB; the mark: 127 = none */
                const float d = j ? s.mark[i] : s.bar[i];
                w[c++] = j && d >= 0.0f ? 127u : d > -60.0f ? d < 0.0f ? (uint8_t)((d + 60.0f) * 2.0f) : 120u : 0u;
            }
            for (int i = 0; i < 8; i++) w[c++] = s.note[i] & 0x7Fu;
            w[c++] = 0xF7;
            usb_midi_send_sysex(w, c);
            return 1;
        }
    }
    if (!g_fx_list || pi_link_tx_used() > 2048u) return 0;
    uint8_t m[256] = { 0xF0, 0x7D, 0x4E, 0x32, PI_CMD, 16u, 0u };
    int n = 7;
    const rig_fx_t *f = 0;
    while (g_fx_list <= PI_FX_COUNT && !(f = pi_fx_get(g_fx_list))) { g_fx_list++; g_fx_knob = 0; }
    if (!f) g_fx_list = 0;
    else if (!g_fx_knob) {
        m[6] = (uint8_t)g_fx_list;
        m[n++] = (uint8_t)pi_fx_state(g_fx_list);
        m[n++] = (uint8_t)f->knobs;
        n = put_text(m, n, f->name, 23); m[n++] = 1u;
        n = put_text(m, n, f->author, 31); m[n++] = 1u;
        n = put_text(m, n, f->about, 119); m[n++] = 1u;
        n = put_text(m, n, pi_fx_shows(g_fx_list), 40);
        g_fx_knob = 1;
    } else {
        const rig_fx_knob_t *q = &f->knob[g_fx_knob - 1];
        m[5] = 17u;
        m[6] = (uint8_t)g_fx_list;
        m[n++] = (uint8_t)(g_fx_knob - 1);
        n = put_float(m, n, q->lo); n = put_float(m, n, q->hi); n = put_float(m, n, q->normal);
        m[n++] = q->even ? 1u : 0u;
        n = put_text(m, n, q->name, 15); m[n++] = 1u;
        n = put_text(m, n, q->unit, 7); m[n++] = 1u;
        n = put_text(m, n, q->choices, 79);
        g_fx_knob++;
    }
    if (f && g_fx_knob > (int)f->knobs) { g_fx_list++; g_fx_knob = 0; }
    m[n++] = 0xF7;
    usb_midi_send_sysex(m, n);
    return 1;
}
static void pi_command(const uint8_t *p, int n) {
    if (n < 1) return;
    if (p[0] == 0u) {
        const uint8_t r[4] = { 1u, FX_NUM_BLOCKS, FX_TIME_INSTANCES, 0x7Fu /* plays A2-Full, records riffs, has the NAM pedal, the output level, modulation of its own, reverbs from files and loaded effects */ };
        pi_reply(0u, r, 4);
    } else if (g_proto.role != PROTO_ROLE_EDITOR) {
        proto_send_error(PI_CMD, PROTO_ERR_ROLE);
    } else if (p[0] == 6u && n >= 2) {
        g_ctl_learn = p[1] ? 3000u : 0u;
    } else if ((p[0] == 9u || p[0] == 10u) && n >= 3) {
        int slot = p[1] == 0x7Fu && p[2] == 0x7Fu ? dsp_state()->active_slot : (int)p[1] | ((int)p[2] << 7);
        if (slot >= DSP_NUM_SLOTS) return;
        if (p[0] == 10u) dsp_clear_ped(slot);
        ped_report(slot);
    } else if (p[0] == 11u) {
        if (n >= 2) pi_out_set(p[1]);
        out_report();
    } else if (p[0] == 7u) {
        pi_riff_command(p + 1, n - 1);
    } else if (p[0] == 13u && n >= 11) {
        const uint32_t bytes = (uint32_t)p[2] | ((uint32_t)p[3] << 7) | ((uint32_t)p[4] << 14) | ((uint32_t)p[5] << 21);
        if (!pi_ir_store(p[1], bytes, unpack_u32_5(p + 6))) ir_reply(p[1], 3);
    } else if (p[0] == 14u) {
        g_ir_list = 1;
    } else if (p[0] == 16u) {
        g_fx_list = 1;
        g_fx_knob = 0;
    } else if (p[0] == 15u && n >= 2) {
        if (!pi_ir_drop(p[1])) ir_reply(p[1], 4);
    } else if ((p[0] == 1u && n >= 5) || (p[0] == 12u && n >= 6)) {
        const int first = p[0] == 12u ? 5 : 4; /* four bytes of offset, or three */
        uint32_t off = (uint32_t)p[1] | ((uint32_t)p[2] << 7) | ((uint32_t)p[3] << 14) | (first == 5 ? (uint32_t)p[4] << 21 : 0u);
        uint8_t raw[280];
        uint32_t k = 0;
        for (int i = first; i < n;) {
            uint8_t msbs = p[i++];
            for (int b = 0; b < 7 && i < n; b++) raw[k++] = (uint8_t)(p[i++] | (((msbs >> b) & 1u) << 7));
        }
        if (first == 5) pi_ir_piece(off, raw, k); else pi_full_piece(off, raw, k);
    } else if ((p[0] == 2u || p[0] == 3u) && n >= 6) {
        uint32_t crc = unpack_u32_5(p + 1);
        uint8_t r = (uint8_t)(p[0] == 2u ? pi_full_store(crc) : !pi_full_have(crc));
        pi_reply(p[0], &r, 1);
    }
}

static void message(void) {
    if (g_msg[0] != 0xF0u) { /* Note, CC, Program Change: the MIDI map decides */
        midi_map_msg_t m;
        if (midi_map_decode((uint8_t)(g_msg[0] >> 4), g_msg[0], g_msg_len > 1 ? g_msg[1] : 0u,
                            g_msg_len > 2 ? g_msg[2] : 0u, &m)) dispatch_midi_map(&m);
        return;
    }
    if (g_msg_len >= 6u && g_msg[1] == 0x7Du && g_msg[2] == 0x4Eu && g_msg[3] == 0x32u) {
        if (g_msg[4] == PI_CMD) { pi_command(g_msg + 5, (int)g_msg_len - 6); return; }
        uint8_t cmd = g_msg[4];
        if (cmd == PROTO_CMD_SLOT_EXT && g_msg_len >= 9u) cmd = g_msg[7]; /* the one inside */
        if (pedal_only(cmd)) { proto_send_error(cmd, PROTO_ERR_UNKNOWN); return; }
    }
    for (uint32_t i = 0; i < g_msg_len; i++) sysex_push(g_msg[i]);
}

static uint32_t short_len(uint8_t status) {
    uint8_t h = status & 0xF0u;
    if (h == 0xC0u || h == 0xD0u) return 2u;
    if (h != 0xF0u) return 3u;
    return status == 0xF2u ? 3u : (status == 0xF1u || status == 0xF3u) ? 2u : 1u;
}

int pi_main_poll(void) {
    uint32_t s = LD(g_sessions), open = LD(g_open);
    if (s != g_seen_session) { /* a new connection: as if the cable was plugged in again */
        g_seen_session = s;
        g_msg_len = g_msg_over = 0u;
        g_in_sysex = 0;
        g_stats.configured = 0u;
        proto_session_watch(&g_proto, 0u, ++g_stats.bus_resets);
        g_tx_mark = g_tx_w;
        g_ctl_told = g_out_told = ~0u;
        g_ctl_learn = 0u;
        g_ir_told = ~0u;
        g_ir_list = 0;
        g_fx_told = ~0u;
        g_fx_list = 0;
        pi_riff_session();
        ST(g_tx_session, s);
    }
    if (g_stats.configured && !open) pi_riff_session();
    g_stats.configured = open;
    if (controller_step() || ir_step() || fx_step()) return 1;
    uint32_t r = g_rx_r, w = LD(g_rx_w), start = r;
    while (r != w) {
        uint8_t b = g_rx[r++ % RX_SIZE];
        if (b >= 0xF8u) continue; /* clock and active sensing */
        if (b & 0x80u && b != 0xF7u) { g_msg_len = 0u; g_msg_over = 0u; }
        else if (g_msg_len == 0u) continue; /* data before any status byte */
        if (g_msg_len < sizeof g_msg) g_msg[g_msg_len++] = b; else g_msg_over = 1u;
        int done = g_msg[0] == 0xF0u ? b == 0xF7u : g_msg_len >= short_len(g_msg[0]);
        if (!done) continue;
        ST(g_rx_r, r);
        if (!g_msg_over && open) message();
        g_msg_len = 0u;
        return 1;
    }
    ST(g_rx_r, r);
    if (r == start && g_stats.configured && g_proto.role == PROTO_ROLE_EDITOR) return pi_riff_step();
    return r != start;
}

/* ---- the pedal's 100 Hz work that means something here ---- */
/* 1 = the saved presets are in place, 0 = nothing saved yet: the caller's factory presets stay. */
int pi_main_init(void) {
    int restored = 0;
    if (pi_store_on()) {
        preset_store_set_install_finalize(1); /* the preset store may write from here on */
        if (preset_store_flash_valid()) {
            persist_restore_presets(0); /* through qspi_ro_read, never the pedal's fixed addresses */
            restored = 1;
        }
        pt_set_boot_from_flash(1);
        g_booted_from_flash = 1u; /* what the app takes for "keeps what it is told" */
    }
    dsp_set_draft_bits(g_draft_bits);
    autosave_init_bits(g_booted_from_flash, g_boot_autosave_en, g_boot_autosave_bits);
    return restored;
}

void pi_main_tick(void) {
    uint32_t t = ++g_ui_tick;
    dsp_state_t *st = dsp_state();
    if (g_ctl_learn) g_ctl_learn--;
    if (g_stats.configured && g_proto.role == PROTO_ROLE_EDITOR && g_out_told != pi_out_cut()) out_report();
    pi_riff_tick(g_stats.configured && g_proto.role == PROTO_ROLE_EDITOR);
    midi_press_tick(t);
    tempo_tick();
    spectrum_check_timeout(t);
    if (g_spec_block != SPEC_OFF) spectrum_tick(t);
    proto_session_watch(&g_proto, g_stats.configured, g_stats.bus_resets);
    /* Undo and Reset put a capture back without the state message (0x35) that would start it. */
    static uint32_t dirty_ticks;
    if (!g_silent_active_dirty) dirty_ticks = 0u;
    else if (++dirty_ticks >= 25u) {
        g_silent_active_dirty = 0u;
        (void)dsp_reload_live_nam_unit(0); /* plans both NAM blocks */
    }
    if (g_booted_from_flash && !pi_store_on()) { /* the card failed: say so rather than lose presets quietly */
        g_booted_from_flash = 0u;
        autosave_init_bits(0, 0, g_boot_autosave_bits);
    }
    if (autosave_tick(st->in_peak, st->out_peak, !g_booted_from_flash)) autosave_write();
    if (!g_stats.configured) return;
    if (g_proto.role == PROTO_ROLE_EDITOR) {
        if (usb_midi_tx_idle() && autosave_host_present()) {
            if (tuner_state()->active) {
                if ((t & 3u) == 0u) send_tuner_sysex();
                else if ((t & 3u) == 2u) send_meters_sysex();
            } else if ((t & 3u) == 0u) {
                send_meters_sysex();
            }
        }
    } else {
        proto_tick(t);
    }
}

void pi_main_select(int slot) { select_slot_and_notify(slot); }
void pi_main_step(int forward) { if (forward) select_next_valid_slot(); else select_prev_valid_slot(); }
void pi_main_param(uint8_t param, uint8_t value) {
    apply_param(param, value);
    send_param_report(param, value);
    controller_edit();
}
void pi_main_blocks_changed(void) { controller_edit(); send_fx_state_reply(); }
