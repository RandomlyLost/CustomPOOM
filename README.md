# CustomPOOM: POOM + THE TRICK

One flash gives you the normal POOM firmware with a new main menu, **THE TRICK**:

| Entry | What it does |
| --- | --- |
| **ESP SDR** | Restarts into ESP-SDR, which turns the ESP32-C5 radio into a receive-only SDR you view on a computer over USB. |
| **WIFI MAP** | Draws the path you walk and estimates where the Wi-Fi access points are. |
| **RADAR** | Shows the estimated distance and direction of Wi-Fi access points and Bluetooth LE devices. The LEDs fill up as the selected signal gets stronger, and an alert tells when an address was heard on an earlier visit. |
| **SEEN BEFORE** | Lists the addresses RADAR remembers, and mutes the ones that should not alert, such as your own. |
| **LED PAINT** | Sets each of the nine LEDs on or off and picks its red, green and blue, one LED at a time. |
| **FLASHLIGHT** | Lights LEDs 1-6 white; UP and DOWN change the brightness in 10% steps. |
| **NIGHTLIGHT** | The same as FLASHLIGHT, but red. It keeps its own brightness. |
| **HEARTBEAT SENSOR** | Feels people move through Wi-Fi sensing (CSI). One router tells that something moves; two to four [zone senders](zone-sender/README.md) (cheap ESP32 boards) also tell roughly where. An HLK-LD2450 radar is an optional add-on. |

How to use them, and what they cannot do: [`the_poom/docs/THE_TRICK.md`](the_poom/docs/THE_TRICK.md).

## Flash it from your Mac

1. Get this repo onto the Mac: on GitHub press **Code > Download ZIP** and
   unzip it, or run `git clone https://github.com/RandomlyLost/CustomPOOM.git`.
2. Plug the POOM into the Mac with a USB-C data cable.
3. Open Terminal and go to the repo folder (type `cd `, drag the folder onto
   the Terminal window, press Return).
4. Run:

   ```sh
   bash flash-mac.sh
   ```

   The first run installs `esptool` into `~/.poom-beast-esptool` (needs
   `python3`; if macOS asks to install the command line tools, say yes and
   run the script again). It takes about a minute.
5. The POOM restarts into its menu.

The script writes only the boot files, POOM and ESP SDR. Your POOM settings,
saved Wi-Fi networks and internal files stay. It does replace whatever game is
in GAME SLOT, because ESP SDR uses that slot.

Manual equivalent (from the `firmware` folder, with esptool installed):

```sh
esptool --chip esp32c5 --port /dev/cu.usbmodemXXXX --baud 460800 write-flash @flash_args
```

## SD card (recommended)

WIFI MAP saves its maps, and RADAR the addresses it has heard, in `/trick` on the
card. Without a card the seen-before alert does not work.

Copy `sd-card/apps/ESP_SDR.bin` to the SD card as `/apps/ESP_SDR.bin`.
If you later install a game in GAME SLOT, the game replaces ESP SDR; picking
ESP SDR then offers to reinstall it from that file with one press of A.

## Using ESP SDR

1. On the POOM: THE TRICK > **ESP SDR** > A to start. The screen changes to
   "THE TRICK: ESP SDR".
2. Plug the POOM into the computer and open **POOM SDR Viewer**, the desktop
   app in [`poom-sdr-viewer/`](poom-sdr-viewer/) (Mac, Windows and Linux; see its
   README to install it). Press Connect. The ESPARGOS website viewer
   (https://espargos.net/espsdr/app/ in Chrome) also still works.
3. To go back: hold **B** for 1 second (or LEFT + A + B for 2 seconds). Any
   restart or power cycle also returns to POOM, which reopens THE TRICK.

Do not use ESPARGOS' browser *firmware installer* (flash.html) on the POOM: it
would overwrite POOM with plain ESP-SDR. The viewer page is fine.

## What's in this repo

| Path | What it is |
| --- | --- |
| `flash-mac.sh` | Flashes everything below from a Mac. |
| `poom-sdr-viewer/` | POOM SDR Viewer, the desktop app for seeing what ESP SDR receives (Mac, Windows, Linux). |
| `firmware/` | Built images and `flash_args` (POOM at `0xa0000`, ESP SDR at `0x440000`). |
| `sd-card/apps/ESP_SDR.bin` | Copy to the SD card's `/apps` folder. |
| `the_poom/` | POOM source ([The-POOM/the_poom](https://github.com/The-POOM/the_poom) at `23b9b1f`, with submodules) plus THE TRICK. See `the_poom/docs/THE_TRICK.md` and `TRICK_ESP_SDR.md`. |
| `esp-sdr/` | ESP-SDR source ([ESPARGOS/esp-sdr](https://github.com/ESPARGOS/esp-sdr) at `3ab3b65`, with esp-dsp) plus an opt-in POOM build. |
| `zone-sender/` | Program for ESP32 boards that act as zones for HEARTBEAT SENSOR. |
| `patches/` | The same changes as patches against those upstream commits. |

POOM changes: THE TRICK menu with its art and tools, step-counter access in
`poom_imu_stream`, the ESP SDR launcher screen, `poom_boot_policy` support for an
ESP-SDR image in `ota_1`, and a return to THE TRICK afterwards.
ESP-SDR changes: `sdkconfig.defaults.esp32c5-poom` builds it with an OLED
status screen, hold-B exit, POOM's board pins kept out of its GPIO command, and
no access to POOM's NVS. The stock ESP-SDR builds are unchanged.

## Rebuilding

POOM uses ESP-IDF v6.1 (`fff9895`):

```sh
cd the_poom
idf.py -B build/esp32c5 -DIDF_TARGET=esp32c5 -DSDKCONFIG=build/esp32c5/sdkconfig \
  "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.esp32c5.ram_optimization;sdkconfig.esp32c5.release" build
```

ESP-SDR uses the ESP-IDF commit in `esp-sdr/firmware-targets.json` (`25fe69f`):

```sh
cd esp-sdr
idf.py -B build-poom -DIDF_TARGET=esp32c5 -DSDKCONFIG=build-poom/sdkconfig \
  "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.esp32c5;sdkconfig.defaults.esp32c5-poom" build
```

The firmware in `firmware/` was built this way. It has not been tested on a
POOM yet. The ota_0 slot is 3712 KB and `poom.bin` nearly fills it, so check the
free space the build prints before adding more.

## Licenses

- ESP-SDR is GPL-3.0-or-later (`esp-sdr/LICENSE`). Its modified source is in
  `esp-sdr/`; keep it with the binary if you share `esp_sdr.bin`. ESP-DSP keeps
  its own license (`esp-sdr/components/esp-dsp/LICENSE`).
- POOM SDR Viewer is GPL-3.0-or-later (`poom-sdr-viewer/LICENSE`).
- POOM files carry MIT SPDX headers; bundled third-party code in
  `the_poom/third-party/` keeps its own licenses. The two images are separate
  programs.
