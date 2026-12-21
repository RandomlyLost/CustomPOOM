# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the app's decoder against bytes produced by the real ESP-SDR
spectrum code (compiled for the host from ../esp-sdr), plus the demo device
and a full connect/tune/stream/stop session.

Run from the poom-sdr-viewer folder:  python -m unittest discover -s tests
"""
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
APP = HERE.parent
sys.path.insert(0, str(APP))

from poom_sdr import protocol as P  # noqa: E402
from poom_sdr import simulator as S  # noqa: E402
from poom_sdr.radio import RadioSession, Settings  # noqa: E402

FIRMWARE_COMMON = APP.parent / "esp-sdr" / "main" / "common"


def iq_words(i, negq, gain=40):
    i = np.asarray(i, dtype=np.int64) & 0x3FF
    negq = np.asarray(negq, dtype=np.int64) & 0x3FF
    return (i | (negq << 10) | (gain << 20)).astype("<u4")


def tone(n, k, amp=300.0):
    """Complex tone k bins above the LO, as (I, -Q) the way the wire carries it."""
    x = amp * np.exp(2j * np.pi * k * np.arange(n) / n)
    return np.round(x.real), np.round(-x.imag)


class FirmwareStream(unittest.TestCase):
    exe = None

    @classmethod
    def setUpClass(cls):
        cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
        if not cc or not FIRMWARE_COMMON.exists():
            raise unittest.SkipTest("needs a C compiler and the esp-sdr source next to this app")
        cls.tmp = tempfile.mkdtemp()
        cls.exe = os.path.join(cls.tmp, "harness")
        cmd = [cc, "-O1", "-std=gnu11", "-I", str(HERE / "stubs"), "-I", str(FIRMWARE_COMMON),
               "-DCONFIG_IDF_TARGET_ESP32C5=1", str(HERE / "firmware_harness.c"),
               str(FIRMWARE_COMMON / "spectrum.c"), str(FIRMWARE_COMMON / "spectrum_stats.c"),
               "-lz", "-lm", "-o", cls.exe]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode:
            raise unittest.SkipTest("could not build firmware harness (zlib headers?):\n" + r.stderr)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def run_fw(self, words, spec, freq=2442, stop_after=200):
        r = subprocess.run([self.exe, spec, str(freq), str(stop_after)], input=words.tobytes(),
                           capture_output=True, check=True)
        out = r.stdout
        nl = out.index(b"\n")
        return out[:nl].decode(), out[nl + 1:]

    def decode(self, n, payload, chunk=None):
        d = P.SpectrumDecoder(n)
        events = []
        if chunk:
            for k in range(0, len(payload), chunk):
                events += d.feed(payload[k:k + chunk])
        else:
            events = d.feed(payload)
        return d, events

    def test_tone_lands_on_the_right_side(self):
        for n in (256, 1024, 2048):
            for k in (37, -55):
                i, negq = tone(n, k)
                head, payload = self.run_fw(iq_words(i, negq), f"SPEC 0 1 1 0 2 {n} 1")
                self.assertEqual(P.parse_spec_start(head), (n, 20000000, 2442))
                d, ev = self.decode(n, payload, chunk=97)
                frames = [e for e in ev if isinstance(e, P.SpectrumFrame)]
                ends = [e for e in ev if isinstance(e, P.SpectrumEnd)]
                self.assertTrue(frames)
                self.assertEqual(d.crc_errors, 0)
                self.assertEqual(len(ends), 1)
                self.assertEqual(ends[0].status, 0)
                self.assertTrue(ends[0].stopped_by_host)
                self.assertEqual(sum(f.ffts for f in frames), ends[0].fields[2])
                db = P.codes_to_dbfs(frames[-1].bins, frames[-1].step)
                self.assertEqual(int(np.argmax(db)), n // 2 + k, f"n={n} k={k}")
                f = P.bin_frequencies_mhz(2442, 20000000, n)[int(np.argmax(db))]
                self.assertAlmostEqual(f, 2442 + k * 20 / n, places=6)
                # A 300-count tone is about -4.6 dBFS (full scale 512).
                self.assertAlmostEqual(float(db.max()), 20 * np.log10(300 / 512), delta=1.5)

    def test_stats_records(self):
        i, negq = tone(512, 10)
        _, payload = self.run_fw(iq_words(i, negq), "SPEC 0 1 1 1 0 512 1", stop_after=400)
        d, ev = self.decode(512, payload)
        stats = [e for e in ev if isinstance(e, P.SpectrumStats)]
        self.assertTrue(stats)
        self.assertEqual(stats[0].heap_free, 123456)
        self.assertTrue(all(e.max_hold for e in ev if isinstance(e, P.SpectrumFrame)))

    def test_simulator_encodes_like_firmware(self):
        n = 1024
        rng = np.random.default_rng(3)
        x = rng.normal(size=n) * 40 + 1j * rng.normal(size=n) * 40
        x += 200 * np.exp(2j * np.pi * 101 * np.arange(n) / n)
        i, negq = np.clip(np.round(x.real), -512, 511), np.clip(np.round(-x.imag), -512, 511)
        _, payload = self.run_fw(iq_words(i, negq), f"SPEC 0 1 1 1 3 {n}", stop_after=5)
        _, ev = self.decode(n, payload)
        fw = [e for e in ev if isinstance(e, P.SpectrumFrame)][0].bins.astype(int)
        sim = S.encode_codes(i, negq, n).astype(int)
        keep = np.ones(n, bool)
        keep[[0, 1, n - 1, n // 2, n // 2 - 1, n // 2 + 1]] = False  # on-chip DC correction bins
        keep &= sim > 20  # Q15 rounding dominates near the floor
        self.assertLessEqual(np.abs(fw[keep] - sim[keep]).max(), 2)

    def test_damaged_stream_recovers(self):
        n = 256
        i, negq = tone(n, 20)
        _, payload = self.run_fw(iq_words(i, negq), f"SPEC 0 1 1 0 2 {n}", stop_after=30)
        _, clean = self.decode(n, payload)
        good = sum(isinstance(e, P.SpectrumFrame) for e in clean)
        frame_len = 28 + n + 4
        bad = bytearray(payload)
        bad[frame_len + 100] ^= 0xFF  # corrupt the second frame
        bad[2 * frame_len:2 * frame_len] = b"\x00junk SPC1 noise"  # stray bytes before the third
        d, ev = self.decode(n, bytes(bad), chunk=1)
        frames = sum(isinstance(e, P.SpectrumFrame) for e in ev)
        self.assertEqual(frames, good - 1)
        self.assertGreaterEqual(d.crc_errors, 1)
        self.assertTrue(isinstance(ev[-1], P.SpectrumEnd))
        # A frame cut short by the stop report.
        cut = payload[:frame_len // 2] + b"SPECEND 7 0 1 256 9 0 0 0 0 0 1 1\n"
        d, ev = self.decode(n, cut)
        self.assertEqual(len(ev), 1)
        self.assertEqual(ev[0].status, 7)


class Replies(unittest.TestCase):
    def test_parse(self):
        info = P.DeviceInfo()
        P.parse_info("C5SDR 6 burst 16380", info)
        self.assertEqual((info.family, info.protocol, info.max_samples, info.chip), ("C5", 6, 16380, "ESP32-C5"))
        P.parse_limits('LIMITS {"gain":[0,70,1],"bandwidth":[11,48,1,0],"rates":[80000000],"bits":[8,10]}', info)
        self.assertEqual(info.gain_range, (0, 70, 1))
        P.parse_specinfo('SPECINFO {"continuous":false,"transports":["USB","UART"],'
                         '"profiles":[[80000000,0,256,1,1,0],[20000000,2,1024,1,1,0]]}', info)
        self.assertEqual(info.spec_rates(), [80000000, 20000000])
        self.assertEqual(info.profile(20000000, 1024)[1], 2)
        with self.assertRaises(ValueError):
            P.parse_info("POOM> ", info)


class DemoSession(unittest.TestCase):
    def test_connect_tune_stream_stop(self):
        fake = S.FakeEspSdr(frames_per_s=60)
        events = {"info": None, "errors": [], "closed": threading.Event()}
        sess = RadioSession(
            "demo", Settings(frequency_mhz=2450, rate_hz=20000000, fft=512),
            on_status=lambda s: None,
            on_info=lambda i, s: events.__setitem__("info", (i, s)),
            on_error=lambda e: events["errors"].append(e),
            on_closed=events["closed"].set,
            opener=lambda dev: fake)
        sess.start()

        def wait_frames(pred, timeout=10):
            end = time.time() + timeout
            while time.time() < end:
                while sess.frames:
                    item = sess.frames.popleft()
                    if pred(item):
                        return item
                time.sleep(0.02)
            self.fail("no matching frame; errors: %r" % events["errors"])

        first = wait_frames(lambda it: True)
        self.assertEqual(events["info"][0].chip, "ESP32-C5")
        self.assertEqual(first[3], 2450)
        sess.update(Settings(frequency_mhz=5745, rate_hz=10000000, fft=1024, gain_manual=True, gain_index=30))
        db, frame, s, mhz = wait_frames(lambda it: it[3] == 5745)
        self.assertEqual(len(db), 1024)
        peak = P.bin_frequencies_mhz(mhz, s.rate_hz, len(db))[int(np.argmax(db))]
        self.assertAlmostEqual(peak, 5745, delta=0.05)
        self.assertIn("GAIN MANUAL 30", fake.commands)
        sess.close()
        self.assertTrue(events["closed"].wait(5))
        self.assertEqual(events["errors"], [])
        self.assertEqual(fake.commands[-1], "RELEASE")
        self.assertIsNone(fake.spec)


class NoReset(unittest.TestCase):
    """The serial port must never pulse DTR low while RTS is high."""

    def test_open_serial_line_states(self):
        from poom_sdr import radio
        if radio.serial is None:
            self.skipTest("pyserial missing")
        seen = []

        class Spy(radio.serial.Serial):
            def open(self):
                seen.append(("open", self.dtr, self.rts))

        orig = radio.serial.Serial
        radio.serial.Serial = Spy
        try:
            radio.open_serial("/dev/null-test")
        finally:
            radio.serial.Serial = orig
        self.assertEqual(seen, [("open", True, False)])


if __name__ == "__main__":
    unittest.main()
