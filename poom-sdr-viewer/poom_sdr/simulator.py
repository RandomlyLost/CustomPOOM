# SPDX-License-Identifier: GPL-3.0-or-later
"""A pretend ESP SDR for the Demo mode and the tests.

It answers the same commands as the ESP32-C5 firmware and encodes spectra the
way the firmware does (Hann window, Q15 FFT scaling, 2 codes per dB, Q negated
on the wire), so the whole app can be exercised without a POOM.
"""
from __future__ import annotations

import json
import struct
import time

import numpy as np

from . import protocol as P

C5_RATES = [80000000, 40000000, 20000000, 10000000, 8000000, 4000000]


def encode_codes(iq_words_i: np.ndarray, iq_words_negq: np.ndarray, n: int) -> np.ndarray:
    """Firmware power codes (natural FFT order) for one FFT of 10-bit (I, -Q)."""
    window = np.round(16383.5 * (1 - np.cos(2 * np.pi * np.arange(n) / n)))
    x = (iq_words_i * window / 512.0) + 1j * (iq_words_negq * window / 512.0)
    X = np.fft.fft(x) / n
    p = np.abs(X) ** 2
    with np.errstate(divide="ignore"):
        codes = np.round(20 * np.log10(np.maximum(p, 1e-30)))
    return np.clip(codes, 0, 255).astype(np.uint8)


def pack_frame(seq: int, index: int, n: int, merged: int, det: int, gain: int, codes: np.ndarray) -> bytes:
    log2n = n.bit_length() - 1
    head = b"SPC1" + struct.pack("<IQIHBBHBB", seq, index, n * merged, merged, 8 | det, gain, 0, log2n, 2)
    body = head + codes.astype(np.uint8).tobytes()
    return body + struct.pack("<I", P.crc32(body))


class Scene:
    """Signals at fixed RF frequencies, so tuning moves them like real ones."""

    def __init__(self, seed: int = 1):
        self.rng = np.random.default_rng(seed)
        self.t0 = time.monotonic()

    def iq(self, center_mhz: float, rate_hz: int, n: int, gain_db: float = 0.0):
        t = np.arange(n) / rate_hz
        now = time.monotonic() - self.t0
        x = (self.rng.normal(size=n) + 1j * self.rng.normal(size=n)) * 2.0
        def add_tone(f_mhz, amp):
            nonlocal x
            off = (f_mhz - center_mhz) * 1e6
            if abs(off) < rate_hz / 2:
                x = x + amp * np.exp(2j * np.pi * off * t)
        add_tone(2450.0 + 0.3 * np.sin(now * 0.5), 60)          # a slowly drifting carrier
        add_tone(5745.0, 80)                                     # something at 5 GHz
        hop = 2402 + 2 * int(now * 8 % 40)                       # Bluetooth-like hopping
        if self.rng.random() < 0.6:
            add_tone(hop, 90)
        for ch, duty in ((2412, 0.25), (2437, 0.5), (2462, 0.15), (5180, 0.3)):
            off = (ch - center_mhz) * 1e6
            if abs(off) < rate_hz / 2 + 10e6 and self.rng.random() < duty:
                # 20 MHz wide Wi-Fi-like burst: band-limited noise
                b = self.rng.normal(size=n) + 1j * self.rng.normal(size=n)
                B = np.fft.fft(b)
                B[np.abs(np.fft.fftfreq(n, 1 / rate_hz) - off) > 9e6] = 0
                x = x + np.fft.ifft(B) * 25
        x *= 10 ** (gain_db / 20)
        i = np.clip(np.round(x.real), -512, 511)
        q = np.clip(np.round(x.imag), -512, 511)
        return i, q


class FakeEspSdr:
    """Quacks like a pyserial port connected to ESP SDR on an ESP32-C5."""

    def __init__(self, frames_per_s: float = 40.0, seed: int = 1):
        self.timeout = 0.1
        self.is_open = True
        self.out = bytearray()
        self.inbuf = bytearray()
        self.freq = 2442
        self.gain_mode = "HARDWARE"
        self.gain_code = 40
        self.bandwidth = 0
        self.spec = None  # dict while streaming
        self.fps = frames_per_s
        self.scene = Scene(seed)
        self.commands = []

    # pyserial surface
    @property
    def in_waiting(self):
        return len(self.out)

    def flush(self):
        pass

    def close(self):
        self.is_open = False

    def write(self, data: bytes):
        if self.spec is not None:
            # any byte stops a spectrum; the firmware drains up to the newline
            nl = data.find(b"\n")
            self._end_spec(stopped=True)
            data = data[nl + 1:] if nl >= 0 else b""
        self.inbuf += data
        while True:
            nl = self.inbuf.find(b"\n")
            if nl < 0:
                break
            line = bytes(self.inbuf[:nl]).decode().strip()
            del self.inbuf[:nl + 1]
            if line:
                self.commands.append(line)
                self._handle(line)
        return len(data)

    def read(self, size: int = 1) -> bytes:
        deadline = time.monotonic() + (self.timeout or 0)
        while True:
            self._produce()
            if self.out or time.monotonic() >= deadline:
                break
            time.sleep(0.005)
        data = bytes(self.out[:size])
        del self.out[:size]
        return data

    # firmware behaviour
    def _reply(self, text: str):
        self.out += (text + "\n").encode()

    def _handle(self, line: str):
        parts = line.split()
        cmd = parts[0]
        if cmd == "SYNC":
            self._reply(line)
        elif line == "INFO":
            self._reply("C5SDR 6 burst 16380")
        elif line == "CAPS":
            self._reply("CAPS VERSION GPIO SPEC SPECN SPECCAPS SPECSTAT DCT UARTBAUD RXLIMITS GAIN HWAGC "
                        "IQ8 SERIALLEASE TUNEEXT LPF LPF12 ALPF")
        elif line == "TRANSPORT?":
            self._reply("TRANSPORT USB 0")
        elif line == "RANGE?":
            self._reply("RANGE 100 6000 1")
        elif line == "LIMITS?":
            self._reply("LIMITS " + json.dumps({"gain": [0, 70, 1], "bandwidth": [11, 48, 1, 0],
                                                 "rates": C5_RATES, "bits": [8, 10]}))
        elif line == "SPECINFO?":
            prof = [[r, k, n, 1, 1, 0] for k, r in enumerate(C5_RATES) for n in (256, 512, 1024, 2048)]
            self._reply("SPECINFO " + json.dumps({"continuous": False, "transports": ["USB", "UART"],
                                                   "profiles": prof}, separators=(",", ":")))
        elif line == "VERSION?":
            self._reply('VERSION {"git":"demo","dirty":false}')
        elif cmd == "FREQ" and len(parts) == 2 and 100 <= int(parts[1]) <= 6000:
            self.freq = int(parts[1])
            self._reply("OK")
        elif cmd == "BANDWIDTH" and len(parts) == 2:
            self.bandwidth = int(parts[1])
            self._reply("OK")
        elif line == "GAIN HARDWARE":
            self.gain_mode = "HARDWARE"
            self._reply("OK")
        elif cmd == "GAIN" and len(parts) == 3 and parts[1] == "MANUAL":
            self.gain_mode, self.gain_code = "MANUAL", int(parts[2])
            self._reply("OK")
        elif line == "GAIN?":
            self._reply(f"GAIN {self.gain_mode} {-1 if self.gain_mode == 'HARDWARE' else self.gain_code} 0 70 0")
        elif line == "RELEASE":
            self._reply("OK")
        elif cmd == "SPEC":
            ms, stride, units, det, rate, n = (int(v) for v in parts[1:7])
            stats = len(parts) > 7 and parts[7] == "1"
            self._reply(f"SPEC {n} {C5_RATES[rate]} {n} {self.freq}")
            self.spec = dict(n=n, rate=C5_RATES[rate], det=det, stats=stats, seq=0, ffts=0,
                             start=time.monotonic(), next=time.monotonic(), last_stats=time.monotonic())
        else:
            self._reply("ERR command")

    def _produce(self):
        s = self.spec
        if s is None:
            return
        now = time.monotonic()
        while now >= s["next"] and len(self.out) < 1 << 20:
            s["next"] += 1.0 / self.fps
            n, rate = s["n"], s["rate"]
            gain_db = 0.0 if self.gain_mode == "HARDWARE" else (self.gain_code - 40) * 0.5
            merged = 2
            best = None
            acc = np.zeros(n)
            for _ in range(merged):
                i, q = self.scene.iq(self.freq, rate, n, gain_db)
                codes = encode_codes(i, -q, n).astype(float)  # wire carries -Q
                p = 10 ** (codes / 20)
                if s["det"]:
                    best = p if best is None else np.maximum(best, p)
                else:
                    acc += p
            p = best if s["det"] else acc / merged
            codes = np.clip(np.round(20 * np.log10(np.maximum(p, 1))), 0, 255).astype(np.uint8)
            index = int((now - s["start"]) * rate)
            s["ffts"] += merged
            if s["stats"] and now - s["last_stats"] > 0.25:
                body = struct.pack("<IHHHHIIIIHHI", 0x31535053, 300, 0, 20, 0, 200000, 100000, 0, 0, 0, 0,
                                   int(self.fps * merged))
                self.out += body + struct.pack("<I", P.crc32(body))
                s["last_stats"] = now
            self.out += pack_frame(s["seq"], index, n, merged, s["det"], 40, codes)
            s["seq"] += 1

    def _end_spec(self, stopped: bool):
        s = self.spec
        self.spec = None
        elapsed = int((time.monotonic() - s["start"]) * 1e6)
        self.out += (f"SPECEND 0 0 {s['ffts']} {s['ffts'] * s['n']} {elapsed} 0 0 {s['seq']} 0 0 "
                     f"{s['ffts']} {1 if stopped else 0}\n").encode()


def open_demo(_device: str = "demo"):
    return FakeEspSdr()
