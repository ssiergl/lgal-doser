#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

"""Mock of the doser for its web pages: what the firmware adds to the core, added to the mock of the core
(components/lgal_core/tools/mock/server.py, which lists the test passwords and the settings).

  python3 tools/mock/doser.py [port]     -> http://127.0.0.1:8767/

pump_mock: pumps, schedules, lock times · hist_mock: history · eng_mock: hardware and telemetry of the
engineering area · backup_mock: backup. POST /mock/motor?open=3 takes the motor off pump 3, so that its
doses end with a fault; open=0 connects all of them again.
"""
import functools
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.append(str(ROOT / "components/lgal_core/tools/mock"))
import params  # noqa: E402
import server  # noqa: E402
from sys_mock import eng_locked  # noqa: E402

import backup_mock  # noqa: E402
import eng_mock  # noqa: E402
import hist_mock  # noqa: E402
import pump_mock  # noqa: E402


class Doser(server.Device):
    texts = (ROOT / "components/webui/core_i18n.js").read_text(encoding="utf-8")

    def __init__(self):
        super().__init__()
        if self.board_rev == "1.0":
            self.volts = None  # only board 1.1 measures the supply
        elif self.volts is None:
            self.volts = 24.1
        self.messages = {"prime": functools.partial(self.hold, "priming"), "drain": functools.partial(self.hold, "draining")}

    def hold(self, activity, client, message, reply):
        with server.LOCK:
            return pump_mock.hold(activity, client, message, reply)

    def full(self, method, path):
        """What the engineering area guards"""
        return path.startswith(("/api/v1/engineering/", "/api/v1/hw/")) or path == "/api/v1/backup" or \
            (method, path) in (("DELETE", "/api/v1/history"), ("POST", "/api/v1/history/settings"))

    def route(self, h, method, path, q, body):
        with server.LOCK:
            if (method, path) == ("POST", "/mock/motor"):
                pump_mock.connect_motors(but=params.whole(q, "open", 0, 5, params.REQUIRED))
                h.send(200, {"status": "ok"})
                return True
            return self.full(method, path) and eng_locked(h) or pump_mock.route(h, method, path, q, body) or \
                hist_mock.route(h, method, path, q) or eng_mock.route(h, method, path, q) or backup_mock.route(h, method, path, q, body)

    def live(self):
        return pump_mock.live()

    def tick(self):
        pump_mock.tick()

    def closed(self, client):
        pump_mock.release(client)

    def info(self):
        return {"eeprom_ok": True}

    def busy(self):
        return "pump_running" if pump_mock.running() or eng_mock.running() else None

    def stop(self):
        with server.LOCK:
            for i in range(5):
                pump_mock.stop_pump(i)


if __name__ == "__main__":
    server.serve(Doser())
