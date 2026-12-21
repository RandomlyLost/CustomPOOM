// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/**
 * @file menu_beast_sdr.c
 * @brief THE BEAST > ESP SDR launcher.
 *
 * ESP-SDR (https://github.com/ESPARGOS/esp-sdr, GPL-3.0-or-later) is a separate firmware image.
 * It needs link-time hooks into the Wi-Fi PHY library and its own memory layout, so it cannot
 * share the POOM image. It lives in `ota_1`, the same slot that GAME SLOT uses, and boots
 * through the same one-shot policy: any reset or power cycle returns to POOM, and
 * LEFT + A + B held for 2 s (or B held in ESP-SDR) exits on purpose.
 */

#include "menu_beast_sdr.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "Arduboy2.h"
#include "esp_err.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "poom_boot_policy.h"
#include "poom_sbus.h"

#define POOM_MENU_RESUME_TOPIC "poom/menu/resume"

#define MENU_BEAST_SDR_REFRESH_MS (120U)
#define MENU_BEAST_SDR_STACK      (4096U)
#define MENU_BEAST_SDR_PRIO       (4U)

#define HEADER_H (11)

#ifndef BTN_A
#define BTN_A (0U)
#endif

#ifndef BTN_B
#define BTN_B (1U)
#endif

#ifndef BUTTON_SINGLE_CLICK
#define BUTTON_SINGLE_CLICK (4U)
#endif

/** File names looked up in `/sdcard/apps` when `ota_1` holds a game instead of ESP-SDR. */
static const char* const s_sdr_files[] = {
    "/sdcard/apps/ESP_SDR.bin",
    "/sdcard/apps/esp_sdr.bin",
    "/sdcard/apps/esp-sdr.bin",
    "/sdcard/apps/ESP-SDR.bin",
};

typedef struct
{
    uint8_t button;
    uint8_t event;
    uint32_t ts_ms;
} menu_beast_sdr_button_msg_t;

typedef enum
{
    /** ESP-SDR is in ota_1: A reboots into it. */
    MENU_BEAST_SDR_STATE_READY = 0,
    /** ota_1 holds something else: A installs ESP-SDR from the SD card. */
    MENU_BEAST_SDR_STATE_MISSING,
    /** Writing ESP-SDR into ota_1. */
    MENU_BEAST_SDR_STATE_BUSY,
    /** Error screen. */
    MENU_BEAST_SDR_STATE_ERROR,
} menu_beast_sdr_state_t;

static volatile bool s_active = false;
static volatile bool s_exit_requested = false;
static volatile bool s_primary_requested = false;
static bool s_buttons_subscribed = false;
static TaskHandle_t s_task = NULL;
static char s_sbus_user[] = "menu_beast_sdr";
static menu_beast_sdr_state_t s_state = MENU_BEAST_SDR_STATE_READY;
static const char* s_error_line = "";

static void menu_beast_sdr_button_cb_(const poom_sbus_msg_t* msg, void* user_ctx);

static void menu_beast_sdr_publish_resume_(void)
{
    const uint8_t token = 1U;
    (void)poom_sbus_publish(POOM_MENU_RESUME_TOPIC, &token, sizeof(token), 0U);
}

static void menu_beast_sdr_exit_(void)
{
    s_active = false;
    s_exit_requested = false;
    s_primary_requested = false;

    if(s_buttons_subscribed)
    {
        (void)poom_sbus_unsubscribe_cb("input/button", menu_beast_sdr_button_cb_, s_sbus_user);
        s_buttons_subscribed = false;
    }

    s_task = NULL;
    menu_beast_sdr_publish_resume_();
}

static void menu_beast_sdr_print_at_(int16_t x, int16_t y, const char* text)
{
    poom_arduboy_set_cursor(x, y);
    (void)poom_arduboy_print(text);
}

static void menu_beast_sdr_draw_frame_(const char* title)
{
    const size_t width = strlen(title) * 6U;
    const int16_t x = (width < (size_t)ARDUBOY_WIDTH) ? (int16_t)((ARDUBOY_WIDTH - (int16_t)width) / 2) : 0;

    poom_arduboy_clear();
    poom_arduboy_set_text_size(1);
    menu_beast_sdr_print_at_(x, 2, title);
    poom_arduboy_fill_rect(0, 0, ARDUBOY_WIDTH, HEADER_H, INVERT);
}

static void menu_beast_sdr_draw_(void)
{
    switch(s_state)
    {
        case MENU_BEAST_SDR_STATE_MISSING:
            menu_beast_sdr_draw_frame_("ESP SDR");
            menu_beast_sdr_print_at_(0, 14, "SDR NOT IN SLOT");
            menu_beast_sdr_print_at_(0, 24, "(A GAME REPLACED IT)");
            menu_beast_sdr_print_at_(0, 34, "A: INSTALL FROM SD");
            menu_beast_sdr_print_at_(0, 44, "/apps/ESP_SDR.bin");
            menu_beast_sdr_print_at_(0, 56, "A:INSTALL");
            menu_beast_sdr_print_at_(72, 56, "B:BACK");
            break;
        case MENU_BEAST_SDR_STATE_BUSY:
            menu_beast_sdr_draw_frame_("ESP SDR");
            menu_beast_sdr_print_at_(10, 24, "INSTALLING SDR...");
            menu_beast_sdr_print_at_(10, 36, "PLEASE WAIT");
            break;
        case MENU_BEAST_SDR_STATE_ERROR:
            menu_beast_sdr_draw_frame_("ESP SDR");
            menu_beast_sdr_print_at_(0, 16, "COULD NOT START:");
            menu_beast_sdr_print_at_(0, 28, s_error_line);
            menu_beast_sdr_print_at_(72, 56, "B:BACK");
            break;
        case MENU_BEAST_SDR_STATE_READY:
        default:
            menu_beast_sdr_draw_frame_("ESP SDR");
            menu_beast_sdr_print_at_(0, 14, "REBOOTS INTO SDR");
            menu_beast_sdr_print_at_(0, 24, "USE USB + WEB VIEWER");
            menu_beast_sdr_print_at_(0, 34, "EXIT: HOLD B, OR");
            menu_beast_sdr_print_at_(0, 44, "LEFT+A+B FOR 2S");
            menu_beast_sdr_print_at_(0, 56, "A:START");
            menu_beast_sdr_print_at_(72, 56, "B:BACK");
            break;
    }

    poom_arduboy_display();
}

static const char* menu_beast_sdr_find_file_(void)
{
    struct stat st;

    for(size_t i = 0U; i < (sizeof(s_sdr_files) / sizeof(s_sdr_files[0])); i++)
    {
        if((stat(s_sdr_files[i], &st) == 0) && S_ISREG(st.st_mode) && (st.st_size > 0))
        {
            return s_sdr_files[i];
        }
    }

    return NULL;
}

static void menu_beast_sdr_boot_(void)
{
    const esp_err_t err = poom_boot_policy_boot_sdr();

    if(err != ESP_OK)
    {
        s_error_line = (err == ESP_ERR_NOT_FOUND) ? "SDR IMAGE MISSING" : "BOOT SELECT FAILED";
        s_state = MENU_BEAST_SDR_STATE_ERROR;
        return;
    }

    menu_beast_sdr_draw_frame_("ESP SDR");
    menu_beast_sdr_print_at_(10, 28, "STARTING SDR...");
    poom_arduboy_display();
    vTaskDelay(pdMS_TO_TICKS(300U));
    esp_restart();
}

static void menu_beast_sdr_install_(void)
{
    const char* path;
    esp_err_t err;

    s_state = MENU_BEAST_SDR_STATE_BUSY;
    menu_beast_sdr_draw_();
    vTaskDelay(pdMS_TO_TICKS(20U));

    err = poom_boot_policy_prepare_apps_dir();
    if(err != ESP_OK)
    {
        s_error_line = "NO SD CARD";
        s_state = MENU_BEAST_SDR_STATE_ERROR;
        return;
    }

    path = menu_beast_sdr_find_file_();
    if(path == NULL)
    {
        s_error_line = "NO /apps/ESP_SDR.bin";
        s_state = MENU_BEAST_SDR_STATE_ERROR;
        return;
    }

    err = poom_boot_policy_install(path);
    if((err != ESP_OK) || !poom_boot_policy_sdr_present())
    {
        s_error_line = (err == ESP_OK) ? "FILE IS NOT ESP SDR" : "INSTALL FAILED";
        s_state = MENU_BEAST_SDR_STATE_ERROR;
        return;
    }

    menu_beast_sdr_boot_();
}

static void menu_beast_sdr_button_cb_(const poom_sbus_msg_t* msg, void* user_ctx)
{
    menu_beast_sdr_button_msg_t ev;

    (void)user_ctx;

    if((msg == NULL) || (msg->len < sizeof(ev)))
    {
        return;
    }

    (void)memcpy(&ev, msg->data, sizeof(ev));
    if(ev.event != BUTTON_SINGLE_CLICK)
    {
        return;
    }

    if(s_state == MENU_BEAST_SDR_STATE_BUSY)
    {
        return;
    }

    if(ev.button == BTN_B)
    {
        s_exit_requested = true;
    }
    else if((ev.button == BTN_A) && (s_state != MENU_BEAST_SDR_STATE_ERROR))
    {
        s_primary_requested = true;
    }
}

static void menu_beast_sdr_task_(void* arg)
{
    (void)arg;

    while(s_active)
    {
        if(s_exit_requested)
        {
            break;
        }

        if(s_primary_requested)
        {
            s_primary_requested = false;
            if(s_state == MENU_BEAST_SDR_STATE_READY)
            {
                menu_beast_sdr_boot_();
            }
            else if(s_state == MENU_BEAST_SDR_STATE_MISSING)
            {
                menu_beast_sdr_install_();
            }
        }

        menu_beast_sdr_draw_();
        vTaskDelay(pdMS_TO_TICKS(MENU_BEAST_SDR_REFRESH_MS));
    }

    menu_beast_sdr_exit_();
    vTaskDelete(NULL);
}

void menu_beast_sdr_show(void)
{
    if(s_task != NULL)
    {
        return;
    }

    s_active = true;
    s_exit_requested = false;
    s_primary_requested = false;
    s_state = poom_boot_policy_sdr_present() ? MENU_BEAST_SDR_STATE_READY : MENU_BEAST_SDR_STATE_MISSING;

    if(!s_buttons_subscribed)
    {
        if(poom_sbus_subscribe_cb("input/button", menu_beast_sdr_button_cb_, s_sbus_user))
        {
            s_buttons_subscribed = true;
        }
        else
        {
            s_active = false;
            menu_beast_sdr_publish_resume_();
            return;
        }
    }

    if(xTaskCreate(menu_beast_sdr_task_, "menu_beast_sdr", MENU_BEAST_SDR_STACK, NULL, MENU_BEAST_SDR_PRIO, &s_task) !=
       pdPASS)
    {
        s_task = NULL;
        menu_beast_sdr_exit_();
    }
}
