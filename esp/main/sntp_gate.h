#ifndef SNTP_GATE_H
#define SNTP_GATE_H

/* M2.3 SNTP sanity gate (user ruling 2026-12-10 ②): a SNTP-synced time may
 * only be forwarded to the STM32 as TIME_SET if it is plausible against the
 * firmware's own build timestamp (__DATE__/__TIME__), the only reference
 * clock an ESP32-S3 has that cannot lie:
 *  - time() after boot is garbage (no battery-backed RTC);
 *  - the STM32 clock cannot be the reference (it comes FROM the ESP);
 *  - the build timestamp is always <= the true wall clock, so any sync
 *    result MORE THAN ONE DAY BEFORE the build is impossible and rejected
 *    (the E1 anomaly: pool.ntp.org answering 2026-11-19 when the wall
 *    clock read 2026-12-10 — likely a captive AP answering NTP itself).
 * Future direction: anything beyond the STM32 RTC calendar ceiling
 * (2099-12-31, year register 00-99) is also rejected.
 *
 * Both sides are pure integer functions (host-testable, no ESP headers):
 * the ESP side supplies BUILD_EPOCH_UNIX via -DBUILD_EPOCH_UNIX=<epoch>
 * (exact, from the build script) or falls back to parsing __DATE__ /
 * __TIME__ in sntp_gate.c itself (per-unit frozen, pitfall 16: an
 * incremental build that skips recompilation only loosens the lower
 * bound — safe direction).
 */

#include <stdint.h>

/* C++-friendly bool via stdbool in tests; ESP builds are C. */
#include <stdbool.h>

/* Parse __DATE__ ("Mmm dd yyyy") + __TIME__ ("hh:mm:ss") to Unix seconds.
 * Returns < 0 on malformed input. Pure; used to derive the reference
 * epoch at compile time. */
int64_t sntp_gate_epoch_from(const char *date, const char *time_s);

/* Decide whether a SNTP result may be forwarded as TIME_SET.
 *  synced       Unix seconds from the SNTP result (time(NULL) at callback)
 *  build_epoch  Unix seconds of the firmware build timestamp
 *  rtc_max      Unix seconds of the STM32 RTC calendar ceiling
 * Returns true = forward, false = reject (log and drop). */
bool sntp_gate_allow(int64_t synced, int64_t build_epoch, int64_t rtc_max);

/* Resolve the reference build epoch: the injected BUILD_EPOCH_UNIX when
 * non-zero, else this unit's parsed __DATE__/__TIME__. A negative return
 * makes sntp_gate_allow fail-closed (reject everything), by design. */
int64_t sntp_gate_build_epoch(void);

/* Reference value for the STM32 RTC ceiling (2099-12-31 23:59:59 UTC). */
#define SNTP_GATE_RTC_MAX 4102444799LL

#endif /* SNTP_GATE_H */
