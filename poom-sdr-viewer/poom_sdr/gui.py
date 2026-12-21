# SPDX-License-Identifier: GPL-3.0-or-later
"""POOM SDR Viewer: desktop window for ESP SDR on the POOM (Qt + pyqtgraph)."""
from __future__ import annotations

import csv
import sys
import time

import numpy as np
from PySide6 import QtCore, QtWidgets

import pyqtgraph as pg

from . import __version__
from . import protocol as P
from .icon import app_icon
from .radio import RadioSession, Settings, find_ports
from .simulator import open_demo

DEMO = "demo"
PRESETS = [
    ("Wi-Fi 2.4 GHz channel 1", 2412, 20000000),
    ("Wi-Fi 2.4 GHz channel 6", 2437, 20000000),
    ("Wi-Fi 2.4 GHz channel 11", 2462, 20000000),
    ("Whole 2.4 GHz band", 2442, 80000000),
    ("Wi-Fi 5 GHz channel 36", 5180, 20000000),
    ("Wi-Fi 5 GHz channel 149", 5745, 20000000),
    ("Lower 5 GHz band", 5220, 80000000),
    ("Upper 5 GHz band", 5785, 80000000),
]
WATERFALL_ROWS = 400


class Bridge(QtCore.QObject):
    """Carries worker-thread callbacks into the GUI thread."""
    status = QtCore.Signal(str)
    info = QtCore.Signal(object, object)
    error = QtCore.Signal(str)
    closed = QtCore.Signal()


def fmt_rate(hz: int) -> str:
    return f"{hz / 1e6:g} MS/s  ({hz / 1e6:g} MHz wide)"


class MainWindow(QtWidgets.QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("POOM SDR Viewer")
        self.setWindowIcon(app_icon())
        self.prefs = QtCore.QSettings("POOM", "POOM SDR Viewer")
        self.session: RadioSession | None = None
        self.info: P.DeviceInfo | None = None
        self.bridge = Bridge()
        self.bridge.status.connect(self.on_status)
        self.bridge.info.connect(self.on_info)
        self.bridge.error.connect(self.on_error)
        self.bridge.closed.connect(self.on_closed)
        self._updating = False
        self.reset_display_state()
        self.build_ui()
        self.load_prefs()
        self.refresh_ports()
        self.set_connected(False)
        self.timer = QtCore.QTimer(self)
        self.timer.timeout.connect(self.tick)
        self.timer.start(33)
        self.port_timer = QtCore.QTimer(self)
        self.port_timer.timeout.connect(self.auto_refresh_ports)
        self.port_timer.start(2000)

    # ------------------------------------------------------------------ UI
    def build_ui(self):
        pg.setConfigOptions(imageAxisOrder="row-major", antialias=False)
        side = QtWidgets.QWidget()
        form = QtWidgets.QVBoxLayout(side)
        form.setContentsMargins(8, 8, 8, 8)

        # Device
        dev = QtWidgets.QGroupBox("POOM")
        g = QtWidgets.QGridLayout(dev)
        self.port_box = QtWidgets.QComboBox()
        self.port_box.setMinimumContentsLength(18)
        self.port_box.setSizeAdjustPolicy(QtWidgets.QComboBox.AdjustToMinimumContentsLengthWithIcon)
        self.refresh_btn = QtWidgets.QToolButton(text="↻")
        self.refresh_btn.setToolTip("Look for USB ports again")
        self.refresh_btn.clicked.connect(self.refresh_ports)
        self.connect_btn = QtWidgets.QPushButton("Connect")
        self.connect_btn.setDefault(True)
        self.connect_btn.clicked.connect(self.toggle_connect)
        self.status_lbl = QtWidgets.QLabel("Not connected")
        self.status_lbl.setWordWrap(True)
        self.device_lbl = QtWidgets.QLabel("")
        self.device_lbl.setWordWrap(True)
        self.device_lbl.setStyleSheet("color: gray")
        g.addWidget(self.port_box, 0, 0)
        g.addWidget(self.refresh_btn, 0, 1)
        g.addWidget(self.connect_btn, 1, 0, 1, 2)
        g.addWidget(self.status_lbl, 2, 0, 1, 2)
        g.addWidget(self.device_lbl, 3, 0, 1, 2)
        form.addWidget(dev)

        # Tuning
        tune = QtWidgets.QGroupBox("Tuning")
        t = QtWidgets.QFormLayout(tune)
        self.preset_box = QtWidgets.QComboBox()
        self.preset_box.addItem("Jump to…")
        for name, *_ in PRESETS:
            self.preset_box.addItem(name)
        self.preset_box.activated.connect(self.on_preset)
        self.freq_box = QtWidgets.QSpinBox()
        self.freq_box.setRange(100, 6000)
        self.freq_box.setSuffix(" MHz")
        self.freq_box.setKeyboardTracking(False)
        self.freq_box.valueChanged.connect(self.settings_changed)
        step = QtWidgets.QHBoxLayout()
        self.down_btn = QtWidgets.QPushButton("◀")
        self.up_btn = QtWidgets.QPushButton("▶")
        for b, sign in ((self.down_btn, -1), (self.up_btn, 1)):
            b.setToolTip("Move by half the shown width")
            b.clicked.connect(lambda _=False, s=sign: self.step_freq(s))
            b.setAutoRepeat(True)
            b.setAutoRepeatDelay(500)
            b.setAutoRepeatInterval(400)
        step.addWidget(self.down_btn)
        step.addWidget(self.freq_box, 1)
        step.addWidget(self.up_btn)
        self.band_hint = QtWidgets.QLabel("")
        self.band_hint.setStyleSheet("color: #c77d00")
        self.rate_box = QtWidgets.QComboBox()
        self.rate_box.activated.connect(self.on_rate)
        self.fft_box = QtWidgets.QComboBox()
        self.fft_box.activated.connect(self.settings_changed)
        self.det_box = QtWidgets.QComboBox()
        self.det_box.addItems(["Average", "Peak (catches short bursts)"])
        self.det_box.activated.connect(self.settings_changed)
        t.addRow(self.preset_box)
        t.addRow("Centre", step)
        t.addRow(self.band_hint)
        t.addRow("Width", self.rate_box)
        t.addRow("Detail", self.fft_box)
        t.addRow("Detector", self.det_box)
        form.addWidget(tune)

        # Receiver
        rx = QtWidgets.QGroupBox("Receiver")
        r = QtWidgets.QFormLayout(rx)
        self.agc_box = QtWidgets.QCheckBox("Automatic gain")
        self.agc_box.setChecked(True)
        self.agc_box.toggled.connect(self.settings_changed)
        gain_row = QtWidgets.QHBoxLayout()
        self.gain_slider = QtWidgets.QSlider(QtCore.Qt.Horizontal)
        self.gain_slider.setRange(0, 70)
        self.gain_slider.setValue(40)
        self.gain_value = QtWidgets.QLabel("40")
        self.gain_value.setMinimumWidth(24)
        self.gain_slider.valueChanged.connect(lambda v: self.gain_value.setText(str(v)))
        self.gain_slider.sliderReleased.connect(self.settings_changed)
        self.gain_slider.valueChanged.connect(self.gain_key_changed)
        gain_row.addWidget(self.gain_slider, 1)
        gain_row.addWidget(self.gain_value)
        self.bw_box = QtWidgets.QComboBox()
        self.bw_box.activated.connect(self.settings_changed)
        r.addRow(self.agc_box)
        r.addRow("Gain", gain_row)
        r.addRow("Filter", self.bw_box)
        note = QtWidgets.QLabel("Gain is a hardware table step, not dB. Use manual gain if a strong "
                                "nearby signal swamps the picture.")
        note.setWordWrap(True)
        note.setStyleSheet("color: gray; font-size: 11px")
        r.addRow(note)
        form.addWidget(rx)

        # Display
        disp = QtWidgets.QGroupBox("Display")
        d = QtWidgets.QFormLayout(disp)
        self.floor_slider = QtWidgets.QSlider(QtCore.Qt.Horizontal)
        self.floor_slider.setRange(-110, -20)
        self.floor_slider.setValue(-80)
        self.range_slider = QtWidgets.QSlider(QtCore.Qt.Horizontal)
        self.range_slider.setRange(10, 90)
        self.range_slider.setValue(50)
        self.floor_slider.valueChanged.connect(self.update_levels)
        self.range_slider.valueChanged.connect(self.update_levels)
        self.levels_lbl = QtWidgets.QLabel("")
        self.auto_btn = QtWidgets.QPushButton("Auto colours")
        self.auto_btn.clicked.connect(self.auto_levels)
        self.avg_slider = QtWidgets.QSlider(QtCore.Qt.Horizontal)
        self.avg_slider.setRange(0, 95)
        self.avg_slider.setValue(50)
        self.avg_slider.setToolTip("Smooths the spectrum line (the waterfall is not smoothed)")
        self.hold_box = QtWidgets.QCheckBox("Max hold line")
        self.hold_box.toggled.connect(lambda on: (self.hold_curve.setVisible(on), self.clear_hold()))
        buttons = QtWidgets.QGridLayout()
        self.pause_btn = QtWidgets.QPushButton("Pause")
        self.pause_btn.setCheckable(True)
        self.pause_btn.toggled.connect(self.on_pause)
        clear = QtWidgets.QPushButton("Clear")
        clear.clicked.connect(self.clear_display)
        save = QtWidgets.QPushButton("Save CSV…")
        save.setToolTip("Save the current spectrum as a spreadsheet file")
        save.clicked.connect(self.save_csv)
        shot = QtWidgets.QPushButton("Save picture…")
        shot.clicked.connect(self.save_picture)
        buttons.addWidget(self.pause_btn, 0, 0)
        buttons.addWidget(clear, 0, 1)
        buttons.addWidget(save, 1, 0)
        buttons.addWidget(shot, 1, 1)
        d.addRow("Colour floor", self.floor_slider)
        d.addRow("Colour range", self.range_slider)
        d.addRow(self.levels_lbl, self.auto_btn)
        d.addRow("Smoothing", self.avg_slider)
        d.addRow(self.hold_box)
        d.addRow(buttons)
        form.addWidget(disp)
        form.addStretch(1)
        about = QtWidgets.QLabel(f"Receive only. v{__version__} · GPL-3.0<br>Built on ESPARGOS ESP-SDR.")
        about.setStyleSheet("color: gray; font-size: 11px")
        form.addWidget(about)

        scroll = QtWidgets.QScrollArea()
        scroll.setWidget(side)
        scroll.setWidgetResizable(True)
        scroll.setMinimumWidth(300)
        scroll.setMaximumWidth(380)
        scroll.setFrameShape(QtWidgets.QFrame.NoFrame)

        # Plots
        pg.setConfigOption("background", "#101418")
        pg.setConfigOption("foreground", "#c8d0d8")
        self.spec_plot = pg.PlotWidget()
        self.spec_plot.setLabel("left", "Level", units="dBFS")
        self.spec_plot.setLabel("bottom", "Frequency (MHz)")
        self.spec_plot.showGrid(x=True, y=True, alpha=0.25)
        self.spec_plot.setYRange(-90, 0)
        self.spec_plot.setMouseEnabled(x=False, y=True)
        self.spec_plot.getPlotItem().setMenuEnabled(False)
        self.hold_curve = self.spec_plot.plot(pen=pg.mkPen("#ff9f43", width=1))
        self.hold_curve.setVisible(False)
        self.curve = self.spec_plot.plot(pen=pg.mkPen("#4fd1ff", width=1.4),
                                          fillLevel=-120, brush=(79, 209, 255, 40))
        self.centre_line = pg.InfiniteLine(angle=90, pen=pg.mkPen((255, 255, 255, 50), style=QtCore.Qt.DashLine))
        self.spec_plot.addItem(self.centre_line)
        self.cursor_text = pg.TextItem(anchor=(0, 0), color="#ffffff")
        self.spec_plot.addItem(self.cursor_text, ignoreBounds=True)
        self.spec_plot.scene().sigMouseMoved.connect(self.on_mouse)
        self.spec_plot.scene().sigMouseClicked.connect(self.on_click)
        self.peak_text = pg.TextItem(anchor=(1, 0), color="#ff9f43")
        self.spec_plot.addItem(self.peak_text, ignoreBounds=True)

        self.water_plot = pg.PlotWidget()
        self.water_plot.setMouseEnabled(x=False, y=False)
        self.water_plot.getPlotItem().setMenuEnabled(False)
        self.water_plot.hideAxis("left")
        self.water_plot.setLabel("bottom", "Frequency (MHz)")
        self.water_plot.getViewBox().invertY(True)
        self.water_plot.setXLink(self.spec_plot)
        self.water_img = pg.ImageItem()
        self.water_img.setColorMap(pg.colormap.get("inferno"))
        self.water_plot.addItem(self.water_img)

        split = QtWidgets.QSplitter(QtCore.Qt.Vertical)
        split.addWidget(self.spec_plot)
        split.addWidget(self.water_plot)
        split.setSizes([300, 420])

        hint = QtWidgets.QLabel("Double-click the spectrum to tune there. Scroll on the level axis to zoom.")
        hint.setStyleSheet("color: gray; font-size: 11px")
        right = QtWidgets.QWidget()
        rl = QtWidgets.QVBoxLayout(right)
        rl.setContentsMargins(0, 0, 0, 0)
        rl.addWidget(split, 1)
        rl.addWidget(hint)

        main = QtWidgets.QSplitter(QtCore.Qt.Horizontal)
        main.addWidget(scroll)
        main.addWidget(right)
        main.setStretchFactor(1, 1)
        self.setCentralWidget(main)

        self.rate_lbl = QtWidgets.QLabel("")
        self.err_lbl = QtWidgets.QLabel("")
        self.statusBar().addPermanentWidget(self.err_lbl)
        self.statusBar().addPermanentWidget(self.rate_lbl)
        self.resize(1200, 780)
        self.fill_rate_boxes(None)
        self.update_levels()

    # ------------------------------------------------------------- prefs
    def load_prefs(self):
        p = self.prefs
        self._updating = True
        self.freq_box.setValue(int(p.value("freq", 2442)))
        self.pref_rate = int(p.value("rate", 20000000))
        self.pref_fft = int(p.value("fft", 1024))
        self.det_box.setCurrentIndex(int(p.value("detector", 0)))
        self.agc_box.setChecked(str(p.value("agc", "true")).lower() == "true")
        self.gain_slider.setValue(int(p.value("gain", 40)))
        self.pref_bw = int(p.value("bandwidth", 0))
        self.floor_slider.setValue(int(p.value("floor", -80)))
        self.range_slider.setValue(int(p.value("range", 50)))
        self.avg_slider.setValue(int(p.value("smooth", 50)))
        geo = p.value("geometry")
        if geo is not None:
            self.restoreGeometry(geo)
        self._updating = False
        self.select_combo(self.rate_box, self.pref_rate)
        self.fill_fft_box()
        self.update_band_hint()

    def save_prefs(self):
        p = self.prefs
        s = self.current_settings()
        p.setValue("freq", s.frequency_mhz)
        p.setValue("rate", s.rate_hz)
        p.setValue("fft", s.fft)
        p.setValue("detector", self.det_box.currentIndex())
        p.setValue("agc", "true" if self.agc_box.isChecked() else "false")
        p.setValue("gain", self.gain_slider.value())
        p.setValue("bandwidth", s.bandwidth_mhz)
        p.setValue("floor", self.floor_slider.value())
        p.setValue("range", self.range_slider.value())
        p.setValue("smooth", self.avg_slider.value())
        p.setValue("port", self.port_box.currentData() or "")
        p.setValue("geometry", self.saveGeometry())

    # ----------------------------------------------------------- ports
    def refresh_ports(self):
        current = self.port_box.currentData() or self.prefs.value("port", "")
        self._port_list = [c.device for c in find_ports()]
        self.port_box.clear()
        for c in find_ports():
            self.port_box.addItem(c.label, c.device)
        self.port_box.addItem("Demo (no POOM needed)", DEMO)
        k = self.port_box.findData(current)
        if k < 0:
            k = 0  # an ESP port sorts first
        self.port_box.setCurrentIndex(k)

    def auto_refresh_ports(self):
        if self.session is not None or self.port_box.view().isVisible():
            return
        if [c.device for c in find_ports()] != getattr(self, "_port_list", None):
            self.refresh_ports()

    # ------------------------------------------------------- settings
    def select_combo(self, box, value):
        k = box.findData(value)
        if k >= 0:
            box.setCurrentIndex(k)

    def fill_rate_boxes(self, info):
        rates = info.spec_rates() if info else [80000000, 40000000, 20000000, 10000000, 8000000, 4000000]
        cur = self.rate_box.currentData() or getattr(self, "pref_rate", 20000000)
        self.rate_box.clear()
        for r in rates:
            self.rate_box.addItem(fmt_rate(r), r)
        self.select_combo(self.rate_box, cur)
        self.fill_fft_box()
        self.bw_box.clear()
        self.bw_box.addItem("Widest", 0)
        bw = info.bandwidth if info else None
        if bw:
            lo, hi, step = int(bw[0]), int(bw[1]), int(bw[2]) or 1
            for v in range(lo, hi + 1, step):
                self.bw_box.addItem(f"{v} MHz", v)
        self.select_combo(self.bw_box, getattr(self, "pref_bw", 0))
        if info:
            gmin, gmax, gstep = info.gain_range
            if gmax > gmin:
                self.gain_slider.setRange(gmin, gmax)
                self.gain_slider.setSingleStep(gstep)
            lo, hi = info.tune_range
            self.freq_box.setRange(lo, hi)

    def fill_fft_box(self):
        rate = self.rate_box.currentData()
        sizes = self.info.spec_sizes(rate) if self.info else [256, 512, 1024, 2048]
        cur = self.fft_box.currentData() or getattr(self, "pref_fft", 1024)
        self.fft_box.clear()
        for n in sizes:
            res = (rate or 20000000) / n / 1e3
            self.fft_box.addItem(f"{n} points  ({res:g} kHz each)", n)
        if self.fft_box.findData(cur) < 0 and sizes:
            cur = min(sizes, key=lambda n: abs(n - cur))
        self.select_combo(self.fft_box, cur)

    def current_settings(self) -> Settings:
        return Settings(
            frequency_mhz=self.freq_box.value(),
            rate_hz=int(self.rate_box.currentData() or 20000000),
            fft=int(self.fft_box.currentData() or 1024),
            max_hold=self.det_box.currentIndex() == 1,
            gain_manual=not self.agc_box.isChecked(),
            gain_index=self.gain_slider.value(),
            bandwidth_mhz=int(self.bw_box.currentData() or 0),
        )

    def on_rate(self):
        self.fill_fft_box()
        self.settings_changed()

    def on_preset(self, index):
        if index <= 0:
            return
        _, mhz, rate = PRESETS[index - 1]
        self._updating = True
        self.freq_box.setValue(mhz)
        self.select_combo(self.rate_box, rate)
        self.fill_fft_box()
        self._updating = False
        self.preset_box.setCurrentIndex(0)
        self.settings_changed()

    def step_freq(self, sign):
        span = (self.rate_box.currentData() or 20000000) / 1e6
        self.freq_box.setValue(int(round(self.freq_box.value() + sign * max(1, span / 2))))

    def gain_key_changed(self, _v):
        if not self.gain_slider.isSliderDown():
            self.settings_changed()

    def settings_changed(self, *_):
        self.gain_slider.setEnabled(not self.agc_box.isChecked())
        self.update_band_hint()
        if self._updating:
            return
        if self.session is not None:
            self.session.update(self.current_settings())

    def update_band_hint(self):
        f = self.freq_box.value()
        span = (self.rate_box.currentData() or 20000000) / 2e6
        if P.in_receive_band(f) or any(P.in_receive_band(x) for x in (f - span, f + span)):
            self.band_hint.setText("")
            self.band_hint.hide()
        else:
            self.band_hint.show()
            self.band_hint.setText("Outside the POOM's receive range")
            self.band_hint.setToolTip("The ESP32-C5 receives around 2.2–2.65 GHz and 5.15–5.9 GHz. "
                                      "Other frequencies are accepted but usually show nothing.")

    # -------------------------------------------------------- connect
    def toggle_connect(self):
        if self.session is not None:
            self.connect_btn.setEnabled(False)
            self.on_status("Disconnecting…")
            self.session.close(wait=0)
            return
        device = self.port_box.currentData()
        if not device:
            self.on_error("No USB port found. Plug in the POOM, start ESP SDR on it, then press ↻.")
            return
        b = self.bridge
        self.session = RadioSession(
            device, self.current_settings(),
            on_status=b.status.emit, on_info=b.info.emit, on_error=b.error.emit, on_closed=b.closed.emit,
            **({"opener": open_demo} if device == DEMO else {}))
        self.err_lbl.setText("")
        self.set_connected(True)
        self.session.start()

    def set_connected(self, on: bool):
        self.connect_btn.setText("Disconnect" if on else "Connect")
        self.connect_btn.setEnabled(True)
        self.port_box.setEnabled(not on)
        self.refresh_btn.setEnabled(not on)
        self.pause_btn.setEnabled(on)
        if not on:
            self.pause_btn.setChecked(False)

    @QtCore.Slot(str)
    def on_status(self, text):
        self.status_lbl.setText(text)

    @QtCore.Slot(object, object)
    def on_info(self, info: P.DeviceInfo, settings: Settings):
        self.info = info
        self._updating = True
        self.fill_rate_boxes(info)
        self.freq_box.setValue(settings.frequency_mhz)
        self.select_combo(self.rate_box, settings.rate_hz)
        self.fill_fft_box()
        self.select_combo(self.fft_box, settings.fft)
        self._updating = False
        git = info.version.get("git") or info.version.get("revision") or ""
        self.device_lbl.setText(f"{info.chip} · ESP-SDR protocol {info.protocol}" + (f" · {git}" if git else ""))
        if self.session is not None and settings != self.current_settings():
            self.session.update(self.current_settings())

    @QtCore.Slot(str)
    def on_error(self, text):
        self.status_lbl.setText("Not connected")
        QtWidgets.QMessageBox.warning(self, "POOM SDR Viewer", text)

    @QtCore.Slot()
    def on_closed(self):
        self.session = None
        self.info = None
        self.device_lbl.setText("")
        if self.status_lbl.text() not in ("Not connected",):
            self.status_lbl.setText("Not connected")
        self.set_connected(False)
        self.refresh_ports()

    def on_pause(self, paused):
        self.pause_btn.setText("Resume" if paused else "Pause")
        if self.session is not None:
            self.session.set_paused(paused)

    # --------------------------------------------------------- display
    def reset_display_state(self):
        self.key = None
        self.freqs = None
        self.smooth = None
        self.hold = None
        self.latest = None
        self.water = None
        self.water_at = 0
        self.water_rows = 0
        self.frame_times = []

    def clear_display(self):
        self.reset_display_state()
        self.curve.setData([], [])
        self.hold_curve.setData([], [])
        self.water_img.clear()

    def clear_hold(self):
        self.hold = None
        self.hold_curve.setData([], [])

    def update_levels(self):
        lo = self.floor_slider.value()
        hi = lo + self.range_slider.value()
        self.levels_lbl.setText(f"{lo} to {hi} dBFS")
        if self.water is not None:
            self.water_img.setLevels((lo, hi))

    def auto_levels(self):
        if self.water is None or not self.water_rows:
            return
        rows = np.roll(self.water, -self.water_at, axis=0)[: min(self.water_rows, WATERFALL_ROWS)]
        lo = float(np.percentile(rows, 20)) - 3
        hi = float(np.percentile(rows, 99.7)) + 3
        self.floor_slider.setValue(int(round(lo)))
        self.range_slider.setValue(int(max(10, min(90, round(hi - lo)))))

    def tick(self):
        s = self.session
        if s is None or not s.frames:
            return
        alpha = 1.0 - self.avg_slider.value() / 100.0
        new_rows = []
        latest = None
        while s.frames:
            db, frame, settings, mhz = s.frames.popleft()
            key = (len(db), settings.rate_hz, mhz)
            if key != self.key:
                self.start_display(key)
                new_rows = []
            new_rows.append(db)
            self.smooth = db.copy() if self.smooth is None else self.smooth + alpha * (db - self.smooth)
            if self.hold_box.isChecked():
                self.hold = db.copy() if self.hold is None else np.maximum(self.hold, db)
            latest = (db, frame, settings, mhz)
            self.frame_times.append(time.monotonic())
        self.latest = latest
        for row in new_rows[-WATERFALL_ROWS:]:
            self.water_at = (self.water_at - 1) % WATERFALL_ROWS
            self.water[self.water_at] = row
            self.water_rows += 1
        self.curve.setData(self.freqs, self.smooth)
        if self.hold is not None:
            self.hold_curve.setData(self.freqs, self.hold)
        view = np.roll(self.water, -self.water_at, axis=0)
        lo = self.floor_slider.value()
        self.water_img.setImage(view, autoLevels=False, levels=(lo, lo + self.range_slider.value()))
        span = self.freqs[-1] - self.freqs[0]
        bin_w = span / (len(self.freqs) - 1)
        self.water_img.setRect(QtCore.QRectF(self.freqs[0] - bin_w / 2, 0, span + bin_w, WATERFALL_ROWS))
        # peak and rates
        k = int(np.argmax(self.smooth))
        self.peak_text.setText(f"Peak {self.freqs[k]:.3f} MHz  {self.smooth[k]:.1f} dBFS")
        vr = self.spec_plot.getViewBox().viewRange()
        self.peak_text.setPos(vr[0][1], vr[1][1])
        now = time.monotonic()
        self.frame_times = [t for t in self.frame_times if now - t < 2.0]
        fps = len(self.frame_times) / 2.0
        stats = s.stats
        extra = f" · {stats.coverage:.1f}% of signal analysed" if stats else ""
        self.rate_lbl.setText(f"{fps:.0f} spectra/s{extra}")
        errs = s.crc_errors_live
        self.err_lbl.setText(f"{errs} damaged frames skipped  " if errs else "")
        if latest and latest[1].snapshot_gaps:
            self.status_lbl.setText("Receiving (snapshots, with gaps between them)")

    def start_display(self, key):
        n, rate, mhz = key
        self.key = key
        self.freqs = P.bin_frequencies_mhz(mhz, rate, n)
        self.smooth = None
        self.hold = None
        self.water = np.full((WATERFALL_ROWS, n), -120.0, dtype=np.float32)
        self.water_at = 0
        self.water_rows = 0
        self.spec_plot.setXRange(self.freqs[0], self.freqs[-1], padding=0)
        self.centre_line.setValue(mhz)

    def on_mouse(self, pos):
        vb = self.spec_plot.getViewBox()
        if self.freqs is None or self.smooth is None or not self.spec_plot.sceneBoundingRect().contains(pos):
            self.cursor_text.setText("")
            return
        p = vb.mapSceneToView(pos)
        k = int(np.clip(np.searchsorted(self.freqs, p.x()), 0, len(self.freqs) - 1))
        self.cursor_text.setText(f"{self.freqs[k]:.3f} MHz\n{self.smooth[k]:.1f} dBFS")
        vr = vb.viewRange()
        self.cursor_text.setPos(vr[0][0], vr[1][1])

    def on_click(self, ev):
        if not ev.double() or self.freqs is None:
            return
        p = self.spec_plot.getViewBox().mapSceneToView(ev.scenePos())
        if self.freqs[0] <= p.x() <= self.freqs[-1]:
            self.freq_box.setValue(int(round(p.x())))

    # ------------------------------------------------------------ files
    def save_csv(self):
        if self.latest is None:
            QtWidgets.QMessageBox.information(self, "Save CSV", "Nothing received yet.")
            return
        db, frame, s, mhz = self.latest
        name = time.strftime(f"poom-sdr-{mhz}MHz-%Y%m%d-%H%M%S.csv")
        path, _ = QtWidgets.QFileDialog.getSaveFileName(self, "Save spectrum", name, "CSV files (*.csv)")
        if not path:
            return
        with open(path, "w", newline="") as fh:
            w = csv.writer(fh)
            w.writerow(["frequency_mhz", "latest_dbfs", "smoothed_dbfs"] + (["max_hold_dbfs"] if self.hold is not None else []))
            for j, f in enumerate(self.freqs):
                row = [f"{f:.6f}", f"{db[j]:.1f}", f"{self.smooth[j]:.2f}"]
                if self.hold is not None:
                    row.append(f"{self.hold[j]:.1f}")
                w.writerow(row)

    def save_picture(self):
        name = time.strftime("poom-sdr-%Y%m%d-%H%M%S.png")
        path, _ = QtWidgets.QFileDialog.getSaveFileName(self, "Save picture", name, "PNG images (*.png)")
        if path:
            self.centralWidget().grab().save(path, "PNG")

    def closeEvent(self, ev):
        self.save_prefs()
        if self.session is not None:
            self.session.close(wait=3.0)
        super().closeEvent(ev)


def main(argv=None):
    argv = list(sys.argv if argv is None else argv)
    QtCore.QCoreApplication.setApplicationName("POOM SDR Viewer")
    QtCore.QCoreApplication.setOrganizationName("POOM")
    app = QtWidgets.QApplication(argv)
    app.setWindowIcon(app_icon())
    win = MainWindow()
    if "--demo" in argv:
        win.select_combo(win.port_box, DEMO)
        win.toggle_connect()
    win.show()
    return app.exec()
