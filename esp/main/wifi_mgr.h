#ifndef WIFI_MGR_H
#define WIFI_MGR_H

/* InduLogger ESP32-S3 M2.3 wifi_mgr: WiFi STA lifecycle.
 * NVS credentials, connect, exponential-backoff reconnect (workorder §2.1.2).
 * Credentials live ONLY here and in NVS — never log the password (C8). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char ssid[33];    /* 32 B + NUL (0x30 field limit) */
    char pass[65];    /* 64 B + NUL */
    char broker[65];  /* 64 B + NUL; empty string -> default broker (D1) */
    uint16_t port;    /* 0 -> default 1883 */
} wifi_cfg_t;

typedef enum {
    WIFI_IDLE = 0,       /* no credentials loaded */
    WIFI_CONNECTING,     /* esp_wifi_connect in flight */
    WIFI_GOT_IP,         /* station associated + IP (A1) */
    WIFI_RETRYING        /* backoff scheduled (X5) */
} wifi_state_t;

/* Create the wifi_mgr task (prio 4 < link_task 5, C4), init NVS + esp_wifi,
 * load stored credentials and connect if present. */
void wifi_mgr_start(void);

/* Deliver a config frame from the link_task dispatch context:
 * 0x30 -> validate + NVS write + reconnect (bad payload: log, drop, no retry
 *         storm — STM32 side owns command UX);
 * 0x31 -> masked reply (cmd 0x30, password "***") queued via link_task_send. */
void wifi_mgr_on_frame(uint8_t cmd, const uint8_t *pl, size_t len);

bool wifi_mgr_get(wifi_cfg_t *out); /* pass masked as "***" */
wifi_state_t wifi_mgr_state(void);
int8_t wifi_mgr_rssi(void);         /* 0 when not associated */
bool wifi_mgr_has_ip(void);

#endif /* WIFI_MGR_H */
