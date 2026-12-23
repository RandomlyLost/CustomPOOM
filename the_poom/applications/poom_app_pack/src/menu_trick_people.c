// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/*
 * THE TRICK > HEARTBEAT SENSOR
 *
 * A sweep screen for a HLK-LD2450 24 GHz radar, which reports the position of up to three moving
 * targets within 6 m and 60 degrees to either side. The POOM's own radio cannot do this. The radar
 * streams over its built-in Bluetooth, so it only needs 5 V power and no wire to the POOM.
 *
 * The radar sees movement, not people: pets and fans show up, and someone who keeps still fades
 * out. Its own movement makes the whole room appear to move, so with the radar fixed to the POOM
 * (HELD) the blips are hidden while the motion sensor says the POOM is moving.
 *
 * DEMO shows invented blips. It only starts on request and is labelled on every frame.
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
#include "poom_ble_gatt_client.h"
#include "poom_ble_scan.h"
#include "poom_secrets_store.h"
#include "poom_ui_menu.h"
#include "trick_core.h"
#include "trick_ld2450.h"
#include "trick_motion.h"
#include "trick_ui.h"

#define PEOPLE_NAME          "HLK-LD2450"
#define PEOPLE_SERVICE       (0xFFF0U)
#define PEOPLE_NOTIFY        (0xFFF1U)
#define PEOPLE_KEY           "trick_ld2450"
/* Only offer a radar held next to the POOM, so a neighbour's is never picked up. */
#define PEOPLE_PAIR_RSSI     (-55)
#define PEOPLE_PAIR_MS       (4000U)
#define PEOPLE_WORK_STACK    (4096U)
#define PEOPLE_WORK_PRIO     (4U)
#define PEOPLE_TICK_MS       (50U)
#define PEOPLE_STALE_MS      (600U)   /* the radar sends ten frames a second */
#define PEOPLE_DROP_MS       (4000U)
#define PEOPLE_CONNECT_MS    (20000U)

#define FAN_CX               (64)
#define FAN_CY               (52)
#define FAN_R                (42)
#define PULSE_MS             (1400U)
#define PULSE_TRAVEL_MS      (900U)

typedef struct
{
    uint8_t addr[6];
    uint8_t paired;
    uint8_t fixed;   /* radar stands still by itself instead of moving with the POOM */
    uint8_t flip;    /* radar mounted upside down: left and right swap */
} people_cfg_t;

typedef enum
{
    PEOPLE_FIND = 0,  /* looking for a radar to pair with */
    PEOPLE_OFFER,     /* one is close enough */
    PEOPLE_CONNECT,
    PEOPLE_LIVE,
    PEOPLE_DEMO,
} people_view_t;

typedef struct
{
    SemaphoreHandle_t lock;
    people_cfg_t cfg;
    trick_ld2450_parser_t parser;
    trick_ld2450_scan_t scan;
    uint32_t frame_ms;  /* last frame, 0 = none on this connection */
    uint8_t offer_addr[6];
    char offer_name[17];
    uint32_t offer_ms;  /* 0 = none */
    volatile bool demo;
    volatile bool relink;
    volatile bool stop;
    volatile bool worker_done;
    volatile bool radio_error;
} people_t;

static people_t *s_p;

static uint32_t now_ms_(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000LL) | 1U;
}

/* ---- Radio callbacks ---- */

static void on_adv_(const esp_ble_gap_cb_param_t *p)
{
    people_t *r = s_p;
    uint8_t len = 0U;
    if((r == NULL) || (p == NULL) || (p->scan_rst.search_evt != ESP_GAP_SEARCH_INQ_RES_EVT) ||
       (p->scan_rst.rssi < PEOPLE_PAIR_RSSI))
    {
        return;
    }
    const uint8_t *name = esp_ble_resolve_adv_data((uint8_t *)p->scan_rst.ble_adv, ESP_BLE_AD_TYPE_NAME_CMPL, &len);
    if((name == NULL) || (len < (sizeof(PEOPLE_NAME) - 1U)) ||
       (memcmp(name, PEOPLE_NAME, sizeof(PEOPLE_NAME) - 1U) != 0))
    {
        return;
    }
    if(xSemaphoreTake(r->lock, pdMS_TO_TICKS(5U)) != pdTRUE) return;
    /* Keep the offer steady when two radars are close. */
    if((r->offer_ms == 0U) || (memcmp(r->offer_addr, p->scan_rst.bda, 6U) == 0) ||
       ((now_ms_() - r->offer_ms) > PEOPLE_PAIR_MS))
    {
        (void)memcpy(r->offer_addr, p->scan_rst.bda, 6U);
        trick_clean_name(r->offer_name, sizeof(r->offer_name), (const char *)name, len);
        r->offer_ms = now_ms_();
    }
    (void)xSemaphoreGive(r->lock);
}

static void on_gatt_(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if, esp_ble_gattc_cb_param_t *p)
{
    people_t *r = s_p;
    (void)gattc_if;
    if((r == NULL) || (p == NULL)) return;
    if(event == ESP_GATTC_DISCONNECT_EVT) r->relink = true;
    if((event == ESP_GATTC_OPEN_EVT) && (p->open.status != ESP_GATT_OK)) r->relink = true;
    if((event != ESP_GATTC_NOTIFY_EVT) || (xSemaphoreTake(r->lock, pdMS_TO_TICKS(5U)) != pdTRUE)) return;
    for(uint16_t i = 0U; i < p->notify.value_len; ++i)
    {
        if(trick_ld2450_feed(&r->parser, p->notify.value[i], &r->scan)) r->frame_ms = now_ms_();
    }
    (void)xSemaphoreGive(r->lock);
}

/* ---- Radio worker: the only task that starts and stops Bluetooth ---- */

typedef enum
{
    RADIO_OFF = 0,
    RADIO_SCAN,
    RADIO_LINK,
} radio_t;

static void radio_stop_(radio_t from)
{
    if(from == RADIO_SCAN)
    {
        poom_ble_scan_register_cb(NULL);
        (void)poom_ble_scan_stop();
    }
    else if(from == RADIO_LINK)
    {
        const poom_ble_gatt_client_event_cb_t none = {0};
        poom_ble_gatt_client_set_callbacks(none);
        (void)poom_ble_gatt_client_stop();
    }
}

static bool radio_start_(people_t *r, radio_t to)
{
    if(to == RADIO_SCAN)
    {
        poom_ble_scan_set_uart_forward_enabled(false);
        poom_ble_scan_set_scan_type(BLE_SCAN_TYPE_ACTIVE);
        poom_ble_scan_set_filter_type(BLE_SCAN_FILTER_ALLOW_ALL);
        poom_ble_scan_register_cb(on_adv_);
        return poom_ble_scan_start() == ESP_OK;
    }
    if(to == RADIO_LINK)
    {
        const poom_ble_gatt_client_event_cb_t cb = {.handler_client_cb = on_gatt_};
        poom_ble_gatt_client_scan_params_t params = {
            .remote_filter_service_uuid = {.len = ESP_UUID_LEN_16, .uuid = {.uuid16 = PEOPLE_SERVICE}},
            .remote_filter_char_uuid = {.len = ESP_UUID_LEN_16, .uuid = {.uuid16 = PEOPLE_NOTIFY}},
            .notify_descr_uuid = poom_ble_gatt_client_default_notify_descr_uuid(),
            .ble_scan_params = poom_ble_gatt_client_default_scan_params(),
        };
        (void)xSemaphoreTake(r->lock, portMAX_DELAY);
        (void)memset(&r->parser, 0, sizeof(r->parser));
        r->frame_ms = 0U;
        r->relink = false;
        (void)xSemaphoreGive(r->lock);
        poom_ble_gatt_client_set_scan_params(&params);
        poom_ble_gatt_client_set_remote_bda(r->cfg.addr);
        poom_ble_gatt_client_set_callbacks(cb);
        return poom_ble_gatt_client_start() == ESP_OK;
    }
    return true;
}

static void people_worker_(void *arg)
{
    people_t *r = arg;
    radio_t radio = RADIO_OFF;
    uint32_t since_ms = 0U;

    while(!r->stop)
    {
        const radio_t want = r->demo ? RADIO_OFF : (r->cfg.paired != 0U) ? RADIO_LINK : RADIO_SCAN;
        const uint32_t now = now_ms_();
        bool restart = false;
        if((radio == RADIO_LINK) && (want == RADIO_LINK))
        {
            const uint32_t frame = r->frame_ms;
            restart = r->relink || ((frame != 0U) ? ((int32_t)(now - frame) > (int32_t)PEOPLE_DROP_MS)
                                                  : ((now - since_ms) > PEOPLE_CONNECT_MS));
        }
        if((radio != want) || restart)
        {
            radio_stop_(radio);
            r->radio_error = !radio_start_(r, want);
            radio = want;
            since_ms = now_ms_();
            if(restart || r->radio_error) vTaskDelay(pdMS_TO_TICKS(500U));
        }
        vTaskDelay(pdMS_TO_TICKS(50U));
    }
    radio_stop_(radio);
    r->worker_done = true;
    vTaskDelete(NULL);
}

/* ---- Screen ---- */

/* Two people walking about; nothing here comes from a sensor. */
static void demo_scan_(trick_ld2450_scan_t *s, uint32_t now)
{
    const float t = (float)(now % 62832U) / 1000.0f;
    s->count = 2U;
    s->target[0] = (trick_ld2450_target_t){.x_mm = (int16_t)(1500.0f * sinf(t * 0.4f)),
                                           .y_mm = (int16_t)(3400.0f + (900.0f * cosf(t * 0.3f))), .speed_cms = 40};
    s->target[1] = (trick_ld2450_target_t){.x_mm = (int16_t)(-1700.0f + (500.0f * cosf(t * 0.5f))),
                                           .y_mm = (int16_t)(4700.0f + (400.0f * sinf(t * 0.6f))), .speed_cms = 20};
}

static float range_mm_(const trick_ld2450_target_t *t)
{
    return sqrtf(((float)t->x_mm * (float)t->x_mm) + ((float)t->y_mm * (float)t->y_mm));
}

static int nearest_(const trick_ld2450_scan_t *s)
{
    int best = -1;
    for(int i = 0; i < s->count; ++i)
    {
        if((best < 0) || (range_mm_(&s->target[i]) < range_mm_(&s->target[best]))) best = i;
    }
    return best;
}

static void arc_(float radius, float step_deg)
{
    for(float deg = -60.0f; deg <= 60.0f; deg += step_deg)
    {
        const float a = deg * 3.14159265f / 180.0f;
        poom_arduboy_draw_pixel((int16_t)lroundf((float)FAN_CX + (radius * sinf(a))),
                                (int16_t)(lroundf((float)FAN_CY - (radius * cosf(a))) + TRICK_UI_LIFT), WHITE);
    }
}

static void draw_fan_(const trick_ld2450_scan_t *s, bool flip, uint32_t now)
{
    const uint32_t phase = now % PULSE_MS;
    const int16_t edge_x = (int16_t)lroundf((float)FAN_R * 0.8660254f), edge_y = FAN_R / 2;

    poom_arduboy_draw_line(FAN_CX, FAN_CY + TRICK_UI_LIFT, FAN_CX - edge_x, FAN_CY - edge_y + TRICK_UI_LIFT, WHITE);
    poom_arduboy_draw_line(FAN_CX, FAN_CY + TRICK_UI_LIFT, FAN_CX + edge_x, FAN_CY - edge_y + TRICK_UI_LIFT, WHITE);
    arc_((float)FAN_R, 1.25f);
    arc_((float)FAN_R / 3.0f, 15.0f);
    arc_((float)FAN_R * 2.0f / 3.0f, 7.5f);
    if(phase < PULSE_TRAVEL_MS) arc_((float)FAN_R * (float)phase / (float)PULSE_TRAVEL_MS, 2.5f);

    for(int i = 0; i < s->count; ++i)
    {
        const float mm = range_mm_(&s->target[i]);
        const float k = (float)FAN_R / (float)TRICK_LD2450_RANGE_MM * ((mm > 6000.0f) ? (6000.0f / mm) : 1.0f);
        const float x = (float)s->target[i].x_mm * (flip ? -k : k), y = (float)s->target[i].y_mm * k;
        /* A blip flares when the pulse reaches it, then shrinks. */
        const uint32_t hit = (uint32_t)(mm * k * (float)PULSE_TRAVEL_MS / (float)FAN_R);
        const uint32_t age = (phase + PULSE_MS - hit) % PULSE_MS;
        const int16_t size = (age < 300U) ? 5 : (age < 700U) ? 4 : 3;
        const int16_t px = (int16_t)lroundf((float)FAN_CX + x), py = (int16_t)(lroundf((float)FAN_CY - y) + TRICK_UI_LIFT);
        poom_arduboy_fill_rect((int16_t)(px - 4), (int16_t)(py - 4), 9, 9, BLACK);
        poom_arduboy_fill_rect((int16_t)(px - (size / 2)), (int16_t)(py - (size / 2)), size, size, WHITE);
    }
}

static void centre_(int16_t y, const char *text)
{
    const int16_t w = poom_ui_text_width(text), x = (int16_t)((128 - w) / 2);
    poom_arduboy_fill_rect((int16_t)(x - 2), (int16_t)(y - 2 + TRICK_UI_LIFT), (int16_t)(w + 4), 9, BLACK);
    trick_ui_text(x, y, text);
}

static void draw_(people_view_t view, const trick_ld2450_scan_t *scan, const char *offer, bool saved, bool fixed,
                  bool flip, bool moving, bool stale, bool radio_error, uint32_t now)
{
    static const trick_ld2450_scan_t none = {0};
    char line[24];

    poom_arduboy_clear();
    if((view == PEOPLE_LIVE) || (view == PEOPLE_DEMO))
    {
        const bool hide = (view == PEOPLE_LIVE) && (moving || stale);
        const trick_ld2450_scan_t *s = hide ? &none : scan;
        const int near = nearest_(s);
        draw_fan_(s, flip, now);
        if(near >= 0)
        {
            (void)snprintf(line, sizeof(line), "%u MOVING", (unsigned)s->count);
            trick_ui_text(3, 10, line);
            const int dm = (int)lroundf(range_mm_(&s->target[near]) / 100.0f);
            (void)snprintf(line, sizeof(line), "%d.%d M", dm / 10, dm % 10);
            trick_ui_text(3, 17, line);
        }
        else if(!hide) trick_ui_text(3, 10, "NOTHING");
        trick_ui_text(107, 24, "6 M");
        if(view == PEOPLE_DEMO)
        {
            trick_ui_text(91, 10, "NOT REAL");
            if(((now / 500U) & 1U) != 0U) centre_(44, "DEMO");
        }
        else if(stale) centre_(30, "SIGNAL LOST");
        else if(moving) centre_(30, "HOLD STILL");
    }
    else if(radio_error) centre_(28, "BLUETOOTH ERROR");
    else if(view == PEOPLE_OFFER)
    {
        centre_(18, "FOUND A RADAR");
        centre_(28, offer);
        centre_(38, "PRESS A TO USE IT");
    }
    else if(view == PEOPLE_CONNECT)
    {
        centre_(18, "CONNECTING TO YOUR RADAR");
        centre_(28, "CHECK THAT IT HAS POWER");
        centre_(38, "AND NO OTHER APP USES IT");
    }
    else
    {
        centre_(14, "NEEDS A HLK-LD2450 RADAR");
        centre_(24, "POWER IT WITH 5 VOLTS AND");
        centre_(34, "HOLD IT NEXT TO THE POOM");
        centre_(44, "SEARCHING...");
    }

    switch(view)
    {
        case PEOPLE_LIVE: trick_ui_finish("HEARTBEAT SENSOR", "LIVE", "FLIP", NULL, fixed ? "HELD" : "FIXED", "BACK"); break;
        case PEOPLE_DEMO: trick_ui_finish("HEARTBEAT SENSOR", "DEMO", NULL, "END DEMO", NULL, "BACK"); break;
        case PEOPLE_OFFER: trick_ui_finish("HEARTBEAT SENSOR", NULL, NULL, "USE", NULL, "BACK"); break;
        default: trick_ui_finish("HEARTBEAT SENSOR", NULL, NULL, "DEMO", saved ? "FORGET" : NULL, "BACK"); break;
    }
}

static void save_cfg_(const people_cfg_t *cfg)
{
    (void)poom_secrets_set_blob(PEOPLE_KEY, cfg, sizeof(*cfg));
}

static void people_task_(void *arg)
{
    people_t *r;
    bool running = true;
    uint32_t last_phase = 0U;
    size_t len = sizeof(people_cfg_t);
    (void)arg;

    r = heap_caps_calloc(1U, sizeof(*r), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if(r != NULL) r->lock = xSemaphoreCreateMutex();
    if((r == NULL) || (r->lock == NULL))
    {
        free(r);
        trick_ui_message("HEARTBEAT SENSOR", "NOT ENOUGH MEMORY", "");
        while(trick_ui_button(1000U) != BUTTON_B) {}
        trick_ui_leave();
        return;
    }
    if((poom_secrets_get_blob(PEOPLE_KEY, &r->cfg, &len) != ESP_OK) || (len != sizeof(r->cfg)))
    {
        (void)memset(&r->cfg, 0, sizeof(r->cfg));
    }
    (void)trick_motion_start();
    buzzer_init(PIN_NUM_BUZZER);
    s_p = r;
    if(xTaskCreate(people_worker_, "trick_people", PEOPLE_WORK_STACK, r, PEOPLE_WORK_PRIO, NULL) != pdPASS)
    {
        r->worker_done = true;
        r->radio_error = true;
    }

    while(running)
    {
        const uint8_t button = trick_ui_button(PEOPLE_TICK_MS);
        trick_ld2450_scan_t scan;
        char offer[17];
        people_view_t view;
        bool save = false;

        (void)xSemaphoreTake(r->lock, portMAX_DELAY);
        const uint32_t now = now_ms_();
        if((r->offer_ms != 0U) && ((now - r->offer_ms) > PEOPLE_PAIR_MS)) r->offer_ms = 0U;
        view = r->demo ? PEOPLE_DEMO
               : (r->cfg.paired != 0U) ? ((r->frame_ms != 0U) ? PEOPLE_LIVE : PEOPLE_CONNECT)
               : (r->offer_ms != 0U) ? PEOPLE_OFFER : PEOPLE_FIND;

        if(button == BUTTON_B) running = false;
        else if((button == BUTTON_A) && (view == PEOPLE_OFFER))
        {
            (void)memcpy(r->cfg.addr, r->offer_addr, 6U);
            r->cfg.paired = 1U;
            save = true;
        }
        else if((button == BUTTON_A) && (view != PEOPLE_LIVE)) r->demo = !r->demo;
        else if((button == BUTTON_RIGHT) && (view == PEOPLE_CONNECT))
        {
            r->cfg.paired = 0U;
            r->offer_ms = 0U;
            save = true;
        }
        else if((button == BUTTON_RIGHT) && (view == PEOPLE_LIVE))
        {
            r->cfg.fixed ^= 1U;
            save = true;
        }
        else if(((button == BUTTON_UP) || (button == BUTTON_DOWN)) && (view == PEOPLE_LIVE))
        {
            r->cfg.flip ^= 1U;
            save = true;
        }

        const people_cfg_t cfg = r->cfg;
        const bool stale = (now - r->frame_ms) > PEOPLE_STALE_MS;
        scan = r->scan;
        (void)memcpy(offer, r->offer_name, sizeof(offer));
        (void)xSemaphoreGive(r->lock);

        if(save) save_cfg_(&cfg);
        if(view == PEOPLE_DEMO) demo_scan_(&scan, now);
        const bool moving = (cfg.fixed == 0U) && trick_motion_moving();
        draw_(view, &scan, offer, cfg.paired != 0U, cfg.fixed != 0U, (cfg.flip != 0U) && (view == PEOPLE_LIVE), moving,
              stale, r->radio_error, now);

        /* Beep as the pulse passes the nearest target, higher when it is closer. */
        const uint32_t phase = now % PULSE_MS;
        if((view == PEOPLE_DEMO) || ((view == PEOPLE_LIVE) && !moving && !stale))
        {
            const int near = nearest_(&scan);
            if(near >= 0)
            {
                const float mm = fminf(range_mm_(&scan.target[near]), (float)TRICK_LD2450_RANGE_MM);
                const uint32_t hit = (uint32_t)(mm * (float)PULSE_TRAVEL_MS / (float)TRICK_LD2450_RANGE_MM);
                if((last_phase < hit) && (phase >= hit)) buzzer_tone((uint32_t)(2200.0f - (mm / 5.0f)), 35U);
            }
        }
        last_phase = phase;
    }

    trick_ui_message("HEARTBEAT SENSOR", "CLOSING...", "");
    r->stop = true;
    while(!r->worker_done) vTaskDelay(pdMS_TO_TICKS(20U));
    s_p = NULL;
    /* Let a radio callback that already read s_p finish. */
    vTaskDelay(pdMS_TO_TICKS(50U));
    trick_motion_stop();
    vSemaphoreDelete(r->lock);
    free(r);
    trick_ui_leave();
}

void menu_trick_people_show(void)
{
    trick_ui_launch(people_task_, "trick_people_ui");
}
