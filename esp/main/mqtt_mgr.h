#ifndef MQTT_MGR_H
#define MQTT_MGR_H

/* InduLogger ESP32-S3 M2.3 mqtt_mgr (workorder §2.1.3):
 * broker session + SNTP time sync + DATA_REPORT uplink.
 * Topics: indulogger/<chipid>/data | /status | /cmd (public broker, C9). */

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    MQTT_DISCONNECTED = 0,
    MQTT_CONNECTED = 1
} mqtt_state_t;

/* Create the mqtt_mgr task (prio 4, C4) + init SNTP (not started yet —
 * started on first GOT_IP, D5). Must be called after wifi_mgr_start(). */
void mqtt_mgr_start(void);

/* wifi_mgr GOT_IP event hook: flags the task loop to (re)build the client
 * with the current wifi_mgr broker/port and starts SNTP (D5). Sets flags
 * only — esp_event callbacks never block (same discipline as X5). */
void mqtt_mgr_on_wifi_got_ip(void);

/* Forward one DATA_REPORT CSV row (≤512 B) to the broker. Drops (counted,
 * logged) while disconnected — the row is already on the SD card, MQTT is
 * only the online copy. Called from link_task dispatch context. */
void mqtt_mgr_publish_row(const char *row, size_t len);

bool mqtt_mgr_connected(void); /* NET_STATUS broker byte (A4) */

#endif /* MQTT_MGR_H */
