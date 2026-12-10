/* Host TDD for bsp/comm_cfg 0x30/0x31 payload codec (M2.3 workorder §2.1.4
 * step 1, X4 boundaries). Frozen layout §1.4:
 *   SSID\0 PASS\0 BROKER\0 PORT(2B BE), total <= 165 B.
 * SSID/password mandatory non-empty; broker may be empty (default applies
 * on ESP side); every string field is NUL-terminated by construction. */
#include <string.h>

#include "unity.h"

#include "bsp/comm_cfg/comm_cfg.h"

void setUp(void) {}
void tearDown(void) {}

void test_build_roundtrip_typical(void)
{
    wifi_cfg_t in;
    comm_cfg_fill(&in, "MyHome", "secret1", "broker.emqx.io", 1883);
    uint8_t buf[COMMF_CFG_MAX];
    int n = comm_cfg_build(&in, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_INT(6 + 1 + 7 + 1 + 14 + 1 + 2, n);
    TEST_ASSERT_EQUAL_UINT8(0, buf[6]);   /* SSID NUL */
    TEST_ASSERT_EQUAL_UINT8(0, buf[14]);  /* PASS NUL */
    TEST_ASSERT_EQUAL_UINT8(0, buf[29]);  /* BROKER NUL */
    TEST_ASSERT_EQUAL_UINT8(0x07, buf[30]); /* port 1883 hi */
    TEST_ASSERT_EQUAL_UINT8(0x5B, buf[31]); /* port 1883 lo */

    wifi_cfg_t out;
    TEST_ASSERT_EQUAL_INT(n, comm_cfg_parse(buf, (size_t)n, &out));
    TEST_ASSERT_EQUAL_STRING("MyHome", out.ssid);
    TEST_ASSERT_EQUAL_STRING("secret1", out.pass);
    TEST_ASSERT_EQUAL_STRING("broker.emqx.io", out.broker);
    TEST_ASSERT_EQUAL_UINT16(1883, out.port);
}

void test_build_empty_broker_ok(void)
{
    /* empty broker is legal (ESP applies default D1) */
    wifi_cfg_t in;
    comm_cfg_fill(&in, "ap", "pw", "", 0);
    uint8_t buf[COMMF_CFG_MAX];
    int n = comm_cfg_build(&in, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_INT(2 + 1 + 2 + 1 + 0 + 1 + 2, n);
    wifi_cfg_t out;
    TEST_ASSERT_EQUAL_INT(n, comm_cfg_parse(buf, (size_t)n, &out));
    TEST_ASSERT_EQUAL_STRING("", out.broker);
    TEST_ASSERT_EQUAL_UINT16(0, out.port);
}

void test_parse_masked_reply(void)
{
    /* 0x31 reply echo: password replaced with "***" must parse cleanly */
    uint8_t buf[COMMF_CFG_MAX];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, "ssid1\0***\0b.emqx.io\0\x07\x5B", 22);
    wifi_cfg_t out;
    TEST_ASSERT_EQUAL_INT(22, comm_cfg_parse(buf, 22, &out));
    TEST_ASSERT_EQUAL_STRING("***", out.pass);
}

void test_build_rejects_empty_ssid_or_pass(void)
{
    wifi_cfg_t a, b;
    uint8_t buf[COMMF_CFG_MAX];
    comm_cfg_fill(&a, "", "pw", "b", 0);
    comm_cfg_fill(&b, "ssid", "", "b", 0);
    TEST_ASSERT_EQUAL_INT(-1, comm_cfg_build(&a, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_INT(-1, comm_cfg_build(&b, buf, sizeof(buf)));
}

void test_build_rejects_oversize_fields(void)
{
    /* comm_cfg_fill truncates, so oversize fields must be built manually */
    wifi_cfg_t a;
    uint8_t buf[COMMF_CFG_MAX];
    memset(&a, 0, sizeof(a));
    memcpy(a.ssid, "012345678901234567890123456789012", 33); /* 33 > 32 */
    memcpy(a.pass, "pw", 2);
    memcpy(a.broker, "b", 1);
    TEST_ASSERT_EQUAL_INT(-1, comm_cfg_build(&a, buf, sizeof(buf)));
    /* pass 65 chars > 64 limit */
    memset(&a, 0, sizeof(a));
    memcpy(a.ssid, "ssid", 4);
    memset(a.pass, 'x', 65);
    memcpy(a.broker, "b", 1);
    TEST_ASSERT_EQUAL_INT(-1, comm_cfg_build(&a, buf, sizeof(buf)));
    /* broker 65 chars > 64 limit */
    memset(&a, 0, sizeof(a));
    memcpy(a.ssid, "ssid", 4);
    memcpy(a.pass, "pw", 2);
    memset(a.broker, 'y', 65);
    TEST_ASSERT_EQUAL_INT(-1, comm_cfg_build(&a, buf, sizeof(buf)));
}

void test_build_rejects_small_out_buffer(void)
{
    wifi_cfg_t in;
    comm_cfg_fill(&in, "ssid", "password", "b", 0);
    uint8_t small[COMMF_CFG_MAX - 1];
    int need = comm_cfg_build(&in, NULL, 0); /* dry-run size probe */
    TEST_ASSERT_TRUE(need > 0 && need <= (int)COMMF_CFG_MAX);
    TEST_ASSERT_EQUAL_INT(-1, comm_cfg_build(&in, small, (size_t)need - 1));
}

void test_parse_rejects_unterminated_ssid(void)
{
    uint8_t buf[32];
    memset(buf, 'A', sizeof(buf)); /* 32 B of ssid with no NUL, then nothing */
    wifi_cfg_t out;
    TEST_ASSERT_EQUAL_INT(-1, comm_cfg_parse(buf, sizeof(buf), &out));
}

void test_parse_rejects_unterminated_pass(void)
{
    uint8_t buf[COMMF_CFG_MAX];
    size_t o = 0;
    memcpy(buf + o, "s", 1); o += 1; buf[o++] = 0; /* ssid ok */
    memset(buf + o, 'P', 70); o += 70;             /* pass: no NUL */
    wifi_cfg_t out;
    TEST_ASSERT_EQUAL_INT(-1, comm_cfg_parse(buf, o, &out));
}

void test_parse_rejects_wrong_tail(void)
{
    uint8_t buf[COMMF_CFG_MAX] = "s\0p\0\0xyz"; /* 3 B trailing, not 2 */
    wifi_cfg_t out;
    TEST_ASSERT_EQUAL_INT(-1, comm_cfg_parse(buf, 8, &out));
}

void test_parse_rejects_empty_ssid_or_pass(void)
{
    uint8_t a[COMMF_CFG_MAX] = "\0p\0b\0\x00\x50";
    uint8_t b[COMMF_CFG_MAX] = "s\0\0b\0\x00\x50";
    wifi_cfg_t out;
    TEST_ASSERT_EQUAL_INT(-1, comm_cfg_parse(a, 8, &out));
    TEST_ASSERT_EQUAL_INT(-1, comm_cfg_parse(b, 8, &out));
}

void test_parse_rejects_len_zero(void)
{
    wifi_cfg_t out;
    TEST_ASSERT_EQUAL_INT(-1, comm_cfg_parse(NULL, 0, &out));
}

void test_parse_rejects_oversize_broker(void)
{
    uint8_t buf[COMMF_CFG_MAX];
    size_t o = 0;
    memcpy(buf + o, "s", 1); o += 1; buf[o++] = 0;
    memcpy(buf + o, "p", 1); o += 1; buf[o++] = 0;
    memset(buf + o, 'b', 65); o += 65; /* broker 65 B, NUL at 66th byte */
    buf[o++] = 0;
    buf[o++] = 0x00; buf[o++] = 0x50;
    wifi_cfg_t out;
    TEST_ASSERT_EQUAL_INT(-1, comm_cfg_parse(buf, o, &out));
}

void test_parse_full_length_fields(void)
{
    /* exactly-at-limit fields must round-trip: ssid 32, pass 64, broker 64 */
    wifi_cfg_t in;
    comm_cfg_fill(&in,
                  "01234567890123456789012345678901",          /* 32 */
                  "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789ab", /* 64 */
                  "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789cd", /* 64 */
                  65535);
    uint8_t buf[COMMF_CFG_MAX];
    int n = comm_cfg_build(&in, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_INT(32 + 1 + 64 + 1 + 64 + 1 + 2, n);
    wifi_cfg_t out;
    TEST_ASSERT_EQUAL_INT(n, comm_cfg_parse(buf, (size_t)n, &out));
    TEST_ASSERT_EQUAL_UINT16(65535, out.port);
    TEST_ASSERT_EQUAL_STRING(in.ssid, out.ssid);
    TEST_ASSERT_EQUAL_STRING(in.pass, out.pass);
    TEST_ASSERT_EQUAL_STRING(in.broker, out.broker);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_build_roundtrip_typical);
    RUN_TEST(test_build_empty_broker_ok);
    RUN_TEST(test_parse_masked_reply);
    RUN_TEST(test_build_rejects_empty_ssid_or_pass);
    RUN_TEST(test_build_rejects_oversize_fields);
    RUN_TEST(test_build_rejects_small_out_buffer);
    RUN_TEST(test_parse_rejects_unterminated_ssid);
    RUN_TEST(test_parse_rejects_unterminated_pass);
    RUN_TEST(test_parse_rejects_wrong_tail);
    RUN_TEST(test_parse_rejects_empty_ssid_or_pass);
    RUN_TEST(test_parse_rejects_len_zero);
    RUN_TEST(test_parse_rejects_oversize_broker);
    RUN_TEST(test_parse_full_length_fields);
    return UNITY_END();
}
