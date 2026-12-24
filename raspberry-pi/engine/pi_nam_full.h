/* A2-Full captures. The firmware's capture pool holds A2-Lite's 1871 weights per entry. A Full capture
 * is kept in a pool of its own and stands in the firmware's pool as a short handle naming it by CRC,
 * so presets, copies, saving and comparing work as for any capture. */
#ifndef PI_NAM_FULL_H
#define PI_NAM_FULL_H
#include <stddef.h>
#include <stdint.h>
#define PI_LITE_WEIGHTS 1871
#define PI_FULL_WEIGHTS 12146
size_t pi_full_bytes(void);
void   pi_full_init(void *mem);                               /* pi_full_bytes() of memory */
void   pi_full_piece(uint32_t off, const uint8_t *d, uint32_t n); /* in order from 0 */
int    pi_full_store(uint32_t crc);                           /* 0 stored, 1 damaged, 2 no room */
int    pi_full_have(uint32_t crc);
int    pi_full_store_weights(const float *w, uint32_t *crc);
void   pi_full_handle(float w[PI_LITE_WEIGHTS], uint32_t crc);
int    pi_full_handle_crc(const float *w, uint32_t *crc);     /* 1 = w is a handle */
const float *pi_capture_lite(void);                           /* the build's test capture, or 0 */
#endif
