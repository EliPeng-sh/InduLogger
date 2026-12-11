/* M2.3 workorder §2.1.F? SNTP sanity gate (host-side, ruling @239 ②):
 * SNTP-synced times that are implausible vs the firmware build timestamp
 * must not be forwarded as TIME_SET to the STM32.
 *
 * Why a build timestamp as reference clock (ruling analysis):
 *  - ESP32-S3 has no battery-backed RTC: time() after boot is garbage.
 *  - STM32 time cannot be the reference: it comes FROM the ESP (circular).
 *  - __DATE__ "Mmm dd yyyy" / __TIME__ "hh:mm:ss" are baked in at compile
 *    time — always <= true wall clock (past direction) with seconds
 *    granularity, so "synced < build_epoch - 86400" (>1 day in the past)
 *    and "synced > 2099-12-31" (STM32 RTC year-register ceiling) are the
 *    two rejected windows.
 * NOTE (pitfall 16): __DATE__/__TIME__ freeze per translation unit; an
 * incremental build that skips sntp_gate.c only loosens the lower bound
 * (safe direction). Build-time injection via -DBUILD_EPOCH_UNIX overrides
 * the in-file parse when CI wants an exact value.
 */

#include "unity.h"
#include "sntp_gate.h"
#include <stdio.h>

void setUp(void) {}
void tearDown(void) {}

/* Known anchor: 2026-12-01 00:00:00 UTC = 1796083200 (date -u verified) */
#define T_2026_12_01 1796083200u
/* 2099-12-31 23:59:59 = RTC ceiling (date -u verified) */
#define T_RTC_MAX    4102444799u

void test_epoch_from_known_moments(void)
{
    /* "Dec 01 2026", "00:00:00" -> 1764547200 */
    TEST_ASSERT_EQUAL_INT64(T_2026_12_01,
                            sntp_gate_epoch_from("Dec 01 2026", "00:00:00"));
    /* Leap-day handling: 2028-02-29 exists. */
    /* 2028-02-29 12:00:00 = 1835438400 (date -u verified) */
    TEST_ASSERT_EQUAL_INT64(1835438400,
                            sntp_gate_epoch_from("Feb 29 2028", "12:00:00"));
    /* 2000-01-01 00:00:00 = 946684800 (RTC_EPOCH_MIN domain start) */
    TEST_ASSERT_EQUAL_INT64(946684800,
                            sntp_gate_epoch_from("Jan 01 2000", "00:00:00"));
}

void test_epoch_from_rejects_malformed(void)
{
    TEST_ASSERT_EQUAL_INT64(-1, sntp_gate_epoch_from("Foo 01 2026", "00:00:00"));
    TEST_ASSERT_EQUAL_INT64(-1, sntp_gate_epoch_from("Dec 00 2026", "00:00:00"));
    TEST_ASSERT_EQUAL_INT64(-1, sntp_gate_epoch_from("Dec 32 2026", "00:00:00"));
    TEST_ASSERT_EQUAL_INT64(-1, sntp_gate_epoch_from("Dec 01 2026", "24:00:00"));
    TEST_ASSERT_EQUAL_INT64(-1, sntp_gate_epoch_from("Dec 01 2026", "12:60:00"));
    TEST_ASSERT_EQUAL_INT64(-1, sntp_gate_epoch_from(NULL, "00:00:00"));
    TEST_ASSERT_EQUAL_INT64(-1, sntp_gate_epoch_from("Dec 01 2026", NULL));
}

void test_allow_synced_after_build(void)
{
    /* Synced 1 h after build time: normal case, must pass. */
    TEST_ASSERT_TRUE(sntp_gate_allow(T_2026_12_01 + 3600,
                                     T_2026_12_01, T_RTC_MAX));
    /* Synced exactly 1 day after build: boundary, pass. */
    TEST_ASSERT_TRUE(sntp_gate_allow(T_2026_12_01 + 86400,
                                     T_2026_12_01, T_RTC_MAX));
    /* One day + 1 s after build: ">1 day" is about the PAST direction
     * (impossible clock); future deviation up to the RTC ceiling is
     * harmless, so still pass. */
    TEST_ASSERT_TRUE(sntp_gate_allow(T_2026_12_01 + 86400 + 1,
                                     T_2026_12_01, T_RTC_MAX));
}

void test_reject_synced_more_than_day_before_build(void)
{
    /* The E1 anomaly shape: synced 3 weeks "before" plausible build time. */
    TEST_ASSERT_FALSE(sntp_gate_allow(T_2026_12_01 - 21 * 86400,
                                      T_2026_12_01, T_RTC_MAX));
    /* One day past the tolerance: reject. */
    TEST_ASSERT_FALSE(sntp_gate_allow(T_2026_12_01 - 86400 - 1,
                                      T_2026_12_01, T_RTC_MAX));
    /* Exactly 1 day before build: ruling is ">1 day rejects", so this
     * passes. (build_epoch <= wall clock, so the true deviation may exceed
     * 1 day here — false-allow is the safe direction: TIME_SET must still
     * pass the STM32 rtc_set_unix domain check, and the gate's job is to
     * catch gross anomalies, not second-order precision.) */
    TEST_ASSERT_TRUE(sntp_gate_allow(T_2026_12_01 - 86400,
                                     T_2026_12_01, T_RTC_MAX));
}

void test_reject_future_beyond_rtc_ceiling(void)
{
    TEST_ASSERT_FALSE(sntp_gate_allow((int64_t)T_RTC_MAX + 1,
                                      T_2026_12_01, T_RTC_MAX));
    TEST_ASSERT_FALSE(sntp_gate_allow(5000000000LL, T_2026_12_01, T_RTC_MAX));
    /* Exactly at ceiling: pass (RTC can represent it). */
    TEST_ASSERT_TRUE(sntp_gate_allow((int64_t)T_RTC_MAX,
                                     T_2026_12_01, T_RTC_MAX));
}

void test_reject_pre_epoch_min(void)
{
    /* Anything below 2000-01-01 is garbage and unusable by the STM32 RTC. */
    TEST_ASSERT_FALSE(sntp_gate_allow(946684799, T_2026_12_01, T_RTC_MAX));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_epoch_from_known_moments);
    RUN_TEST(test_epoch_from_rejects_malformed);
    RUN_TEST(test_allow_synced_after_build);
    RUN_TEST(test_reject_synced_more_than_day_before_build);
    RUN_TEST(test_reject_future_beyond_rtc_ceiling);
    RUN_TEST(test_reject_pre_epoch_min);
    return UNITY_END();
}
