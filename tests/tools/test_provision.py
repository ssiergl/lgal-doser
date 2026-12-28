# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# What the doser adds to provision.py of the core (tested there): the factory population of the
# pumps, a bit mask the firmware reads at start (doser::hwconfig).
import importlib.util

import pytest

from conftest import ROOT

# by its path: the tool of the core has the same name
spec = importlib.util.spec_from_file_location("doser_provision", ROOT / "tools" / "provision.py")
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)


@pytest.mark.parametrize("text,mask", [("1", 0b1), ("1,2,3", 0b111), ("5", 0b10000), (" 2 , 4 ", 0b1010)])
def test_parse_pumps(text, mask):
    assert tool.parse_pumps(text) == mask


@pytest.mark.parametrize("text", ["0", "6", "1,,2", "a", ""])
def test_parse_pumps_rejects(text):
    with pytest.raises(ValueError):
        tool.parse_pumps(text)


def test_report_pumps():
    assert tool.report_pumps(0b10101) == "Pumps fitted from the factory: 1, 3, 5"
    assert tool.report_pumps(None) == "Pumps fitted from the factory: all of the board"


def test_names_match_the_firmware():
    # the key hwconfig.cpp looks up, next to the board revision of the core
    source = (ROOT / "components" / "doser_app" / "src" / "hwconfig.cpp").read_text(encoding="utf-8")
    assert tool.PUMPS.option == "--pumps" and f'"{tool.PUMPS.key}"' in source


def test_factory_partition_same_in_all_tables():
    offset, size = tool.provision.factory_partition()
    assert offset % 0x1000 == 0 and size >= 0x1000
