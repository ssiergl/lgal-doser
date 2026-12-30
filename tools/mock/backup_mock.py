# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# Mock of the backup (mirrors backup_api): the file holds what the mock runs with. A restore is only
# checked and confirmed, all it does is to sign everyone out with the passwords.
import time

import eng_mock, hist_mock, mqtt_mock, params, pump_mock, sys_mock
from sys_mock import err

PARTS = ("system", "network", "pumps", "engineering", "mqtt", "auth")

def _backup(secrets):
    E, mqtt = eng_mock.ENG, mqtt_mock.CFG
    doc = {"format": "lgal-doser-backup", "version": 1, "firmware": sys_mock.SYS["version"], "device": sys_mock.hostname(), "exported_utc": int(time.time()),
           "system": {"language": sys_mock.LANG["code"], "timezone": sys_mock.TIME["timezone"], "ntp_server": sys_mock.TIME["ntp_server"],
                      "led_night": sys_mock.LED, "name": sys_mock.NAMES["name"], "own_hostname": sys_mock.NAMES["own"]},
           "network": dict(sys_mock.NET),
           "pumps": [{"pump": i + 1, "name": pump_mock.NAMES[i], "mode": p["mode"], "tier": p["tier"], "daily_limit_ml": p["limit"],
                      "retract_mrev": {"global": -1, "off": 0}.get(p["rset"], round(p["rrev"] * 1000)), "capacity_ml": pump_mock.CAP[i],
                      "on_empty": p["onempty"], "warn_days": p["warn"], "low_days": p["low"], "recal_months": p["recal"],
                      "ul_per_rev": round(p["mlrev"] * 1000, 3), "calibrated_at": p["calat"], "schedule": pump_mock.SCHED[i]}
                     for i, p in enumerate(pump_mock.P)],
           "locks": pump_mock.LOCKS,
           "engineering": {"dosing": {"retract_mrev": round(E["retract_rev"] * 1000),
                                      **{k: E[k] for k in ("calib_ml", "tier_rpm", "prime_max_s", "prime_heartbeat_ms", "min_dose_ml",
                                                           "tube_life_h", "limit_mode", "warn_days", "low_days")}},
                           "scheduler": eng_mock.SCH, "hardware": {"pumps": eng_mock.CFG, "fitted": eng_mock.FIT["next"]},
                           "history": {"keep_days": hist_mock.SET["keep"]}},
           "mqtt": {**{k: v for k, v in mqtt.items() if k != "password"}, "password_set": bool(mqtt["password"]), "ca_pem": mqtt_mock.CA["pem"]}}
    if secrets:
        if mqtt["password"]: doc["mqtt"]["password"] = mqtt["password"]
        doc["network"]["wlan_password"] = "test-wlan-pw"
        doc["auth"] = {"password": "00" * 56, "keys": "00" * 264}
    return doc

def _restore(h, q, doc):
    parts = q["parts"].split(",") if q.get("parts") else [] if "parts" in q else PARTS
    if any(p not in PARTS for p in parts): raise params.Invalid("parts")
    if doc.get("format") != "lgal-doser-backup": return err(h, 400, "invalid_format", "Backup document rejected", field="format")
    todo = [p for p in PARTS if p in parts and doc.get(p) is not None]
    if not todo: return err(h, 400, "nothing_to_restore", "No selected part in the document")
    if "auth" in todo:
        for sessions in (sys_mock.SESSIONS, sys_mock.REMEMBERED, sys_mock.ENG): sessions.clear()
    return h.send(200, {"status": "ok", "applied": todo, "network_changed": "network" in todo, "signed_out": "auth" in todo})

def route(h, method, path, q, body):
    if path != "/api/v1/backup" or method not in ("GET", "POST"): return False
    if method == "GET": h.send(200, _backup(params.whole(q, "secrets", 0, 1, 0)))
    else: _restore(h, q, body)
    return True
