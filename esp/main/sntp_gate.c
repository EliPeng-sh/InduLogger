/* SNTP sanity gate implementation — see sntp_gate.h for the ruling context.
 * Pure C99, no ESP headers: compiled both into the ESP app and the host
 * test suite. */

#include "sntp_gate.h"

#include <stdio.h>
#include <string.h>

/* Build-epoch: prefer -DBUILD_EPOCH_UNIX=<n> injected by the build system
 * (exact to the second); fall back to parsing this file's own
 * __DATE__/__TIME__ (per-unit frozen, pitfall 16: safe direction). */
#ifndef BUILD_EPOCH_UNIX
#define BUILD_EPOCH_UNIX 0 /* sentinel: derive from __DATE__/__TIME__ */
#endif

static const char *const k_months[12] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
};

/* Days from 1970-01-01 to the given civil date (Hinnant's days_from_civil,
 * proleptic Gregorian). y may be < 1970; returns negative accordingly. */
static int64_t days_from_civil(int y, unsigned m, unsigned d)
{
    y -= (m <= 2u) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);            /* [0,399] */
    const unsigned doy = (153u * (m + (m > 2u ? -3u : 9u)) + 2u) / 5u + d - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097LL + (int64_t)doe - 719468LL;
}

int64_t sntp_gate_epoch_from(const char *date, const char *time_s)
{
    if (date == NULL || time_s == NULL) {
        return -1;
    }
    /* __DATE__ format: "Mmm dd yyyy" (day may be space-padded). */
    char mon[4] = {0};
    int day = 0, year = 0;
    if (sscanf(date, "%3s %d %d", mon, &day, &year) != 3) {
        return -1;
    }
    int mi = -1;
    for (int i = 0; i < 12; i++) {
        if (strncmp(mon, k_months[i], 3) == 0) {
            mi = i;
            break;
        }
    }
    if (mi < 0 || day < 1 || day > 31 || year < 1970) {
        return -1;
    }
    /* __TIME__ format: "hh:mm:ss". */
    int hh = 0, mm = 0, ss = 0;
    if (sscanf(time_s, "%d:%d:%d", &hh, &mm, &ss) != 3 ||
        hh < 0 || hh > 23 || mm < 0 || mm > 59 || ss < 0 || ss > 59) {
        return -1;
    }
    const int64_t days = days_from_civil(year, (unsigned)mi + 1u,
                                         (unsigned)day);
    return days * 86400LL + hh * 3600LL + mm * 60LL + ss;
}

bool sntp_gate_allow(int64_t synced, int64_t build_epoch, int64_t rtc_max)
{
    if (build_epoch <= 0) {
        /* Reference unavailable: do not forward anything (fail-closed).
         * Unreachable with BUILD_EPOCH_UNIX != 0; guards misuse. */
        return false;
    }
    if (synced < build_epoch - 86400LL) {
        return false; /* more than one day BEFORE the firmware existed */
    }
    if (synced > rtc_max) {
        return false; /* beyond the STM32 RTC calendar ceiling (2099) */
    }
    return true;
}

/* Build-epoch accessor used by mqtt_mgr: resolves the injected value or
 * parses this unit's __DATE__/__TIME__ once. */
int64_t sntp_gate_build_epoch(void)
{
#if BUILD_EPOCH_UNIX != 0
    return (int64_t)BUILD_EPOCH_UNIX;
#else
    return sntp_gate_epoch_from(__DATE__, __TIME__);
#endif
}
