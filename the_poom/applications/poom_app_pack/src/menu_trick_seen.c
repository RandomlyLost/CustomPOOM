// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/*
 * THE TRICK > SEEN BEFORE
 *
 * Shows the addresses RADAR remembers, most recent first. Muted ones stay in the list but no
 * longer raise the alert, for the user's own devices.
 */

#include "menu_trick.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Arduboy2.h"
#include "esp_heap_caps.h"
#include "poom_ui_menu.h"
#include "trick_seen.h"
#include "trick_ui.h"

#define SEEN_ROWS (5U)

static int newest_first_(const void *a, const void *b)
{
    const trick_seen_entry_t *e = trick_seen_table()->entries;
    const uint16_t ia = *(const uint16_t *)a, ib = *(const uint16_t *)b;
    if(e[ia].last_session != e[ib].last_session) return (e[ia].last_session < e[ib].last_session) ? 1 : -1;
    return (ia > ib) - (ia < ib);
}

static void draw_(const trick_seen_table_t *t, const uint16_t *order, uint16_t sel)
{
    char line[24];
    const uint16_t top = (sel < 3U) ? 0U
                         : ((t->count > SEEN_ROWS) && (sel > (t->count - 3U))) ? (uint16_t)(t->count - SEEN_ROWS)
                         : (t->count > SEEN_ROWS) ? (uint16_t)(sel - 2U) : 0U;

    poom_arduboy_clear();
    poom_arduboy_set_text_size(1);
    for(uint16_t row = 0U; (row < SEEN_ROWS) && ((top + row) < t->count); ++row)
    {
        const trick_seen_entry_t *e = &t->entries[order[top + row]];
        const int16_t y = (int16_t)(12 + (row * 9U));
        char id[16];
        if(e->name[0] != '\0') (void)snprintf(id, sizeof(id), "%s", e->name);
        else (void)snprintf(id, sizeof(id), "%02X%02X%02X%02X%02X%02X", e->addr[0], e->addr[1], e->addr[2], e->addr[3],
                            e->addr[4], e->addr[5]);
        (void)snprintf(line, sizeof(line), "%-13.13s %c%3u", id, ((e->flags & TRICK_SEEN_IGNORED) != 0U) ? 'M' : ' ',
                       (unsigned)((e->visits > 999U) ? 999U : e->visits));
        poom_arduboy_set_cursor(6, y);
        (void)poom_arduboy_print(line);
        if((top + row) == sel) poom_arduboy_fill_rect(3, (int16_t)(y - 1), 117, 9, INVERT);
    }
    poom_ui_scrollbar_draw(top, SEEN_ROWS, t->count);
    (void)snprintf(line, sizeof(line), "%u", (unsigned)t->count);
    const bool muted = (t->entries[order[sel]].flags & TRICK_SEEN_IGNORED) != 0U;
    trick_ui_finish("SEEN BEFORE", line, "PICK", muted ? "UNMUTE" : "MUTE", "CLEAR", "BACK");
}

static void seen_task_(void *arg)
{
    trick_seen_table_t *t = trick_seen_table();
    uint16_t *order = NULL;
    uint16_t sel = 0U;
    bool confirm = false;
    const bool open = trick_seen_open(false);
    (void)arg;

    if(open && (t->count > 0U))
    {
        order = heap_caps_malloc(t->count * sizeof(*order), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if(order != NULL)
        {
            for(uint16_t i = 0U; i < t->count; ++i) order[i] = i;
            qsort(order, t->count, sizeof(*order), newest_first_);
        }
    }

    for(;;)
    {
        if(!open) trick_ui_message("SEEN BEFORE", "NEEDS AN SD CARD", "TO REMEMBER ADDRESSES");
        else if((t->count == 0U) || (order == NULL)) trick_ui_message("SEEN BEFORE", "NOTHING REMEMBERED YET", "OPEN RADAR FIRST");
        else if(confirm)
        {
            poom_arduboy_clear();
            trick_ui_text(12, 24, "FORGET ALL ADDRESSES?");
            trick_ui_text(12, 34, "THIS CANNOT BE UNDONE");
            trick_ui_finish("SEEN BEFORE", NULL, NULL, "FORGET", NULL, "KEEP");
        }
        else draw_(t, order, sel);

        const uint8_t button = trick_ui_button(1000U);
        if(confirm)
        {
            if(button == BUTTON_A)
            {
                t->count = 0U;
                t->dirty = true;
            }
            if((button == BUTTON_A) || (button == BUTTON_B)) confirm = false;
            continue;
        }
        if(button == BUTTON_B) break;
        if(!open || (t->count == 0U) || (order == NULL)) continue;
        if(button == BUTTON_DOWN) sel = (uint16_t)((sel + 1U) % t->count);
        else if(button == BUTTON_UP) sel = (uint16_t)((sel + t->count - 1U) % t->count);
        else if(button == BUTTON_RIGHT) confirm = true;
        else if(button == BUTTON_A)
        {
            t->entries[order[sel]].flags ^= TRICK_SEEN_IGNORED;
            t->dirty = true;
        }
    }

    trick_seen_close();
    free(order);
    trick_ui_leave();
}

void menu_trick_seen_show(void)
{
    trick_ui_launch(seen_task_, "trick_seen_ui");
}
