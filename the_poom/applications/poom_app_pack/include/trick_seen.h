// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/**
 * @file trick_seen.h
 * @brief Address memory kept on the SD card for THE TRICK's "seen before" alert.
 */

#ifndef TRICK_SEEN_H
#define TRICK_SEEN_H

#include "trick_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Set to 1 to bring back the SEEN BEFORE menu entry and the radar's alert. While 0, the radar never
 * opens the memory, so no address is stored and every trick_seen_* call does nothing.
 */
#define TRICK_SEEN_ENABLED (0)

#define TRICK_SD_DIR "/sdcard/trick"

/**
 * Loads the memory from the SD card. With @p new_visit, starts a new session unless the last one
 * ended under 10 minutes ago in this same boot, so reopening a tool does not alert again.
 * @return true when the memory is backed by the SD card. When false, nothing is remembered.
 */
bool trick_seen_open(bool new_visit);

/** See trick_seen_table_note(). Returns false in @p done when the memory was busy; try again. */
bool trick_seen_note(trick_kind_t kind, const uint8_t addr[6], const char *name,
                     uint16_t *earlier, bool *done);

/** Writes the memory if it changed. */
void trick_seen_save(void);

/** Saves and frees the memory. */
void trick_seen_close(void);

/** Direct access for the SEEN BEFORE screen, which is the only user while it is open. */
trick_seen_table_t *trick_seen_table(void);

/** Mounts the SD card and creates TRICK_SD_DIR. Pair with trick_sd_end(). */
bool trick_sd_begin(void);
void trick_sd_end(void);

#ifdef __cplusplus
}
#endif

#endif /* TRICK_SEEN_H */
