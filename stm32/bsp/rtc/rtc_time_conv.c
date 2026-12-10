/* Calendar<->unix conversion, Howard Hinnant civil_from_days algorithm.
 * Pure integer arithmetic, no HAL — host-tested by host/tests/test_rtc_conv.c.
 * Leap handling is arithmetic, never a lookup table (see Hinnant's chono++
 * essay; months 3..14, March=1, so Feb 29 needs no special case). */
#include "bsp/rtc/rtc_time_conv.h"

/* days since 1970-01-01 -> y/m/d (civil_from_days, Hinnant 2013) */
static void civil_from_days(int64_t z, int64_t *y_out, unsigned *m_out,
                            unsigned *d_out)
{
    z += 719468; /* shift epoch to 0000-03-01 */
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);                 /* [0, 146096] */
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; /* [0, 399] */
    int64_t y = yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);      /* [0, 365] */
    unsigned mp = (5 * doy + 2) / 153;                           /* [0, 11] */
    unsigned d = doy - (153 * mp + 2) / 5 + 1;                   /* [1, 31] */
    unsigned m = (mp < 10u) ? (mp + 3u) : (mp - 9u);             /* [1, 12] */
    *y_out = y + ((m <= 2u) ? 1 : 0);
    *m_out = m;
    *d_out = d;
}

/* y/m/d -> days since 1970-01-01 (days_from_civil, Hinnant 2013) */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d)
{
    y -= (m <= 2u) ? 1 : 0;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);                    /* [0, 399] */
    unsigned doy = (153u * ((m > 2u) ? (m - 3u) : (m + 9u)) + 2u) / 5u + d - 1u;
    unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

void rtc_unix_to_cal(uint32_t unix_sec, rtc_cal_t *out)
{
    int64_t days = (int64_t)unix_sec / 86400;
    unsigned rem = (unsigned)(unix_sec % 86400u);
    int64_t y;
    unsigned m, d;
    civil_from_days(days, &y, &m, &d);
    out->yy = (uint8_t)(y - 2000); /* caller guarantees 2000..2099 domain */
    out->mo = (uint8_t)m;
    out->md = (uint8_t)d;
    out->hh = (uint8_t)(rem / 3600u);
    out->mi = (uint8_t)((rem % 3600u) / 60u);
    out->ss = (uint8_t)(rem % 60u);
}

uint32_t rtc_cal_to_unix(const rtc_cal_t *c)
{
    int64_t days = days_from_civil(2000 + c->yy, c->mo, c->md);
    return (uint32_t)(days * 86400 + (int64_t)c->hh * 3600 +
                      (int64_t)c->mi * 60 + c->ss);
}
