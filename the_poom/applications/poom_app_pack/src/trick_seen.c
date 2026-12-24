// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

#include "trick_seen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sd_card.h"

#define SEEN_FILE         TRICK_SD_DIR "/seen.bin"
#define SEEN_TEMP         TRICK_SD_DIR "/seen.tmp"
#define SEEN_BAD          TRICK_SD_DIR "/seen.bad"
#define SEEN_MAGIC        (0x314B5254UL) /* "TRK1" */
#define SEEN_REOPEN_US    (600000000LL)

typedef struct
{
    uint32_t magic;
    uint16_t session;
    uint16_t count;
} seen_header_t;

static trick_seen_table_t s_table;
static SemaphoreHandle_t s_lock;
static bool s_we_mounted;
/* End of the last visit in this boot; negative until the first one ends. */
static int64_t s_last_end_us = -1;
static bool s_visiting;

bool trick_sd_begin(void)
{
    s_we_mounted = !sd_card_is_mounted();
    if(s_we_mounted && (sd_card_mount() != ESP_OK))
    {
        s_we_mounted = false;
        return false;
    }
    (void)mkdir(TRICK_SD_DIR, 0775);
    return true;
}

void trick_sd_end(void)
{
    if(s_we_mounted) (void)sd_card_unmount();
    s_we_mounted = false;
}

static bool seen_load_file_(const char *path)
{
    seen_header_t h;
    bool ok = false;
    FILE *f = fopen(path, "rb");
    if(f == NULL) return false;
    if((fread(&h, sizeof(h), 1U, f) == 1U) && (h.magic == SEEN_MAGIC) && (h.count <= s_table.cap) &&
       (fread(s_table.entries, sizeof(trick_seen_entry_t), h.count, f) == h.count))
    {
        s_table.count = h.count;
        s_table.session = h.session;
        ok = true;
        /* Text comes from a removable card: never trust its terminators. */
        for(uint16_t i = 0U; i < h.count; ++i) s_table.entries[i].name[sizeof(s_table.entries[i].name) - 1U] = '\0';
    }
    (void)fclose(f);
    return ok;
}

bool trick_seen_open(bool new_visit)
{
    struct stat st;

    if(s_lock == NULL) s_lock = xSemaphoreCreateMutex();
    if((s_lock == NULL) || (s_table.entries != NULL)) return s_table.entries != NULL;

    (void)memset(&s_table, 0, sizeof(s_table));
    if(!trick_sd_begin()) return false;

    s_table.cap = TRICK_SEEN_CAP;
    s_table.entries = heap_caps_calloc(s_table.cap, sizeof(trick_seen_entry_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if(s_table.entries != NULL)
    {
        /* seen.tmp alone means power was lost between the two renames of a save. */
        if(!seen_load_file_(SEEN_FILE))
        {
            if(stat(SEEN_FILE, &st) == 0)
            {
                (void)unlink(SEEN_BAD);
                (void)rename(SEEN_FILE, SEEN_BAD);
            }
            (void)seen_load_file_(SEEN_TEMP);
        }
        if(new_visit && ((s_table.session == 0U) || (s_last_end_us < 0) ||
                         ((esp_timer_get_time() - s_last_end_us) > SEEN_REOPEN_US)))
        {
            ++s_table.session;
            s_table.dirty = true;
        }
    }
    trick_sd_end();
    s_visiting = new_visit;
    return s_table.entries != NULL;
}

bool trick_seen_note(trick_kind_t kind, const uint8_t addr[6], const char *name,
                     uint16_t *earlier, bool *done)
{
    bool alert = false;
    *earlier = 0U;
    *done = true;
    if(s_table.entries == NULL) return false;
    if(xSemaphoreTake(s_lock, 0) != pdTRUE)
    {
        *done = false;
        return false;
    }
    alert = trick_seen_table_note(&s_table, kind, addr, name, earlier);
    (void)xSemaphoreGive(s_lock);
    return alert;
}

void trick_seen_save(void)
{
    if((s_table.entries == NULL) || !s_table.dirty) return;
    (void)xSemaphoreTake(s_lock, portMAX_DELAY);
    if(trick_sd_begin())
    {
        const seen_header_t h = {.magic = SEEN_MAGIC, .session = s_table.session, .count = s_table.count};
        FILE *f = fopen(SEEN_TEMP, "wb");
        if(f != NULL)
        {
            bool ok = (fwrite(&h, sizeof(h), 1U, f) == 1U) &&
                      (fwrite(s_table.entries, sizeof(trick_seen_entry_t), h.count, f) == h.count);
            ok = (fclose(f) == 0) && ok;
            if(ok)
            {
                (void)unlink(SEEN_FILE);
                if(rename(SEEN_TEMP, SEEN_FILE) == 0) s_table.dirty = false;
            }
        }
        trick_sd_end();
    }
    (void)xSemaphoreGive(s_lock);
}

void trick_seen_close(void)
{
    if(s_table.entries == NULL) return;
    trick_seen_save();
    if(s_visiting) s_last_end_us = esp_timer_get_time();
    free(s_table.entries);
    (void)memset(&s_table, 0, sizeof(s_table));
}

trick_seen_table_t *trick_seen_table(void)
{
    return &s_table;
}
