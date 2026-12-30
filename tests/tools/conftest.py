# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# Tests of the Python tools in tools/ (pytest):  python3 -m pytest tests/tools
import pathlib
import sys

import pytest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.append(str(ROOT / "components/lgal_core/tests/tools"))
pytest.register_assert_rewrite("api_contract")
import api_contract  # noqa: E402


@pytest.fixture(scope="session")
def contract():
    """Firmware, web pages and mock of the doser; the mock is started with contract.running(MOCK_...)"""
    return api_contract.Contract(ROOT, ROOT / "tools/mock/doser.py", query={
        "/api/v1/pumps/schedule": "?pump=1", "/api/v1/pumps/boost": "?pump=1&days=3", "/api/v1/hw/tmc": "?pump=1"})
