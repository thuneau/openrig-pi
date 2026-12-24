/* A2-Full captures. The firmware's capture pool holds A2-Lite's 1871 weights per entry, so a Full
 * capture is stored there as a short handle and its weights stay outside the pool. */
#ifndef PI_NAM_FULL_H
#define PI_NAM_FULL_H
#define PI_LITE_WEIGHTS 1871
#define PI_FULL_WEIGHTS 12146
const float *pi_capture_lite(void);              /* the build's test capture, or 0 */
void pi_full_handle(float w[PI_LITE_WEIGHTS]);   /* what to load for its Full size */
int  pi_is_full_handle(const float *w);
#endif
