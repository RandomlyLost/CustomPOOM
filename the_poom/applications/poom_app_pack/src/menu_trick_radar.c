// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/*
 * THE TRICK > RADAR
 *
 * Lists nearby Wi-Fi access points or BLE devices and estimates how far away and in which
 * direction they are. One antenna cannot measure direction, so the user turns around once with
 * the POOM held in front: their body blocks signals from behind, and trick_bearing_fit() finds
 * the direction in which the signal peaks. Devices without a direction yet are drawn as a dotted
 * ring at their estimated distance.
 *
 * The LEDs are a signal meter for the selected device, so it can be followed without looking at
 * the screen: more LEDs mean a stronger signal.
 *
 * Addresses heard on an earlier visit raise the SEEN BEFORE alert, which also flashes the LEDs blue,
 * when TRICK_SEEN_ENABLED is set.
 */

#include "menu_trick.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Arduboy2.h"
#include "bsp_pong.h"
#include "buzzer.h"
#include "esp_gap_ble_api.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "poom_ble_scan.h"
#include "poom_led_rainbow.h"
#include "poom_wifi_ctrl.h"
#include "trick_core.h"
#include "trick_motion.h"
#include "trick_seen.h"
#include "trick_ui.h"
#include "trick_wifi.h"
#include "ws2812.h"

#define RADAR_MAX_DEV      (64U)
#define RADAR_WORK_STACK   (4608U)
#define RADAR_WORK_PRIO    (4U)
#define RADAR_TICK_MS      (100U)
#define RADAR_STALE_MS     (15000U)
#define RADAR_SAVE_MS      (60000U)
#define RADAR_ALERT_MS     (2500U)

#define LED_RESOLUTION     (10 * 1000 * 1000)
#define LED_BRIGHTNESS     (64U)
#define LED_FLASH_MS       (250U)    /* half a flash: two flashes a second */
#define LED_REFRESH_MS     (1000U)   /* repairs a frame that radio activity garbled */

#define RADAR_CX           (27)
#define RADAR_CY           (31)
#define RADAR_R            (22)
#define RADAR_RANGE_M      (50.0f)
#define PANEL_X            (54)

typedef struct
{
    uint8_t addr[6];
    uint8_t kind;
    uint8_t channel;
    bool rotates;       /* BLE privacy address: not worth remembering */
    bool noted;         /* the address memory has been asked */
    uint16_t earlier;   /* earlier visits that heard it */
    float rssi;
    uint32_t last_ms;
    char name[17];
    trick_bearing_t bearing;
} radar_dev_t;

typedef struct
{
    SemaphoreHandle_t lock;
    radar_dev_t dev[RADAR_MAX_DEV];
    uint8_t count;
    volatile trick_kind_t kind;
    volatile bool locked;
    volatile bool stop;
    volatile bool worker_done;
    volatile bool radio_error;
    int sel;            /* index into dev, -1 = none */
    bool user_picked;   /* stop following the strongest device */
    uint8_t lock_addr[6];
    uint8_t lock_channel;
    /* alert (guarded by lock) */
    char alert_name[17];
    uint16_t alert_earlier;
    uint16_t alert_more;
    uint32_t alert_ms;  /* 0 = none */
    bool alert_beep;
} radar_t;

static radar_t *s_r;

static uint32_t now_ms_(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000LL) | 1U;
}

/* ---- Device table (radio callbacks) ---- */

static bool fresh_(const radar_dev_t *d, uint32_t now)
{
    return (now - d->last_ms) < RADAR_STALE_MS;
}

static radar_dev_t *slot_for_(radar_t *r, trick_kind_t kind, const uint8_t addr[6], uint32_t now)
{
    int victim = -1;
    for(uint8_t i = 0U; i < r->count; ++i)
    {
        radar_dev_t *d = &r->dev[i];
        if((d->kind == (uint8_t)kind) && (memcmp(d->addr, addr, 6U) == 0)) return d;
        if((i != r->sel) && !fresh_(d, now) && ((victim < 0) || (d->last_ms < r->dev[victim].last_ms))) victim = i;
    }
    if(r->count < RADAR_MAX_DEV) victim = r->count++;
    if(victim < 0) return NULL;
    (void)memset(&r->dev[victim], 0, sizeof(r->dev[victim]));
    (void)memcpy(r->dev[victim].addr, addr, 6U);
    r->dev[victim].kind = (uint8_t)kind;
    return &r->dev[victim];
}

static void heard_(trick_kind_t kind, const uint8_t addr[6], uint8_t channel, int rssi,
                   const char *name, size_t name_len, bool rotates, float smooth)
{
    radar_t *r = s_r;
    /* Never hold up the radio stack: another reading follows soon. */
    if((r == NULL) || r->stop || (xSemaphoreTake(r->lock, pdMS_TO_TICKS(5U)) != pdTRUE)) return;

    const uint32_t now = now_ms_();
    radar_dev_t *d = slot_for_(r, kind, addr, now);
    if(d != NULL)
    {
        const bool first = d->last_ms == 0U;
        d->rssi = (first || !fresh_(d, now)) ? (float)rssi : (d->rssi + (smooth * ((float)rssi - d->rssi)));
        d->last_ms = now;
        d->channel = channel;
        d->rotates = rotates;
        if((d->name[0] == '\0') && (name_len > 0U)) trick_clean_name(d->name, sizeof(d->name), name, name_len);
        if(trick_motion_state() == TRICK_MOTION_READY)
        {
            trick_bearing_add(&d->bearing, trick_motion_heading(), (float)rssi, (now / 1000U) + 1U);
        }
        if(!d->noted && !rotates)
        {
            const bool alert = trick_seen_note(kind, addr, d->name, &d->earlier, &d->noted);
            if(alert)
            {
                if(r->alert_ms != 0U)
                {
                    ++r->alert_more;
                }
                else
                {
                    if(d->name[0] != '\0') (void)snprintf(r->alert_name, sizeof(r->alert_name), "%s", d->name);
                    else (void)snprintf(r->alert_name, sizeof(r->alert_name), "%02X%02X%02X%02X%02X%02X",
                                        addr[0], addr[1], addr[2], addr[3], addr[4], addr[5]);
                    r->alert_earlier = d->earlier;
                    r->alert_more = 0U;
                    r->alert_ms = now;
                    r->alert_beep = true;
                }
            }
        }
    }
    (void)xSemaphoreGive(r->lock);
}

static void on_ap_(const wifi_ap_record_t *ap)
{
    heard_(TRICK_KIND_WIFI, ap->bssid, ap->primary, ap->rssi, (const char *)ap->ssid,
           strnlen((const char *)ap->ssid, sizeof(ap->ssid)), false, 0.4f);
}

static void on_ble_(const esp_ble_gap_cb_param_t *p)
{
    if((p == NULL) || (p->scan_rst.search_evt != ESP_GAP_SEARCH_INQ_RES_EVT)) return;
    uint8_t len = 0U;
    uint8_t *adv = (uint8_t *)p->scan_rst.ble_adv;
    uint8_t *name = esp_ble_resolve_adv_data(adv, ESP_BLE_AD_TYPE_NAME_CMPL, &len);
    if((name == NULL) || (len == 0U)) name = esp_ble_resolve_adv_data(adv, ESP_BLE_AD_TYPE_NAME_SHORT, &len);
    const bool random = (p->scan_rst.ble_addr_type == BLE_ADDR_TYPE_RANDOM) ||
                        (p->scan_rst.ble_addr_type == BLE_ADDR_TYPE_RPA_RANDOM);
    heard_(TRICK_KIND_BLE, p->scan_rst.bda, 0U, p->scan_rst.rssi, (const char *)name, (name != NULL) ? len : 0U,
           trick_ble_addr_rotates(random, p->scan_rst.bda), 0.2f);
}

/* Locked on an access point: its own beacons arrive about ten times a second. */
static void on_beacon_(void *buf, wifi_promiscuous_pkt_type_t type)
{
    const wifi_promiscuous_pkt_t *pkt = buf;
    radar_t *r = s_r;
    if((r == NULL) || (type != WIFI_PKT_MGMT) || (pkt->rx_ctrl.sig_len < 24U) || (pkt->payload[0] != 0x80U) ||
       (memcmp(&pkt->payload[10], r->lock_addr, 6U) != 0))
    {
        return;
    }
    heard_(TRICK_KIND_WIFI, r->lock_addr, r->lock_channel, pkt->rx_ctrl.rssi, NULL, 0U, false, 0.1f);
}

/* ---- Radio worker: the only task that starts and stops radios or writes the memory ---- */

typedef enum
{
    RADIO_OFF = 0,
    RADIO_SCAN,
    RADIO_BEACON,
    RADIO_BLE,
} radio_t;

static radio_t radio_switch_(radar_t *r, radio_t from, radio_t to)
{
    bool ok = true;
    if(from == RADIO_BEACON)
    {
        (void)poom_wifi_ctrl_set_promiscuous(false);
        (void)poom_wifi_ctrl_set_promiscuous_rx_cb(NULL);
    }
    if(from == RADIO_BLE)
    {
        poom_ble_scan_register_cb(NULL);
        (void)poom_ble_scan_stop();
    }
    const bool had_wifi = (from == RADIO_SCAN) || (from == RADIO_BEACON);
    const bool want_wifi = (to == RADIO_SCAN) || (to == RADIO_BEACON);
    if(had_wifi && !want_wifi) trick_wifi_stop();
    if(want_wifi && !had_wifi) ok = trick_wifi_start();

    if(ok && (to == RADIO_BEACON))
    {
        const wifi_promiscuous_filter_t filter = {.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT};
        (void)esp_wifi_set_promiscuous_filter(&filter);
        (void)poom_wifi_ctrl_set_promiscuous_rx_cb(on_beacon_);
        ok = (poom_wifi_ctrl_set_promiscuous(true) == ESP_OK) &&
             (esp_wifi_set_channel(r->lock_channel, WIFI_SECOND_CHAN_NONE) == ESP_OK);
    }
    if(to == RADIO_BLE)
    {
        poom_ble_scan_set_uart_forward_enabled(false);
        poom_ble_scan_set_scan_type(BLE_SCAN_TYPE_ACTIVE);
        poom_ble_scan_set_filter_type(BLE_SCAN_FILTER_ALLOW_ALL);
        poom_ble_scan_register_cb(on_ble_);
        ok = poom_ble_scan_start() == ESP_OK;
    }
    r->radio_error = !ok;
    return to;
}

static void radar_worker_(void *arg)
{
    radar_t *r = arg;
    radio_t radio = RADIO_OFF;
    uint32_t saved_ms = now_ms_();

    while(!r->stop)
    {
        const radio_t want = (r->kind == TRICK_KIND_BLE) ? RADIO_BLE : r->locked ? RADIO_BEACON : RADIO_SCAN;
        if(radio != want) radio = radio_switch_(r, radio, want);
        if((radio == RADIO_SCAN) && !r->radio_error) trick_wifi_scan_next(on_ap_);
        else vTaskDelay(pdMS_TO_TICKS(50U));
        if((now_ms_() - saved_ms) > RADAR_SAVE_MS)
        {
            trick_seen_save();
            saved_ms = now_ms_();
        }
    }
    (void)radio_switch_(r, radio, RADIO_OFF);
    r->worker_done = true;
    vTaskDelete(NULL);
}

/* ---- Screen ---- */

/* Next device by signal strength: dir +1 = weaker, -1 = stronger, 0 = strongest. */
static int pick_(const radar_t *r, int dir, uint32_t now)
{
    int best = -1;
    for(int i = 0; i < r->count; ++i)
    {
        const radar_dev_t *d = &r->dev[i];
        if((d->kind != (uint8_t)r->kind) || !fresh_(d, now) || (i == r->sel && dir != 0)) continue;
        if((dir != 0) && (r->sel >= 0))
        {
            const radar_dev_t *cur = &r->dev[r->sel];
            const bool weaker = (d->rssi < cur->rssi) || ((d->rssi == cur->rssi) && (i > r->sel));
            if(weaker != (dir > 0)) continue;
        }
        if((best < 0) || ((dir > 0 || dir == 0) ? (d->rssi > r->dev[best].rssi) : (d->rssi < r->dev[best].rssi))) best = i;
    }
    return (best < 0) ? r->sel : best;
}

static float radius_(float metres)
{
    const float f = logf(1.0f + metres) / logf(1.0f + RADAR_RANGE_M);
    return (float)RADAR_R * ((f > 1.0f) ? 1.0f : f);
}

static void dot_(float cx, float cy, uint8_t size)
{
    const int16_t x = (int16_t)lroundf(cx) - (size / 2), y = (int16_t)lroundf(cy) - (size / 2) + TRICK_UI_LIFT;
    poom_arduboy_fill_rect(x, y, size, size, WHITE);
}

static void draw_scope_(const radar_t *r, uint32_t now)
{
    const float heading = trick_motion_heading();
    const uint32_t now_s = (now / 1000U) + 1U;
    const float sweep = (float)(now % 3000U) * (2.0f * 3.14159265f / 3000.0f);

    poom_arduboy_draw_circle(RADAR_CX, RADAR_CY + TRICK_UI_LIFT, RADAR_R, WHITE);
    for(int i = 0; i < 8; ++i)
    {
        /* 10 m mark */
        const float a = (float)i * 0.785398f, q = radius_(10.0f);
        dot_(RADAR_CX + (q * sinf(a)), RADAR_CY - (q * cosf(a)), 1U);
    }
    poom_arduboy_draw_line(RADAR_CX, RADAR_CY + TRICK_UI_LIFT, (int16_t)(RADAR_CX + (RADAR_R * sinf(sweep))),
                           (int16_t)(RADAR_CY + TRICK_UI_LIFT - (RADAR_R * cosf(sweep))), WHITE);

    for(int i = 0; i < r->count; ++i)
    {
        const radar_dev_t *d = &r->dev[i];
        float dir;
        if((d->kind != (uint8_t)r->kind) || !fresh_(d, now) || (r->locked && (i != r->sel))) continue;
        const float q = radius_(trick_distance_m(r->kind, d->channel, d->rssi));
        if(trick_bearing_fit(&d->bearing, now_s, &dir))
        {
            const float a = (dir - heading) * 3.14159265f / 180.0f;
            const float x = RADAR_CX + (q * sinf(a)), y = RADAR_CY - (q * cosf(a));
            dot_(x, y, (i == r->sel) ? 4U : 2U);
            if((i == r->sel) && ((now / 300U) & 1U))
            {
                poom_arduboy_draw_circle((int16_t)lroundf(x), (int16_t)lroundf(y) + TRICK_UI_LIFT, 4, WHITE);
            }
        }
        else if(i == r->sel)
        {
            for(int k = 0; k < 24; ++k)
            {
                const float a = (float)k * 0.2617994f;
                dot_(RADAR_CX + (q * sinf(a)), RADAR_CY - (q * cosf(a)), 1U);
            }
        }
    }
}

static void draw_panel_(const radar_t *r, uint32_t now)
{
    char line[24];
    uint8_t nearby = 0U;

    for(int i = 0; i < r->count; ++i)
    {
        if((r->dev[i].kind == (uint8_t)r->kind) && fresh_(&r->dev[i], now)) ++nearby;
    }
    if(r->radio_error)
    {
        trick_ui_text(PANEL_X, 24, "RADIO ERROR");
        return;
    }
    if(r->sel < 0)
    {
        trick_ui_text(PANEL_X, 24, "SEARCHING...");
        return;
    }

    const radar_dev_t *d = &r->dev[r->sel];
    float dir;
    if(d->name[0] != '\0') trick_ui_text_clip(PANEL_X, 9, d->name);
    else
    {
        (void)snprintf(line, sizeof(line), "%02X%02X%02X%02X%02X%02X", d->addr[0], d->addr[1], d->addr[2],
                       d->addr[3], d->addr[4], d->addr[5]);
        trick_ui_text(PANEL_X, 9, line);
    }

    if(!fresh_(d, now)) (void)snprintf(line, sizeof(line), "SIGNAL LOST");
    else (void)snprintf(line, sizeof(line), "EST %d M %dDBM", (int)lroundf(trick_distance_m(r->kind, d->channel, d->rssi)),
                        (int)lroundf(d->rssi));
    trick_ui_text(PANEL_X, 17, line);

    const trick_motion_state_t motion = trick_motion_state();
    const uint32_t now_s = (now / 1000U) + 1U;
    if(motion == TRICK_MOTION_ERROR) trick_ui_text(PANEL_X, 25, "NO MOTION SENSOR");
    else if(motion != TRICK_MOTION_READY) trick_ui_text(PANEL_X, 25, "HOLD STILL...");
    else if(trick_bearing_fit(&d->bearing, now_s, &dir)) trick_ui_text(PANEL_X, 25, trick_ui_side(dir - trick_motion_heading()));
    else
    {
        const unsigned pct = (100U * trick_bearing_coverage(&d->bearing, now_s)) / TRICK_BEARING_BINS;
        if(pct >= 95U) (void)snprintf(line, sizeof(line), "NO CLEAR DIRECTION");
        else (void)snprintf(line, sizeof(line), "TURN AROUND %u%%", pct);
        trick_ui_text(PANEL_X, 25, line);
    }

    int16_t y = 33;
#if TRICK_SEEN_ENABLED
    if(d->rotates) (void)snprintf(line, sizeof(line), "CHANGING ADDRESS");
    else if(!d->noted || (trick_seen_table()->entries == NULL)) (void)snprintf(line, sizeof(line), "NO SD: NO MEMORY");
    else if(d->earlier == 0U) (void)snprintf(line, sizeof(line), "NEW ADDRESS");
    else (void)snprintf(line, sizeof(line), "SEEN %u TIME%s", (unsigned)d->earlier, (d->earlier == 1U) ? "" : "S");
    trick_ui_text(PANEL_X, y, line);
    y = 41;
#endif

    if(d->kind == TRICK_KIND_WIFI) (void)snprintf(line, sizeof(line), "CHANNEL %u", (unsigned)d->channel);
    else (void)snprintf(line, sizeof(line), "BLUETOOTH LE");
    trick_ui_text(PANEL_X, y, line);
    (void)snprintf(line, sizeof(line), "%u NEARBY", (unsigned)nearby);
    trick_ui_text(PANEL_X, (int16_t)(y + 7), line);
}

static void draw_alert_(const radar_t *r)
{
    char line[24];
    poom_arduboy_fill_rect(10, 14 + TRICK_UI_LIFT, 108, 34, BLACK);
    poom_arduboy_draw_rect(10, 14 + TRICK_UI_LIFT, 108, 34, WHITE);
    poom_arduboy_set_text_size(1);
    poom_arduboy_set_cursor(28, 17 + TRICK_UI_LIFT);
    (void)poom_arduboy_print("SEEN BEFORE!");
    trick_ui_text(15, 28, r->alert_name);
    if(r->alert_more > 0U) (void)snprintf(line, sizeof(line), "AND %u MORE", (unsigned)r->alert_more);
    else (void)snprintf(line, sizeof(line), "ON %u EARLIER VISIT%s", (unsigned)r->alert_earlier, (r->alert_earlier == 1U) ? "" : "S");
    trick_ui_text(15, 38, line);
}

/* ---- LED meter ---- */

typedef struct
{
    ws2812_strip_t strip;
    bool ok;
    uint8_t lit;        /* meter level, kept through an alert */
    bool blue;          /* what the last frame showed */
    uint8_t sent;
    uint32_t sent_ms;   /* 0 = nothing sent yet */
} leds_t;

static void leds_open_(leds_t *l)
{
    (void)memset(l, 0, sizeof(*l));
    (void)poom_led_rainbow_deinit();
    l->ok = ws2812_init(&l->strip, PIN_NUM_WS2812, PIN_NUM_LEDS, false, LED_RESOLUTION) == ESP_OK;
    if(l->ok) ws2812_set_brightness(&l->strip, LED_BRIGHTNESS);
}

static void leds_close_(leds_t *l)
{
    if(l->ok)
    {
        ws2812_clear(&l->strip);
        (void)ws2812_show(&l->strip);
        ws2812_deinit(&l->strip);
    }
    poom_led_rainbow_init();
}

/* @p alert_age_ms is only used while @p alert is set. */
static void leds_update_(leds_t *l, bool alert, uint32_t alert_age_ms, uint32_t now)
{
    const bool blue = alert && (((alert_age_ms / LED_FLASH_MS) & 1U) == 0U);
    const uint8_t count = alert ? (blue ? PIN_NUM_LEDS : 0U) : l->lit;

    if(!l->ok) return;
    if((l->sent_ms != 0U) && (blue == l->blue) && (count == l->sent) && ((now - l->sent_ms) < LED_REFRESH_MS)) return;

    ws2812_clear(&l->strip);
    for(uint8_t i = 0U; i < count; ++i)
    {
        /* Red, yellow, then green as the signal grows. */
        if(blue) ws2812_set_pixel(&l->strip, i, 0U, 0U, 255U, 0U);
        else ws2812_set_pixel(&l->strip, i, (i < 6U) ? 255U : 0U, (i < 3U) ? 0U : (i < 6U) ? 160U : 255U, 0U, 0U);
    }
    (void)ws2812_show(&l->strip);
    l->blue = blue;
    l->sent = count;
    l->sent_ms = now;
}

static void radar_task_(void *arg)
{
    radar_t *r;
    leds_t leds;
    bool running = true;
    (void)arg;

    r = heap_caps_calloc(1U, sizeof(*r), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if(r != NULL) r->lock = xSemaphoreCreateMutex();
    if((r == NULL) || (r->lock == NULL))
    {
        free(r);
        trick_ui_message("RADAR", "NOT ENOUGH MEMORY", "");
        while(trick_ui_button(1000U) != BUTTON_B) {}
        trick_ui_leave();
        return;
    }
    r->sel = -1;
    trick_ui_message("RADAR", "HOLD STILL A MOMENT", "THEN TURN AROUND SLOWLY");
#if TRICK_SEEN_ENABLED
    (void)trick_seen_open(true);
#endif
    (void)trick_motion_start();
    buzzer_init(PIN_NUM_BUZZER);
    leds_open_(&leds);
    s_r = r;
    if(xTaskCreate(radar_worker_, "trick_radar", RADAR_WORK_STACK, r, RADAR_WORK_PRIO, NULL) != pdPASS)
    {
        r->worker_done = true;
        r->radio_error = true;
    }

    while(running)
    {
        const uint8_t button = trick_ui_button(RADAR_TICK_MS);
        bool beep;

        (void)xSemaphoreTake(r->lock, portMAX_DELAY);
        const uint32_t now = now_ms_();
        if((r->alert_ms != 0U) && ((now - r->alert_ms) > RADAR_ALERT_MS)) r->alert_ms = 0U;

        if((button != TRICK_UI_NONE) && (r->alert_ms != 0U) && (button != BUTTON_B)) r->alert_ms = 0U;
        else if(button == BUTTON_B)
        {
            if(r->locked) r->locked = false;
            else running = false;
        }
        else if((button == BUTTON_A) && r->locked) r->locked = false;
        else if((button == BUTTON_A) && (r->sel >= 0))
        {
            (void)memcpy(r->lock_addr, r->dev[r->sel].addr, 6U);
            r->lock_channel = r->dev[r->sel].channel;
            r->user_picked = true;
            r->locked = true;
        }
        else if(!r->locked && ((button == BUTTON_UP) || (button == BUTTON_DOWN)))
        {
            r->sel = pick_(r, (button == BUTTON_DOWN) ? 1 : -1, now);
            r->user_picked = true;
        }
        else if(!r->locked && ((button == BUTTON_LEFT) || (button == BUTTON_RIGHT)))
        {
            r->kind = (r->kind == TRICK_KIND_WIFI) ? TRICK_KIND_BLE : TRICK_KIND_WIFI;
            r->sel = -1;
            r->user_picked = false;
        }

        if(!r->locked)
        {
            if((r->sel >= 0) && !fresh_(&r->dev[r->sel], now))
            {
                r->sel = -1;
                r->user_picked = false;
            }
            if(!r->user_picked)
            {
                r->sel = -1;
                r->sel = pick_(r, 0, now);
            }
        }

        poom_arduboy_clear();
        draw_scope_(r, now);
        draw_panel_(r, now);
        if(r->alert_ms != 0U) draw_alert_(r);
        beep = r->alert_beep;
        r->alert_beep = false;
        const radar_dev_t *d = (r->sel >= 0) ? &r->dev[r->sel] : NULL;
        leds.lit = ((d != NULL) && fresh_(d, now)) ? trick_signal_leds(r->kind, d->rssi, PIN_NUM_LEDS, leds.lit) : 0U;
        const bool alert = r->alert_ms != 0U;
        const uint32_t alert_age = now - r->alert_ms;
        const bool locked = r->locked;
        const bool wifi = r->kind == TRICK_KIND_WIFI;
        (void)xSemaphoreGive(r->lock);

        trick_ui_finish(locked ? "RADAR LOCKED" : "RADAR", wifi ? "WIFI" : "BLUETOOTH", locked ? NULL : "PICK",
                        locked ? "UNLOCK" : "LOCK", locked ? NULL : (wifi ? "BLE" : "WIFI"), "BACK");
        leds_update_(&leds, alert, alert_age, now);
        if(beep)
        {
            buzzer_tone(1800U, 70U);
            buzzer_tone(2600U, 110U);
        }
    }

    trick_ui_message("RADAR", "CLOSING...", "");
    leds_close_(&leds);
    r->stop = true;
    while(!r->worker_done) vTaskDelay(pdMS_TO_TICKS(20U));
    s_r = NULL;
    /* Let a radio callback that already read s_r finish. */
    vTaskDelay(pdMS_TO_TICKS(50U));
    trick_motion_stop();
    trick_seen_close();
    vSemaphoreDelete(r->lock);
    free(r);
    trick_ui_leave();
}

void menu_trick_radar_show(void)
{
    trick_ui_launch(radar_task_, "trick_radar_ui");
}
