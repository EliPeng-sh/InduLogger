#ifndef COMM_CFG_H
#define COMM_CFG_H

/* M2.3 workorder §2.1.4: 0x30/0x31 payload codec, pure HAL-free functions
 * (host-testable, X4). Frozen layout §1.4:
 *   SSID\0 PASS\0 BROKER\0 PORT(2B BE) — total <= 165 B.
 * SSID/password non-empty mandatory; broker may be empty (ESP default D1);
 * all string fields NUL-terminated by construction. */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define COMMF_SSID_MAX 32u
#define COMMF_PASS_MAX 64u
#define COMMF_BROKER_MAX 64u
/* 32+1 + 64+1 + 64+1 + 2 */
#define COMMF_CFG_MAX 165u

typedef struct {
    char ssid[COMMF_SSID_MAX + 1u];
    char pass[COMMF_PASS_MAX + 1u];
    char broker[COMMF_BROKER_MAX + 1u];
    uint16_t port;
} wifi_cfg_t;

/* strlcpy-style bounded copy helper (also used by app_comm console glue). */
static inline void snprintf_trunc(char *dst, size_t sz, const char *src)
{
    snprintf(dst, sz, "%s", src);
}

/* Convenience: strlcpy-style fill (truncates to field limits). */
void comm_cfg_fill(wifi_cfg_t *c, const char *ssid, const char *pass,
                   const char *broker, uint16_t port);

/* Encode into out/sz. Returns encoded length (>0) or -1 (invalid fields or
 * buffer too small). out may be NULL with sz 0 for a dry-run size probe. */
int comm_cfg_build(const wifi_cfg_t *c, uint8_t *out, size_t sz);

/* Decode in/n. Returns decoded length (>0) or -1 (malformed: unterminated
 * field, overlong field, empty ssid/pass, trailing bytes != 2). */
int comm_cfg_parse(const uint8_t *in, size_t n, wifi_cfg_t *out);

#endif /* COMM_CFG_H */
