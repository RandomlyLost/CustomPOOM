// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/*
 * THE TRICK > LED PAINT
 *
 * Per-LED control of the nine WS2812 LEDs: choose a LED, turn it on or off, and set its red, green
 * and blue (0 to 255). SETTINGS > LED RGB sets the whole strip to one colour; this sets each LED on
 * its own.
 *
 * The pattern is saved, so it comes back when you open this screen again. The menu runs a rainbow on
 * the LEDs the rest of the time, so the pattern shows while this screen is open; it does not stay lit
 * after you leave.
 */

#include "menu_trick.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "Arduboy2.h"
#include "esp_heap_caps.h"
#include "poom_led_rainbow.h"
#include "poom_secrets_store.h"
#include "poom_ui_menu.h"
#include "trick_ui.h"
#include "ws2812.h"

#include "bsp_pong.h"

#define LEDS_TITLE      "LED PAINT"
#define LEDS_KEY        "trick_leds"
#define LEDS_COUNT      (PIN_NUM_LEDS)      /* nine on the POOM */
#define LEDS_BRIGHTNESS (128U)              /* half, so the colours are clear without being harsh */
#define LEDS_RESOLUTION (10 * 1000 * 1000)
#define LEDS_STEP       (17)                /* 0,17,...,255: sixteen even steps per channel */
#define LEDS_TICK_MS    (80U)

typedef struct
{
    uint8_t r, g, b, on;
} led_cfg_t;

typedef enum
{
    ROW_LED = 0,
    ROW_RED,
    ROW_GREEN,
    ROW_BLUE,
    ROW_COUNT,
} led_row_t;

typedef struct
{
    led_cfg_t led[LEDS_COUNT];
    ws2812_strip_t strip;
    bool strip_ok;
    uint8_t sel;   /* chosen LED 0..8 */
    led_row_t row; /* active field */
} leds_t;

static uint8_t adjust_(uint8_t value, int delta)
{
    int v = ((int)value / LEDS_STEP) * LEDS_STEP + (delta * LEDS_STEP);
    if(v < 0) v = 0;
    if(v > 255) v = 255;
    return (uint8_t)v;
}

/* Push the whole pattern to the strip. */
static void apply_(leds_t *s)
{
    if(!s->strip_ok) return;
    for(int i = 0; i < LEDS_COUNT; ++i)
    {
        const led_cfg_t *c = &s->led[i];
        if(c->on) ws2812_set_pixel(&s->strip, i, c->r, c->g, c->b, 0U);
        else ws2812_set_pixel(&s->strip, i, 0U, 0U, 0U, 0U);
    }
    (void)ws2812_show(&s->strip);
}

static void save_(const leds_t *s)
{
    (void)poom_secrets_set_blob(LEDS_KEY, s->led, sizeof(s->led));
}

static void bar_(int16_t y, const char *label, uint8_t value, bool active)
{
    char num[8];
    const int16_t bx = 44, bw = 50;
    trick_ui_text(4, (int16_t)(y + 1), label);
    poom_arduboy_draw_rect(bx, (int16_t)(y + TRICK_UI_LIFT), bw, 7, WHITE);
    poom_arduboy_fill_rect((int16_t)(bx + 1), (int16_t)(y + 1 + TRICK_UI_LIFT),
                           (int16_t)(((int)value * (bw - 2)) / 255), 5, WHITE);
    (void)snprintf(num, sizeof(num), "%u", (unsigned)value);
    trick_ui_text((int16_t)(98), (int16_t)(y + 1), num);
    if(active) poom_arduboy_fill_rect(0, (int16_t)(y + TRICK_UI_LIFT), 2, 7, WHITE);
}

static void draw_(const leds_t *s)
{
    const led_cfg_t *c = &s->led[s->sel];
    char line[20];

    poom_arduboy_clear();
    /* Nine cells: filled = on, outline = off, bracket under the chosen one. */
    for(int i = 0; i < LEDS_COUNT; ++i)
    {
        const int16_t x = (int16_t)(5 + (i * 13));
        const int16_t y = (int16_t)(9 + TRICK_UI_LIFT);
        if(s->led[i].on) poom_arduboy_fill_rect(x, y, 10, 8, WHITE);
        else poom_arduboy_draw_rect(x, y, 10, 8, WHITE);
        if(i == s->sel)
        {
            poom_arduboy_draw_fast_hline(x, (int16_t)(y + 10), 10, WHITE);
        }
    }

    (void)snprintf(line, sizeof(line), "LED %d  %s", (int)(s->sel + 1), c->on ? "ON" : "OFF");
    trick_ui_text(4, 20, line);
    if(s->row == ROW_LED) poom_arduboy_fill_rect(0, (int16_t)(20 + TRICK_UI_LIFT), 2, 7, WHITE);

    bar_(29, "RED", c->r, s->row == ROW_RED);
    bar_(38, "GREEN", c->g, s->row == ROW_GREEN);
    bar_(47, "BLUE", c->b, s->row == ROW_BLUE);

    trick_ui_finish(LEDS_TITLE, NULL, "PICK", "ON/OFF", "SET", "BACK");
}

static void leds_task_(void *arg)
{
    leds_t *s = heap_caps_calloc(1U, sizeof(*s), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    size_t len = sizeof(s->led);
    bool running = true;
    (void)arg;

    if(s == NULL)
    {
        trick_ui_message(LEDS_TITLE, "NOT ENOUGH MEMORY", "");
        while(trick_ui_button(1000U) != BUTTON_B) {}
        trick_ui_leave();
        return;
    }
    if((poom_secrets_get_blob(LEDS_KEY, s->led, &len) != ESP_OK) || (len != sizeof(s->led)))
    {
        (void)memset(s->led, 0, sizeof(s->led));
    }

    /* Take the LEDs from the menu's rainbow while this screen is open. */
    (void)poom_led_rainbow_deinit();
    s->strip_ok = ws2812_init(&s->strip, PIN_NUM_WS2812, LEDS_COUNT, false, LEDS_RESOLUTION) == ESP_OK;
    if(s->strip_ok) ws2812_set_brightness(&s->strip, LEDS_BRIGHTNESS);
    apply_(s);

    /* Send the pattern once more after the first tick: an update sent while the
     * screen is still opening can land one LED off, later ones do not. */
    bool resend = true;
    while(running)
    {
        draw_(s);
        const uint8_t button = trick_ui_button(LEDS_TICK_MS);
        led_cfg_t *c = &s->led[s->sel];
        bool changed = false;

        switch(button)
        {
            case BUTTON_B: running = false; break;
            case BUTTON_UP: s->row = (led_row_t)((s->row + ROW_COUNT - 1U) % ROW_COUNT); break;
            case BUTTON_DOWN: s->row = (led_row_t)((s->row + 1U) % ROW_COUNT); break;
            case BUTTON_A:
                if(s->row == ROW_LED) { c->on ^= 1U; changed = true; }
                break;
            case BUTTON_LEFT:
            case BUTTON_RIGHT:
            {
                const int d = (button == BUTTON_RIGHT) ? 1 : -1;
                if(s->row == ROW_LED) s->sel = (uint8_t)((s->sel + LEDS_COUNT + d) % LEDS_COUNT);
                else
                {
                    uint8_t *ch = (s->row == ROW_RED) ? &c->r : (s->row == ROW_GREEN) ? &c->g : &c->b;
                    *ch = adjust_(*ch, d);
                    c->on = 1U; /* setting a colour turns the LED on */
                    changed = true;
                }
                break;
            }
            default: break;
        }
        if(changed || resend) apply_(s);
        resend = false;
    }

    save_(s);
    if(s->strip_ok)
    {
        ws2812_clear(&s->strip);
        (void)ws2812_show(&s->strip);
        ws2812_deinit(&s->strip);
    }
    poom_led_rainbow_init(); /* hand the LEDs back to the menu's rainbow */
    free(s);
    trick_ui_leave();
}

void menu_trick_leds_show(void)
{
    trick_ui_launch(leds_task_, "trick_leds");
}
