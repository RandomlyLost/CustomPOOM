// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/**
 * @file trick_motion.h
 * @brief Heading and step tracking from the POOM's motion sensor.
 *
 * There is no compass: heading is relative to the way the user faced at the start and drifts
 * slowly. It is measured around gravity, so the POOM may be held at any tilt.
 */

#ifndef TRICK_MOTION_H
#define TRICK_MOTION_H

#include <stdbool.h>
#include <stdint.h>

typedef enum
{
    TRICK_MOTION_OFF = 0,
    TRICK_MOTION_CALIBRATING, /**< Waiting for the POOM to be held still for about a second. */
    TRICK_MOTION_READY,
    TRICK_MOTION_ERROR,       /**< No sensor. */
} trick_motion_state_t;

/** Starts tracking. Heading and steps restart from zero. */
bool trick_motion_start(void);
void trick_motion_stop(void);
trick_motion_state_t trick_motion_state(void);

/** Clockwise degrees from the starting direction, [0, 360). */
float trick_motion_heading(void);

/** True while the POOM is turning or being moved, and until it has been steady for a moment. */
bool trick_motion_moving(void);

/** Steps walked since the start. */
uint32_t trick_motion_steps(void);

#endif /* TRICK_MOTION_H */
