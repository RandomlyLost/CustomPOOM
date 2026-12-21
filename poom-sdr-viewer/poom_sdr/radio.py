# SPDX-License-Identifier: GPL-3.0-or-later
"""Talking to ESP SDR over a serial port (no GUI code here).

Important for the POOM: ESP SDR runs as a one-shot image, so any chip reset
drops the POOM back to its normal firmware. The ESP32-C5's USB Serial/JTAG
resets the chip when DTR falls while RTS is high. This module therefore never
toggles the modem lines: RTS is held low and DTR high from the moment the port
opens, so closing the port (which drops DTR) cannot reset the chip either.
"""
from __future__ import annotations

import sys
import threading
import time
from collections import deque
from dataclasses import dataclass, replace
from typing import Callable, Optional

from . import protocol as P

try:
    import serial  # pyserial
    from serial.tools import list_ports
except ImportError:  # pragma: no cover - reported in the GUI
    serial = None
    list_ports = None


class RadioError(Exception):
    pass


@dataclass(frozen=True)
class Settings:
    frequency_mhz: int = 2442
    rate_hz: int = 20000000
    fft: int = 1024
    max_hold: bool = False
    gain_manual: bool = False
    gain_index: int = 40
    bandwidth_mhz: int = 0  # 0 = widest


@dataclass
class PortChoice:
    device: str
    label: str
    is_esp: bool


def find_ports():
    """Serial ports, Espressif USB Serial/JTAG ports first."""
    if list_ports is None:
        return []
    ports = []
    for p in list_ports.comports():
        is_esp = p.vid == P.ESPRESSIF_VID
        if sys.platform == "darwin" and p.device.startswith("/dev/tty."):
            continue  # macOS: use the /dev/cu.* twin
        if sys.platform.startswith("linux") and not p.vid and p.device.startswith("/dev/ttyS"):
            continue  # built-in legacy serial ports
        desc = p.description if p.description and p.description != "n/a" else ""
        label = p.device + (f"  ({desc})" if desc else "")
        if is_esp:
            label = p.device + "  (POOM / ESP32 USB)"
        ports.append(PortChoice(p.device, label, is_esp))
    ports.sort(key=lambda c: (not c.is_esp, c.device))
    return ports


class Link:
    """Buffered byte stream over pyserial (or anything with read/write)."""

    def __init__(self, port):
        self.port = port
        self.buf = bytearray()

    def write_line(self, text: str) -> None:
        self.port.write((text + "\n").encode("ascii"))
        self.port.flush()

    def read_some(self, timeout: float) -> bytes:
        if self.buf:
            data = bytes(self.buf)
            self.buf.clear()
            return data
        self.port.timeout = timeout
        waiting = getattr(self.port, "in_waiting", 0) or 0
        return self.port.read(max(1, min(waiting, 65536)))

    def read_line(self, timeout: float = 3.0, prefix: str = "") -> str:
        deadline = time.monotonic() + timeout
        while True:
            nl = self.buf.find(b"\n")
            if nl >= 0:
                line = bytes(self.buf[:nl]).decode("ascii", "replace").strip("\r ")
                del self.buf[:nl + 1]
                if line.startswith("ERR"):
                    raise RadioError(f"Device answered {line}")
                if prefix and not line.startswith(prefix):
                    raise RadioError(f"Expected {prefix.strip()}..., got {line!r}")
                return line
            left = deadline - time.monotonic()
            if left <= 0:
                raise RadioError("The device stopped answering")
            if len(self.buf) > 65536:
                raise RadioError("Unexpected data from the device")
            self.port.timeout = min(left, 0.2)
            waiting = getattr(self.port, "in_waiting", 0) or 0
            self.buf += self.port.read(max(1, min(waiting, 65536)))

    def command(self, text: str, prefix: str = "", timeout: float = 3.0) -> str:
        self.write_line(text)
        return self.read_line(timeout, prefix)

    def synchronize(self, attempts: int = 3) -> None:
        """Discard everything up to an echoed SYNC marker. The leading newline
        also stops a spectrum stream left running by an earlier session."""
        for _ in range(attempts):
            marker = f"SYNC {int(time.time() * 1000)}".encode()
            self.port.write(b"\n" + marker + b"\n")
            self.port.flush()
            window = b""
            deadline = time.monotonic() + 2.0
            self.buf.clear()
            while time.monotonic() < deadline:
                self.port.timeout = 0.1
                chunk = self.port.read(4096)
                if not chunk:
                    continue
                window = (window + chunk)[-(len(marker) + 4096):]
                k = window.find(marker + b"\n")
                if k >= 0:
                    self.buf += window[k + len(marker) + 1:]
                    return
        raise RadioError(
            "ESP SDR did not answer. On the POOM, open THE BEAST > ESP SDR and press A, "
            "then connect again. Close any other SDR app or browser tab using the port.")


def open_serial(device: str):
    if serial is None:
        raise RadioError("pyserial is not installed")
    port = serial.Serial()
    port.port = device
    port.baudrate = 2000000  # ignored by native USB, used if a UART bridge is chosen
    port.timeout = 0.1
    port.write_timeout = 5
    # Set before open so pyserial applies them right away: no DTR fall while RTS
    # is high, ever, so the chip is never reset (see module docstring).
    port.rts = False
    port.dtr = True
    port.open()
    return port


class RadioSession:
    """One connection: negotiate, then stream spectra until told to stop.

    Runs in its own thread. Callbacks are called from that thread.
    """

    def __init__(self, device: str, settings: Settings,
                 on_status: Callable[[str], None],
                 on_info: Callable[[P.DeviceInfo, Settings], None],
                 on_error: Callable[[str], None],
                 on_closed: Callable[[], None],
                 opener: Callable = open_serial):
        self.device = device
        self._settings = settings
        self._pending: Optional[Settings] = None
        self._lock = threading.Lock()
        self._stop = threading.Event()
        self._paused = False
        self.on_status, self.on_info, self.on_error, self.on_closed = on_status, on_info, on_error, on_closed
        self.opener = opener
        self.frames = deque(maxlen=512)  # (dbfs array, frame, Settings, centre MHz)
        self.info = P.DeviceInfo()
        self.crc_errors = 0
        self.crc_errors_live = 0
        self.frame_count = 0
        self.stats: Optional[P.SpectrumStats] = None
        self.current_gain = None
        self._thread = threading.Thread(target=self._run, name="esp-sdr", daemon=True)

    # ---- called from the GUI thread
    def start(self):
        self._thread.start()

    def update(self, settings: Settings):
        with self._lock:
            self._pending = settings

    def set_paused(self, paused: bool):
        with self._lock:
            self._paused = paused
            self._pending = self._pending or self._settings

    def close(self, wait: float = 3.0):
        self._stop.set()
        if self._thread.is_alive() and threading.current_thread() is not self._thread:
            self._thread.join(wait)

    # ---- worker thread
    def _run(self):
        port = None
        try:
            self.on_status(f"Opening {self.device}…")
            try:
                port = self.opener(self.device)
            except Exception as e:  # serial.SerialException and OS errors
                raise RadioError(port_error_text(self.device, e)) from e
            link = Link(port)
            self.on_status("Waiting for ESP SDR…")
            link.synchronize()
            self._negotiate(link)
            self._settings = self._valid(self._settings)
            self.on_info(self.info, self._settings)
            while not self._stop.is_set():
                with self._lock:
                    if self._pending is not None:
                        self._settings = self._valid(self._pending)
                        self._pending = None
                    paused = self._paused
                if paused:
                    self.on_status("Paused")
                    while not self._stop.is_set():
                        with self._lock:
                            if not self._paused:
                                break
                        time.sleep(0.05)
                    continue
                self._apply(link, self._settings)
                self._stream(link, self._settings)
            try:
                link.command("RELEASE", "OK", 1.0)
            except Exception:
                pass
        except RadioError as e:
            self.on_error(str(e))
        except Exception as e:  # serial dropped (unplugged, POOM left ESP SDR)
            self.on_error(port_error_text(self.device, e))
        finally:
            if port is not None:
                try:
                    port.close()
                except Exception:
                    pass
            self.on_closed()

    def _negotiate(self, link: Link):
        info = P.DeviceInfo()
        P.parse_info(link.command("INFO"), info)
        P.parse_caps(link.command("CAPS", "CAPS"), info)
        if "UARTBAUD" in info.caps:
            t = link.command("TRANSPORT?", "TRANSPORT ").split()
            info.transport = t[1] if len(t) > 1 else ""
        if "TUNEEXT" in info.caps:
            P.parse_range(link.command("RANGE?", "RANGE "), info)
        if "RXLIMITS" in info.caps:
            P.parse_limits(link.command("LIMITS?", "LIMITS "), info)
        if "SPECCAPS" not in info.caps:
            raise RadioError("This ESP SDR firmware has no spectrum mode. Flash the POOM build from this repo.")
        P.parse_specinfo(link.command("SPECINFO?", "SPECINFO ", 5.0), info)
        if "VERSION" in info.caps:
            try:
                import json
                info.version = json.loads(link.command("VERSION?", "VERSION ")[8:])
            except Exception:
                info.version = {}
        if not info.spec_profiles:
            raise RadioError("The device offers no spectrum settings on this connection.")
        self.info = info
        self._applied = None

    def _valid(self, s: Settings) -> Settings:
        info = self.info
        if not info.spec_profiles:
            return s
        lo, hi = info.tune_range
        s = replace(s, frequency_mhz=int(min(hi, max(lo, s.frequency_mhz))))
        rates = info.spec_rates()
        if s.rate_hz not in rates:
            s = replace(s, rate_hz=min(rates, key=lambda r: abs(r - s.rate_hz)))
        sizes = info.spec_sizes(s.rate_hz)
        if s.fft not in sizes:
            s = replace(s, fft=min(sizes, key=lambda n: abs(n - s.fft)))
        gmin, gmax, gstep = info.gain_range
        if gmax > gmin:
            g = int(min(gmax, max(gmin, s.gain_index)))
            s = replace(s, gain_index=gmin + (g - gmin) // gstep * gstep)
        bw = info.bandwidth
        if s.bandwidth_mhz and (not bw or not bw[0] <= s.bandwidth_mhz <= bw[1]):
            s = replace(s, bandwidth_mhz=0)
        return s

    def _apply(self, link: Link, s: Settings):
        a = getattr(self, "_applied", None)
        if a is None or a.frequency_mhz != s.frequency_mhz:
            self.on_status(f"Tuning to {s.frequency_mhz} MHz…")
            link.command(f"FREQ {s.frequency_mhz}", "OK", 10.0)
        if self.info.bandwidth and (a is None or a.bandwidth_mhz != s.bandwidth_mhz):
            link.command(f"BANDWIDTH {s.bandwidth_mhz}", "OK", 10.0)
        if "GAIN" in self.info.caps and (a is None or (a.gain_manual, a.gain_index) != (s.gain_manual, s.gain_index)):
            if s.gain_manual:
                link.command(f"GAIN MANUAL {s.gain_index}", "OK")
            elif "HWAGC" in self.info.caps:
                link.command("GAIN HARDWARE", "OK")
            g = link.command("GAIN?", "GAIN ").split()
            self.current_gain = g[1] if g[1] == "HARDWARE" else f"manual {g[2]}"
        self._applied = s

    def _stream(self, link: Link, s: Settings):
        profile = self.info.profile(s.rate_hz, s.fft)
        code = profile[1] if profile else P.RATE_CODES.index(s.rate_hz)
        stride = profile[3] if profile else 1
        units = profile[4] if profile else 1
        cmd = f"SPEC 0 {stride} {units} {1 if s.max_hold else 0} {code}"
        if "SPECN" in self.info.caps:
            cmd += f" {s.fft}"
            if "SPECSTAT" in self.info.caps:
                cmd += " 1"
        n, fs, mhz = P.parse_spec_start(link.command(cmd, "SPEC ", 5.0))
        if n != s.fft or fs != s.rate_hz:
            raise RadioError(f"Device started an unexpected spectrum ({n} bins at {fs} S/s)")
        decoder = P.SpectrumDecoder(n)
        self.on_status("Receiving")
        stopping = False
        stop_sent_at = 0.0
        last_data = time.monotonic()
        while True:
            if not stopping:
                with self._lock:
                    want_stop = self._pending is not None or self._paused
                if want_stop or self._stop.is_set():
                    link.port.write(b"\n")  # any byte stops SPEC; it drains to the newline
                    link.port.flush()
                    stopping, stop_sent_at = True, time.monotonic()
            data = link.read_some(0.05)
            now = time.monotonic()
            if data:
                last_data = now
            elif now - last_data > 5.0:
                raise RadioError("ESP SDR stopped sending. Is the POOM still in ESP SDR?")
            if stopping and now - stop_sent_at > 5.0:
                # Lost the end marker: resynchronise rather than guess.
                link.synchronize()
                return
            for ev in decoder.feed(data):
                if isinstance(ev, P.SpectrumFrame):
                    self.frame_count += 1
                    self.frames.append((P.codes_to_dbfs(ev.bins, ev.step), ev, s, mhz))
                elif isinstance(ev, P.SpectrumStats):
                    self.stats = ev
                elif isinstance(ev, P.SpectrumEnd):
                    self.crc_errors += decoder.crc_errors
                    # Anything after SPECEND is a normal reply; keep it.
                    link.buf[:0] = bytes(decoder.buf)
                    if ev.status != 0:
                        raise RadioError(f"Spectrum stopped by the device ({ev.report})")
                    return
            self.crc_errors_live = self.crc_errors + decoder.crc_errors


def port_error_text(device: str, e: Exception) -> str:
    msg = str(e)
    low = msg.lower()
    if "permission" in low or "errno 13" in low or "access is denied" in low:
        if sys.platform.startswith("linux"):
            return (f"No permission to open {device}. Add yourself to the serial group with "
                    "'sudo usermod -aG dialout $USER' (on Arch: uucp), then log out and back in.")
        return (f"{device} is in use by another program (for example a browser tab with the "
                "ESPARGOS viewer, or a terminal). Close it and connect again.")
    if "busy" in low or "resource busy" in low:
        return f"{device} is in use by another program. Close it and connect again."
    if "no such file" in low or "could not open port" in low or "filenotfound" in low:
        return f"{device} is gone. Check the USB cable and that the POOM is in ESP SDR."
    return f"Connection lost on {device}: {msg or type(e).__name__}"
