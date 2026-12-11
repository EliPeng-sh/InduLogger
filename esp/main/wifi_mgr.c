/* InduLogger ESP32-S3 M2.3 wifi_mgr (workorder §2.1.2).
 * Event handler sets state only; the task loop drives reconnects on a timer
 * so esp_event callbacks never block (X5: no reconnect storm). */
#include <string.h>
#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "nvs.h"

#include "coproc_proto.h"
#include "wifi_mgr.h"
#include "link_task.h"
#include "mqtt_mgr.h"

#define WIFI_MGR_PRIO       4      /* C4: below link_task (5) */
#define WIFI_MGR_STACK      4096
#define WIFI_LOOP_MS        100
#define NVS_NS              "wlog"
#define RETRY_BASE_MS       5000
#define RETRY_CAP_MS        60000
#define DEFAULT_BROKER      "broker.emqx.io" /* D1: public test broker */
#define DEFAULT_PORT        1883

static const char *TAG = "wifimgr";

static wifi_cfg_t s_cfg;
static volatile wifi_state_t s_state = WIFI_IDLE;
static volatile bool s_has_cfg;
static uint32_t s_backoff_ms = RETRY_BASE_MS;
static int64_t s_next_retry_us;
static bool s_wifi_started;

/* ---- 0x30 payload: SSID\0 PASS\0 BROKER\0 PORT(2B BE), max 165 B ---- */
static const uint8_t *field_nul(const uint8_t *p, const uint8_t *end,
                                size_t max_len)
{
    const uint8_t *lim = p + max_len;
    if (lim > end) {
        lim = end;
    }
    while (p < lim && *p != 0) {
        p++;
    }
    return (p < lim) ? p : NULL; /* NULL = no terminator inside field limit */
}

static esp_err_t cfg_parse_0x30(const uint8_t *pl, size_t len, wifi_cfg_t *out)
{
    memset(out, 0, sizeof(*out));
    const uint8_t *p = pl, *end = pl + len;

    const uint8_t *f[3]; /* field starts */
    for (int i = 0; i < 3; i++) {
        f[i] = p;
        const uint8_t *nul = field_nul(p, end, (i == 0) ? 32u : 64u);
        if (nul == NULL) {
            return ESP_ERR_INVALID_ARG; /* X4: unterminated/overlong field */
        }
        p = nul + 1;
    }
    if ((size_t)(end - p) != 2u) {
        return ESP_ERR_INVALID_ARG; /* exactly 2 B of port must remain */
    }
    size_t l0 = (size_t)(f[1] - f[0]);
    size_t l1 = (size_t)(f[2] - f[1]);
    size_t l2 = (size_t)(p - 1 - f[2]);
    if (l0 == 0u || l1 == 0u) {
        return ESP_ERR_INVALID_ARG; /* SSID and password are mandatory */
    }
    memcpy(out->ssid, f[0], l0);
    memcpy(out->pass, f[1], l1);
    memcpy(out->broker, f[2], l2); /* may be empty -> default broker */
    out->port = ((uint16_t)end[-2] << 8) | end[-1];
    return ESP_OK;
}

static size_t cfg_encode(const wifi_cfg_t *c, const char *pass_override,
                         uint8_t *buf, size_t buf_sz)
{
    /* Mirror the parse-side X4 discipline: an invalid config must not
     * produce a frame. Empty ssid/pass = nothing meaningfully stored, so
     * a 0x31 GET with no stored config sends NO echo (board test
     * 2026-12-10: unmasked empty-ssid echo was rejected by the STM32
     * parser as malformed). */
    if (c->ssid[0] == '\0' || (pass_override == NULL && c->pass[0] == '\0')) {
        return 0;
    }
    const char *pass = (pass_override != NULL) ? pass_override : c->pass;
    size_t o = 0;
    const char *fields[3] = { c->ssid, pass, c->broker };
    for (int i = 0; i < 3; i++) {
        size_t l = strlen(fields[i]);
        if (o + l + 1u > buf_sz) {
            return 0;
        }
        memcpy(buf + o, fields[i], l);
        o += l;
        buf[o++] = 0;
    }
    if (o + 2u > buf_sz) {
        return 0;
    }
    buf[o++] = (uint8_t)(c->port >> 8);
    buf[o++] = (uint8_t)(c->port & 0xFFu);
    return o;
}

/* ---- NVS (write once per explicit set; X7: no periodic NVS traffic) ---- */
static void cfg_nvs_save(const wifi_cfg_t *c)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "nvs open failed");
        return;
    }
    nvs_set_str(h, "ssid", c->ssid);
    nvs_set_str(h, "pass", c->pass);
    nvs_set_str(h, "broker", c->broker);
    nvs_set_u16(h, "port", c->port);
    ESP_ERROR_CHECK(nvs_commit(h));
    nvs_close(h);
}

static bool cfg_nvs_load(wifi_cfg_t *c)
{
    memset(c, 0, sizeof(*c));
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t l;
    bool ok = true;
    l = sizeof(c->ssid);
    ok = ok && nvs_get_str(h, "ssid", c->ssid, &l) == ESP_OK;
    l = sizeof(c->pass);
    ok = ok && nvs_get_str(h, "pass", c->pass, &l) == ESP_OK;
    l = sizeof(c->broker);
    ok = ok && nvs_get_str(h, "broker", c->broker, &l) == ESP_OK;
    ok = ok && nvs_get_u16(h, "port", &c->port) == ESP_OK;
    nvs_close(h);
    return ok && c->ssid[0] != 0;
}

/* ---- wifi lifecycle ---- */
static void apply_defaults(wifi_cfg_t *c)
{
    if (c->broker[0] == 0) {
        strcpy(c->broker, DEFAULT_BROKER);
    }
    if (c->port == 0) {
        c->port = DEFAULT_PORT;
    }
}

static void wifi_connect_now(void)
{
    wifi_config_t wc = { 0 };
    strlcpy((char *)wc.sta.ssid, s_cfg.ssid, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, s_cfg.pass, sizeof(wc.sta.password));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "connect refused 0x%x", err);
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)data;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        s_wifi_started = true;
        if (s_has_cfg) {
            s_state = WIFI_CONNECTING;
            wifi_connect_now();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        /* retry timer armed here; task loop fires it (X5) */
        s_state = WIFI_RETRYING;
        s_next_retry_us = esp_timer_get_time() +
                          (int64_t)s_backoff_ms * 1000;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_state = WIFI_GOT_IP;
        s_backoff_ms = RETRY_BASE_MS; /* success resets the backoff ladder */
        mqtt_mgr_on_wifi_got_ip();    /* §2.1.3: SNTP + broker connect hook */
        ESP_LOGI(TAG, "GOT_IP ssid=%s", s_cfg.ssid); /* never logs pass (C8) */
    }
}

static void wifi_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(WIFI_LOOP_MS));
        if (s_state == WIFI_RETRYING &&
            (int64_t)(esp_timer_get_time() - s_next_retry_us) >= 0) {
            s_state = WIFI_CONNECTING;
            s_backoff_ms = (s_backoff_ms < RETRY_CAP_MS)
                               ? s_backoff_ms * 2u
                               : RETRY_CAP_MS;
            ESP_LOGI(TAG, "retry connect (backoff %" PRIu32 " ms)",
                     s_backoff_ms);
            wifi_connect_now();
        }
    }
}

void wifi_mgr_start(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase()); /* OTA-partition-growth recovery */
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    s_has_cfg = cfg_nvs_load(&s_cfg);
    apply_defaults(&s_cfg);
    if (s_has_cfg) {
        ESP_LOGI(TAG, "stored cfg: ssid=%s broker=%s port=%u",
                 s_cfg.ssid, s_cfg.broker, s_cfg.port);
    } else {
        ESP_LOGI(TAG, "no stored wifi cfg (waiting for 0x30)");
    }

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t wicfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wicfg));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());

    BaseType_t ok = xTaskCreate(wifi_task, "wifi_mgr", WIFI_MGR_STACK, NULL,
                                WIFI_MGR_PRIO, NULL);
    ESP_ERROR_CHECK(ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}

void wifi_mgr_on_frame(uint8_t cmd, const uint8_t *pl, size_t len)
{
    if (cmd == CP_CMD_WIFI_CONFIG_SET) {
        wifi_cfg_t c;
        if (cfg_parse_0x30(pl, len, &c) != ESP_OK) {
            ESP_LOGW(TAG, "0x30 malformed (len=%u)", (unsigned)len);
            return;
        }
        s_cfg = c;
        apply_defaults(&s_cfg);
        cfg_nvs_save(&s_cfg); /* explicit set only (X7) */
        s_has_cfg = true;
        s_state = s_wifi_started ? WIFI_CONNECTING : WIFI_IDLE;
        ESP_LOGI(TAG, "cfg applied: ssid=%s broker=%s port=%u",
                 s_cfg.ssid, s_cfg.broker, s_cfg.port);
        if (s_wifi_started) {
            wifi_connect_now();
        }
    } else if (cmd == CP_CMD_WIFI_CONFIG_GET) {
        /* X7 runtime probe (S11 runbook J4): NVS stats on every GET — read
         * path, never writes. used_entries at t0 must equal t4h. */
        nvs_stats_t st;
        if (nvs_get_stats(NULL, &st) == ESP_OK) {
            ESP_LOGI(TAG, "NVS stats used=%u free=%u total=%u",
                     (unsigned)st.used_entries, (unsigned)st.free_entries,
                     (unsigned)st.total_entries);
        }
        uint8_t rep[CP_PAYLOAD_MAX];
        size_t n = cfg_encode(&s_cfg, "***", rep, sizeof(rep)); /* mask (§1.4) */
        if (n > 0) {
            link_task_send(CP_CMD_WIFI_CONFIG_SET, rep, n);
            ESP_LOGI(TAG, "GET: echo cfg ssid=%s (pass masked)", s_cfg.ssid);
        } else {
            /* F2 companion: silence here once hid the difference between
             * "no stored cfg" and "frame lost" (board debug 2026-12-11:
             * driver-flash auto-connect ran on the E1 leftover while wlog
             * was empty). Never answer a query with pure silence. */
            ESP_LOGI(TAG, "GET: no stored cfg, nothing to echo (wlog empty)");
        }
    }
}

bool wifi_mgr_get(wifi_cfg_t *out)
{
    wifi_cfg_t c = s_cfg;
    strcpy(c.pass, "***");
    *out = c;
    return s_has_cfg;
}

wifi_state_t wifi_mgr_state(void) { return s_state; }

int8_t wifi_mgr_rssi(void)
{
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        return ap.rssi;
    }
    return 0;
}

bool wifi_mgr_has_ip(void) { return s_state == WIFI_GOT_IP; }
