// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/**
 * @file menu_trick.h
 * @brief THE TRICK tools: WIFI MAP, RADAR, HEARTBEAT SENSOR and SEEN BEFORE.
 *
 * Each call opens its screen and returns; B publishes the menu-resume topic on the way out.
 */

#ifndef MENU_TRICK_H
#define MENU_TRICK_H

#ifdef __cplusplus
extern "C" {
#endif

/** Walk around to draw your path, network strength along it and where each network seems to be. */
void menu_trick_map_show(void);

/** Distance and direction of nearby Wi-Fi and BLE devices, with the seen-before alert. */
void menu_trick_radar_show(void);

/** Feels movement through Wi-Fi (CSI) and names the disturbed path; optional HLK-LD2450 radar screen. */
void menu_trick_heartbeat_show(void);

/** Pick each of the nine LEDs on or off and set its red, green and blue. */
void menu_trick_leds_show(void);

/** Lights LEDs 1-6 white; UP/DOWN change brightness in 10% steps. */
void menu_trick_flashlight_show(void);

/** The same light in red, with its own saved brightness. */
void menu_trick_nightlight_show(void);

/** Lists remembered addresses; mute the alert for known ones or forget them all. */
void menu_trick_seen_show(void);

#ifdef __cplusplus
}
#endif

#endif /* MENU_TRICK_H */
