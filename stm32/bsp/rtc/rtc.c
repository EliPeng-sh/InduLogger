/* RTC HAL glue: LSI time source, VBAT backup domain, calendar get/set.
 * Workorder §2.1.1 step 4. See rtc.h for lifecycle rules. */
#include "bsp/rtc/rtc.h"

#include <string.h>

#include "stm32f4xx_hal.h"

#include "bsp/rtc/rtc_time_conv.h"

/* Magic in backup register DR0: proves *we* initialized this domain (INITS
 * only proves the domain powered up initialized-by-anyone; after a battery
 * swap the stale INITS could guard a garbage calendar). */
#define RTC_BKP_MAGIC 0x49444C52u /* "IDLR" — InduLogger */

static RTC_HandleTypeDef s_hrtc;
static bool s_inited;
static bool s_backup_valid;

static bool rtc_clk_ready(void)
{
    /* LSI must be running before it can drive the RTC prescalers. */
    uint32_t t0 = HAL_GetTick();
    while (!__HAL_RCC_GET_FLAG(RCC_FLAG_LSIRDY)) {
        if ((HAL_GetTick() - t0) > 100u) { /* wrap-safe diff (pitfall 20) */
            return false;
        }
    }
    return true;
}

bool rtc_init(void)
{
    /* Exit paths: s_inited already true -> re-read validity, keep result. */
    if (s_inited) {
        return true;
    }

    __HAL_RCC_PWR_CLK_ENABLE();
    HAL_PWR_EnableBkUpAccess(); /* DBP: without this every calendar write is a NOP (X2) */

    bool domain_reset = false;
    if (__HAL_RCC_GET_FLAG(RCC_FLAG_PORRST) && !__HAL_RCC_GET_FLAG(RCC_FLAG_BORRST)) {
        /* cold power-up hints only; the authoritative check is the magic below */
        domain_reset = false;
    }
    (void)domain_reset;

    if (!rtc_clk_ready()) {
        return false;
    }

    RCC_PeriphCLKInitTypeDef pc = { 0 };
    pc.PeriphClockSelection = RCC_PERIPHCLK_RTC;
    pc.RTCClockSelection = RCC_RTCCLKSOURCE_LSI; /* D3: no crystal */
    pc.PLLI2S.PLLI2SN = 0; /* unused fields; keep zeroed */
    if (HAL_RCCEx_PeriphCLKConfig(&pc) != HAL_OK) {
        return false;
    }
    __HAL_RCC_RTC_ENABLE();

    s_hrtc.Instance = RTC;
    s_hrtc.Init.HourFormat = RTC_HOURFORMAT_24;
    /* LSI is nominally 32 kHz (CubeMX RCC.LSI_VALUE=32000): 32000/(127+1)/249 ≈ 1.0000 Hz.
     * LSI +-2% drift lands on the calendar; SNTP hourly TIME_SET recalibrates (D5). */
    s_hrtc.Init.AsynchPrediv = 127;
    s_hrtc.Init.SynchPrediv = 249;
    s_hrtc.Init.OutPut = RTC_OUTPUT_DISABLE;
    s_hrtc.Init.OutPutPolarity = RTC_OUTPUT_POLARITY_HIGH;
    s_hrtc.Init.OutPutType = RTC_OUTPUT_TYPE_OPENDRAIN;
    if (HAL_RTC_Init(&s_hrtc) != HAL_OK) {
        return false;
    }

    if (HAL_RTCEx_BKUPRead(&s_hrtc, RTC_BKP_DR0) == RTC_BKP_MAGIC) {
        s_backup_valid = true; /* warm reset: keep calendar, VBAT did its job (A3) */
    } else {
        /* First init since backup-domain loss: default calendar 2000-01-01,
         * flagged invalid until the first TIME_SET lands (X3: never serve a
         * garbage calendar as time). */
        rtc_cal_t def = { .yy = 0, .mo = 1, .md = 1, .hh = 0, .mi = 0, .ss = 0 };
        (void)rtc_set_unix(rtc_cal_to_unix(&def));
        HAL_RTCEx_BKUPWrite(&s_hrtc, RTC_BKP_DR0, RTC_BKP_MAGIC);
        s_backup_valid = false;
    }

    s_inited = true;
    return true;
}

bool rtc_backup_valid(void)
{
    return s_backup_valid;
}

bool rtc_set_unix(uint32_t unix_sec)
{
    if (!s_inited || unix_sec < RTC_EPOCH_MIN || unix_sec > RTC_EPOCH_MAX) {
        return false;
    }

    rtc_cal_t c;
    rtc_unix_to_cal(unix_sec, &c);

    RTC_TimeTypeDef t = { 0 };
    t.Hours = c.hh;
    t.Minutes = c.mi;
    t.Seconds = c.ss;
    /* TimeFormat is only meaningful in 12 h mode; zeroed init is correct for
     * RTC_HOURFORMAT_24 (no RTC_HOURFORMAT12_NONE constant exists in this HAL). */
    t.SubSeconds = 0;
    t.SecondFraction = 0;
    t.DayLightSaving = RTC_DAYLIGHTSAVING_NONE;
    t.StoreOperation = RTC_STOREOPERATION_RESET;

    /* SetTime first, then SetDate: HAL latches both via the same enter/exit
     * init sequence; reversed order loses the seconds tick boundary. */
    if (HAL_RTC_SetTime(&s_hrtc, &t, RTC_FORMAT_BIN) != HAL_OK) {
        return false;
    }

    RTC_DateTypeDef d = { 0 };
    d.Year = c.yy;
    d.Month = c.mo;
    d.Date = c.md;
    d.WeekDay = RTC_WEEKDAY_MONDAY; /* unused by app; HAL requires a value */
    if (HAL_RTC_SetDate(&s_hrtc, &d, RTC_FORMAT_BIN) != HAL_OK) {
        return false;
    }

    s_backup_valid = true; /* a successful write implies a working domain */
    return true;
}

uint32_t rtc_get_unix(void)
{
    if (!s_inited || !s_backup_valid) {
        return 0; /* X3: never serve an uninitialized calendar */
    }

    RTC_TimeTypeDef t = { 0 };
    RTC_DateTypeDef d = { 0 };
    if (HAL_RTC_GetTime(&s_hrtc, &t, RTC_FORMAT_BIN) != HAL_OK) {
        return 0;
    }
    /* F4 quirk: GetTime locks the calendar shadow registers; GetDate must
     * follow every GetTime or the shadow stays locked and time freezes. */
    if (HAL_RTC_GetDate(&s_hrtc, &d, RTC_FORMAT_BIN) != HAL_OK) {
        return 0;
    }

    rtc_cal_t c = {
        .yy = d.Year, .mo = d.Month, .md = d.Date,
        .hh = t.Hours, .mi = t.Minutes, .ss = t.Seconds,
    };
    return rtc_cal_to_unix(&c);
}
