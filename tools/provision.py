#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

"""Starts the tool of the same name in the shared core, components/lgal_core/tools/, with the option
of the doser: --pumps, the pumps fitted on delivery, again after every factory reset. Without it all
pumps of the board are fitted. Board d5v1 v1.1 needs --board-rev 1.1 for its 24 V sense input. What
the tool does and all options are described there and shown with --help."""
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
TOOL = ROOT / "components" / "lgal_core" / "tools" / pathlib.Path(__file__).name
if not TOOL.is_file():
    sys.exit(f"{TOOL.relative_to(ROOT)} is missing: run 'git submodule update --init' (or clone with --recursive)")
sys.path.insert(0, str(TOOL.parent))
import provision  # noqa: E402

MAX_PUMPS = 5  # doser::kMaxPumps


def parse_pumps(text: str) -> int:
    """'1,2,4' -> bit mask (bit i = pump i+1)."""
    mask = 0
    for part in text.split(","):
        part = part.strip()
        if not part.isdigit() or not 1 <= int(part) <= MAX_PUMPS:
            raise ValueError(f"pump numbers 1..{MAX_PUMPS}, separated by commas: {text!r}")
        mask |= 1 << (int(part) - 1)
    return mask


def report_pumps(mask) -> str:
    fitted = ", ".join(str(i + 1) for i in range(MAX_PUMPS) if mask >> i & 1) if mask else "all of the board"
    return f"Pumps fitted from the factory: {fitted}"


# read by doser::hwconfig (components/doser_app/src/hwconfig.cpp)
PUMPS = provision.Value("--pumps", "pumps", "factory pump population, e.g. 1,2,3 (default: all pumps of the board)",
                        parse_pumps, report_pumps)

if __name__ == "__main__":
    provision.main([PUMPS])
