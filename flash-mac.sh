#!/bin/bash
# Flashes POOM + THE TRICK menu onto a POOM (ESP32-C5, 8 MB) from a Mac.
# Writes only the bootloader, partition table, OTA selector, POOM (ota_0) and
# ESP SDR (ota_1). Your POOM settings and internal files are not erased.
#
# Usage:  bash flash-mac.sh            (finds the POOM's USB port)
#         bash flash-mac.sh /dev/cu.usbmodem1101
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
FW="$HERE/firmware"
VENV="$HOME/.poom-beast-esptool"

if ! command -v python3 >/dev/null 2>&1; then
  echo "python3 is missing. Run: xcode-select --install   then run this script again."
  exit 1
fi

if [ ! -x "$VENV/bin/esptool" ]; then
  echo "Installing esptool (one time)..."
  python3 -m venv "$VENV"
  "$VENV/bin/pip" install --quiet --upgrade pip
  "$VENV/bin/pip" install --quiet "esptool>=5"
fi

PORT="${1:-}"
if [ -z "$PORT" ]; then
  PORTS=(/dev/cu.usbmodem*)
  if [ ! -e "${PORTS[0]}" ]; then
    echo "No POOM found. Plug it in with a data USB-C cable and try again."
    exit 1
  fi
  if [ "${#PORTS[@]}" -gt 1 ]; then
    echo "More than one USB device found:"; printf '  %s\n' "${PORTS[@]}"
    echo "Run again with the right one, for example: bash flash-mac.sh ${PORTS[0]}"
    exit 1
  fi
  PORT="${PORTS[0]}"
fi

echo "Checking files..."
(cd "$FW" && shasum -a 256 -c SHA256SUMS.txt)

echo "Flashing POOM + ESP SDR on $PORT ..."
cd "$FW"
"$VENV/bin/esptool" --chip esp32c5 --port "$PORT" --baud 460800 \
  --before default-reset --after hard-reset write-flash @flash_args

echo
echo "Done. POOM restarts on its own. THE TRICK is in the main menu, before SETTINGS."
