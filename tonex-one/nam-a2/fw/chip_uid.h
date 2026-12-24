#ifndef CHIP_UID_H
#define CHIP_UID_H
/* The i.MX RT106x's 64-bit unique ID (OCOTP CFG1:CFG0 fuse shadows), so two pedals of the same
 * model are told apart: in the USB serial (usb_dev.c, the OS keeps one device entry per unit) and
 * in the PING reply (main.c, the app keeps one window per unit). Both boards have the same chip. */
#include <stdint.h>

#define CHIP_UID_HEX_LEN 16u

/* `hi`:`lo` as 16 upper-case hex digits plus a NUL. Pure, for the host tests. */
static inline void chip_uid_hex_from(uint32_t hi, uint32_t lo, char out[CHIP_UID_HEX_LEN + 1u]) {
    static const char k_hex[] = "0123456789ABCDEF";
    for (unsigned i = 0u; i < 8u; i++) {
        out[i] = k_hex[(hi >> (28u - 4u * i)) & 0xFu];
        out[8u + i] = k_hex[(lo >> (28u - 4u * i)) & 0xFu];
    }
    out[CHIP_UID_HEX_LEN] = '\0';
}

#ifdef OPENRIG_PI /* the Pi's own serial number */
void chip_uid_hex(char out[CHIP_UID_HEX_LEN + 1u]);
#elif !defined(CHIP_UID_HOST_TEST)
/* OCOTP shadow registers (the OCOTP clock is on: board init opens every CCM gate). */
#define OCOTP_CFG0 (*(const volatile uint32_t *)0x401F4410u)
#define OCOTP_CFG1 (*(const volatile uint32_t *)0x401F4420u)

static inline void chip_uid_hex(char out[CHIP_UID_HEX_LEN + 1u]) {
    chip_uid_hex_from(OCOTP_CFG1, OCOTP_CFG0, out);
}
#endif

#endif
