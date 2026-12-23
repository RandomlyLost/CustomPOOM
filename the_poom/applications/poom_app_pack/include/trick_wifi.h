// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/**
 * @file trick_wifi.h
 * @brief Channel-by-channel access point scan shared by THE TRICK tools.
 */

#ifndef TRICK_WIFI_H
#define TRICK_WIFI_H

#include <stdbool.h>

#include "esp_wifi.h"

#define TRICK_WIFI_CHANNELS (38U) /**< Calls of trick_wifi_scan_next() for a full round. */

typedef void (*trick_wifi_ap_cb_t)(const wifi_ap_record_t *ap);

bool trick_wifi_start(void);
void trick_wifi_stop(void);

/** Scans the next 2.4 or 5 GHz channel (about 0.1 s) and reports each access point on it. */
void trick_wifi_scan_next(trick_wifi_ap_cb_t cb);

#endif /* TRICK_WIFI_H */
