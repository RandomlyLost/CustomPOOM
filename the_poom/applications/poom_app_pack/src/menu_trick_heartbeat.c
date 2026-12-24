// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/*
 * THE TRICK > HEARTBEAT SENSOR
 *
 * Wi-Fi sensing: the POOM stands still and measures how much the channel state information (CSI)
 * of nearby transmitters is disturbed. Someone moving near the straight path between a transmitter
 * and the POOM disturbs that path most. With one transmitter this only tells that something moves.
 * With up to four on one channel, in different places, the most disturbed path is a rough zone.
 *
 * It is not a position, a count or a heartbeat: the screen names a path and never draws a blip.
 * Pets, fans and doors count too, and someone who keeps still is not noticed.
 *
 * Zone senders (see zone-sender/) are networks called ZONE-something. They are ticked at once.
 */

#include "menu_trick.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Arduboy2.h"
#include "bsp_pong.h"
#include "buzzer.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "poom_ui_menu.h"
#include "poom_wifi_csi.h"
#include "trick_core.h"
#include "trick_motion.h"
#include "trick_radar.h"
#include "trick_ui.h"
#include "trick_wifi.h"

#define HB_TITLE        "HEARTBEAT SENSOR"
#define HB_PREFIX       "ZONE-"
#define HB_PREFIX_LEN   (sizeof(HB_PREFIX) - 1U)
#define HB_APS          (24U)
#define HB_EXTRA_ROWS   (2U)      /* below the networks: SCAN AGAIN, LD2450 RADAR */
#define HB_VISIBLE      (5U)
#define HB_TICK_MS      (50U)
#define HB_SETTLE_MS    (10000U)  /* time to put the POOM down and step back */
#define HB_MOVED_MS     (2000U)   /* moved for longer than this: the learned quiet level is void */
#define HB_NO_DATA_MS   (6000U)
#define HB_NOTICE_MS    (1800U)
#define HB_STOP_TRIES   (20U)
#define HB_BEAT_MS      (1000U)
#define HB_HISTORY      (32)
#define HB_MOTION_SCORE (28)      /* the CSI model calls it movement from here */

typedef struct
{
    uint8_t bssid[6];
    int8_t rssi;
    uint8_t channel;
    bool zone;
    bool ticked;
    char name[14];
} hb_ap_t;

typedef enum
{
    HB_SETTLE = 0,
    HB_LEARN,
    HB_LIVE,
} hb_phase_t;

typedef struct
{
    hb_ap_t aps[HB_APS];
    uint8_t ap_count;
    uint8_t row;
    const char *notice;
    uint32_t notice_ms;

    poom_wifi_csi_t *csi;
    uint8_t link_ap[POOM_WIFI_CSI_MAX_LINKS];
    poom_csi_status_t link[POOM_WIFI_CSI_MAX_LINKS];
    uint8_t links;
    hb_phase_t phase;
    uint32_t phase_ms;
    uint32_t moving_ms; /* since when the POOM is being moved, 0 = still */
} hb_t;

static hb_t *s_hb; /* for the scan callback, which runs in the screen task */

static uint32_t now_ms_(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000LL) | 1U;
}

/* ---- Drawing ---- */

static void centre_(int16_t y, const char *text)
{
    trick_ui_text((int16_t)((128 - poom_ui_text_width(text)) / 2), y, text);
}

static void draw_pick_(const hb_t *h, uint32_t now)
{
    const uint8_t total = (uint8_t)(h->ap_count + HB_EXTRA_ROWS);
    const uint8_t first = (h->row < HB_VISIBLE) ? 0U : (uint8_t)(h->row - HB_VISIBLE + 1U);
    const char *action = (h->row < h->ap_count) ? "TICK" : "OPEN";
    char line[24];

    poom_arduboy_clear();
    for(uint8_t i = 0U; (i < HB_VISIBLE) && ((first + i) < total); ++i)
    {
        const uint8_t row = (uint8_t)(first + i);
        const int16_t y = (int16_t)(9 + (9 * i) + TRICK_UI_LIFT);
        const uint8_t ink = (row == h->row) ? BLACK : WHITE;
        if(row == h->row) poom_arduboy_fill_rect(1, (int16_t)(y - 1), 126, 9, WHITE);
        if(row >= h->ap_count)
        {
            poom_ui_text_draw(4, (int16_t)(y + 1), (row == h->ap_count) ? "SCAN AGAIN" : "LD2450 RADAR ADD-ON", ink);
            continue;
        }
        const hb_ap_t *ap = &h->aps[row];
        poom_arduboy_draw_rect(3, y, 7, 7, ink);
        if(ap->ticked) poom_arduboy_fill_rect(5, (int16_t)(y + 2), 3, 3, ink);
        poom_ui_text_draw(13, (int16_t)(y + 1), ap->name, ink);
        (void)snprintf(line, sizeof(line), "CH%u %d", (unsigned)ap->channel, (int)ap->rssi);
        poom_ui_text_draw((int16_t)(125 - poom_ui_text_width(line)), (int16_t)(y + 1), line, ink);
    }
    if((h->notice != NULL) && ((now - h->notice_ms) < HB_NOTICE_MS))
    {
        const int16_t w = poom_ui_text_width(h->notice);
        poom_arduboy_fill_rect((int16_t)((128 - w) / 2 - 5), 24 + TRICK_UI_LIFT, (int16_t)(w + 10), 15, BLACK);
        poom_arduboy_draw_rect((int16_t)((128 - w) / 2 - 4), 25 + TRICK_UI_LIFT, (int16_t)(w + 8), 13, WHITE);
        centre_(29, h->notice);
    }
    trick_ui_finish(HB_TITLE, NULL, NULL, action, "START", "BACK");
}

static void heart_(int16_t x, int16_t y, bool big)
{
    static const uint8_t rows[2][7] = {{0x00, 0x14, 0x3E, 0x1C, 0x08, 0x00, 0x00}, {0x36, 0x7F, 0x7F, 0x7F, 0x3E, 0x1C, 0x08}};
    for(int16_t r = 0; r < 7; ++r)
    {
        for(int16_t c = 0; c < 7; ++c)
        {
            if(((rows[big ? 1 : 0][r] >> c) & 1U) != 0U) poom_arduboy_draw_pixel((int16_t)(x + c), (int16_t)(y + r + TRICK_UI_LIFT), WHITE);
        }
    }
}

static bool has_data_(const poom_csi_status_t *st)
{
    return st->samples_per_second >= 2U;
}

static const char *state_label_(const poom_csi_status_t *st, hb_phase_t phase, uint32_t phase_age)
{
    if(!has_data_(st)) return ((phase == HB_LIVE) || (phase_age > HB_NO_DATA_MS)) ? "NO DATA" : "...";
    if(phase != HB_LIVE) return "";
    switch(st->state)
    {
        case POOM_CSI_MOTION: return "MOVING";
        case POOM_CSI_POSSIBLE: return "MAYBE";
        case POOM_CSI_STILL: return "QUIET";
        case POOM_CSI_CALIBRATING: return "LEARNING";
        default: return "WEAK";
    }
}

static void draw_history_(const poom_csi_status_t *st)
{
    const int16_t base = 51 + TRICK_UI_LIFT, height = 20;
    for(int16_t x = 1; x < 127; x = (int16_t)(x + 4))
    {
        poom_arduboy_draw_pixel(x, (int16_t)(base - (height * HB_MOTION_SCORE / 100)), WHITE);
    }
    poom_arduboy_draw_fast_hline(1, base, 126, WHITE);
    for(int i = 0; i < HB_HISTORY; ++i)
    {
        const uint8_t v = st->history[64 - HB_HISTORY + i];
        if((v == UINT8_MAX) || (v == 0U)) continue;
        const int16_t bar = (int16_t)(1 + ((int)((v > 100U) ? 100U : v) * (height - 1) / 100));
        poom_arduboy_fill_rect((int16_t)(1 + (i * 4)), (int16_t)(base - bar), 3, bar, WHITE);
    }
}

/* Returns the disturbed path, TRICK_ZONE_NONE or TRICK_ZONE_SEVERAL. */
static int zone_(const hb_t *h)
{
    uint8_t score[POOM_WIFI_CSI_MAX_LINKS];
    bool moving[POOM_WIFI_CSI_MAX_LINKS];
    for(uint8_t i = 0U; i < h->links; ++i)
    {
        const bool usable = h->link[i].calibrated && has_data_(&h->link[i]);
        score[i] = usable ? h->link[i].score : 0U;
        moving[i] = usable && (h->link[i].state == POOM_CSI_MOTION);
    }
    return trick_zone_pick(score, moving, h->links);
}

static void draw_run_(const hb_t *h, bool moved, uint32_t now)
{
    const uint32_t age = now - h->phase_ms;
    const int zone = ((h->phase == HB_LIVE) && !moved) ? zone_(h) : TRICK_ZONE_NONE;
    char line[32];
    uint8_t usable = 0U, percent = 100U;

    for(uint8_t i = 0U; i < h->links; ++i)
    {
        if(!has_data_(&h->link[i])) continue;
        ++usable;
        if(h->link[i].calibration < percent) percent = h->link[i].calibration;
    }

    poom_arduboy_clear();
    if(h->phase == HB_SETTLE)
    {
        (void)snprintf(line, sizeof(line), "PUT DOWN, STEP BACK: %u", (unsigned)((HB_SETTLE_MS - ((age < HB_SETTLE_MS) ? age : HB_SETTLE_MS) + 999U) / 1000U));
    }
    else if((usable == 0U) && ((h->phase == HB_LIVE) || (age > HB_NO_DATA_MS))) (void)snprintf(line, sizeof(line), "NO USABLE SIGNAL");
    else if(h->phase == HB_LEARN) (void)snprintf(line, sizeof(line), "KEEP STILL: %u%% LEARNED", (unsigned)((usable != 0U) ? percent : 0U));
    else if(moved) (void)snprintf(line, sizeof(line), "HOLD STILL");
    else if(zone == TRICK_ZONE_NONE) (void)snprintf(line, sizeof(line), "NO MOVEMENT");
    else if(h->links == 1U) (void)snprintf(line, sizeof(line), "MOVEMENT");
    else if(zone == TRICK_ZONE_SEVERAL) (void)snprintf(line, sizeof(line), "MOVEMENT: ZONE UNCLEAR");
    else (void)snprintf(line, sizeof(line), "NEAR %s", h->aps[h->link_ap[zone]].name);

    if(zone != TRICK_ZONE_NONE) heart_(2, 9, (now % HB_BEAT_MS) < (HB_BEAT_MS / 3U));
    trick_ui_text_clip((h->phase == HB_LIVE) ? 12 : 3, 10, line);

    for(uint8_t i = 0U; i < h->links; ++i)
    {
        const poom_csi_status_t *st = &h->link[i];
        const int16_t y = (int16_t)(19 + (9 * i));
        const char *label = state_label_(st, h->phase, age);
        if((int)i == zone) poom_arduboy_fill_rect(1, (int16_t)(y + TRICK_UI_LIFT), 2, 7, WHITE);
        trick_ui_text(5, (int16_t)(y + 1), h->aps[h->link_ap[i]].name);
        poom_arduboy_fill_rect(57, (int16_t)(y + TRICK_UI_LIFT), 71, 8, BLACK);
        poom_arduboy_draw_rect(59, (int16_t)(y + TRICK_UI_LIFT), 32, 7, WHITE);
        if((h->phase == HB_LIVE) && st->calibrated && has_data_(st) && !moved)
        {
            poom_arduboy_fill_rect(60, (int16_t)(y + 1 + TRICK_UI_LIFT), (int16_t)((int)((st->score > 100U) ? 100U : st->score) * 30 / 100), 5, WHITE);
        }
        trick_ui_text_clip(93, (int16_t)(y + 1), label);
    }
    if((h->links == 1U) && (h->phase == HB_LIVE)) draw_history_(&h->link[0]);

    (void)snprintf(line, sizeof(line), "CH%u", (unsigned)h->aps[h->link_ap[0]].channel);
    trick_ui_finish(HB_TITLE, line, NULL, "RELEARN", NULL, "BACK");
}

/* ---- Network list ---- */

static void on_ap_(const wifi_ap_record_t *rec)
{
    hb_t *h = s_hb;
    hb_ap_t ap = {.rssi = rec->rssi, .channel = rec->primary};
    const size_t len = strnlen((const char *)rec->ssid, sizeof(rec->ssid));
    uint8_t slot = h->ap_count;

    ap.zone = (len > HB_PREFIX_LEN) && (memcmp(rec->ssid, HB_PREFIX, HB_PREFIX_LEN) == 0);
    (void)memcpy(ap.bssid, rec->bssid, 6U);
    if(len == 0U) (void)strcpy(ap.name, "HIDDEN");
    else trick_clean_name(ap.name, sizeof(ap.name), (const char *)rec->ssid + (ap.zone ? HB_PREFIX_LEN : 0U), len - (ap.zone ? HB_PREFIX_LEN : 0U));

    for(uint8_t i = 0U; i < h->ap_count; ++i)
    {
        if(memcmp(h->aps[i].bssid, ap.bssid, 6U) == 0) slot = i;
    }
    if(slot == HB_APS)
    {
        /* Full: replace the weakest ordinary network. */
        for(uint8_t i = 0U; i < HB_APS; ++i)
        {
            if(!h->aps[i].zone && ((slot == HB_APS) || (h->aps[i].rssi < h->aps[slot].rssi))) slot = i;
        }
        if((slot == HB_APS) || (!ap.zone && (ap.rssi <= h->aps[slot].rssi))) return;
    }
    if(slot == h->ap_count) ++h->ap_count;
    h->aps[slot] = ap;
}

static int by_use_(const void *a, const void *b)
{
    const hb_ap_t *x = a, *y = b;
    if(x->zone != y->zone) return x->zone ? -1 : 1;
    return (int)y->rssi - (int)x->rssi;
}

/* Says why a network cannot be used together with the ticked ones, or NULL. */
static const char *refusal_(const hb_t *h, uint8_t row)
{
    const hb_ap_t *ap = &h->aps[row];
    uint8_t ticked = 0U;
    for(uint8_t i = 0U; i < h->ap_count; ++i)
    {
        const hb_ap_t *other = &h->aps[i];
        if(!other->ticked || (i == row)) continue;
        ++ticked;
        if(other->channel != ap->channel) return "ONLY ONE CHANNEL AT A TIME";
        if(!ap->zone && !other->zone && trick_same_router(ap->bssid, other->bssid)) return "SAME ROUTER, SAME PLACE";
    }
    return (ticked >= POOM_WIFI_CSI_MAX_LINKS) ? "4 IS THE MOST" : NULL;
}

static void note_(hb_t *h, const char *text)
{
    h->notice = text;
    h->notice_ms = now_ms_();
}

/* Returns false when the user wants to leave. */
static bool scan_(hb_t *h)
{
    char line[24];
    bool stay = true;
    h->ap_count = 0U;
    h->row = 0U;
    trick_ui_message(HB_TITLE, "LOOKING FOR WI-FI...", "");
    if(!trick_wifi_start())
    {
        note_(h, "WI-FI ERROR");
        return true;
    }
    s_hb = h;
    for(uint8_t i = 0U; stay && (i < TRICK_WIFI_CHANNELS); ++i)
    {
        if((i % 4U) == 0U)
        {
            (void)snprintf(line, sizeof(line), "%u%%", (unsigned)(i * 100U / TRICK_WIFI_CHANNELS));
            trick_ui_message(HB_TITLE, "LOOKING FOR WI-FI...", line);
        }
        trick_wifi_scan_next(on_ap_);
        stay = trick_ui_button(0U) != BUTTON_B;
    }
    s_hb = NULL;
    trick_wifi_stop();
    qsort(h->aps, h->ap_count, sizeof(h->aps[0]), by_use_);
    for(uint8_t i = 0U; i < h->ap_count; ++i)
    {
        h->aps[i].ticked = h->aps[i].zone && (refusal_(h, i) == NULL);
    }
    if(h->ap_count == 0U) note_(h, "NO NETWORKS FOUND");
    return stay;
}

/* ---- Sensing ---- */

static void settle_(hb_t *h)
{
    h->phase = HB_SETTLE;
    h->phase_ms = now_ms_();
}

static bool start_(hb_t *h)
{
    uint8_t bssid[POOM_WIFI_CSI_MAX_LINKS][6];
    h->links = 0U;
    for(uint8_t i = 0U; (i < h->ap_count) && (h->links < POOM_WIFI_CSI_MAX_LINKS); ++i)
    {
        if(h->aps[i].ticked) h->link_ap[h->links++] = i;
    }
    if((h->links == 0U) && (h->row < h->ap_count)) h->link_ap[h->links++] = h->row;
    if(h->links == 0U)
    {
        note_(h, "TICK A NETWORK FIRST");
        return false;
    }
    for(uint8_t i = 0U; i < h->links; ++i) (void)memcpy(bssid[i], h->aps[h->link_ap[i]].bssid, 6U);
    (void)memset(h->link, 0, sizeof(h->link));
    if(poom_wifi_csi_start_links(&h->csi, bssid, h->links, h->aps[h->link_ap[0]].channel) != ESP_OK)
    {
        note_(h, "WI-FI ERROR");
        return false;
    }
    h->moving_ms = 0U;
    settle_(h);
    return true;
}

/* A failed stop keeps the session, so it can be tried again. */
static bool stop_(hb_t *h)
{
    for(uint8_t i = 0U; i < HB_STOP_TRIES; ++i)
    {
        if(poom_wifi_csi_stop(&h->csi) == ESP_OK) return true;
        vTaskDelay(pdMS_TO_TICKS(100U));
    }
    return false;
}

static void step_(hb_t *h, bool moved, uint32_t now)
{
    uint8_t usable = 0U, ready = 0U;
    for(uint8_t i = 0U; i < h->links; ++i)
    {
        poom_wifi_csi_poll_link(h->csi, i, &h->link[i]);
        if(has_data_(&h->link[i])) ++usable;
        if(has_data_(&h->link[i]) && h->link[i].calibrated) ++ready;
    }
    if(!moved) h->moving_ms = 0U;
    else if(h->moving_ms == 0U) h->moving_ms = now;

    switch(h->phase)
    {
        case HB_SETTLE:
            if(moved) h->phase_ms = now;
            else if((now - h->phase_ms) >= HB_SETTLE_MS)
            {
                poom_wifi_csi_recalibrate(h->csi);
                h->phase = HB_LEARN;
                h->phase_ms = now;
            }
            break;
        case HB_LEARN:
            if(moved) settle_(h);
            else if((usable != 0U) && (ready == usable)) h->phase = HB_LIVE;
            break;
        default:
            if(moved && ((now - h->moving_ms) >= HB_MOVED_MS)) settle_(h);
            break;
    }
}

/* Returns when the user goes back to the list. */
static void run_(hb_t *h)
{
    uint32_t last_beat = 0U;
    for(;;)
    {
        const uint8_t button = trick_ui_button(HB_TICK_MS);
        if(button == BUTTON_B) break;
        if(button == BUTTON_A) settle_(h);

        const bool moved = trick_motion_moving();
        const uint32_t now = now_ms_();
        step_(h, moved, now);
        draw_run_(h, moved, now);

        const uint32_t beat = now / HB_BEAT_MS;
        if((beat != last_beat) && (h->phase == HB_LIVE) && !moved && (zone_(h) != TRICK_ZONE_NONE))
        {
            uint8_t strongest = 0U;
            for(uint8_t i = 0U; i < h->links; ++i)
            {
                if(h->link[i].score > strongest) strongest = h->link[i].score;
            }
            buzzer_tone(1000U + (12U * strongest), 35U);
        }
        last_beat = beat;
    }
}

static void heartbeat_task_(void *arg)
{
    hb_t *h = heap_caps_calloc(1U, sizeof(*h), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    bool stay = h != NULL;
    (void)arg;

    if(h == NULL)
    {
        trick_ui_message(HB_TITLE, "NOT ENOUGH MEMORY", "");
        while(trick_ui_button(1000U) != BUTTON_B) {}
        trick_ui_leave();
        return;
    }
    buzzer_init(PIN_NUM_BUZZER);
    stay = scan_(h);
    while(stay)
    {
        draw_pick_(h, now_ms_());
        const uint8_t button = trick_ui_button(100U);
        const uint8_t total = (uint8_t)(h->ap_count + HB_EXTRA_ROWS);
        if(button == BUTTON_B) stay = false;
        else if(button == BUTTON_UP) h->row = (uint8_t)((h->row + total - 1U) % total);
        else if(button == BUTTON_DOWN) h->row = (uint8_t)((h->row + 1U) % total);
        else if(button == BUTTON_RIGHT)
        {
            if(!start_(h)) continue;
            (void)trick_motion_start();
            run_(h);
            trick_motion_stop();
            if(!stop_(h))
            {
                /* The radio is still held: leave instead of offering a list that cannot start. */
                note_(h, "WI-FI ERROR");
                stay = false;
            }
        }
        else if(button == BUTTON_A)
        {
            if(h->row == h->ap_count) stay = scan_(h);
            else if(h->row > h->ap_count) trick_radar_run();
            else if(h->aps[h->row].ticked) h->aps[h->row].ticked = false;
            else
            {
                const char *why = refusal_(h, h->row);
                if(why == NULL) h->aps[h->row].ticked = true;
                else note_(h, why);
            }
        }
    }
    free(h);
    trick_ui_leave();
}

void menu_trick_heartbeat_show(void)
{
    trick_ui_launch(heartbeat_task_, "trick_heartbeat");
}
