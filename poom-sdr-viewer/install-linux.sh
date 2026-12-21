#!/bin/sh
# Install POOM SDR Viewer for this user (app menu entry). Run:  sh install-linux.sh
cd "$(dirname "$0")" || exit 1
for c in python3.13 python3.12 python3.11 python3.10 python3; do
  if command -v "$c" >/dev/null 2>&1 && "$c" -c 'import sys; sys.exit(sys.version_info < (3, 9))' 2>/dev/null; then
    exec "$c" installer/install.py "$@"
  fi
done
echo "Python 3.9 or newer was not found. Install it first, for example:"
echo "  Debian/Ubuntu/Mint:  sudo apt install python3 python3-venv"
echo "  Fedora:              sudo dnf install python3"
echo "  Arch:                sudo pacman -S python"
exit 1
