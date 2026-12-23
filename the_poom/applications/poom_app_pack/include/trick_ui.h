// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/**
 * @file trick_ui.h
 * @brief Button queue and frame helpers shared by THE TRICK screens.
 */

#ifndef TRICK_UI_H
#define TRICK_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "button_driver.h"
#include "freertos/FreeRTOS.h"

/** Shared POOM frame content is drawn 3 px low and lifted by poom_ui_frame_finish(). */
#define TRICK_UI_LIFT (3)

#define TRICK_UI_NONE (0xFF)

/** Runs @p task as the only open THE TRICK screen. Returns to the menu if it cannot start. */
void trick_ui_launch(void (*task)(void *), const char *name);

/** Waits for a click. Returns a button_layout_t, or TRICK_UI_NONE on timeout. */
uint8_t trick_ui_button(uint32_t wait_ms);

/** Last call of a screen task: returns to the menu and deletes the task. */
void trick_ui_leave(void);

/** Finishes and shows the frame. @p right and any control except @p b may be NULL. */
void trick_ui_finish(const char *title, const char *right, const char *ud, const char *a,
                     const char *r, const char *b);

/** Shows a two-line message in the shared frame. */
void trick_ui_message(const char *title, const char *line1, const char *line2);

/** Compact text at real screen coordinates (y 8..53). */
void trick_ui_text(int16_t x, int16_t y, const char *text);

/** Same, cut so that it ends before the right edge. */
void trick_ui_text_clip(int16_t x, int16_t y, const char *text);

/** Arrow from (x, y) pointing @p deg clockwise from up, at real screen coordinates. */
void trick_ui_arrow(int16_t x, int16_t y, float deg, float len);

/** Eight-way description of an angle relative to the way the user faces. */
const char *trick_ui_side(float relative_deg);

#endif /* TRICK_UI_H */
