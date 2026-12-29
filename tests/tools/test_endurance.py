# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# tools/endurance.py: the matching of planned doses and history entries, and short runs against the
# mock (strict sign-in, board v1.1) – a quiet run, the hardware with the engineering key, a restart.
import datetime
import importlib.util
import json
import os
import re
import subprocess
import sys
import threading
import time

import pytest

from test_api_contract import ROOT, _key, running_mock

SCRIPT = ROOT / "tools" / "endurance.py"
_spec = importlib.util.spec_from_file_location("endurance", SCRIPT)
endurance = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(endurance)


def at(text):
    return datetime.datetime.strptime("2026-11-" + text, "%Y-%m-%d %H:%M:%S")


def ev(kind, local, code, **extra):
    return {"kind": kind, "local": "2026-11-" + local, "pump": 1, "source": "schedule", "code": code, **extra}


def test_match_doses():
    plan = [(at("18 " + t), 5.0) for t in ("07:55:00", "09:00:00", "10:00:00", "11:00:00", "12:00:00",
                                         "13:00:00", "14:00:00", "14:05:00")] + [(at("19 07:50:00"), 5.0)]
    events = [
        ev("dose", "18 08:00:30", "success", target_ml=5.0, done_ml=5.0),   # the slot before the start
        ev("dose", "18 09:00:40", "success", target_ml=5.0, done_ml=5.0),
        ev("dose", "18 10:20:00", "success", target_ml=5.0, done_ml=4.5),   # late (lock time) and short
        ev("skip", "18 11:00:01", "daily_limit", count=1, target_ml=5.0),
        # 12:00: nothing
        ev("dose", "18 13:00:30", "fault", target_ml=5.0, done_ml=1.0),
        ev("skip", "18 16:30:00", "missed", count=2),                       # after an outage, for 14:00 and 14:05
        ev("dose", "18 20:00:00", "success", target_ml=2.0, done_ml=2.0),   # no plan for it
        ev("dose", "19 07:50:20", "success", target_ml=5.0, done_ml=5.0),   # too close to the end: not counted
    ]
    m = endurance.match_doses(plan, events, at("18 08:00:00"), at("19 08:00:00"), 130 * 60)
    assert m["planned"] == 7
    assert m["done"] == 2 and m["ml"] == pytest.approx(9.5) and m["short"] == 1
    assert m["skipped"] == {"daily_limit": 1, "missed": 2}
    assert m["failed"] == {"fault": 1}
    assert m["missing"] == [at("18 12:00:00")]
    assert m["extra"] == 1


def test_match_doses_too_late_is_missing():
    m = endurance.match_doses([(at("18 09:00:00"), 5.0)],
                              [ev("dose", "18 12:00:00", "success", target_ml=5.0, done_ml=5.0)],
                              at("18 08:00:00"), at("18 20:00:00"), 130 * 60)
    assert m["missing"] == [at("18 09:00:00")] and m["extra"] == 1


def test_match_doses_behind_a_lock_time():
    # 08:00 waited until 12:50 for a lock time, the next four came due meanwhile
    plan = [(at(f"18 {h:02}:00:00"), 5.0) for h in range(8, 14)]
    events = [ev("skip", "18 12:50:01", "collision_lock", count=4),
              ev("dose", "18 12:50:09", "success", target_ml=5.0, done_ml=5.0),
              ev("dose", "18 13:00:09", "success", target_ml=5.0, done_ml=5.0)]
    m = endurance.match_doses(plan, events, at("18 07:00:00"), at("18 20:00:00"), 340 * 60)
    assert (m["planned"], m["done"], m["skipped"], m["missing"], m["extra"]) == (6, 2, {"collision_lock": 4}, [], 0)
    # skips count however long ago the slots were
    m = endurance.match_doses(plan, events[:1], at("18 07:00:00"), at("18 20:00:00"), 10 * 60)
    assert m["skipped"] == {"collision_lock": 4}


class Answers:
    """A device with fixed answers, one per path"""
    eng_key = None

    def __init__(self, answers):
        self.answers = answers

    def json(self, path):
        return self.answers[path.split("?")[0]]


class Lines(endurance.Report):
    """Keeps the lines of the report"""
    def __init__(self):
        super().__init__()
        self.lines = []

    def line(self, kind, name, detail=""):
        self.lines.append((kind, name, detail))


def test_a_dose_may_wait_for_a_lock_time():
    run = endurance.Run(Answers({
        "/api/v1/pumps": {"pumps": [{"pump": 1, "fitted": True, "mode": "auto"}]},
        "/api/v1/pumps/schedule": {"today": {"date": "2026-11-18", "slots": [{"time": "08:00", "ml": 5.0}]}},
        "/api/v1/schedule/locks": {"manual": "queue", "rules": [{"pumps": [2, 3], "gap_min": 900},
                                                                {"pumps": [1, 2], "gap_min": 300}]},
        "/api/v1/history": {"events": [ev("dose", "18 12:50:02", "success", target_ml=5.0, done_ml=5.0)]},
    }))
    run.slow({})
    assert run.lock_min == {1: 300, 2: 900, 3: 900}
    ends = [{"time_valid": True, "utc": 0, "local": f"2026-11-18 {t}"} for t in ("07:00:00", "20:00:00")]
    r = Lines()
    run.evaluate_doses(r, ends)
    assert r.lines[0] == ("PASS", "pump 1", "1 of 1 doses, 5.00 ml")
    # longer than the lock time and the limit of a delay: not the dose of 08:00 any more
    run.dev.answers["/api/v1/history"] = {"events": [ev("dose", "18 17:00:00", "success", target_ml=5.0, done_ml=5.0)]}
    r = Lines()
    run.evaluate_doses(r, ends)
    assert r.lines[0][:2] == ("FAIL", "pump 1") and r.lines[0][2].startswith("0 of 1 doses"), r.lines


def test_a_task_close_to_overflowing_its_stack():
    def report(*samples):
        run = endurance.Run(Answers({
            "/api/v1/pumps": {"pumps": []}, "/api/v1/schedule/locks": {}, "/api/v1/engineering/scheduler": {},
            "/api/v1/hw/status": {}, "/api/v1/engineering/telemetry": {},
        }))
        run.dev.eng_key = "x"
        for stacks in samples:
            run.dev.answers["/api/v1/engineering/telemetry"] = {
                "stacks": [{"task": t, "free": n} for t, n in stacks.items()]}
            run.slow({})
        r = Lines()
        run.evaluate_hardware(r)
        return {name: (kind, detail) for kind, name, detail in r.lines}["stack reserve"]

    calm = {"ipc0": 412, "httpd": 1208, "motion": 1636, "sched": 2592}
    assert report(calm) == ("PASS", "tightest tasks: ipc0 412 bytes, httpd 1208 bytes, motion 1636 bytes")
    # after a restart the device counts from the start again: the least of the whole run counts
    assert report(calm, {**calm, "httpd": 299}, calm) == ("WARN", "close to overflowing: httpd 299 bytes")
    assert report({**calm, "httpd": 300})[0] == "PASS"


def test_live_watch_pings(monkeypatch):
    sent = []

    class FakeSocket:
        def settimeout(self, t):
            pass

    class FakeWs:
        status = 101
        s = FakeSocket()

        def __init__(self, dev):
            pass

        def send(self, msg):
            sent.append(msg)

        def recv(self):
            time.sleep(0.02)
            return {"type": "status"}

        def close(self):
            pass

    monkeypatch.setattr(endurance, "WebSocket", FakeWs)
    monkeypatch.setattr(endurance, "WS_PING_S", 0.1)
    live = endurance.LiveWatch(None)
    live.start()
    time.sleep(0.5)
    live.stop()
    live.join(1)
    assert 3 <= len(sent) <= 6 and all(m == {"type": "ping"} for m in sent), sent
    assert live.frames > 10 and live.drops == 0


@pytest.fixture
def device():
    with running_mock(MOCK_STRICT_AUTH="1") as c:
        yield c


def run(device, *args, eng=False):
    env = {k: v for k, v in os.environ.items() if not k.startswith("LGAL_")}
    env["LGAL_PASSWORD"] = _key(r'AUTH = \{"password": "([^"]+)"')
    if eng:
        env["LGAL_ENG_KEY"] = _key(r'ENGKEY = "([^"]+)"')
    p = subprocess.run([sys.executable, str(SCRIPT), f"127.0.0.1:{device.port}", "--interval", "1", *args],
                       env=env, stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=120)
    lines = {}
    for m in re.finditer(r"^  (PASS|WARN|FAIL|SKIP)  (.+?)(?: – (.*))?$", p.stdout, re.M):
        lines.setdefault(m[2], (m[1], m[3] or ""))
    return p.returncode, lines, p.stdout + p.stderr


def test_quiet_run(device, tmp_path):
    log = tmp_path / "run.csv"
    code, r, out = run(device, "--hours", "0.002", "--log", str(log))
    assert code == 0, out
    for name in ("device answers", "no restart", "valid time", "network", "WebSocket", "no alarm"):
        assert r[name][0] == "PASS", (name, out)
    assert r["24 V supply"] == ("PASS", "24.1 – 24.1 V"), out
    assert r["no crash"][0] == "WARN"           # the mock keeps an older core dump
    assert r["no leak"][0] == "SKIP"            # too short for a trend
    assert r["pump 4"] == ("SKIP", "mode disabled: no schedule")
    assert r["drivers, UART, temperature"][0] == "SKIP"
    rows = log.read_text().splitlines()
    assert rows[0].startswith("time,device_utc,uptime_s,heap_free") and len(rows) >= 6


def test_hardware_with_the_engineering_key(device):
    code, r, out = run(device, "--hours", "0.002", eng=True)
    assert code == 1, out
    assert r["driver 4"][0] == "FAIL"           # the mock's driver 4 does not answer
    assert r["UART bus A"][0] == "PASS" and r["chip temperature"][0] == "PASS", out
    assert r["stack reserve"][0] == "PASS", out
    # the engineering area is locked again afterwards
    assert json.loads(device.call("GET", "/api/v1/auth/status")[2])["engineering"] is False


def test_a_restart_fails_the_run(device):
    threading.Timer(4, lambda: device.call("POST", "/api/v1/system/reboot")).start()
    code, r, out = run(device, "--hours", "0.004")
    assert code == 1, out
    assert r["no restart"][0] == "FAIL" and r["no restart"][1].endswith(" SW"), out
    assert r["device answers"][0] == "WARN", out   # unanswered while restarting, but not for long
    assert "the device restarted (SW)" in out
