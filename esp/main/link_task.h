#ifndef LINK_TASK_H
#define LINK_TASK_H

/* Starts the M2.2 echo-responder task on UART1 (GPIO13 TX / GPIO12 RX). */
void link_task_start(void);

/* ---- M2.3 D6: outbound app-frame queue (single cp_session_send site kept
 * inside link_task; callers fill their own buffer, the queue copies). ---- */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Queue one application frame for stop-and-wait send. Drops (logged) when
 * the 8-deep queue is full or the session refuses for reasons other than
 * BUSY (BUSY requeues head-of-line until drained). */
void link_task_send(uint8_t cmd, const uint8_t *pl, size_t len);

/* Stop-and-wait session link state (peer seen within 15 s). */
bool link_task_up(void);

#endif /* LINK_TASK_H */
