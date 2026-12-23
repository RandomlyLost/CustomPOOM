// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

#include "trick_wifi.h"

#include <stdint.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "poom_wifi_ctrl.h"

#define SCAN_ACTIVE_MIN_MS (40U)
#define SCAN_ACTIVE_MAX_MS (80U)
#define SCAN_PASSIVE_MS    (110U) /* longer than one beacon interval, for radar-protected channels */

static const uint8_t s_channels[] = {
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13,
    36, 40, 44, 48, 52, 56, 60, 64,
    100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
    149, 153, 157, 161, 165,
};
#define CHANNEL_COUNT (sizeof(s_channels))
_Static_assert(CHANNEL_COUNT == TRICK_WIFI_CHANNELS, "update TRICK_WIFI_CHANNELS");

static bool s_refused[CHANNEL_COUNT]; /* not allowed by the current regulatory domain */
static uint8_t s_next;

bool trick_wifi_start(void)
{
    (void)memset(s_refused, 0, sizeof(s_refused));
    s_next = 0U;
    if(poom_wifi_ctrl_init_sta() != ESP_OK)
    {
        (void)poom_wifi_ctrl_deinit();
        return false;
    }
    (void)poom_wifi_ctrl_sta_disconnect();
    (void)esp_wifi_set_ps(WIFI_PS_NONE);
    return true;
}

void trick_wifi_stop(void)
{
    (void)poom_wifi_ctrl_deinit();
}

void trick_wifi_scan_next(trick_wifi_ap_cb_t cb)
{
    wifi_scan_config_t cfg;
    wifi_ap_record_t ap;
    uint16_t found = 0U;
    esp_err_t err;

    for(uint8_t tries = 0U; s_refused[s_next] && (tries < CHANNEL_COUNT); ++tries)
    {
        s_next = (uint8_t)((s_next + 1U) % CHANNEL_COUNT);
    }
    const uint8_t index = s_next;
    s_next = (uint8_t)((s_next + 1U) % CHANNEL_COUNT);

    (void)memset(&cfg, 0, sizeof(cfg));
    cfg.channel = s_channels[index];
    cfg.show_hidden = true;
    cfg.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    cfg.scan_time.active.min = SCAN_ACTIVE_MIN_MS;
    cfg.scan_time.active.max = SCAN_ACTIVE_MAX_MS;
    cfg.scan_time.passive = SCAN_PASSIVE_MS;
    err = esp_wifi_scan_start(&cfg, true);
    if(err != ESP_OK)
    {
        if(err == ESP_ERR_INVALID_ARG) s_refused[index] = true;
        vTaskDelay(pdMS_TO_TICKS(20U));
        return;
    }
    if(esp_wifi_scan_get_ap_num(&found) != ESP_OK) found = 0U;
    while((found-- > 0U) && (esp_wifi_scan_get_ap_record(&ap) == ESP_OK)) cb(&ap);
    (void)esp_wifi_clear_ap_list();
}
