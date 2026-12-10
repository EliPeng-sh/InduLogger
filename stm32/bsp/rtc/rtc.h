#ifndef BSP_RTC_RTC_H
#define BSP_RTC_RTC_H

/* STM32 F411 RTC: LSI clock source + VBAT backup domain (M2.3 D3).
 * Clock accuracy is LSI-grade (~32 kHz RC, +-2%); SNTP TIME_SET recalibration
 * every 1 h (workorder D5) keeps drift bounded — do NOT add crystal logic here.
 *
 * Lifecycle rules (workorder X2/X3 review focus):
 *  - rtc_init() must be idempotent-safe across warm resets: it never resets the
 *    backup domain when it is already valid (VBAT would be defeated).
 *  - A "valid" domain = INITS flag set AND our magic in RTC_BKP_DR0 written by
 *    the first successful init after a backup-domain reset.
 *  - rtc_set_unix() rejects anything below RTC_EPOCH_MIN (2000-01-01): the RTC
 *    year register (00-99) cannot represent 1999 or earlier.
 */

#include <stdbool.h>
#include <stdint.h>

#include "bsp/rtc/rtc_time_conv.h"

/* Returns false only when RTC hardware bring-up itself failed (unexpected
 * backup-domain clock source, HAL init error); app keeps running, TIME_SET
 * degrades to the in-RAM copy. */
bool rtc_init(void);

/* Backup domain survived (VBAT ok) and calendar was initialized by us. */
bool rtc_backup_valid(void);

/* Write the calendar from a Unix timestamp. Refuses RTC_EPOCH_MIN-boundary
 * violations; returns the real HAL result (never fakes success). */
bool rtc_set_unix(uint32_t unix_sec);

/* Current Unix seconds; 0 when the calendar was never set (see backup_valid). */
uint32_t rtc_get_unix(void);

#endif /* BSP_RTC_RTC_H */
