// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/*
 * THE TRICK > WIFI MAP
 *
 * The POOM has no GPS, so the map is drawn by dead reckoning: the motion sensor counts steps and
 * tracks turns. Every access point heard is recorded at the current spot, and its position is
 * estimated as the centre of the spots weighted by signal power. Positions are approximate and
 * drift on long walks. "Up" on the map is the way the user faced at the start.
 *
 * Maps are saved as CSV in /sdcard/trick.
 */

#include "menu_trick.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "Arduboy2.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "trick_core.h"
#include "trick_motion.h"
#include "trick_seen.h"
#include "trick_ui.h"
#include "trick_wifi.h"

#define MAP_MAX_POINTS   (1000U)
#define MAP_MAX_AP       (96U)
#define MAP_STEP_M       (0.7f)
#define MAP_WORK_STACK   (4608U)
#define MAP_WORK_PRIO    (4U)
#define MAP_TICK_MS      (150U)
#define MAP_AUTOSAVE_MIN (5U)
/* An access point's place needs a few spots, some distance and a real change in signal. */
#define MAP_EST_POINTS   (4U)
#define MAP_EST_SPREAD_M (5.0f)
#define MAP_EST_RANGE_DB (6)

#define VIEW_X0 (3)
#define VIEW_Y0 (10)
#define VIEW_W  (74)
#define VIEW_H  (42)
#define PANEL_X (82)

typedef struct
{
    uint8_t bssid[6];
    uint8_t channel;
    int8_t best;
    char name[33];
} map_ap_t;

typedef struct
{
    SemaphoreHandle_t lock;
    float x[MAP_MAX_POINTS], y[MAP_MAX_POINTS]; /* metres */
    int8_t sig[MAP_MAX_POINTS][MAP_MAX_AP];     /* dBm, 0 = not heard */
    uint16_t points;
    map_ap_t ap[MAP_MAX_AP];
    uint8_t aps;
    int sel;
    bool user_picked;
    bool full;
    bool unsaved;
    uint32_t steps;
    volatile bool stop;
    volatile bool worker_done;
    volatile bool radio_error;
} map_t;

static map_t *s_m;

static void on_ap_(const wifi_ap_record_t *rec)
{
    map_t *m = s_m;
    uint8_t i;
    if((m == NULL) || (rec->rssi >= 0)) return;
    (void)xSemaphoreTake(m->lock, portMAX_DELAY);
    for(i = 0U; (i < m->aps) && (memcmp(m->ap[i].bssid, rec->bssid, 6U) != 0); ++i) {}
    if((i == m->aps) && (m->aps < MAP_MAX_AP))
    {
        map_ap_t *a = &m->ap[m->aps++];
        (void)memcpy(a->bssid, rec->bssid, 6U);
        a->best = -128;
        trick_clean_name(a->name, sizeof(a->name), (const char *)rec->ssid, sizeof(rec->ssid));
    }
    if(i < m->aps)
    {
        int8_t *s = &m->sig[m->points - 1U][i];
        if((*s == 0) || (rec->rssi > *s)) *s = rec->rssi;
        if(rec->rssi > m->ap[i].best) m->ap[i].best = rec->rssi;
        m->ap[i].channel = rec->primary;
        m->unsaved = true;
    }
    (void)xSemaphoreGive(m->lock);
}

static void map_worker_(void *arg)
{
    map_t *m = arg;
    m->radio_error = !trick_wifi_start();
    while(!m->stop)
    {
        if(m->radio_error) vTaskDelay(pdMS_TO_TICKS(100U));
        else trick_wifi_scan_next(on_ap_);
    }
    trick_wifi_stop();
    m->worker_done = true;
    vTaskDelete(NULL);
}

static void walk_(map_t *m)
{
    const uint32_t steps = trick_motion_steps();
    const uint32_t walked = steps - m->steps;
    if(walked == 0U) return;
    m->steps = steps;
    if(m->points >= MAP_MAX_POINTS)
    {
        m->full = true;
        return;
    }
    const float a = trick_motion_heading() * 3.14159265f / 180.0f;
    const float len = MAP_STEP_M * (float)walked;
    m->x[m->points] = m->x[m->points - 1U] + (len * sinf(a));
    m->y[m->points] = m->y[m->points - 1U] + (len * cosf(a));
    ++m->points;
    m->unsaved = true;
}

static bool locate_(const map_t *m, int ap, float *x, float *y)
{
    float w = 0.0f, wx = 0.0f, wy = 0.0f;
    float x0 = 0.0f, x1 = 0.0f, y0 = 0.0f, y1 = 0.0f;
    int lo = 0, hi = -128;
    uint16_t n = 0U;
    for(uint16_t i = 0U; i < m->points; ++i)
    {
        const int s = m->sig[i][ap];
        if(s == 0) continue;
        if((n == 0U) || (m->x[i] < x0)) x0 = m->x[i];
        if((n == 0U) || (m->x[i] > x1)) x1 = m->x[i];
        if((n == 0U) || (m->y[i] < y0)) y0 = m->y[i];
        if((n == 0U) || (m->y[i] > y1)) y1 = m->y[i];
        if(s < lo) lo = s;
        if(s > hi) hi = s;
        ++n;
        const float p = powf(10.0f, (float)(s + 60) / 10.0f);
        w += p;
        wx += p * m->x[i];
        wy += p * m->y[i];
    }
    if((n < MAP_EST_POINTS) || ((hi - lo) < MAP_EST_RANGE_DB) ||
       (((x1 - x0) + (y1 - y0)) < MAP_EST_SPREAD_M)) return false;
    *x = wx / w;
    *y = wy / w;
    return true;
}

/* dir +1 = next weaker, -1 = next stronger, 0 = strongest (by best signal so far). */
static int pick_(const map_t *m, int dir)
{
    int best = -1;
    for(int i = 0; i < m->aps; ++i)
    {
        if((dir != 0) && (m->sel >= 0))
        {
            const int cur = m->ap[m->sel].best;
            if(i == m->sel) continue;
            const bool weaker = (m->ap[i].best < cur) || ((m->ap[i].best == cur) && (i > m->sel));
            if(weaker != (dir > 0)) continue;
        }
        if(best < 0) best = i;
        else if((dir >= 0) ? (m->ap[i].best > m->ap[best].best) : (m->ap[i].best <= m->ap[best].best)) best = i;
    }
    return (best < 0) ? m->sel : best;
}

static void draw_(const map_t *m)
{
    float ax = 0.0f, ay = 0.0f;
    const bool located = (m->sel >= 0) && locate_(m, m->sel, &ax, &ay);
    float x0 = 0.0f, x1 = 0.0f, y0 = 0.0f, y1 = 0.0f;
    char line[24];

    /* The estimate always lies within the path, so the path alone sets the view. */
    for(uint16_t i = 0U; i < m->points; ++i)
    {
        x0 = fminf(x0, m->x[i]); x1 = fmaxf(x1, m->x[i]);
        y0 = fminf(y0, m->y[i]); y1 = fmaxf(y1, m->y[i]);
    }
    const float scale = fminf((float)VIEW_W / fmaxf(x1 - x0, 12.0f), (float)VIEW_H / fmaxf(y1 - y0, 7.0f));
    const float ox = (float)VIEW_X0 + (((float)VIEW_W - ((x0 + x1) * scale)) / 2.0f);
    const float oy = (float)(VIEW_Y0 + TRICK_UI_LIFT) + (((float)VIEW_H + ((y0 + y1) * scale)) / 2.0f);

    poom_arduboy_clear();
    for(uint16_t i = 0U; i < m->points; ++i)
    {
        const int s = (m->sel >= 0) ? m->sig[i][m->sel] : 0;
        const int16_t size = ((s == 0) || (s < -80)) ? 1 : (s < -65) ? 2 : 3;
        poom_arduboy_fill_rect((int16_t)lroundf(ox + (m->x[i] * scale)) - (size / 2),
                               (int16_t)lroundf(oy - (m->y[i] * scale)) - (size / 2), size, size, WHITE);
    }
    if(located)
    {
        const int16_t px = (int16_t)lroundf(ox + (ax * scale)), py = (int16_t)lroundf(oy - (ay * scale));
        poom_arduboy_fill_rect(px - 2, py - 2, 5, 5, BLACK);
        poom_arduboy_draw_circle(px, py, 3, WHITE);
        poom_arduboy_draw_pixel(px, py, WHITE);
    }
    const float ux = m->x[m->points - 1U], uy = m->y[m->points - 1U];
    trick_ui_arrow((int16_t)lroundf(ox + (ux * scale)), (int16_t)(lroundf(oy - (uy * scale)) - TRICK_UI_LIFT),
                   trick_motion_heading(), 4.0f);
    poom_arduboy_draw_fast_vline(PANEL_X - 3, 7 + TRICK_UI_LIFT, 47, WHITE);

    if(m->radio_error) trick_ui_text(PANEL_X, 10, "RADIO ERR");
    else if(m->sel < 0) trick_ui_text(PANEL_X, 10, "SCANNING");
    else
    {
        const map_ap_t *a = &m->ap[m->sel];
        if(a->name[0] != '\0') trick_ui_text_clip(PANEL_X, 10, a->name);
        else trick_ui_text(PANEL_X, 10, "HIDDEN");
        (void)snprintf(line, sizeof(line), "BEST %d", (int)a->best);
        trick_ui_text(PANEL_X, 17, line);
        if(located)
        {
            const float dx = ax - ux, dy = ay - uy;
            (void)snprintf(line, sizeof(line), "%d M", (int)lroundf(sqrtf((dx * dx) + (dy * dy))));
            trick_ui_text(PANEL_X, 24, line);
            trick_ui_arrow(119, 26, (atan2f(dx, dy) * 180.0f / 3.14159265f) - trick_motion_heading(), 4.0f);
        }
        else trick_ui_text(PANEL_X, 24, "WALK MORE");
    }
    (void)snprintf(line, sizeof(line), "%u APS", (unsigned)m->aps);
    trick_ui_text(PANEL_X, 34, line);
    (void)snprintf(line, sizeof(line), "%lu STEPS", (unsigned long)m->steps);
    trick_ui_text(PANEL_X, 41, line);
    (void)snprintf(line, sizeof(line), "%d M WIDE", (int)lroundf((float)VIEW_W / scale));
    trick_ui_text(PANEL_X, 48, line);
}

/* Returns false on failure; name receives the file name. The table must be locked or idle. */
static bool save_(map_t *m, char *name, size_t name_len)
{
    char path[40];
    struct stat st;
    bool ok = false;
    unsigned n = 1U;

    if(!trick_sd_begin()) return false;
    for(; n < 1000U; ++n)
    {
        (void)snprintf(path, sizeof(path), TRICK_SD_DIR "/map_%03u.csv", n);
        if(stat(path, &st) != 0) break;
    }
    FILE *f = (n < 1000U) ? fopen(path, "w") : NULL;
    if(f != NULL)
    {
        ok = fprintf(f, "# Approximate metres from the start; +y is the way you faced at the start\n"
                        "type,bssid,name,channel,rssi_dbm,x_m,y_m\n") > 0;
        for(uint16_t i = 0U; i < m->points; ++i)
        {
            ok = (fprintf(f, "path,,,,,%.1f,%.1f\n", (double)m->x[i], (double)m->y[i]) > 0) && ok;
        }
        for(uint8_t k = 0U; k < m->aps; ++k)
        {
            const map_ap_t *a = &m->ap[k];
            char id[20];
            float x, y;
            (void)snprintf(id, sizeof(id), "%02X:%02X:%02X:%02X:%02X:%02X", a->bssid[0], a->bssid[1], a->bssid[2],
                           a->bssid[3], a->bssid[4], a->bssid[5]);
            if(locate_(m, k, &x, &y))
            {
                ok = (fprintf(f, "ap,%s,%s,%u,%d,%.1f,%.1f\n", id, a->name, (unsigned)a->channel, (int)a->best,
                              (double)x, (double)y) > 0) && ok;
            }
            else
            {
                ok = (fprintf(f, "ap,%s,%s,%u,%d,,\n", id, a->name, (unsigned)a->channel, (int)a->best) > 0) && ok;
            }
            for(uint16_t i = 0U; i < m->points; ++i)
            {
                if(m->sig[i][k] == 0) continue;
                ok = (fprintf(f, "sample,%s,,%u,%d,%.1f,%.1f\n", id, (unsigned)a->channel, (int)m->sig[i][k],
                              (double)m->x[i], (double)m->y[i]) > 0) && ok;
            }
        }
        ok = (fclose(f) == 0) && ok;
        (void)snprintf(name, name_len, "MAP_%03u.CSV", n);
    }
    trick_sd_end();
    if(ok) m->unsaved = false;
    return ok;
}

static void map_task_(void *arg)
{
    map_t *m;
    char file[16] = "";
    bool running = true;
    (void)arg;

    m = heap_caps_calloc(1U, sizeof(*m), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if(m != NULL) m->lock = xSemaphoreCreateMutex();
    if((m == NULL) || (m->lock == NULL) || !trick_motion_start())
    {
        trick_ui_message("WIFI MAP", (m == NULL) || (m->lock == NULL) ? "NOT ENOUGH MEMORY" : "NO MOTION SENSOR", "");
        if((m != NULL) && (m->lock != NULL)) vSemaphoreDelete(m->lock);
        free(m);
        while(trick_ui_button(1000U) != BUTTON_B) {}
        trick_ui_leave();
        return;
    }
    m->sel = -1;
    m->points = 1U;

    trick_ui_message("WIFI MAP", "HOLD STILL A MOMENT", "POINT IT WHERE YOU WALK");
    while(trick_motion_state() == TRICK_MOTION_CALIBRATING)
    {
        if(trick_ui_button(100U) == BUTTON_B)
        {
            trick_motion_stop();
            vSemaphoreDelete(m->lock);
            free(m);
            trick_ui_leave();
            return;
        }
    }

    s_m = m;
    if(xTaskCreate(map_worker_, "trick_map", MAP_WORK_STACK, m, MAP_WORK_PRIO, NULL) != pdPASS)
    {
        m->worker_done = true;
        m->radio_error = true;
    }

    while(running)
    {
        const uint8_t button = trick_ui_button(MAP_TICK_MS);
        (void)xSemaphoreTake(m->lock, portMAX_DELAY);
        walk_(m);
        if((button == BUTTON_UP) || (button == BUTTON_DOWN))
        {
            m->sel = pick_(m, (button == BUTTON_DOWN) ? 1 : -1);
            m->user_picked = true;
        }
        else if(button == BUTTON_B) running = false;
        else if(button == BUTTON_A)
        {
            const bool ok = save_(m, file, sizeof(file));
            (void)xSemaphoreGive(m->lock);
            trick_ui_message("WIFI MAP", ok ? "SAVED TO /TRICK" : "COULD NOT SAVE", ok ? file : "CHECK THE SD CARD");
            (void)trick_ui_button(1500U);
            continue;
        }
        if(!m->user_picked) m->sel = pick_(m, 0);
        draw_(m);
        const bool full = m->full;
        (void)xSemaphoreGive(m->lock);
        trick_ui_finish("WIFI MAP", full ? "FULL" : NULL, "PICK", "SAVE", NULL, "BACK");
    }

    trick_ui_message("WIFI MAP", "CLOSING...", "");
    m->stop = true;
    while(!m->worker_done) vTaskDelay(pdMS_TO_TICKS(20U));
    s_m = NULL;
    trick_motion_stop();
    if(m->unsaved && (m->points >= MAP_AUTOSAVE_MIN))
    {
        const bool ok = save_(m, file, sizeof(file));
        trick_ui_message("WIFI MAP", ok ? "SAVED TO /TRICK" : "MAP NOT SAVED", ok ? file : "CHECK THE SD CARD");
        (void)trick_ui_button(1500U);
    }
    vSemaphoreDelete(m->lock);
    free(m);
    trick_ui_leave();
}

void menu_trick_map_show(void)
{
    trick_ui_launch(map_task_, "trick_map_ui");
}
