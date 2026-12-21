#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Start POOM SDR Viewer from this folder: python3 run.py [--demo]"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from poom_sdr.__main__ import run  # noqa: E402

sys.exit(run())
