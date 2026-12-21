# SPDX-License-Identifier: GPL-3.0-or-later
"""ESP-SDR serial protocol: reply parsing and the SPEC spectrum stream decoder.

The wire format follows esp-sdr/docs/protocol.md and docs/spectrum.md, and the
decoder mirrors the ESPARGOS browser viewer (esp-web-sdr, GPL-3.0). This module
has no GUI or serial dependencies so it can be tested on its own.
"""
from __future__ import annotations

import json
import re
import struct
import zlib
from dataclasses import dataclass, field
from typing import List, Optional

import numpy as np

# Rate codes used by CAP and SPEC (docs/protocol.md).
RATE_CODES = [80000000, 40000000, 20000000, 10000000, 8000000, 4000000,
              16000000, 32000000, 10666667, 6400000]

# Espressif's USB Serial/JTAG (what ESP SDR uses on the POOM's ESP32-C5).
ESPRESSIF_VID = 0x303A
USB_JTAG_PID = 0x1001

FRAME_HEADER = 28
STATS_BYTES = 40
END_RE = re.compile(rb"^SPECEND(?: \d+){12}$")

# Where the ESP32-C5 actually receives (esp-sdr docs/rx-controls.md, measured).
C5_RECEIVE_BANDS_MHZ = [(2200, 2650), (5150, 5895)]


def crc32(data) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def codes_to_dbfs(bins: np.ndarray, step: int = 2) -> np.ndarray:
    """Convert firmware power codes to dBFS, ordered from lowest to highest
    frequency (index n/2 is the tuned centre).

    The firmware transmits Q negated, so its FFT is of conj(I+jQ): display bin
    j holds firmware bin (n/2 - j) mod n. The 84.3 dB offset maps the code
    scale to dBFS (full scale 512, Hann power normalisation), as in the
    ESPARGOS viewer.
    """
    n = len(bins)
    idx = (n // 2 - np.arange(n)) % n
    return bins[idx].astype(np.float32) / float(step or 2) - 84.3


def bin_frequencies_mhz(center_mhz: float, rate_hz: int, n: int) -> np.ndarray:
    return center_mhz + (np.arange(n) - n // 2) * (rate_hz / n) / 1e6


def in_receive_band(freq_mhz: float) -> bool:
    return any(lo <= freq_mhz <= hi for lo, hi in C5_RECEIVE_BANDS_MHZ)


@dataclass
class SpectrumFrame:
    sequence: int
    pair_index: int
    pairs: int
    ffts: int
    flags: int
    gain: int
    drops: int
    step: int
    bins: np.ndarray  # uint8 codes in firmware (natural FFT) order

    @property
    def max_hold(self) -> bool:
        return bool(self.flags & 1)

    @property
    def snapshot_gaps(self) -> bool:
        return bool(self.flags & 8)


@dataclass
class SpectrumStats:
    core0: float
    core1: float
    coverage: float
    heap_free: int
    heap_largest: int
    abandoned: int
    drops: int
    ffts_per_s: int


@dataclass
class SpectrumEnd:
    report: str

    @property
    def fields(self) -> List[int]:
        return [int(x) for x in self.report.split()[1:]]

    @property
    def status(self) -> int:
        return self.fields[0]

    @property
    def stopped_by_host(self) -> bool:
        return bool(self.fields[11])


class SpectrumDecoder:
    """Incremental decoder for the bytes that follow a SPEC start reply.

    Feed raw bytes; get back SpectrumFrame / SpectrumStats / SpectrumEnd
    events. Damaged data is skipped a byte at a time until the next CRC-valid
    record, exactly like the browser viewer.
    """

    _TAGS = (b"SPC1", b"SPS1", b"SPEC")

    def __init__(self, n: int):
        if n & (n - 1) or not 256 <= n <= 2048:
            raise ValueError("FFT size must be 256, 512, 1024 or 2048")
        self.n = n
        self.log2n = n.bit_length() - 1
        self.buf = bytearray()
        self.crc_errors = 0

    def _next_tag(self, start: int) -> int:
        """Index of the next possible record start at or after start."""
        best = -1
        for tag in self._TAGS:
            k = self.buf.find(tag, start)
            if k >= 0 and (best < 0 or k < best):
                best = k
        return best

    def feed(self, data: bytes) -> list:
        self.buf += data
        events = []
        at = 0
        buf = self.buf
        while len(buf) - at >= 4:
            tag = bytes(buf[at:at + 4])
            if tag == b"SPC1":
                used, event = self._frame(at)
            elif tag == b"SPS1":
                used, event = self._stats(at)
            elif tag == b"SPEC":
                used, event = self._end(at)
            else:
                k = self._next_tag(at + 1)
                if k < 0:
                    # Keep the last 3 bytes: they may start a tag.
                    at = max(at, len(buf) - 3)
                    break
                at = k
                continue
            if used is None:
                break
            if event is not None:
                events.append(event)
            at += used
        del self.buf[:at]
        return events

    def _end(self, at: int):
        buf = self.buf
        if len(buf) - at < 8:
            return None, None
        if bytes(buf[at:at + 8]) != b"SPECEND ":
            return 1, None
        nl = buf.find(b"\n", at)
        if nl < 0:
            return (1, None) if len(buf) - at > 256 else (None, None)
        report = bytes(buf[at:nl]).strip()
        if not END_RE.match(report):
            return 1, None
        return nl + 1 - at, SpectrumEnd(report.decode("ascii"))

    def _stats(self, at: int):
        buf = self.buf
        if len(buf) - at < STATS_BYTES:
            return None, None
        body = bytes(buf[at:at + 36])
        (crc,) = struct.unpack_from("<I", buf, at + 36)
        if crc32(body) != crc:
            self.crc_errors += 1
            return 1, None
        (_, core0, core1, coverage, _mode, heap_free, heap_largest, abandoned,
         drops, _late, _queue, ffts) = struct.unpack("<IHHHHIIIIHHI", body)
        return STATS_BYTES, SpectrumStats(core0 / 10, core1 / 10, coverage / 10,
                                          heap_free, heap_largest, abandoned, drops, ffts)

    def _frame(self, at: int):
        buf = self.buf
        length = FRAME_HEADER + self.n + 4
        if len(buf) - at < length:
            # A stop report inside a partial frame means the frame was cut short.
            stop = buf.find(b"SPECEND ", at)
            if stop >= 0:
                nl = buf.find(b"\n", stop)
                if nl >= 0 and END_RE.match(bytes(buf[stop:nl]).strip()):
                    self.crc_errors += 1
                    return stop - at, None
            return None, None
        if buf[at + 26] != self.log2n or buf[at + 27] != 2:
            self.crc_errors += 1
            return 1, None
        (crc,) = struct.unpack_from("<I", buf, at + length - 4)
        if crc32(memoryview(buf)[at:at + length - 4]) != crc:
            self.crc_errors += 1
            return 1, None
        seq, pair_index, pairs, ffts, flags, gain, drops = struct.unpack_from("<IQIHBBH", buf, at + 4)
        bins = np.frombuffer(bytes(buf[at + FRAME_HEADER:at + FRAME_HEADER + self.n]), dtype=np.uint8)
        return length, SpectrumFrame(seq, pair_index, pairs, ffts, flags, gain, drops, buf[at + 27], bins)


# ---------------------------------------------------------------- replies


@dataclass
class DeviceInfo:
    identity: str = ""
    family: str = ""
    protocol: int = 0
    max_samples: int = 0
    caps: set = field(default_factory=set)
    transport: str = ""
    tune_range: tuple = (100, 6000)
    gain_range: tuple = (0, 0, 1)
    bandwidth: Optional[list] = None  # [min, max, step, default] MHz
    rates: list = field(default_factory=list)
    spec_profiles: list = field(default_factory=list)  # [rate_hz, code, n, stride, units(, continuous)]
    version: dict = field(default_factory=dict)

    @property
    def chip(self) -> str:
        return "ESP32" if self.family == "ESP32" else "ESP32-" + self.family if self.family else "?"

    def spec_rates(self) -> List[int]:
        seen = []
        for p in self.spec_profiles:
            if p[0] not in seen:
                seen.append(p[0])
        return sorted(seen, reverse=True)

    def spec_sizes(self, rate_hz: int) -> List[int]:
        return sorted({p[2] for p in self.spec_profiles if p[0] == rate_hz})

    def profile(self, rate_hz: int, n: int):
        for p in self.spec_profiles:
            if p[0] == rate_hz and p[2] == n:
                return p
        return None


def parse_info(line: str, info: DeviceInfo) -> None:
    # e.g. "C5SDR 6 burst 16380"
    parts = line.split()
    if len(parts) < 4 or not parts[0].endswith("SDR"):
        raise ValueError(f"Not an ESP-SDR device (INFO said {line!r})")
    info.identity = line
    info.family = parts[0][:-3]
    info.protocol = int(parts[1])
    info.max_samples = int(parts[3])


def parse_caps(line: str, info: DeviceInfo) -> None:
    if not line.startswith("CAPS"):
        raise ValueError(f"Bad CAPS reply {line!r}")
    info.caps = set(line.split()[1:])


def parse_range(line: str, info: DeviceInfo) -> None:
    p = line.split()
    lo, hi = int(p[1]), int(p[2])
    if not (100 <= lo < hi <= 6000):
        raise ValueError(f"Bad RANGE reply {line!r}")
    info.tune_range = (lo, hi)


def parse_limits(line: str, info: DeviceInfo) -> None:
    data = json.loads(line[len("LIMITS "):])
    g = data.get("gain") or [0, 0, 1]
    info.gain_range = (int(g[0]), int(g[1]), int(g[2]) or 1)
    info.bandwidth = data.get("bandwidth")
    info.rates = [int(r) for r in data.get("rates") or []]


def parse_specinfo(line: str, info: DeviceInfo) -> None:
    data = json.loads(line[len("SPECINFO "):])
    profiles = []
    for p in data.get("profiles", []):
        if len(p) in (5, 6) and all(isinstance(v, int) for v in p) and p[2] in (256, 512, 1024, 2048):
            profiles.append(list(p))
    info.spec_profiles = profiles


def parse_spec_start(line: str):
    # "SPEC <fft_bins> <sample_rate_hz> <unit_pairs> <MHz>"
    p = line.split()
    if len(p) != 5 or p[0] != "SPEC":
        raise ValueError(f"Unexpected spectrum header {line!r}")
    return int(p[1]), int(p[2]), int(p[4])
