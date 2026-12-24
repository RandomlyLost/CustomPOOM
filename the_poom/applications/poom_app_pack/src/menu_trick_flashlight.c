// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/*
 * THE TRICK > FLASHLIGHT and NIGHTLIGHT
 *
 * Lights LEDs 1 to 6, white for the flashlight and red for the nightlight. UP and DOWN change the
 * brightness in steps of 10%. LEDs 7 to 9 stay off.
 *
 * The menu runs its own colour cycle on the LEDs when no app is open, so the light is on while this
 * screen is open and the cycle takes back over on exit. Each light saves its own brightness.
 */

#include "menu_trick.h"

#include <stdint.h>
#include <stdio.h>

#include "Arduboy2.h"
#include "esp_err.h"
#include "poom_led_rainbow.h"
#include "poom_secrets_store.h"
#include "poom_ui_menu.h"
#include "trick_ui.h"
#include "ws2812.h"

#include "bsp_pong.h"

#define FL_LIT_LEDS   (6)                 /* LEDs 1..6 */
#define FL_RESOLUTION (10 * 1000 * 1000)
#define FL_STEP       (10)                /* percent */
#define FL_DEFAULT    (60)                /* percent */
#define FL_TICK_MS    (80U)

typedef struct
{
    const char *title;
    const char *key;   /* where the brightness is saved */
    uint8_t r, g, b;
} light_t;

static const light_t s_flashlight = {"FLASHLIGHT", "trick_flash", 255U, 255U, 255U};
static const light_t s_nightlight = {"NIGHTLIGHT", "trick_night", 255U, 0U, 0U};

static uint8_t pct_to_u8_(int pct)
{
    if(pct <= 0) return 0U;
    if(pct >= 100) return 255U;
    return (uint8_t)((pct * 255 + 50) / 100);
}

static void apply_(const light_t *light, ws2812_strip_t *strip, bool ok, int pct)
{
    if(!ok) return;
    ws2812_set_brightness(strip, pct_to_u8_(pct));
    for(int i = 0; i < PIN_NUM_LEDS; ++i)
    {
        if(i < FL_LIT_LEDS) ws2812_set_pixel(strip, i, light->r, light->g, light->b, 0U);
        else ws2812_set_pixel(strip, i, 0U, 0U, 0U, 0U);
    }
    (void)ws2812_show(strip);
}

static void draw_(const light_t *light, int pct)
{
    char line[20];

    poom_arduboy_clear();
    for(int i = 0; i < PIN_NUM_LEDS; ++i)
    {
        const int16_t x = (int16_t)(5 + (i * 13));
        const int16_t y = (int16_t)(12 + TRICK_UI_LIFT);
        if(i < FL_LIT_LEDS) poom_arduboy_fill_rect(x, y, 10, 10, WHITE);
        else poom_arduboy_draw_rect(x, y, 10, 10, WHITE);
    }
    (void)snprintf(line, sizeof(line), "BRIGHTNESS %d%%", pct);
    trick_ui_text(4, 30, line);
    poom_arduboy_draw_rect(4, (int16_t)(40 + TRICK_UI_LIFT), 104, 8, WHITE);
    poom_arduboy_fill_rect(5, (int16_t)(41 + TRICK_UI_LIFT), (int16_t)((pct * 102) / 100), 6, WHITE);

    trick_ui_finish(light->title, NULL, "BRIGHT", NULL, NULL, "BACK");
}

static void run_(const light_t *light)
{
    ws2812_strip_t strip;
    uint32_t stored = 0U;
    int pct = FL_DEFAULT;
    bool ok, running = true;

    if(poom_secrets_get_u32(light->key, &stored) == ESP_OK && stored <= 100U) pct = (int)stored;

    (void)poom_led_rainbow_deinit();
    ok = ws2812_init(&strip, PIN_NUM_WS2812, PIN_NUM_LEDS, false, FL_RESOLUTION) == ESP_OK;
    apply_(light, &strip, ok, pct);

    /* Send the pattern once more after the first tick: an update sent while the
     * screen is still opening can land one LED off, later ones do not. */
    bool resend = true;
    while(running)
    {
        draw_(light, pct);
        const uint8_t button = trick_ui_button(FL_TICK_MS);
        int next = pct;
        if(button == BUTTON_B) running = false;
        else if(button == BUTTON_UP) next = (pct + FL_STEP > 100) ? 100 : pct + FL_STEP;
        else if(button == BUTTON_DOWN) next = (pct - FL_STEP < 0) ? 0 : pct - FL_STEP;
        if((next != pct) || resend)
        {
            pct = next;
            resend = false;
            apply_(light, &strip, ok, pct);
        }
    }

    (void)poom_secrets_set_u32(light->key, (uint32_t)pct);
    if(ok)
    {
        ws2812_clear(&strip);
        (void)ws2812_show(&strip);
        ws2812_deinit(&strip);
    }
    poom_led_rainbow_init();
    trick_ui_leave();
}

static void flashlight_task_(void *arg)
{
    (void)arg;
    run_(&s_flashlight);
}

static void nightlight_task_(void *arg)
{
    (void)arg;
    run_(&s_nightlight);
}

void menu_trick_flashlight_show(void)
{
    trick_ui_launch(flashlight_task_, "trick_flashlight");
}

void menu_trick_nightlight_show(void)
{
    trick_ui_launch(nightlight_task_, "trick_nightlight");
}
