#ifndef BSP_RTC_RTC_TIME_CONV_H
#define BSP_RTC_RTC_TIME_CONV_H

/* Host-testable calendar<->unix conversion for the F411 RTC calendar registers.
 * HAL-free by design (AGENTS M2.3 workorder §2.1.1): the RTC year register is
 * BCD 00-99 mapped to 2000-2099, so the supported domain is
 * 935964800 (2000-01-01 00:00:00) .. 4102444799 (2099-12-31 23:59:59).
 * Behavior for out-of-domain inputs is NOT defined here — callers
 * (bsp/rtc/rtc.c) must reject them before converting. */

#include <stdint.h>

typedef struct {
    uint8_t yy; /* 0..99, represents 2000+yy */
    uint8_t mo; /* 1..12 */
    uint8_t md; /* 1..31 */
    uint8_t hh; /* 0..23 */
    uint8_t mi; /* 0..59 */
    uint8_t ss; /* 0..59 */
} rtc_cal_t;

#define RTC_EPOCH_MIN 946684800u  /* 2000-01-01 00:00:00 UTC */
#define RTC_EPOCH_MAX 4102444799u /* 2099-12-31 23:59:59 UTC */

void rtc_unix_to_cal(uint32_t unix_sec, rtc_cal_t *out);

uint32_t rtc_cal_to_unix(const rtc_cal_t *c);

#endif /* BSP_RTC_RTC_TIME_CONV_H */
