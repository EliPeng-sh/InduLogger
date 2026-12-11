/* InduLogger ESP32-S3 M2.3 mqtt_mgr (workorder §2.1.3).
 * Event callbacks set flags only; the task loop drives client (re)connect
 * on an exponential backoff (X5 discipline — no reconnect storm from
 * esp_event context). SNTP sync callback queues TIME_SET via link_task_send
 * (D6) — never touches the UART directly. */
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "mqtt_client.h"
#include "esp_netif_sntp.h"

#include "coproc_proto.h"
#include "wifi_mgr.h"
#include "link_task.h"
#include "mqtt_mgr.h"
#include "sntp_gate.h"

#define MQTT_MGR_PRIO     4      /* C4: below link_task (5) */
#define MQTT_MGR_STACK    6144
#define MQTT_LOOP_MS      100
#define RETRY_BASE_MS     5000   /* broker reconnect ladder (X5) */
#define RETRY_CAP_MS      60000
#define NETSTAT_PERIOD_MS 10000u /* NET_STATUS 0x40 period (A4) */
#define EPOCH_MIN_UNIX    946684800u /* 2000-01-01: not-synced sentinel */

static const char *TAG = "mqttmgr";

static esp_mqtt_client_handle_t s_client;
static volatile mqtt_state_t s_state = MQTT_DISCONNECTED;
static volatile bool s_wifi_got_ip;    /* set by event, consumed by task */
static char s_topic_data[48];
static char s_topic_status[50];
static char s_topic_cmd[47];

static uint32_t s_backoff_ms = RETRY_BASE_MS;
static int64_t  s_next_broker_try_us;
static bool     s_broker_in_flight;    /* connect attempt outstanding */

static int64_t  s_last_sync_us;        /* 0 = never synced */
static uint32_t s_drop_rows;           /* rows dropped while disconnected */
static uint32_t s_pub_rows;
static bool     s_sntp_started;

static int64_t now_us(void) { return esp_timer_get_time(); }

static uint32_t now_ms(void) { return (uint32_t)(now_us() / 1000); }

static void mqtt_event_cb(void *arg, esp_event_base_t base, int32_t id,
                          void *event_data);

/* ---- topics: indulogger/<chipid>/{data,status,cmd} (C9) ---- */
static void build_topics(void)
{
    uint8_t mac[6] = { 0 };
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_topic_data, sizeof(s_topic_data),
             "indulogger/%02X%02X%02X%02X%02X%02X/data",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    snprintf(s_topic_status, sizeof(s_topic_status),
             "indulogger/%02X%02X%02X%02X%02X%02X/status",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    snprintf(s_topic_cmd, sizeof(s_topic_cmd),
             "indulogger/%02X%02X%02X%02X%02X%02X/cmd",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

/* ---- TIME_SET 0x50: unix seconds, 4 B BE (§1.4) ---- */
static void timeset_send(void)
{
    time_t t = time(NULL);
    if ((uint32_t)t < EPOCH_MIN_UNIX) {
        return; /* not synced yet; STM32 rtc_set_unix would reject anyway */
    }
    /* Sanity gate (user ruling 2026-12-10 ②): refuse implausible syncs.
     * Reference clock = firmware build timestamp (sntp_gate.h rationale:
     * no battery RTC on ESP, STM32 clock is circular). Catches the E1
     * anomaly shape (captive AP answering NTP with a stale clock). */
    if (!sntp_gate_allow((int64_t)t, sntp_gate_build_epoch(),
                         SNTP_GATE_RTC_MAX)) {
        ESP_LOGW(TAG, "TIME_SET rejected by sanity gate: synced=%lld "
                      "build_epoch=%lld", (long long)t, sntp_gate_build_epoch());
        return;
    }
    uint8_t pl[4] = {
        (uint8_t)((uint32_t)t >> 24), (uint8_t)((uint32_t)t >> 16),
        (uint8_t)((uint32_t)t >> 8),  (uint8_t)(uint32_t)t,
    };
    link_task_send(CP_CMD_TIME_SET, pl, sizeof(pl));
    ESP_LOGI(TAG, "TIME_SET sent: %lld", (long long)t);
}

static void sntp_sync_cb(struct timeval *tv)
{
    (void)tv;
    /* SNTP/lwIP task context: queue the frame, never block (D6 contract). */
    timeset_send();
    s_last_sync_us = now_us();
    ESP_LOGI(TAG, "SNTP synced"); /* CONFIG_LWIP_SNTP_UPDATE_DELAY=3600000:
                                     next callback fires in 1 h (D5) */
}

static void sntp_start_once(void)
{
    if (s_sntp_started) {
        return;
    }
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    cfg.sync_cb = sntp_sync_cb;
    cfg.start = false;          /* started explicitly below (D5) */
    cfg.wait_for_sync = false;  /* never block on the sync semaphore */
    ESP_ERROR_CHECK(esp_netif_sntp_init(&cfg));
    ESP_ERROR_CHECK(esp_netif_sntp_start());
    s_sntp_started = true;
    ESP_LOGI(TAG, "SNTP started (pool.ntp.org)");
}

/* ---- broker client: built fresh per GOT_IP (broker/port may change) ---- */
static void broker_connect(void)
{
    wifi_cfg_t cfg;
    if (!wifi_mgr_get(&cfg)) {
        return;
    }
    const esp_mqtt_client_config_t mc = {
        .broker.address.hostname = cfg.broker,
        .broker.address.port = cfg.port,
        .broker.address.transport = MQTT_TRANSPORT_OVER_TCP, /* D4: 1883 plaintext */
        .session.keepalive = 30,
        .network.disable_auto_reconnect = true, /* we own the ladder (X5) */
    };
    if (s_client != NULL) {
        esp_mqtt_client_destroy(s_client);
        s_client = NULL;
    }
    s_client = esp_mqtt_client_init(&mc);
    if (s_client == NULL) {
        ESP_LOGE(TAG, "mqtt client init failed");
        return;
    }
    ESP_ERROR_CHECK(esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID,
                                                   mqtt_event_cb, NULL));
    s_broker_in_flight = true;
    ESP_ERROR_CHECK(esp_mqtt_client_start(s_client));
    ESP_LOGI(TAG, "broker connect -> %s:%u", cfg.broker, cfg.port);
}

static void mqtt_event_cb(void *arg, esp_event_base_t base, int32_t id,
                          void *event_data)
{
    (void)arg; (void)base;
    esp_mqtt_event_handle_t ev = event_data;
    switch (id) {
    case MQTT_EVENT_CONNECTED:
        s_state = MQTT_CONNECTED;
        s_broker_in_flight = false;
        s_backoff_ms = RETRY_BASE_MS; /* success resets the ladder */
        esp_mqtt_client_subscribe(s_client, s_topic_cmd, 1); /* A2 loop */
        int pub_id = esp_mqtt_client_publish(s_client, s_topic_status,
                                             "online", (int)strlen("online"),
                                             1, 1);
        /* F5: publish does NOT auto-strlen; len=0 sent an empty payload,
         * and per MQTT 3.1.1 a zero-byte retained publish DELETES the
         * retained message — subscribers never saw "online". Log the msg_id
         * so the boot capture is positive evidence (id > 0 = enqueued). */
        ESP_LOGI(TAG, "broker CONNECTED, subscribed %s, status pub id=%d",
                 s_topic_cmd, pub_id);
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_state = MQTT_DISCONNECTED;
        s_broker_in_flight = false;
        s_next_broker_try_us = now_us() + (int64_t)s_backoff_ms * 1000;
        ESP_LOGW(TAG, "broker DISCONNECTED (retry in %" PRIu32 " ms)",
                 s_backoff_ms);
        break;
    case MQTT_EVENT_DATA:
        /* subscribed command topic: A2 closed loop — log for now (§1.4) */
        ESP_LOGI(TAG, "MQTT RX %.*s: %.*s", ev->topic_len, ev->topic,
                 ev->data_len, ev->data);
        break;
    default:
        break;
    }
}

/* ---- task loop: flags from events acted on here only ---- */
static void mqtt_task(void *arg)
{
    (void)arg;
    uint32_t next_netstat = now_ms() + NETSTAT_PERIOD_MS;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(MQTT_LOOP_MS));

        if (s_wifi_got_ip) {
            s_wifi_got_ip = false;
            sntp_start_once();
            s_state = MQTT_DISCONNECTED;
            s_backoff_ms = RETRY_BASE_MS;
            s_next_broker_try_us = 0; /* try immediately (broker_connect
                                         rebuilds the client) */
        }

        if (!wifi_mgr_has_ip()) {
            s_state = MQTT_DISCONNECTED; /* wifi gone: broker side idle (A5) */
            /* NOTE: no continue — NET_STATUS below must still fire: A4
             * reports the NO-WIFI state to the STM32 (that is what the
             * wifi_state/broker_state payload fields are for). Gating the
             * whole loop on has_ip hid every offline NET_STATUS (board
             * test 2026-12-10: ESP tx=1 in 55 s, no 0x40 frames). */
        } else if (s_state == MQTT_DISCONNECTED && !s_broker_in_flight &&
                   (int64_t)(now_us() - s_next_broker_try_us) >= 0) {
            if (s_next_broker_try_us != 0) {
                s_backoff_ms = (s_backoff_ms < RETRY_CAP_MS)
                                   ? s_backoff_ms * 2u : RETRY_CAP_MS;
            }
            broker_connect();
            s_next_broker_try_us = now_us() + (int64_t)s_backoff_ms * 1000;
        }

        /* NET_STATUS 0x40 every 10 s while link is up (A4) */
        if ((int32_t)(now_ms() - next_netstat) >= 0 && link_task_up()) {
            next_netstat = now_ms() + NETSTAT_PERIOD_MS;
            uint8_t pl[4] = {
                (uint8_t)wifi_mgr_state(),
                (uint8_t)wifi_mgr_rssi(), /* int8 bit-cast into the byte */
                (uint8_t)s_state,
                0, /* reserved (§1.4) */
            };
            link_task_send(CP_CMD_NET_STATUS, pl, sizeof(pl));
        }
    }
}

void mqtt_mgr_start(void)
{
    build_topics();
    BaseType_t ok = xTaskCreate(mqtt_task, "mqtt_mgr", MQTT_MGR_STACK, NULL,
                                MQTT_MGR_PRIO, NULL);
    ESP_ERROR_CHECK(ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_LOGI(TAG, "mqtt_mgr up (topics %s | %s)", s_topic_data, s_topic_status);
}

void mqtt_mgr_on_wifi_got_ip(void)
{
    s_wifi_got_ip = true;
}

void mqtt_mgr_publish_row(const char *row, size_t len)
{
    if (row == NULL || len == 0 || len > CP_PAYLOAD_MAX) {
        return;
    }
    if (s_state != MQTT_CONNECTED || s_client == NULL) {
        s_drop_rows++; /* row already on SD; MQTT is only the online copy */
        if ((s_drop_rows & (s_drop_rows - 1)) == 0) { /* log 1,2,4,8… */
            ESP_LOGW(TAG, "row dropped (offline), total=%" PRIu32, s_drop_rows);
        }
        return;
    }
    int msg_id = esp_mqtt_client_publish(s_client, s_topic_data, row,
                                         (int)len, 1, 0);
    if (msg_id < 0) {
        s_drop_rows++;
    } else {
        s_pub_rows++;
    }
}

bool mqtt_mgr_connected(void) { return s_state == MQTT_CONNECTED; }
