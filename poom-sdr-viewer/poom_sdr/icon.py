# SPDX-License-Identifier: GPL-3.0-or-later
"""The app icon, drawn in code (a small spectrum over a waterfall)."""
import math

from PySide6 import QtCore, QtGui


def render(size: int = 256) -> QtGui.QImage:
    img = QtGui.QImage(size, size, QtGui.QImage.Format_ARGB32)
    img.fill(QtCore.Qt.transparent)
    p = QtGui.QPainter(img)
    p.setRenderHint(QtGui.QPainter.Antialiasing)
    s = size / 256.0
    rect = QtCore.QRectF(16 * s, 16 * s, 224 * s, 224 * s)
    path = QtGui.QPainterPath()
    path.addRoundedRect(rect, 48 * s, 48 * s)
    p.setClipPath(path)
    p.fillRect(rect, QtGui.QColor("#101418"))
    # waterfall stripes
    for row in range(10):
        y = 132 * s + row * 10.8 * s
        for col in range(24):
            x = 16 * s + col * 9.34 * s
            v = math.exp(-((col - 15) ** 2) / 6.0) * (1 - row / 14) + 0.25 * math.exp(-((col - 6) ** 2) / 2.0) * ((row + 1) % 3 != 0)
            c = QtGui.QColor.fromHsvF(0.08 + 0.55 * (1 - min(1, v)), 0.9, 0.15 + 0.85 * min(1, v))
            p.fillRect(QtCore.QRectF(x, y, 9.6 * s, 11 * s), c)
    # spectrum line
    pen = QtGui.QPen(QtGui.QColor("#4fd1ff"), 9 * s)
    pen.setJoinStyle(QtCore.Qt.RoundJoin)
    pen.setCapStyle(QtCore.Qt.RoundCap)
    p.setPen(pen)
    pts = []
    for k in range(41):
        x = 36 + k * 4.6
        y = 112 - 62 * math.exp(-((k - 26) ** 2) / 12.0) - 22 * math.exp(-((k - 10) ** 2) / 3.0) - 6 * math.sin(k * 1.7) ** 2
        pts.append(QtCore.QPointF(x * s, y * s))
    p.drawPolyline(pts)
    p.end()
    return img


def app_icon() -> QtGui.QIcon:
    icon = QtGui.QIcon()
    for n in (16, 32, 64, 128, 256, 512):
        icon.addPixmap(QtGui.QPixmap.fromImage(render(n)))
    return icon


def write_icon(path: str, size: int = 512) -> int:
    app = QtGui.QGuiApplication.instance() or QtGui.QGuiApplication(["icon"])  # painting needs one
    ok = render(size).save(path)
    del app
    return 0 if ok else 1
