// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/**
 * @file trick_radar.h
 * @brief Optional HLK-LD2450 radar screen inside HEARTBEAT SENSOR.
 */

#ifndef TRICK_RADAR_H
#define TRICK_RADAR_H

/** Runs the radar screen in the calling THE TRICK task until the user goes back. Needs the radio to be free. */
void trick_radar_run(void);

#endif /* TRICK_RADAR_H */
