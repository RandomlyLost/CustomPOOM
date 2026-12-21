# SPDX-License-Identifier: GPL-3.0-or-later
"""Installs POOM SDR Viewer for the current user on macOS, Windows or Linux.

Run by the double-click files next to the README (or: python3 installer/install.py).
Uses only the standard library. Everything goes into a per-user folder:

  macOS    ~/Library/Application Support/POOM SDR Viewer  (+ ~/Applications/POOM SDR Viewer.app)
  Windows  %LOCALAPPDATA%\\POOM SDR Viewer                 (+ Start menu and desktop shortcuts)
  Linux    ~/.local/share/poom-sdr-viewer                 (+ app menu entry)

Nothing needs administrator rights. Run it again to update.
"""
from __future__ import annotations

import argparse
import ctypes.util
import os
import platform
import shutil
import subprocess
import sys
import tempfile
import venv
from pathlib import Path

NAME = "POOM SDR Viewer"
HERE = Path(__file__).resolve().parent
SRC = HERE.parent  # the poom-sdr-viewer folder
IS_MAC = sys.platform == "darwin"
IS_WIN = sys.platform.startswith("win")
IS_LINUX = sys.platform.startswith("linux")


def say(msg=""):
    print(msg, flush=True)


def fail(msg):
    say()
    say("Install stopped: " + msg)
    raise SystemExit(1)


def data_dir() -> Path:
    if IS_MAC:
        return Path.home() / "Library" / "Application Support" / NAME
    if IS_WIN:
        return Path(os.environ.get("LOCALAPPDATA") or Path.home() / "AppData" / "Local") / NAME
    return Path(os.environ.get("XDG_DATA_HOME") or Path.home() / ".local" / "share") / "poom-sdr-viewer"


def venv_python(root: Path) -> Path:
    return root / ("Scripts/python.exe" if IS_WIN else "bin/python")


def run(cmd, **kw):
    say("  $ " + " ".join(str(c) for c in cmd))
    r = subprocess.run([str(c) for c in cmd], **kw)
    if r.returncode:
        fail(f"this step failed (exit code {r.returncode}). Check your internet connection and run the installer again.")
    return r


def make_venv(root: Path) -> Path:
    py = venv_python(root / "venv")
    ok = False
    if py.exists():
        ok = subprocess.run([str(py), "-c", "import sys; print(sys.version)"], capture_output=True).returncode == 0
    if not ok:
        if (root / "venv").exists():
            shutil.rmtree(root / "venv")
        say("Creating a private Python environment…")
        try:
            venv.EnvBuilder(with_pip=True, clear=True).create(root / "venv")
        except Exception as e:
            if IS_LINUX:
                fail(f"Python could not create an environment ({e}).\n"
                     "On Debian/Ubuntu/Mint run:  sudo apt install python3-venv\n"
                     "then run this installer again.")
            fail(f"Python could not create an environment ({e}).")
    return py


def install_packages(py: Path, extra=()):
    say("Downloading the app's libraries (Qt, pyqtgraph, pyserial, numpy). This can take a few minutes…")
    run([py, "-m", "pip", "install", "--disable-pip-version-check", "--upgrade", "pip"])
    run([py, "-m", "pip", "install", "--disable-pip-version-check", "--upgrade", str(SRC), *extra])


def check_qt(py: Path, root: Path) -> Path:
    say("Checking the app starts…")
    icon = root / "icon.png"
    if icon.exists():
        icon.unlink()
    for env in (dict(os.environ, QT_QPA_PLATFORM="offscreen"), dict(os.environ)):
        r = subprocess.run([str(py), "-m", "poom_sdr", "--make-icon", str(icon), "512"], env=env,
                           capture_output=True, text=True)
        if r.returncode == 0 and icon.exists():
            break
    if r.returncode or not icon.exists():
        fail("the app's libraries did not load:\n" + (r.stderr or r.stdout)[-2000:])
    return icon


def linux_checks():
    missing = []
    for lib, pkg in (("xcb-cursor", "libxcb-cursor0"), ("EGL", "libegl1"), ("xkbcommon-x11", "libxkbcommon-x11-0")):
        if not ctypes.util.find_library(lib):
            missing.append(pkg)
    if missing:
        say()
        say("Note: Qt usually needs these system libraries, which look missing:")
        say("  Debian/Ubuntu/Mint:  sudo apt install " + " ".join(missing))
        say("  Fedora:              sudo dnf install xcb-util-cursor libglvnd-egl libxkbcommon-x11")
        say("  Arch:                sudo pacman -S xcb-util-cursor libglvnd libxkbcommon-x11")
    groups = set()
    try:
        groups = set(subprocess.run(["id", "-nG"], capture_output=True, text=True).stdout.split())
    except Exception:
        pass
    serial_group = None
    for g in ("dialout", "uucp"):
        try:
            import grp
            grp.getgrnam(g)
            serial_group = g
            break
        except Exception:
            continue
    if serial_group and serial_group not in groups:
        say()
        say(f"To open the POOM's USB port, your user must be in the '{serial_group}' group. Run:")
        say(f"  sudo usermod -aG {serial_group} $USER")
        say("then log out and back in (or restart). You only do this once.")
    if shutil.which("ModemManager") or Path("/usr/sbin/ModemManager").exists():
        say()
        say("If the POOM keeps dropping out of ESP SDR when you plug it in, ModemManager may be")
        say("probing it. See the README section 'Linux' for the one-line fix.")


# ----------------------------------------------------------------- macOS

def mac_icns(png: Path, out: Path, py: Path) -> Path | None:
    if not shutil.which("iconutil"):
        return None
    iconset = Path(tempfile.mkdtemp()) / "AppIcon.iconset"
    iconset.mkdir()
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
    for size in (16, 32, 128, 256, 512):
        for scale in (1, 2):
            name = f"icon_{size}x{size}{'@2x' if scale == 2 else ''}.png"
            subprocess.run([str(py), "-m", "poom_sdr", "--make-icon", str(iconset / name), str(size * scale)],
                           env=env, capture_output=True)
    r = subprocess.run(["iconutil", "-c", "icns", str(iconset), "-o", str(out)], capture_output=True)
    return out if r.returncode == 0 and out.exists() else None


def mac_app(py: Path, root: Path, icon_png: Path) -> Path:
    apps = Path.home() / "Applications"
    apps.mkdir(exist_ok=True)
    target = apps / f"{NAME}.app"
    icns = mac_icns(icon_png, root / "AppIcon.icns", py)
    # A real app bundle via PyInstaller, built on this Mac (so macOS trusts it).
    say("Building the Mac app (about a minute)…")
    build = root / "build"
    entry = build / "entry.py"
    build.mkdir(exist_ok=True)
    entry.write_text("from poom_sdr.__main__ import run\nraise SystemExit(run())\n")
    cmd = [py, "-m", "PyInstaller", "--noconfirm", "--windowed", "--name", NAME,
           "--osx-bundle-identifier", "org.poom.sdrviewer",
           "--distpath", root / "dist", "--workpath", build / "work", "--specpath", build,
           "--exclude-module", "pyqtgraph.examples"]
    if icns:
        cmd += ["--icon", icns]
    r = subprocess.run([str(c) for c in cmd + [entry]], capture_output=True, text=True,
                       env=dict(os.environ, QT_QPA_PLATFORM="offscreen"))
    built = root / "dist" / f"{NAME}.app"
    if r.returncode == 0 and built.exists():
        if target.exists():
            shutil.rmtree(target)
        shutil.copytree(built, target, symlinks=True)
        shutil.rmtree(root / "dist", ignore_errors=True)
        shutil.rmtree(build, ignore_errors=True)
        return target
    say("  (PyInstaller could not build the app; making a simple launcher app instead)")
    say("  " + (r.stderr or "")[-800:].replace("\n", "\n  "))
    return mac_wrapper_app(py, target, icns)


def mac_wrapper_app(py: Path, target: Path, icns: Path | None) -> Path:
    if target.exists():
        shutil.rmtree(target)
    macos = target / "Contents" / "MacOS"
    res = target / "Contents" / "Resources"
    macos.mkdir(parents=True)
    res.mkdir(parents=True)
    exe = macos / "launch"
    exe.write_text(f'#!/bin/bash\nexec "{py}" -m poom_sdr "$@"\n')
    exe.chmod(0o755)
    if icns:
        shutil.copy(icns, res / "AppIcon.icns")
    (target / "Contents" / "Info.plist").write_text(f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleName</key><string>{NAME}</string>
<key>CFBundleDisplayName</key><string>{NAME}</string>
<key>CFBundleIdentifier</key><string>org.poom.sdrviewer</string>
<key>CFBundleExecutable</key><string>launch</string>
<key>CFBundleIconFile</key><string>AppIcon</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>1.0.0</string>
<key>NSHighResolutionCapable</key><true/>
</dict></plist>
""")
    return target


# --------------------------------------------------------------- Windows

def win_shortcuts(root: Path, icon_png: Path, py: Path) -> list:
    exe = root / "venv" / "Scripts" / "poom-sdr-viewer.exe"
    ico = root / "icon.ico"
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
    subprocess.run([str(py), "-m", "poom_sdr", "--make-icon", str(ico), "256"], env=env, capture_output=True)
    places = []
    appdata = Path(os.environ.get("APPDATA", Path.home() / "AppData" / "Roaming"))
    places.append(appdata / "Microsoft" / "Windows" / "Start Menu" / "Programs" / f"{NAME}.lnk")
    desktop = Path.home() / "Desktop"
    try:  # the real Desktop folder (OneDrive can move it)
        r = subprocess.run(["powershell", "-NoProfile", "-Command", "[Environment]::GetFolderPath('Desktop')"],
                           capture_output=True, text=True)
        if r.returncode == 0 and r.stdout.strip():
            desktop = Path(r.stdout.strip())
    except Exception:
        pass
    places.append(desktop / f"{NAME}.lnk")
    made = []
    for lnk in places:
        lnk.parent.mkdir(parents=True, exist_ok=True)
        ps = ("$s=(New-Object -ComObject WScript.Shell).CreateShortcut($env:LNK);"
              "$s.TargetPath=$env:TARGET;$s.WorkingDirectory=$env:WORKDIR;"
              "if (Test-Path $env:ICON) { $s.IconLocation=$env:ICON };"
              "$s.Description='Spectrum viewer for ESP SDR on the POOM';$s.Save()")
        e = dict(os.environ, LNK=str(lnk), TARGET=str(exe), WORKDIR=str(Path.home()), ICON=str(ico))
        r = subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", ps], env=e,
                           capture_output=True, text=True)
        if r.returncode == 0:
            made.append(lnk)
    return made


# ----------------------------------------------------------------- Linux

def linux_desktop(root: Path, icon_png: Path) -> Path:
    apps = Path(os.environ.get("XDG_DATA_HOME") or Path.home() / ".local" / "share") / "applications"
    apps.mkdir(parents=True, exist_ok=True)
    f = apps / "poom-sdr-viewer.desktop"
    f.write_text(f"""[Desktop Entry]
Type=Application
Name={NAME}
Comment=Spectrum viewer for ESP SDR on the POOM
Exec="{root / 'venv' / 'bin' / 'poom-sdr-viewer'}"
Icon={icon_png}
Terminal=false
Categories=HamRadio;Utility;
""")
    f.chmod(0o755)
    if shutil.which("update-desktop-database"):
        subprocess.run(["update-desktop-database", str(apps)], capture_output=True)
    return f


def main():
    ap = argparse.ArgumentParser(description=f"Install {NAME}")
    ap.add_argument("--no-launch", action="store_true", help="don't open the app at the end")
    args = ap.parse_args()
    if sys.version_info < (3, 9):
        fail(f"this needs Python 3.9 or newer (found {platform.python_version()}).")
    say(f"Installing {NAME} for {os.environ.get('USER') or os.environ.get('USERNAME') or 'this user'}"
        f" on {platform.system()} with Python {platform.python_version()}")
    root = data_dir()
    root.mkdir(parents=True, exist_ok=True)
    py = make_venv(root)
    install_packages(py, ["pyinstaller"] if IS_MAC else [])
    icon = check_qt(py, root)
    say()
    if IS_MAC:
        app = mac_app(py, root, icon)
        say(f"Done. {NAME} is in your Applications folder ({app}).")
        say("Tip: drag it to the Dock to keep it handy.")
        if not args.no_launch:
            subprocess.run(["open", str(app)])
    elif IS_WIN:
        made = win_shortcuts(root, icon, py)
        say("Done. " + (f"Open '{NAME}' from the Start menu or the desktop." if made else
                        f"Start it with: {root / 'venv' / 'Scripts' / 'poom-sdr-viewer.exe'}"))
        if not args.no_launch:
            subprocess.Popen([str(root / "venv" / "Scripts" / "poom-sdr-viewer.exe")])
    else:
        linux_desktop(root, icon)
        linux_checks()
        say()
        say(f"Done. Open '{NAME}' from your app menu, or run: {root / 'venv' / 'bin' / 'poom-sdr-viewer'}")
        if not args.no_launch and (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
            subprocess.Popen([str(root / "venv" / "bin" / "poom-sdr-viewer")], start_new_session=True)


if __name__ == "__main__":
    main()
