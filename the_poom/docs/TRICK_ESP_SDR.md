# THE TRICK > ESP SDR

`ESP SDR` is the first entry under THE TRICK. It starts
[ESP-SDR](https://github.com/ESPARGOS/esp-sdr), which turns the ESP32-C5 radio
into a receive-only SDR that streams to a computer over USB.

## Why it is a separate image

ESP-SDR patches the Wi-Fi PHY library at link time (`--wrap` of
`phy_chip_set_chan_ana` and the RX DC calibration hook), enables the PHY
certification/debug libraries, reserves the SRAM bank at `0x40820000` for the
RF capture, and runs without power management. Linking that into POOM would
change how every Wi-Fi and BLE tool in POOM uses the radio, so ESP-SDR keeps its
own image and POOM's image is unchanged apart from the launcher entry.

## How it works

- The ESP-SDR image (`esp_sdr.bin`, project name `esp_sdr`) lives in `ota_1`,
  the slot GAME SLOT uses. The partition table is unchanged.
- `ESP SDR` asks for confirmation, then selects `ota_1`, starts the LP-core
  exit watcher and reboots. The existing bootloader hook makes the boot
  one-shot, so any reset or power cycle returns to POOM.
- In ESP-SDR, holding **B** for 1 s returns to POOM. **LEFT + A + B** for 2 s
  (the games' exit combo) also works.
- After an ESP SDR session POOM reopens THE TRICK.
- `poom_boot_policy` never reports the ESP-SDR image as a game.
- If a game replaced ESP-SDR in `ota_1`, `ESP SDR` offers to reinstall it from
  `/sdcard/apps/ESP_SDR.bin`.

## Building the ESP-SDR image for POOM

ESP-SDR pins its own ESP-IDF commit (see its `firmware-targets.json`). In the
ESP-SDR checkout with the POOM changes:

```sh
idf.py -B build-poom -DIDF_TARGET=esp32c5 -DSDKCONFIG=build-poom/sdkconfig \
  "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.esp32c5;sdkconfig.defaults.esp32c5-poom" build
```

Flash `build-poom/esp_sdr.bin` at `0x440000` (`ota_1`).

`sdkconfig.esp32c5.release` recreates the release overlay that
`tools/build_c5.ps1` and `docs/BUILD_C5.md` refer to (size optimization, DIO
80 MHz, 8 MB).
