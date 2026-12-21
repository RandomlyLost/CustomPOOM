@echo off
rem Double-click to install POOM SDR Viewer (Start menu + desktop shortcut).
cd /d "%~dp0"
set PY=
where py >nul 2>nul && (py -3 -c "import sys; sys.exit(sys.version_info < (3, 9))" >nul 2>nul && set PY=py -3)
if not defined PY (
  where python >nul 2>nul && (python -c "import sys; sys.exit(sys.version_info < (3, 9))" >nul 2>nul && set PY=python)
)
if not defined PY (
  echo Python 3 was not found.
  where winget >nul 2>nul
  if not errorlevel 1 (
    choice /m "Install Python 3.12 now with winget"
    if not errorlevel 2 (
      winget install -e --id Python.Python.3.12 --scope user --accept-source-agreements --accept-package-agreements
      echo.
      echo Python is installed. Close this window and double-click the installer again.
      pause
      exit /b 0
    )
  )
  echo Install Python from https://www.python.org/downloads/ ^(tick "Add python.exe to PATH"^),
  echo then double-click this file again.
  pause
  exit /b 1
)
%PY% installer\install.py %*
echo.
pause
