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

/** Sweep screen of moving people around an external HLK-LD2450 radar, with a labelled demo. */
void menu_trick_people_show(void);

/** Lists remembered addresses; mute the alert for known ones or forget them all. */
void menu_trick_seen_show(void);

#ifdef __cplusplus
}
#endif

#endif /* MENU_TRICK_H */
