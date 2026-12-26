// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/**
 * @file trick_core.h
 * @brief Hardware-free maths and records shared by THE TRICK tools.
 *
 * Kept free of ESP-IDF headers so tests/host/test_trick_core.c can run it on a computer.
 */

#ifndef TRICK_CORE_H
#define TRICK_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    TRICK_KIND_WIFI = 0,
    TRICK_KIND_BLE,
} trick_kind_t;

/* ---- Distance ---- */

/** Rough indoor distance in metres from signal strength (log-distance model). */
float trick_distance_m(trick_kind_t kind, uint8_t channel, float rssi_dbm);

/* ---- Signal meter ---- */

/**
 * How many of @p leds to light for a signal: 1 = barely heard, all = right next to it.
 * @param shown Number lit now. An LED only goes out once the signal is clearly below its level, so
 *              a wobbling signal does not make it flicker.
 */
uint8_t trick_signal_leds(trick_kind_t kind, float rssi_dbm, uint8_t leds, uint8_t shown);

/* ---- Direction ---- */

#define TRICK_BEARING_BINS   (16U)
#define TRICK_BEARING_AGE_S  (45U)

/**
 * Signal strength per facing direction. The user's body shadows signals from behind, so turning
 * around once with the POOM held in front makes the reading rise and fall once; the peak is the
 * direction of the transmitter.
 */
typedef struct
{
    int16_t rssi_x16[TRICK_BEARING_BINS];
    uint32_t stamp_s[TRICK_BEARING_BINS]; /**< 0 = empty. */
} trick_bearing_t;

/** Adds a reading taken while facing @p heading_deg. @p now_s must be >= 1. */
void trick_bearing_add(trick_bearing_t *b, float heading_deg, float rssi_dbm, uint32_t now_s);

/** Number of directions with a recent reading, 0..TRICK_BEARING_BINS. */
uint8_t trick_bearing_coverage(const trick_bearing_t *b, uint32_t now_s);

/**
 * Estimates the transmitter's direction.
 * @return false when the turn is incomplete or the peak does not stand out from the noise.
 */
bool trick_bearing_fit(const trick_bearing_t *b, uint32_t now_s, float *out_deg);

/** Wraps an angle to [0, 360). */
float trick_wrap360(float deg);

/* ---- Address memory ---- */

#define TRICK_SEEN_CAP       (4096U)
#define TRICK_SEEN_IGNORED   (0x01U)

typedef struct
{
    uint8_t addr[6];
    uint8_t kind;
    uint8_t flags;
    uint16_t visits;       /**< Sessions in which the address was heard, including the last one. */
    uint16_t last_session;
    char name[16];
} trick_seen_entry_t;

typedef struct
{
    trick_seen_entry_t *entries;
    uint16_t count;
    uint16_t cap;
    uint16_t session;
    bool dirty;
} trick_seen_table_t;

/**
 * Records that an address was heard in the current session.
 * @param[out] earlier Number of earlier sessions that heard it.
 * @return true when an alert is due: heard before, first time this session and not ignored.
 */
bool trick_seen_table_note(trick_seen_table_t *t, trick_kind_t kind, const uint8_t addr[6],
                           const char *name, uint16_t *earlier);

/* ---- Movement zones ---- */

#define TRICK_ZONE_NONE (-1)
#define TRICK_ZONE_SEVERAL (-2)

/**
 * Picks the Wi-Fi path that movement disturbs most.
 * Each score is relative to that path's own quiet level, so only a clear lead (1.5 times the
 * runner-up) counts as an answer.
 * @param score Movement strength 0..100 per path.
 * @param moving Whether each path is confirmed to be disturbed.
 * @return Index of the path, TRICK_ZONE_NONE or TRICK_ZONE_SEVERAL.
 */
int trick_zone_pick(const uint8_t *score, const bool *moving, int count);

/** True when two access point addresses look like networks of one router, thus one place. */
bool trick_same_router(const uint8_t a[6], const uint8_t b[6]);

/** True for BLE random addresses that rotate, so remembering them is pointless. */
bool trick_ble_addr_rotates(bool is_random, const uint8_t addr[6]);

/** Copies text, keeping printable ASCII without quotes or commas (CSV and font safe). */
void trick_clean_name(char *dst, size_t dst_len, const char *src, size_t src_len);

#ifdef __cplusplus
}
#endif

#endif /* TRICK_CORE_H */
