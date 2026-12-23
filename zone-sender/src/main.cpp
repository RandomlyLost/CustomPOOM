// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/*
 * Zone sender for THE TRICK > HEARTBEAT SENSOR.
 *
 * Shows up as a Wi-Fi network called ZONE-<name> and sends 20 tiny frames a second, which the POOM
 * uses to feel movement on the path between them. It listens to nothing and records nothing. The
 * network has a random password made at every start, so nobody can join it.
 *
 * Its own beacons will not do: a 2.4 GHz network sends them at a legacy rate that carries no
 * channel information, so the extra frames go out at 6 Mbit/s (OFDM).
 */

#include <Arduino.h>

#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

/* ---- Change these ---- */
#define ZONE_NAME    "KITCHEN" /* Different on every board. Capital letters, up to 9 look best. */
#define ZONE_CHANNEL 6         /* 1 to 11, the same on every board. */

#define FRAME_MS 50

static_assert(sizeof(ZONE_NAME) > 1 && sizeof(ZONE_NAME) <= 14, "ZONE_NAME must have 1 to 13 characters");
static_assert(ZONE_CHANNEL >= 1 && ZONE_CHANNEL <= 11, "ZONE_CHANNEL must be 1 to 11");

/* Broadcast vendor-specific action frame: header, category 127, a made-up vendor id, padding. */
static uint8_t s_frame[24 + 1 + 3 + 16] = {
    0xD0, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, /* to everyone */
    0, 0, 0, 0, 0, 0,                   /* from this board */
    0, 0, 0, 0, 0, 0,                   /* network: this board */
    0x00, 0x00,
    127, 0x02, 0x54, 0x5A,
};
static uint32_t s_sent, s_failed;

static void check(esp_err_t err, const char *what)
{
    if(err == ESP_OK) return;
    Serial.printf("%s failed (0x%x), restarting\n", what, (unsigned)err);
    delay(2000);
    esp_restart();
}

void setup()
{
    Serial.begin(115200);

    esp_err_t err = nvs_flash_init();
    if(err != ESP_OK)
    {
        check(nvs_flash_erase(), "nvs erase");
        err = nvs_flash_init();
    }
    check(err, "nvs");
    check(esp_netif_init(), "netif");
    err = esp_event_loop_create_default();
    check((err == ESP_ERR_INVALID_STATE) ? ESP_OK : err, "events"); /* Arduino may have made it. */

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    check(esp_wifi_init(&init), "wifi init");
    check(esp_wifi_set_storage(WIFI_STORAGE_RAM), "wifi storage");
    check(esp_wifi_set_mode(WIFI_MODE_AP), "wifi mode");

    wifi_config_t cfg = {};
    cfg.ap.ssid_len = (uint8_t)snprintf((char *)cfg.ap.ssid, sizeof(cfg.ap.ssid), "ZONE-%s", ZONE_NAME);
    snprintf((char *)cfg.ap.password, sizeof(cfg.ap.password), "%08x%08x%08x", (unsigned)esp_random(),
             (unsigned)esp_random(), (unsigned)esp_random());
    cfg.ap.channel = ZONE_CHANNEL;
    cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    cfg.ap.max_connection = 1;
    cfg.ap.beacon_interval = 100;
    check(esp_wifi_set_config(WIFI_IF_AP, &cfg), "wifi config");
    /* Has to be set between init and start. */
    check(esp_wifi_config_80211_tx_rate(WIFI_IF_AP, WIFI_PHY_RATE_6M), "frame rate");
    check(esp_wifi_start(), "wifi start");

    uint8_t mac[6];
    check(esp_wifi_get_mac(WIFI_IF_AP, mac), "address");
    memcpy(&s_frame[10], mac, 6);
    memcpy(&s_frame[16], mac, 6);
    Serial.printf("ZONE-%s on channel %d\n", ZONE_NAME, ZONE_CHANNEL);
}

void loop()
{
    static uint32_t next_ms = millis();
    static uint32_t report_ms = millis();

    if((int32_t)(millis() - next_ms) >= 0)
    {
        next_ms += FRAME_MS;
        if((int32_t)(millis() - next_ms) > FRAME_MS) next_ms = millis() + FRAME_MS;
        if(esp_wifi_80211_tx(WIFI_IF_AP, s_frame, sizeof(s_frame), true) == ESP_OK) ++s_sent;
        else ++s_failed;
    }
    if(millis() - report_ms >= 5000)
    {
        report_ms = millis();
        Serial.printf("sent %u, failed %u\n", (unsigned)s_sent, (unsigned)s_failed);
    }
    delay(2);
}
