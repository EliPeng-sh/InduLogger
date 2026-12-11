/* InduLogger M2.2 CommTask: stop-and-wait session driver for USART1.
 * Design spec §4.3. This task is the ONLY caller of cp_session_send/tick/feed
 * (stop-and-wait serialization point). Priorities: monitor(4) > sensor(3) >
 * comm(2) > logger(1) — comm must never starve the 1 s IWDG feeder. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"

#include "stm32f4xx_hal.h"

#include "bsp/comm_cfg/comm_cfg.h"
#include "bsp/rtc/rtc.h"
#include "bsp/uart_link/uart_link.h"
#include "middleware/coproc_proto/coproc_proto.h"
#include "middleware/coproc_proto/coproc_session.h"
#include "platform/comm/app_comm.h"

/* CubeMX 6.12 keeps the UART handles in main.c (no usart.h pair). */
extern UART_HandleTypeDef huart1;
extern UART_HandleTypeDef huart2;

#define COMM_PERIOD_MS   50u    /* << 500 ms ACK timeout: honest retransmits */
#define COMM_STAT_MS     10000u
#define COMM_BOOT_TICKS  20u    /* first PING after 20 × 50 ms loops */
#define COMM_TXQ_DEPTH   4u
#define COMM_TX_TIMEOUT  100u   /* ms; 520 B @115200 ~ 45 ms worst case */
#define COMM_TASK_STACK  1024u  /* words; session/frame state is static */

typedef struct {
    uint8_t  cmd;
    uint16_t len;
    uint8_t  pl[CP_PAYLOAD_MAX];
} comm_txq_item_t;

/* All protocol state static, never on the task stack (spec §4.3). */
static cp_session_t s_sess;
static cp_frame_t   s_in;
static uint8_t      s_rx[CP_FRAME_MAX];
static uint8_t      s_ack[10];
static uint8_t      s_txbuf[CP_FRAME_MAX];
static QueueHandle_t s_txq;
static volatile uint32_t s_time_unix;
static volatile bool     s_time_valid;
static uint32_t       s_orr;    /* ring overruns observed by this task */
static comm_txq_item_t s_item;  /* static: 516 B frame object never on stack
                                 * (final review, Important #4; single-owner
                                 * task context, same pattern as s_in) */

/* Console line assembly state: one byte per 50 ms CommTask pass from the
 * ST-LINK VCP. Worst-case command "wifi <31> <64> [<64> [<5>]]" needs
 * 5+31+1+64+1+64+1+5 = 172 chars + NUL; 192 leaves margin. A shorter
 * buffer would silently truncate a max-length password into a garbled
 * credential sent to the ESP. */
#define CONSOLE_LINE_MAX 192u
static char    s_line[CONSOLE_LINE_MAX];
static uint8_t s_line_len;

/* Dispatch one completed console line (M2.3 §2.1.4 step 2, S4-S6). */
static void console_dispatch(const char *line)
{
    if (strcmp(line, "p") == 0) {
        (void)app_comm_send(CP_CMD_PING, (const uint8_t *)"abc", 3);
        return;
    }
    if (strcmp(line, "time?") == 0) {
        /* S11 X1 precision drift probe: RTC unix vs wall clock at t0/t1h/t2h/t4h. */
        printf("[comm] RTC unix=%lu backup_valid=%d\r\n",
               (unsigned long)rtc_get_unix(), rtc_backup_valid() ? 1 : 0);
        return;
    }
    if (strcmp(line, "wifi?") == 0) {
        /* Query ESP for the stored config; echo comes back as 0x30. */
        cp_status_t st = app_comm_send(CP_CMD_WIFI_CONFIG_GET, NULL, 0);
        printf("[comm] wifi query sent st=%d (echo arrives as CFG ack)\r\n",
               (int)st);
        return;
    }
    char ssid[COMMF_SSID_MAX + 1u];
    char pass[COMMF_PASS_MAX + 1u];
    char broker[COMMF_BROKER_MAX + 1u];
    unsigned port = 0u;
    int got = sscanf(line, "wifi %31s %64s %64s %5u",
                     ssid, pass, broker, &port);
    if (got >= 2) {
        wifi_cfg_t cfg;
        comm_cfg_fill(&cfg, ssid, pass,
                      (got >= 3) ? broker : "",
                      (uint16_t)port);
        uint8_t buf[COMMF_CFG_MAX];
        int n = comm_cfg_build(&cfg, buf, sizeof(buf));
        if (n < 0) {
            printf("[comm] wifi cfg build refused\r\n");
            return;
        }
        cp_status_t st = app_comm_send(CP_CMD_WIFI_CONFIG_SET, buf, (size_t)n);
        printf("[comm] wifi cfg sent ssid='%s' pass=*** st=%d\r\n",
               cfg.ssid, (int)st);
        return;
    }
    printf("commands: p | time? | wifi? | wifi <ssid> <pass> [<broker> [<port>]]\r\n");
}

/* Non-blocking line reader: builds a line one byte per CommTask pass
 * (115200 VCP human typing needs no faster drain). Handles CR/LF ends,
 * backspace/DEL erase, drops NULs. Calls dispatch on line completion.
 * Idle timeout: a line left unterminated for >2 s (typed "wifi?" without
 * Enter, or a burst-injected line whose tail was lost to RDR overrun —
 * board-verified 2026-12-10) is discarded, so the NEXT command starts
 * clean instead of being silently prefixed by the stale fragment. */
static void console_line_step(void)
{
    static uint32_t last_rx_tick;
    const uint32_t now = HAL_GetTick();
    if (s_line_len > 0u && (uint32_t)(now - last_rx_tick) > 2000u) {
        s_line_len = 0u; /* stale fragment: flush (wrap-safe subtract) */
    }
    uint8_t c;
    if (HAL_UART_Receive(&huart2, &c, 1, 0) != HAL_OK) {
        return;
    }
    last_rx_tick = now;
    if (c == '\r' || c == '\n') {
        if (s_line_len > 0u) {
            s_line[s_line_len] = '\0';
            console_dispatch(s_line);
            s_line_len = 0u;
        }
        return;
    }
    if (c == 0x08u || c == 0x7Fu) {
        if (s_line_len > 0u) {
            s_line_len--;
        }
        return;
    }
    if (c == 0u || c >= 0x80u) {
        return; /* stray framing bytes, not printable console input */
    }
    if (s_line_len < (CONSOLE_LINE_MAX - 1u)) {
        s_line[s_line_len++] = (char)c;
    }
}

void app_comm_task(void *arg)
{
    (void)arg;
    s_txq = xQueueCreate(COMM_TXQ_DEPTH, sizeof(comm_txq_item_t));
    configASSERT(s_txq != NULL);

    TickType_t last_wake = xTaskGetTickCount();
    const uint32_t t0 = HAL_GetTick();
    uint32_t boot_wait = COMM_BOOT_TICKS; /* first PING ~1 s after boot */
    uint32_t next_stat = t0 + COMM_STAT_MS;
    cp_link_state_t last_link;

    cp_session_init(&s_sess, t0);
    last_link = s_sess.link;

    for (;;) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(COMM_PERIOD_MS));
        const uint32_t now = HAL_GetTick();

        /* 1. RX: drain ring -> streaming parser (one frame per feed call). */
        bool overrun = false;
        size_t n = uart_link_read(s_rx, sizeof(s_rx), &overrun);
        if (overrun) {
            s_orr++;
        }
        size_t off = 0;
        while (off < n) {
            size_t consumed = 0;
            size_t ack_len = 0;
            memset(&s_in, 0, sizeof(s_in));
            cp_status_t st = cp_session_feed(&s_sess, s_rx + off, n - off,
                                             now, &s_in, &consumed,
                                             s_ack, sizeof(s_ack), &ack_len);
            if (st == CP_ERR_NO_FRAME || consumed == 0) {
                break;
            }
            off += consumed;
            if (ack_len > 0) {
                HAL_UART_Transmit(&huart1, s_ack, (uint16_t)ack_len,
                                  COMM_TX_TIMEOUT);
            }
            if (s_in.cmd == CP_CMD_PING) {
                /* R9: STM32 never re-echoes; log only. */
                printf("[comm] PING echo seq=%u len=%u\r\n",
                       (unsigned)s_in.seq, (unsigned)s_in.len);
            } else if (s_in.cmd == CP_CMD_TIME_SET && s_in.len == 4u) {
                s_time_unix = ((uint32_t)s_in.payload[0] << 24) |
                              ((uint32_t)s_in.payload[1] << 16) |
                              ((uint32_t)s_in.payload[2] << 8) |
                              ((uint32_t)s_in.payload[3]);
                s_time_valid = true;
                printf("[comm] TIME_SET unix=%lu\r\n",
                       (unsigned long)s_time_unix);
                /* M2.3 A3: land the SNTP time in the RTC backup domain.
                 * rtc_set_unix refuses sub-2000 timestamps; RAM copy stays
                 * authoritative for app_comm_time() either way. */
                if (rtc_set_unix(s_time_unix)) {
                    printf("[comm] TIME_SET -> RTC ok (backup_valid=%d)\r\n",
                           rtc_backup_valid() ? 1 : 0);
                } else {
                    printf("[comm] TIME_SET -> RTC refused\r\n");
                }
            } else if (s_in.cmd == CP_CMD_WIFI_CONFIG_SET && s_in.len >= 6u) {
                /* 0x31 echo comes back as a 0x30 frame (spec §1.4). */
                wifi_cfg_t cfg;
                if (comm_cfg_parse(s_in.payload, s_in.len, &cfg) > 0) {
                    printf("[comm] CFG ack ssid='%s' pass=%s broker='%s' port=%u\r\n",
                           cfg.ssid, cfg.pass, cfg.broker, (unsigned)cfg.port);
                } else {
                    printf("[comm] CFG ack malformed len=%u\r\n",
                           (unsigned)s_in.len);
                }
            } else if (s_in.cmd == CP_CMD_NET_STATUS && s_in.len == 4u) {
                /* 0x40: {wifi_state, rssi_s1, broker_state, rsvd} §1.4. */
                printf("[comm] NET wifi_state=%u rssi=%d broker_state=%u\r\n",
                       (unsigned)s_in.payload[0], (int8_t)s_in.payload[1],
                       (unsigned)s_in.payload[2]);
            } else if (s_in.cmd != 0u) {
                printf("[comm] RX cmd=0x%02X len=%u\r\n",
                       (unsigned)s_in.cmd, (unsigned)s_in.len);
            }
        }

        /* 2. TX queue: the only cp_session_send call site. */
        if (xQueueReceive(s_txq, &s_item, 0) == pdTRUE) {
            size_t out_len = 0;
            cp_status_t st = cp_session_send(&s_sess, s_item.cmd, s_item.pl,
                                             s_item.len, now, s_txbuf,
                                             sizeof(s_txbuf), &out_len);
            if (st == CP_OK) {
                HAL_UART_Transmit(&huart1, s_txbuf, (uint16_t)out_len,
                                  COMM_TX_TIMEOUT);
            } else {
                /* Never drop silently (final review, Important #1): a frame
                 * dequeued but refused (CP_ERR_BUSY while another is pending)
                 * is logged. Requeueing is deliberately NOT done: stop-and-wait
                 * ordering would replay it after a newer frame anyway. */
                printf("[comm] tx drop cmd=0x%02X st=%d\r\n",
                       (unsigned)s_item.cmd, (int)st);
            }
        }

        /* 3. Session tick: heartbeat + retransmit + link supervision.
         * Wrap-safe: HAL_GetTick is a 32-bit ms counter (pitfall 20) —
         * all deadline compares here are library-internal (subtraction
         * based); app-level timing uses only vTaskDelayUntil periods. */
        size_t tick_len = 0;
        if (cp_session_tick(&s_sess, now, s_txbuf, sizeof(s_txbuf),
                            &tick_len) == CP_OK) {
            HAL_UART_Transmit(&huart1, s_txbuf, (uint16_t)tick_len,
                              COMM_TX_TIMEOUT);
        }

        /* 4. Console on ST-LINK VCP: line-oriented commands (M2.3 §2.1.4).
         * HAL_UART_Receive returns HAL_OK on success — a '== 1' comparison
         * was wrong (1 == HAL_ERROR), caught by board test in M2.2. */
        console_line_step();

        /* 5. Boot PING: counted in RTOS loop iterations (20 × 50 ms), not
         * via HAL_GetTick — immune to any ms-clock fast-forward storm. */
        if (boot_wait > 0u) {
            boot_wait--;
            if (boot_wait == 0u) {
                (void)app_comm_send(CP_CMD_PING, (const uint8_t *)"abc", 3);
            }
        }

        /* 6. Link edge + 10 s counter line. */
        if (s_sess.link != last_link) {
            last_link = s_sess.link;
            printf("[comm] link %s\r\n",
                   (last_link == CP_LINK_UP) ? "UP" : "DOWN");
        }
        if ((int32_t)(now - next_stat) >= 0) {
            next_stat = now + COMM_STAT_MS;
            printf("[comm] tx=%lu acked=%lu retry=%lu fault=%lu rx=%lu "
                   "dup=%lu crc=%lu orr=%lu evd=%lu rmm=%lu\r\n",
                   (unsigned long)s_sess.tx_frames,
                   (unsigned long)s_sess.tx_acked,
                   (unsigned long)s_sess.tx_retries,
                   (unsigned long)s_sess.tx_faults,
                   (unsigned long)s_sess.rx_frames,
                   (unsigned long)s_sess.rx_dup,
                   (unsigned long)s_sess.rx_crc_err,
                   (unsigned long)s_orr,
                   (unsigned long)uart_link_ev_drop(),
                   (unsigned long)uart_link_rearm_count());
        }
    }
}

cp_status_t app_comm_send(uint8_t cmd, const uint8_t *payload, size_t len)
{
    if (len > CP_PAYLOAD_MAX) {
        return CP_ERR_LEN;
    }
    /* Static scratch, never caller-stack (final review, Important #4). M2.3
     * D7/C12: logger task now calls this concurrently with CommTask, so the
     * fill+enqueue pair is guarded by a critical section (fill then queue
     * copy must be atomic; no printf/UART inside the section). */
    static comm_txq_item_t item;
    taskENTER_CRITICAL();
    item.cmd = cmd;
    item.len = (uint16_t)len;
    if (len > 0 && payload != NULL) {
        memcpy(item.pl, payload, len);
    }
    BaseType_t sent = pdFALSE;
    if (s_txq != NULL) {
        sent = xQueueSend(s_txq, &item, 0);
    }
    taskEXIT_CRITICAL();
    if (sent != pdTRUE) {
        return CP_ERR_BUF; /* queue full: visible, never silently dropped */
    }
    return CP_OK;
}

uint32_t app_comm_time(void)
{
    return (uint32_t)s_time_unix;
}

bool app_comm_time_valid(void)
{
    return (bool)s_time_valid;
}
