// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

#include "trick_ui.h"

#include <math.h>
#include <string.h>

#include "Arduboy2.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "input_events.h"
#include "poom_sbus.h"
#include "poom_ui_menu.h"
#include "trick_core.h"

#define POOM_MENU_RESUME_TOPIC "poom/menu/resume"
#define UI_STACK               (6144U) /* mounts the SD card and prints floats */
#define UI_PRIO                (4U)

#ifndef BUTTON_SINGLE_CLICK
#define BUTTON_SINGLE_CLICK (4U)
#endif

static QueueHandle_t s_queue;
static volatile bool s_open;
static char s_user[] = "trick_ui";

static void ui_button_cb_(const poom_sbus_msg_t *msg, void *user)
{
    button_event_msg_t ev;
    (void)user;
    if((msg == NULL) || (msg->len < sizeof(ev)) || !s_open) return;
    (void)memcpy(&ev, msg->data, sizeof(ev));
    if(ev.event == BUTTON_SINGLE_CLICK) (void)xQueueSend(s_queue, &ev.button, 0);
}

static void ui_resume_menu_(void)
{
    const uint8_t token = 1U;
    (void)poom_sbus_unsubscribe_cb("input/button", ui_button_cb_, s_user);
    s_open = false;
    (void)poom_sbus_publish(POOM_MENU_RESUME_TOPIC, &token, sizeof(token), 0);
}

void trick_ui_launch(void (*task)(void *), const char *name)
{
    if(s_open) return;
    /* Kept for the life of the firmware so a late button callback never meets a freed queue. */
    if(s_queue == NULL) s_queue = xQueueCreate(8U, sizeof(uint8_t));
    if(s_queue != NULL)
    {
        (void)xQueueReset(s_queue);
        s_open = true;
        if(poom_sbus_subscribe_cb("input/button", ui_button_cb_, s_user) &&
           (xTaskCreate(task, name, UI_STACK, NULL, UI_PRIO, NULL) == pdPASS))
        {
            return;
        }
    }
    ui_resume_menu_();
}

uint8_t trick_ui_button(uint32_t wait_ms)
{
    uint8_t button;
    return (xQueueReceive(s_queue, &button, pdMS_TO_TICKS(wait_ms)) == pdTRUE) ? button : TRICK_UI_NONE;
}

void trick_ui_leave(void)
{
    ui_resume_menu_();
    vTaskDelete(NULL);
}

void trick_ui_finish(const char *title, const char *right, const char *ud, const char *a,
                     const char *r, const char *b)
{
    poom_ui_frame_t frame;
    poom_ui_frame_init(&frame);
    poom_ui_frame_header(&frame, title);
    frame.right = right;
    poom_ui_frame_controls_ex(&frame, ud, a, r, b);
    poom_ui_frame_finish(&frame);
    poom_arduboy_display();
}

void trick_ui_message(const char *title, const char *line1, const char *line2)
{
    poom_arduboy_clear();
    trick_ui_text((int16_t)((128 - poom_ui_text_width(line1)) / 2), 24, line1);
    trick_ui_text((int16_t)((128 - poom_ui_text_width(line2)) / 2), 34, line2);
    trick_ui_finish(title, NULL, NULL, NULL, NULL, "BACK");
}

void trick_ui_text(int16_t x, int16_t y, const char *text)
{
    poom_ui_text_draw(x, (int16_t)(y + TRICK_UI_LIFT), text, WHITE);
}

void trick_ui_text_clip(int16_t x, int16_t y, const char *text)
{
    char buf[24];
    size_t n = strnlen(text, sizeof(buf) - 1U);
    (void)memcpy(buf, text, n);
    buf[n] = '\0';
    while((n > 0U) && ((x + poom_ui_text_width(buf)) > 125)) buf[--n] = '\0';
    trick_ui_text(x, y, buf);
}

void trick_ui_arrow(int16_t x, int16_t y, float deg, float len)
{
    const float a = deg * 3.14159265f / 180.0f;
    const float s = sinf(a), c = cosf(a);
    const float w = len * 0.45f;
    y = (int16_t)(y + TRICK_UI_LIFT);
    poom_arduboy_fill_triangle((int16_t)lroundf((float)x + (len * s)), (int16_t)lroundf((float)y - (len * c)),
                               (int16_t)lroundf((float)x - (w * s) + (w * c)), (int16_t)lroundf((float)y + (w * c) + (w * s)),
                               (int16_t)lroundf((float)x - (w * s) - (w * c)), (int16_t)lroundf((float)y + (w * c) - (w * s)),
                               WHITE);
}

const char *trick_ui_side(float relative_deg)
{
    static const char *const names[8] = {"AHEAD", "AHEAD RIGHT", "RIGHT", "BACK RIGHT",
                                         "BEHIND", "BACK LEFT", "LEFT", "AHEAD LEFT"};
    return names[(uint32_t)((trick_wrap360(relative_deg) / 45.0f) + 0.5f) % 8U];
}
