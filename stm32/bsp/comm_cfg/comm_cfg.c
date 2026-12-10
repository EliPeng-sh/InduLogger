/* M2.3 workorder §2.1.4: 0x30/0x31 payload codec (see header for contract).
 * One authoritative implementation for both directions: STM32 console
 * 'wifi' command builds with it; the 0x31 masked reply parses with it.
 * The ESP side keeps its own independent parser (wifi_mgr.c) — cross-check
 * vectors are shared through this file's test suite. */
#include <string.h>

#include "bsp/comm_cfg/comm_cfg.h"

void comm_cfg_fill(wifi_cfg_t *c, const char *ssid, const char *pass,
                   const char *broker, uint16_t port)
{
    snprintf_trunc(c->ssid, sizeof(c->ssid), ssid);
    snprintf_trunc(c->pass, sizeof(c->pass), pass);
    snprintf_trunc(c->broker, sizeof(c->broker), broker);
    c->port = port;
}

static size_t put_field(char *dst, size_t dst_max, const char *src)
{
    /* returns bytes written including the NUL; src must fit or build fails */
    size_t l = strlen(src);
    if (l >= dst_max) {
        return 0;
    }
    memcpy(dst, src, l + 1u);
    return l + 1u;
}

int comm_cfg_build(const wifi_cfg_t *c, uint8_t *out, size_t sz)
{
    if (c == NULL || c->ssid[0] == 0 || c->pass[0] == 0) {
        return -1;
    }
    uint8_t tmp[COMMF_CFG_MAX];
    size_t o = 0;

    size_t n = put_field((char *)(tmp + o), COMMF_SSID_MAX + 1u, c->ssid);
    if (n == 0) {
        return -1;
    }
    o += n;
    n = put_field((char *)(tmp + o), COMMF_PASS_MAX + 1u, c->pass);
    if (n == 0) {
        return -1;
    }
    o += n;
    n = put_field((char *)(tmp + o), COMMF_BROKER_MAX + 1u, c->broker);
    if (n == 0) {
        return -1;
    }
    o += n;
    tmp[o++] = (uint8_t)(c->port >> 8);
    tmp[o++] = (uint8_t)(c->port & 0xFFu);

    if (out != NULL) {
        if (o > sz) {
            return -1;
        }
        memcpy(out, tmp, o);
    }
    return (int)o;
}

static const char *find_nul(const uint8_t *p, const uint8_t *lim)
{
    while (p < lim && *p != 0) {
        p++;
    }
    return (p < lim) ? (const char *)p : NULL;
}

int comm_cfg_parse(const uint8_t *in, size_t n, wifi_cfg_t *out)
{
    if (in == NULL || out == NULL || n == 0 || n > COMMF_CFG_MAX) {
        return -1;
    }
    const uint8_t *end = in + n;
    const char *f[3];
    size_t l[3];
    const uint8_t *p = in;

    for (int i = 0; i < 3; i++) {
        f[i] = (const char *)p;
        const char *nul = find_nul(p, end);
        if (nul == NULL) {
            return -1; /* unterminated field (X4) */
        }
        l[i] = (size_t)(nul - f[i]);
        p = (const uint8_t *)nul + 1;
    }
    if ((size_t)(end - p) != 2u) {
        return -1; /* exactly 2 B of port must remain */
    }
    if (l[0] > COMMF_SSID_MAX || l[1] > COMMF_PASS_MAX ||
        l[2] > COMMF_BROKER_MAX) {
        return -1; /* field limit violated */
    }
    if (l[0] == 0 || l[1] == 0) {
        return -1; /* ssid/pass mandatory */
    }
    memcpy(out->ssid, f[0], l[0]);
    out->ssid[l[0]] = 0;
    memcpy(out->pass, f[1], l[1]);
    out->pass[l[1]] = 0;
    memcpy(out->broker, f[2], l[2]);
    out->broker[l[2]] = 0;
    out->port = (uint16_t)(((uint16_t)end[-2] << 8) | end[-1]);
    return (int)n;
}
