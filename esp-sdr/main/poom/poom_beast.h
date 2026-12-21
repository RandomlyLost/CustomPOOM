// SPDX-License-Identifier: GPL-3.0-or-later
//
// POOM integration for ESP-SDR ("THE BEAST > ESP SDR").
//
// When CONFIG_ESP_SDR_POOM_BEAST is set, this firmware is built to run from the
// POOM launcher's ota_1 slot on the POOM ESP32-C5 board:
//  - the OLED shows how to use the SDR and how to leave it,
//  - holding B returns to POOM (the POOM bootloader makes this boot one-shot),
//  - POOM's button, display, SD, LED, buzzer, NFC and IR pins are kept out of
//    the GPIO protocol command, and the buttons stay readable so POOM's
//    LP-core exit watcher (LEFT + A + B for 2 s) keeps working,
//  - the LP RAM window used by that watcher is kept out of the heap.

#pragma once

#include <stdint.h>

#include "sdkconfig.h"

#if CONFIG_ESP_SDR_POOM_BEAST

/** Configures POOM's buttons, draws the status screen and starts the exit-button task. */
void poom_beast_start(void);

/** GPIO bit mask of POOM board pins that ESP-SDR must never reconfigure. */
uint64_t poom_beast_reserved_pins(void);

#endif
