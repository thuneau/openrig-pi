/* Stand-in for the pedal chip's register header: main.c saves, restores and reports a few pins.
 * On the Pi they are plain memory nothing looks at. */
#ifndef PI_IMXRT_STANDIN_H
#define PI_IMXRT_STANDIN_H
#include <stdint.h>
extern uint32_t pi_no_register[16];
#define IOMUXC_SW_MUX_CTL_PAD_GPIO_SD_B1_10 pi_no_register[0]
#define IOMUXC_SW_PAD_CTL_PAD_GPIO_SD_B1_10 pi_no_register[1]
#define IOMUXC_SW_MUX_CTL_PAD_GPIO_SD_B1_11 pi_no_register[2]
#define IOMUXC_SW_PAD_CTL_PAD_GPIO_SD_B1_11 pi_no_register[3]
#define GPIO1_PSR  pi_no_register[4]
#define GPIO2_PSR  pi_no_register[4]
#define GPIO3_PSR  pi_no_register[4]
#define GPIO4_PSR  pi_no_register[4]
#define GPIO5_PSR  pi_no_register[4]
#define GPIO1_GDIR pi_no_register[5]
#define GPIO2_GDIR pi_no_register[5]
#define GPIO3_GDIR pi_no_register[5]
#define GPIO1_DR   pi_no_register[6]
#define GPIO2_DR   pi_no_register[6]
#define GPIO3_DR   pi_no_register[6]
#define USB1_ENDPTSTATUS pi_no_register[7]
#endif
