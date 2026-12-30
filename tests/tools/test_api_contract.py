# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# The contract between the firmware, the web pages and the mock: the tests of the core for it
# (components/lgal_core/tests/tools/api_contract.py says what they compare and why), and what the
# mock of the doser (tools/mock/) answers for the pumps and their schedules.
import re
import time

import api_contract
from api_contract import *  # noqa: F403 - the tests every device takes over
from api_contract import ACCESS, Client, WebSocket


def activity(client, pump):
    return client.json("GET", "/api/v1/pumps")[1]["pumps"][pump - 1]["activity"]


def test_errors_of_a_plan_exist_in_the_firmware(contract):
    """The mock hands them on from the check of a plan; the test of the core only sees err(h, 409, "...")"""
    text = contract.mocks["pump_mock.py"]
    codes = set(re.findall(r'return "([a-z_]+)", ', text)) | set(re.findall(r'"code": "([a-z_]+)"', text))
    assert {"off_grid", "slots_too_dense", "collision_lock", "exceeds_daily_limit"} <= codes
    assert sorted(codes - contract.names) == []


def test_api_keys_and_the_pumps(contract):
    with contract.running(MOCK_STRICT_AUTH="1") as browser:
        keys = {access: browser.key(access) for access in ACCESS}
        app = Client(browser.port)  # without the session, which would count before the key
        no = "key_not_allowed"
        assert [app.code("GET", "/api/v1/pumps", headers=k) for k in keys.values()] == [200, 200, 200]
        assert app.code("POST", "/api/v1/pumps/dose?pump=3&ml=1", {}, keys["read"]) == no
        assert app.code("POST", "/api/v1/pumps/dose?pump=3&ml=1", {}, keys["control"]) == 200
        assert app.code("POST", "/api/v1/pumps/stop?pump=3", {}, keys["control"]) == 200
        assert [app.code("GET", "/api/v1/hw/status", headers=k) for k in keys.values()] == [no, no, "engineering_locked"]
        eng = {"X-Engineering-Key": contract.value("ENG_KEY")}
        assert [app.code("GET", "/api/v1/hw/status", headers={**k, **eng}) for k in keys.values()] == [no, no, 200]
        # over the WebSocket a key that only reads gets the live values, but cannot move a pump
        for access, error in (("read", no), ("control", "not_priming")):
            with WebSocket(app, keys[access]) as ws:
                assert len(ws.status()["pumps"]) == 5
                assert ws.ask({"type": "prime", "id": 2, "pump": 1, "action": "stop"})["error"] == error


def test_hold_over_the_websocket(mock):
    # filling and emptying the tube: the reply names pump and action once the pump is valid
    with WebSocket(mock) as ws:
        for message, reply in (
                ({"type": "prime", "id": 2, "pump": 9, "action": "start"}, {"error": "invalid_param"}),
                ({"type": "prime", "id": 3, "pump": 1, "action": "start", "tier": 1}, {"error": "invalid_param"}),
                ({"type": "prime", "id": 4, "pump": 1, "action": "stop"}, {"pump": 1, "action": "stop", "error": "not_priming"}),
                ({"type": "prime", "id": 5, "pump": 1, "action": "spin"}, {"pump": 1, "action": "spin", "error": "invalid_param"}),
                ({"type": "drain", "id": 7, "pump": 1, "action": "stop"}, {"pump": 1, "action": "stop", "error": "not_draining"})):
            assert ws.ask(message) == {"type": message["type"], "id": message["id"], "ok": False, **reply}
        assert ws.ask({"type": "drain", "id": 8, "pump": 5, "action": "start"}) == {
            "type": "drain", "id": 8, "pump": 5, "action": "start", "ok": True}
        assert activity(mock, 5) == "draining"
    # dead man: with the connection the pump stops
    end = time.time() + 5
    while activity(mock, 5) != "idle":
        assert time.time() < end


def test_rest_priming(mock):
    # the page primes over REST when the WebSocket is down: start, heartbeat, stop
    def prime(action):
        return mock.code("POST", f"/api/v1/pumps/prime?pump=1&action={action}", {})
    assert prime("beat") == "not_priming"
    assert prime("stop") == 200  # nothing to stop: answers ok, as on the device
    assert [prime(a) for a in ("start", "beat", "stop")] == [200, 200, 200]
    assert [prime(a) for a in ("", "spin")] == ["invalid_param"] * 2
    assert mock.code("POST", "/api/v1/pumps/prime?pump=9&action=start", {}) == "invalid_param"
    # the stop ends priming only: one that comes after the device ended priming leaves a dose
    # that started since alone (pump 3: no lock time rule)
    assert mock.code("POST", "/api/v1/pumps/dose?pump=3&ml=2", {}) == 200
    assert mock.code("POST", "/api/v1/pumps/prime?pump=3&action=stop", {}) == 200
    assert activity(mock, 3) == "dosing"
    assert mock.code("POST", "/api/v1/pumps/stop?pump=3", {}) == 200
    # one pump at a time, as in the web UI: no "all"
    assert mock.code("POST", "/api/v1/pumps/stop?pump=0", {}) == "invalid_param"


def test_rest_draining(mock):
    # draining runs like priming; a beat or stop of priming leaves it alone
    def call(path, action):
        return mock.code("POST", f"/api/v1/pumps/{path}?pump=5&action={action}", {})
    assert call("drain", "beat") == "not_draining"
    assert call("drain", "start") == 200
    assert call("drain", "beat") == 200
    assert call("prime", "start") == "pump_busy"
    assert call("prime", "beat") == "not_priming"
    assert call("prime", "stop") == 200  # nothing of its own to stop
    assert activity(mock, 5) == "draining"
    assert call("drain", "stop") == 200
    assert activity(mock, 5) == "idle"
    assert call("prime", "start") == 200
    assert call("prime", "stop") == 200


def test_an_update_waits_for_the_pumps(mock):
    assert mock.code("POST", "/api/v1/pumps/dose?pump=3&ml=5", {}) == 200
    assert mock.code("POST", "/api/v1/ota/release/install", {}) == "pump_running"
    assert mock.code("POST", "/api/v1/pumps/stop?pump=3", {}) == 200


def test_speed_only_for_a_dose(mock):
    # as in the web UI: filling, emptying and calibrating run at the pump's speed and refuse a tier
    for path in ("prime", "drain", "calibrate"):
        assert mock.code("POST", f"/api/v1/pumps/{path}?pump=5&action=start&tier=1", {}) == "invalid_param"
    # a manual dose takes one, but no invalid one (it used to run at the pump's speed then)
    for tier in ("3", "-1", "x"):
        assert mock.code("POST", f"/api/v1/pumps/dose?pump=5&ml=1&tier={tier}", {}) == "invalid_param"
    assert activity(mock, 5) == "idle"


# Optional parameters with values the device refuses: malformed, unknown, empty or out of range
REFUSED = {
    "POST /api/v1/pumps/dose?pump=5&ml=1": ("tier=", "tier=1.5", "lock=later"),
    "POST /api/v1/pumps/calibrate?pump=5&action=start": ("ml=x", "ml=0.5", "ml=201"),
    "POST /api/v1/pumps/settings?pump=5": (
        "name=" + 24 * "x", "name=" + 12 * "%C3%BC", "mode=off", "tier=3", "daily_limit_ml=1,5",
        "daily_limit_ml=10001", "retract_rev=on", "retract_rev=2.1", "warn_days=61", "low_days=x",
        "remind_months=25", "remind_months=1.5", "on_empty=stop", "direction=left"),
    "POST /api/v1/pumps/container?pump=5": ("capacity_ml=x", "capacity_ml=100001", "remaining_ml=-1", "remaining_ml="),
    "POST /api/v1/pumps/tube?pump=5": ("hours=-1", "hours=1.5", "hours=100001", "hours="),
    "POST /api/v1/pumps/boost?pump=5&ml=5": ("days=x", "days=0", "days=31", "doses=101", "days=3&doses=x", "days=3&action=start"),
    "GET /api/v1/pumps/boost?pump=5": ("days=", "doses=0"),
    "POST /api/v1/engineering/dosing": (
        "retract_rev=2.1", "calib_ml=0", "tier1_rpm=9", "tier3_rpm=601", "tier2_rpm=x", "prime_max_s=4",
        "prime_heartbeat_ms=5001", "min_dose_ml=0", "tube_life_h=65536", "warn_days=61", "low_days=-1", "limit_mode=week"),
    "POST /api/v1/engineering/scheduler": ("grid_min=0", "grid_min=7", "grid_min=x", "max_delay_min=721", "max_delay_min="),
    "POST /api/v1/hw/pump/config?pump=5": (
        "run_ma=49", "hold_ma=1501", "microsteps=3", "full_steps=1001", "invert=yes", "accel=-1", "vstart=1000001"),
    "POST /api/v1/hw/pump/run?pump=5&steps=100&sps=100": ("force=yes", "accel=500", "vstart="),
    "POST /api/v1/hw/pump/run?pump=5&sps=100": ("steps=0", "steps=960001", "steps=-960001", "steps=1e5"),
    "POST /api/v1/hw/pump/stop?pump=5": ("mode=now",),
    "GET /api/v1/history": (
        "pump=6", "pump=x", "kind=dose,", "kind=doses", "days=0", "days=91", "from=-1", "to=x",
        "limit=0", "limit=501", "offset=-1", "from_date=2026-11-01", "from_date=x&to_date=y"),
    "GET /api/v1/history.csv": ("days=x",),
    "GET /api/v1/history/daily": ("days=91", "days="),
    "GET /api/v1/backup": ("secrets=yes", "secrets=2"),
    "POST /api/v1/backup": ("parts=pump", "parts=pumps,"),
}


def test_malformed_optional_parameters_are_refused(mock):
    def state():
        pumps = mock.json("GET", "/api/v1/pumps")[1]["pumps"]
        paths = ("/api/v1/engineering/dosing", "/api/v1/engineering/scheduler")
        return [(p["name"], p["mode"], p["activity"], p["daily"]["limit_ml"], p["container"], p["tube"], p["direction"])
                for p in pumps] + [mock.json("GET", p) for p in paths]
    before = state()
    assert api_contract.refused(mock, REFUSED) == []
    assert state() == before  # a refused request changes nothing


def test_thresholds_checked_on_change(mock):
    # new service values can put the alarm threshold of a pump above its own warning one: its other
    # settings stay usable, the thresholds only change to a valid pair
    def post(path):
        return mock.code("POST", "/api/v1/" + path, {})
    assert post("pumps/settings?pump=5&warn_days=5") == 200
    assert post("engineering/dosing?warn_days=10&low_days=8") == 200
    assert post("pumps/settings?pump=5&daily_limit_ml=6") == 200
    assert post("pumps/settings?pump=5&daily_limit_ml=6&warn_days=6") == "invalid_param"
    assert post("pumps/settings?pump=5&daily_limit_ml=5&warn_days=0") == 200
    assert post("engineering/dosing?warn_days=7&low_days=4") == 200


def test_min_dose_fits_saved_plans(mock):
    # a higher minimum dose that a saved plan has smaller doses than is refused, naming the pump; nothing changes
    def post(q):
        return mock.json("POST", "/api/v1/engineering/dosing?" + q, {})
    plan = {"kind": "times", "times": [{"time": "08:00", "ml": 3}, {"time": "20:00", "ml": 0.5}]}
    before = mock.json("GET", "/api/v1/pumps/schedule?pump=4")[1]
    assert mock.code("PUT", "/api/v1/pumps/schedule?pump=4", plan) == 200
    status, body = post("min_dose_ml=0.6&prime_max_s=61")
    assert status == 409 and body["error"]["code"] == "dose_too_small"
    assert (body["error"]["pump"], body["error"]["entry"]) == (4, 2)
    eng = mock.json("GET", "/api/v1/engineering/dosing")[1]
    assert eng["min_dose_ml"] == 0.02 and eng["prime_max_s"] != 61
    assert post("min_dose_ml=0.5")[0] == 200
    plan["times"][1]["ml"] = 0.4  # and the other way round
    assert mock.code("PUT", "/api/v1/pumps/schedule?pump=4", plan) == "dose_too_small"
    assert mock.code("PUT", "/api/v1/pumps/schedule?pump=4", before) == 200
    assert post("min_dose_ml=0.02")[0] == 200


def test_speeds_fit_microsteps(mock):
    # the step clocks have an end: refused is what a pump cannot reach, with its highest speed, either way
    def post(path):
        status, body = mock.json("POST", "/api/v1/" + path, {})
        return status, body.get("error")
    status, err = post("hw/pump/config?pump=3&microsteps=256")
    assert (status, err["code"], err["pump"], err["max_rpm"]) == (409, "speed_too_high", 3, 117)
    assert post("hw/pump/config?pump=3&microsteps=64")[0] == 200
    status, err = post("engineering/dosing?tier3_rpm=500&prime_max_s=61")
    assert (status, err["code"], err["pump"], err["max_rpm"]) == (409, "speed_too_high", 3, 468)
    eng = mock.json("GET", "/api/v1/engineering/dosing")[1]
    assert eng["tier_rpm"] == [100, 200, 300] and eng["prime_max_s"] != 61
    hw = mock.json("GET", "/api/v1/hw/status")[1]
    assert [p["config"]["max_sps"] for p in hw["pumps"]] == [32000, 32000, 100000, 32000, 32000]
    assert post("hw/pump/config?pump=3&microsteps=16")[0] == 200
    assert post("engineering/dosing?tier3_rpm=600")[0] == 200
    assert post("engineering/dosing?tier3_rpm=300")[0] == 200


def test_boost_preview(mock):
    # before a boost starts, the page asks how many scheduled doses its window holds and when it ends
    def preview(q):
        return mock.json("GET", "/api/v1/pumps/boost?" + q)
    status, body = preview("pump=1&days=3")
    assert status == 200 and body["doses"] == 36 and body["end_local"]  # 12 doses a day
    status, body = preview("pump=3&doses=5")  # the window ends with the fifth dose
    assert status == 200 and body["doses"] == 5 and body["end_utc"] > time.time()
    status, body = preview("pump=4&days=3")  # off and without a plan
    assert status == 200 and body["doses"] == 0 and body["end_utc"] is None and body["end_local"] is None
    for q in ("pump=1", "pump=1&days=3&doses=2", "pump=1&days=31", "pump=1&doses=101", "pump=9&days=3"):
        status, body = preview(q)
        assert status == 400 and body["error"]["code"] == "invalid_param", q
    # the schedule status names the plan: does it run every day, its amount and doses of a day
    pumps = mock.json("GET", "/api/v1/schedule/status")[1]["pumps"]
    assert pumps[0]["plan"] == {"every_day": True, "day_ml": 60.0, "day_doses": 12}
    assert pumps[2]["plan"] == {"every_day": False, "day_ml": 7.5, "day_doses": 2}
    assert pumps[3]["plan"] is None
