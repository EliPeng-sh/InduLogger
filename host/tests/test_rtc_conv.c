/* Host TDD for bsp/rtc calendar<->unix conversion (M2.3 workorder §2.1.1 step 1).
 * Pure HAL-free layer: Howard Hinnant civil_from_days algorithm.
 * Vectors: 946684800 = 2000-01-01 00:00:00 UTC (RTC year-register lower bound),
 * 1700000000 = 2023-11-14 22:13:20, 1710460799 = 2024-03-14 23:59:59 (leap run-out). */
#include "unity.h"

#include "bsp/rtc/rtc_time_conv.h"

void setUp(void) {}
void tearDown(void) {}

static void assert_cal(uint32_t unix_sec, uint8_t yy, uint8_t mo, uint8_t md,
                       uint8_t hh, uint8_t mi, uint8_t ss)
{
    rtc_cal_t c;
    rtc_unix_to_cal(unix_sec, &c);
    TEST_ASSERT_EQUAL_UINT8(yy, c.yy);
    TEST_ASSERT_EQUAL_UINT8(mo, c.mo);
    TEST_ASSERT_EQUAL_UINT8(md, c.md);
    TEST_ASSERT_EQUAL_UINT8(hh, c.hh);
    TEST_ASSERT_EQUAL_UINT8(mi, c.mi);
    TEST_ASSERT_EQUAL_UINT8(ss, c.ss);
}

void test_unix_to_cal_lower_bound_2000(void)
{
    /* 946684800 = 2000-01-01 00:00:00 */
    assert_cal(946684800u, 0, 1, 1, 0, 0, 0);
}

void test_unix_to_cal_2023_sample(void)
{
    /* 1700000000 = 2023-11-14 22:13:20 UTC */
    assert_cal(1700000000u, 23, 11, 14, 22, 13, 20);
}

void test_unix_to_cal_leap_day_runout(void)
{
    /* 1710460799 = 2024-03-14 23:59:59 (leap year active) */
    assert_cal(1710460799u, 24, 3, 14, 23, 59, 59);
    /* next second rolls into 2024-03-15 00:00:00 */
    assert_cal(1710460800u, 24, 3, 15, 0, 0, 0);
}

void test_roundtrip_present_epoch(void)
{
    static const uint32_t vecs[] = {
        946684800u,   /* 2000-01-01 00:00:00 */
        1700000000u,  /* 2023-11-14 22:13:20 */
        1710460799u,  /* 2024-03-14 23:59:59 */
        1765412345u,  /* 2025-12-11ish (implementation epoch) */
        4102444799u,  /* 2099-12-31 23:59:59 (RTC year-register upper bound) */
    };
    for (size_t i = 0; i < sizeof vecs / sizeof vecs[0]; i++) {
        rtc_cal_t c;
        rtc_unix_to_cal(vecs[i], &c);
        TEST_ASSERT_EQUAL_UINT32(vecs[i], rtc_cal_to_unix(&c));
    }
}

void test_cal_to_unix_known_value(void)
{
    rtc_cal_t c = { .yy = 24, .mo = 3, .md = 15, .hh = 0, .mi = 0, .ss = 0 };
    TEST_ASSERT_EQUAL_UINT32(1710460800u, rtc_cal_to_unix(&c));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_unix_to_cal_lower_bound_2000);
    RUN_TEST(test_unix_to_cal_2023_sample);
    RUN_TEST(test_unix_to_cal_leap_day_runout);
    RUN_TEST(test_roundtrip_present_epoch);
    RUN_TEST(test_cal_to_unix_known_value);
    return UNITY_END();
}
