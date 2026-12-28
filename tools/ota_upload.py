#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

"""Starts the tool of the same name in the shared core, components/lgal_core/tools/. What it does and
its options are described there and shown with --help."""
import pathlib
import runpy
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
TOOL = ROOT / "components" / "lgal_core" / "tools" / pathlib.Path(__file__).name
if not TOOL.is_file():
    sys.exit(f"{TOOL.relative_to(ROOT)} is missing: run 'git submodule update --init' (or clone with --recursive)")
runpy.run_path(str(TOOL), run_name="__main__")
