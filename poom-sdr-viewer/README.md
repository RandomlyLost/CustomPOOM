# POOM SDR Viewer

A desktop app that shows what ESP SDR on the POOM receives: a live spectrum
and a scrolling waterfall. It replaces the ESPARGOS website viewer, so there is
no browser and no internet needed once it's installed. It runs on macOS,
Windows and Linux. Like the firmware, it only listens and never transmits.

![POOM SDR Viewer in Demo mode, showing the whole 2.4 GHz band](docs/demo-screenshot.png)

*Screenshot taken in Demo mode (made-up signals), not from a real POOM.*

## Install

Get this repo onto the computer (on GitHub: **Code > Download ZIP**, then
unzip it, or `git clone`), open the `poom-sdr-viewer` folder, and use the file
for your system. Each one installs for your user only, needs no admin
password, and downloads about 150 MB of libraries the first time (it takes
400–600 MB on disk). Run it again
any time to update.

### Mac

1. Double-click **Install on Mac.command**.
   If macOS says it can't check the file, right-click it, choose **Open**, then
   **Open** again.
2. A Terminal window shows progress. If macOS asks to install the *command
   line developer tools*, choose **Install**, wait, then double-click the
   installer again.
3. When it says Done, **POOM SDR Viewer** is in your Applications folder (the
   one in your home folder) and opens by itself. Drag it to the Dock to keep it.

The installer builds the app on your Mac with PyInstaller, so macOS treats it
as your own app. Needs Python 3.9 or newer (the one from the developer tools
is fine).

### Windows

1. Double-click **Install on Windows.bat**. If Windows SmartScreen warns, choose
   **More info > Run anyway**.
2. If Python isn't installed, it offers to install it with winget (say **Y**),
   then asks you to run the installer again. You can also install Python from
   python.org; tick *Add python.exe to PATH*.
3. When it says Done, open **POOM SDR Viewer** from the Start menu or the
   desktop shortcut.

The POOM uses Windows' built-in USB serial driver, so there's no driver to
install. It shows up as a COM port.

### Linux

```sh
sh install-linux.sh
```

It adds **POOM SDR Viewer** to your app menu. The installer tells you if
something is missing; usually that's one of these, done once:

- **USB permission:** `sudo usermod -aG dialout $USER` (Arch: `uucp`), then
  log out and back in.
- **Qt libraries** (Debian/Ubuntu/Mint): `sudo apt install python3-venv libxcb-cursor0 libxkbcommon-x11-0`
- **ModemManager** can grab the POOM's port and knock it out of ESP SDR. If
  that happens, stop it with `sudo systemctl stop ModemManager`, or tell it to
  ignore the POOM for good:

  ```sh
  echo 'ATTRS{idVendor}=="303a", ATTRS{idProduct}=="1001", ENV{ID_MM_DEVICE_IGNORE}="1"' | \
    sudo tee /etc/udev/rules.d/99-poom-esp-sdr.rules
  sudo udevadm control --reload-rules
  ```

The POOM appears as `/dev/ttyACM0` (or ACM1, …).

### Without installing

With Python and the packages in `requirements.txt` installed, you can run it
straight from this folder: `python3 run.py`.

## Use it

1. On the POOM: **THE BEAST > ESP SDR**, press **A**. The screen shows
   "THE BEAST: ESP SDR".
2. Plug the POOM into the computer with a USB-C data cable.
3. Open POOM SDR Viewer. The POOM's port is picked automatically (it's listed
   as "POOM / ESP32 USB"). Press **Connect**.

Controls:

- **Jump to…** has presets for Wi-Fi channels and the whole 2.4 GHz and 5 GHz
  bands.
- **Centre** is the tuned frequency in MHz. The arrows move by half the shown
  width. You can also double-click the spectrum to tune there.
- **Width** is the sample rate; it sets how many MHz you see at once (4 to 80).
- **Detail** is the FFT size. More points give finer frequency detail.
- **Detector:** *Average* for a steady picture, *Peak* to catch short bursts
  like Bluetooth.
- **Automatic gain** is on by default. Turn it off and use the slider if a
  strong signal nearby swamps everything. The numbers are hardware steps, not dB.
- **Filter** narrows the chip's analog filter (11 to 48 MHz).
- **Colour floor / range** and **Auto colours** set the waterfall colours.
  **Smoothing** steadies the spectrum line. **Max hold line** keeps the highest
  level seen at each frequency.
- **Save CSV…** saves the current spectrum as a spreadsheet; **Save picture…**
  saves a PNG of the window.
- **Demo (no POOM needed)** in the port list shows made-up signals, handy to
  check the app works.

The ESP32-C5 receives around **2.2–2.65 GHz** and **5.15–5.9 GHz**. Other
frequencies are accepted but usually show nothing; the app says so under
Centre. Levels are in dBFS (relative to the chip's full scale), not calibrated
dBm. ESP SDR on the C5 captures short snapshots with gaps between them, so a
spectrum covers a small part of the time (shown in the status bar).

To go back to the normal POOM menu, hold **B** on the POOM for 1 second.
Disconnecting or closing the app doesn't do this by itself.

## Good to know

- **The app never resets the POOM.** ESP SDR runs as a one-time boot, so a
  reset would drop the POOM back to its normal firmware. The ESP32-C5's USB
  port resets the chip when DTR falls while RTS is high; the app holds RTS low
  from the moment it opens the port, so that can't happen. (The website viewer
  does reset the chip if the first contact fails; this app instead tells you to
  start ESP SDR.)
- Only one program can use the port at a time. Close the website viewer, a
  serial monitor or `flash-mac.sh` before connecting.
- If the app says ESP SDR didn't answer, the POOM is probably in its normal
  menu: start ESP SDR on it and press Connect again.

## How it works

`poom_sdr/protocol.py` speaks ESP-SDR's serial protocol
(`../esp-sdr/docs/protocol.md`, `spectrum.md`): it sends `SYNC`, `INFO`,
`CAPS`, `LIMITS?`, `SPECINFO?`, tunes with `FREQ`, `GAIN` and `BANDWIDTH`, then
starts `SPEC` and decodes the `SPC1` spectrum frames (CRC32 checked), `SPS1`
statistics and the `SPECEND` report. Any byte stops a stream; settings changes
stop it, apply, and restart. `radio.py` runs that in a background thread;
`gui.py` is the window (PySide6 + pyqtgraph). `simulator.py` is the Demo
device.

## Tests

```sh
python3 -m unittest discover -s tests
```

The tests compile the real ESP-SDR spectrum code from `../esp-sdr` on your
computer (needs a C compiler and zlib headers), run it with known test
signals, and check that the app decodes every frame, puts a tone on the right
side of the centre at the right level, recovers from damaged bytes, and reads
the end report. They also run a full connect, tune, stream and disconnect
against the Demo device, and check the port is opened with RTS low.

What the tests can't cover: a real POOM over USB. The first real test is
yours.

## License

GPL-3.0-or-later (see `LICENSE`), the same as ESP-SDR and the ESPARGOS web
viewer, whose protocol handling this app follows. Libraries: Qt for Python
(LGPL-3.0), pyqtgraph (MIT), pyserial (BSD-3-Clause), NumPy (BSD-3-Clause).
