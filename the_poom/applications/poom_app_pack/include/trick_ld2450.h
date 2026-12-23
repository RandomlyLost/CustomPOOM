// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/**
 * @file trick_ld2450.h
 * @brief Decoder for the target stream of a HLK-LD2450 24 GHz radar.
 *
 * Kept free of ESP-IDF headers so tests/host/test_trick_ld2450.c can run it on a computer.
 */

#ifndef TRICK_LD2450_H
#define TRICK_LD2450_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TRICK_LD2450_TARGETS   (3U)
#define TRICK_LD2450_FRAME_LEN (30U)
#define TRICK_LD2450_RANGE_MM  (6000)

typedef struct
{
    int16_t x_mm;    /**< Negative = left of the radar's axis. */
    int16_t y_mm;    /**< Straight ahead. */
    int16_t speed_cms;
} trick_ld2450_target_t;

typedef struct
{
    uint8_t count;
    trick_ld2450_target_t target[TRICK_LD2450_TARGETS];
} trick_ld2450_scan_t;

typedef struct
{
    uint8_t buf[TRICK_LD2450_FRAME_LEN];
    uint8_t len;
} trick_ld2450_parser_t;

/**
 * Feeds one received byte.
 * @return true when it completes a valid frame, which is then in @p out.
 */
bool trick_ld2450_feed(trick_ld2450_parser_t *p, uint8_t byte, trick_ld2450_scan_t *out);

#ifdef __cplusplus
}
#endif

#endif /* TRICK_LD2450_H */
