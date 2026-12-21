#!/bin/bash
# Double-click to install POOM SDR Viewer into your Applications folder.
# (If macOS says it can't check this file: right-click it, choose Open, then Open.)
cd "$(dirname "$0")" || exit 1
PY=""
for c in python3.13 python3.12 python3.11 python3.10 \
         /opt/homebrew/bin/python3 /usr/local/bin/python3 \
         /Library/Frameworks/Python.framework/Versions/Current/bin/python3 python3; do
  if command -v "$c" >/dev/null 2>&1 && "$c" -c 'import sys; sys.exit(sys.version_info < (3, 9))' 2>/dev/null; then
    PY="$c"; break
  fi
done
if [ -z "$PY" ]; then
  echo "Python 3 was not found."
  echo "If a window asks to install the Command Line Developer Tools, choose Install,"
  echo "wait for it to finish, then double-click this file again."
  echo "(Or install Python from https://www.python.org/downloads/ and try again.)"
  /usr/bin/python3 --version >/dev/null 2>&1
  read -r -p "Press Return to close."
  exit 1
fi
"$PY" installer/install.py "$@"
status=$?
echo
read -r -p "Press Return to close this window."
exit $status
