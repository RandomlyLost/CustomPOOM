// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/**
 * @file menu_beast_sdr.h
 * @brief THE BEAST > ESP SDR: launches the ESP-SDR receiver image kept in `ota_1`.
 */

#ifndef MENU_BEAST_SDR_H
#define MENU_BEAST_SDR_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Shows the ESP SDR launcher screen.
 *
 * @details A confirms and reboots into ESP-SDR. If `ota_1` holds a game instead, A installs
 *          ESP-SDR again from `/sdcard/apps/ESP_SDR.bin`. B returns to THE BEAST.
 */
void menu_beast_sdr_show(void);

#ifdef __cplusplus
}
#endif

#endif /* MENU_BEAST_SDR_H */
