# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# Engineering menu mock: engineering parameters, hw status/config, raw test,
# telemetry and resets (mirrors dosing_api, schedule_api, hwtest_api, engineering_api).
import random, time
import __main__ as M
import params

SCH = {"grid_min": 5, "max_delay_min": 30}
CFG = [{"run_ma": 650, "hold_ma": 0, "microsteps": 16, "full_steps": 200, "invert": False, "accel": 64000, "v_start": 1066} for _ in range(5)]
RAW = [{"running": False, "start": 0.0, "steps": 0, "sps": 1, "pos": 0, "sg_min": 0} for _ in range(5)]
RTC = {"aging": 0}
ntp_on = lambda: bool(__import__("sys_mock").TIME["ntp_server"])
FIT = {"now": [1, 2, 3, 4, 5], "next": [1, 2, 3, 4, 5], "saved": 0.0}  # channel population (hwconfig)

def fitted():
    """Pumps fitted now: a saved population takes effect with the next restart"""
    if FIT["saved"] and __import__("sys_mock").SYS["boot"] > FIT["saved"]: FIT["now"] = list(FIT["next"]); FIT["saved"] = 0.0
    return FIT["now"]

UART = [{"transfers": 18234, "timeouts": 2, "crc_errors": 0, "echo_errors": 0}, {"transfers": 4521, "timeouts": 0, "crc_errors": 0, "echo_errors": 0}]

def _err(h, code="invalid_param", msg="x", status=400):
    h.send(status, {"error": {"code": code, "message": msg}})

def _spr(i): return CFG[i]["full_steps"] * CFG[i]["microsteps"]
def _max_rpm(spr): return min(600, 100000 * 60 // spr)  # the step clocks do 100000 steps/s

def _too_fast(h, i, spr):
    h.send(409, {"error": {"code": "speed_too_high", "message": "The step clocks cannot reach this speed with the microsteps of the pump",
                           "pump": i + 1, "max_rpm": _max_rpm(spr)}})

def _raw(i):
    r = RAW[i]
    if r["running"]:
        done = int((time.time() - r["start"]) * r["sps"])
        if done >= abs(r["steps"]): r.update(running=False, pos=abs(r["steps"]))
        else: r["pos"] = done
    return r

def _pump(i):
    c, r = CFG[i], _raw(i)
    spr = _spr(i)
    return {"pump": i + 1, "fitted": i + 1 in fitted(), "stepgen": "rmt" if i < 4 else "mcpwm", "present": i != 3, "configured": i != 3, "version": 0x21,
            "running": r["running"], "reverse": r["steps"] < 0, "position": r["pos"], "target": abs(r["steps"]),
            "velocity": r["sps"] if r["running"] else 0, "rpm": round(r["sps"] * 60 / spr, 1) if r["running"] else 0.0,
            "sg_result": random.randint(180, 260) if r["running"] else 0, "sg_min": r["sg_min"], "tstep": 0, "pwm_scale_sum": 40,
            "drv_status": "0x80000000", "gstat": 0, "run_ma": c["run_ma"] if i != 3 else 0, "hold_ma": c["hold_ma"] if i != 3 else 0,
            "fault": "driver_lost" if i == 3 else None,
            "flags": {"standstill": not r["running"], "stealth": True, "cs_actual": 20, "overtemp_warn": False, "overtemp": False,
                      "short": False, "open_load_a": False, "open_load_b": False, "temp_over_120": False},
            "config": {**c, "steps_per_rev": spr, "max_sps": min(spr * 10, 100000), "max_steps": 300 * spr}}

def _status():
    return {"board": {"id": "d5v1", "rev": __import__("sys_mock").BOARD_REV, "model": "LGAL Doser 5", "pumps": 5},
            "drivers_enabled": any(r["running"] for r in RAW), "locked": False, "fitted": fitted(), "fitted_next": FIT["next"], "fitted_factory": [1, 2, 3, 4, 5], "pumps": [_pump(i) for i in range(5)],
            "rtc": {"present": True, "utc": int(time.time()), "time_lost": False, "temp_c": 24.75, "aging": RTC["aging"],
                    "battery_warning": False, "trim": {"automatic": ntp_on(), "measuring": ntp_on(), **({"since": int(time.time()) - 15 * 3600,
                    "start_offset_ms": 4, "offset_ms": 9, "measured_at": int(time.time()) - 600} if ntp_on() else {}),
                    "last": {"at": int(time.time()) - 39 * 3600, "ppm": 1.84, "from": 0, "to": 18}}},
            "eeprom": {"present": True}, "time": {"valid": True, "utc": int(time.time()), "source": "ntp", "timezone": "CET-1CEST,M3.5.0,M10.5.0/3"},
            "uart": [{"bus": "A (TX GPIO38, RX GPIO4, pumps 1-4)" if b == 0 else "B (TX GPIO39, RX GPIO5, pump 5)", **u} for b, u in enumerate(UART)]}

def route(h, method, path, q, eng_ok):
    if not (path.startswith("/api/v1/engineering/") or path.startswith("/api/v1/hw/")): return False
    if not eng_ok(): _err(h, "engineering_locked", "Engineering area is locked", 403); return True
    E = M.ENG
    if path == "/api/v1/engineering/dosing":
        if method == "POST":
            e = dict(E)
            for k, lo, hi in (("retract_rev", 0, 2), ("calib_ml", 1, 200), ("min_dose_ml", 0.001, 10)): e[k] = params.decimal(q, k, lo, hi, e[k])
            for k, lo, hi in (("prime_max_s", 5, 600), ("prime_heartbeat_ms", 200, 5000), ("tube_life_h", 10, 65535),
                              ("warn_days", 0, 60), ("low_days", 0, 60)): e[k] = params.whole(q, k, lo, hi, e[k])
            r = e["tier_rpm"] = [params.whole(q, "tier%d_rpm" % (t + 1), 10, 600, E["tier_rpm"][t]) for t in range(3)]
            e["limit_mode"] = params.word(q, "limit_mode", ("calendar_day", "rolling_24h"), e["limit_mode"])
            if e["low_days"] > e["warn_days"]: raise params.Invalid("low_days")
            if r[1] < r[0] or r[2] < r[1]: raise params.Invalid("tier_rpm")  # must be ascending
            i = max((p - 1 for p in fitted()), key=_spr)  # the pump that allows the lowest speeds
            if any(n > _max_rpm(_spr(i)) and n != o for n, o in zip(r, E["tier_rpm"])): _too_fast(h, i, _spr(i)); return True
            if e["min_dose_ml"] > E["min_dose_ml"]:  # the saved plans must keep their doses, or nothing changes
                m = M.misfit(M.SCHED, M.LOCKS, M.GRID, e["min_dose_ml"])
                if m and m["code"] == "dose_too_small":
                    M.refuse(h, m, 409, "Existing schedules do not fit the new parameters"); return True
            E.clear(); E.update(e)
        h.send(200, E); return True
    if path == "/api/v1/engineering/scheduler":
        if method == "POST":
            g = params.whole(q, "grid_min", 1, 60, SCH["grid_min"])
            delay = params.whole(q, "max_delay_min", 1, 720, SCH["max_delay_min"])
            if 1440 % g: raise params.Invalid("grid_min")  # must divide a day
            m = M.misfit(M.SCHED, M.LOCKS, g)  # the saved plans must fit, or nothing changes
            if m: M.refuse(h, m, 409, "Existing schedules do not fit the new parameters"); return True
            SCH.update(grid_min=g, max_delay_min=delay); M.GRID = g
        h.send(200, SCH); return True
    if path == "/api/v1/engineering/telemetry" and method == "GET":
        ht = 337 * 1024; free = random.randint(150, 160) * 1024
        h.send(200, {"uptime_s": __import__("sys_mock").uptime(), "reset_reason": "SW", "tasks": 27,
                     "chip_temp_c": round(41 + random.random() * 2, 1),
                     "heap": {"free": free, "min_free": 121 * 1024, "largest_block": 96 * 1024, "total": ht,
                              "fragmentation_pct": round(100 * (1 - 96 * 1024 / free), 1)},
                     "psram": {"free": 8_100_000, "total": 8_388_608},
                     "nvs": {"used_entries": 412, "free_entries": 1604, "total_entries": 2016, "namespaces": 11},
                     "storage": {"total": 6_029_312, "used": 155_648, "history_days": 23, "history_bytes": 98_304, "history_dropped": 0},
                     "stacks": [{"task": n, "free": f} for n, f in (
                         ("ipc0", 412), ("httpd", 1208), ("motion", 1636), ("dosing", 2124), ("tiT", 2240), ("sched", 2592),
                         ("history", 2680), ("ws_push", 2716), ("mqtt_ha", 3420), ("wifi", 3784), ("IDLE0", 864))]})
        return True
    if path == "/api/v1/engineering/reset" and method == "POST":
        w = q.get("what")
        if w == "network": h.send(200, {"status": "ok"}); return True
        _err(h, "invalid_param", "what=network"); return True
    if path == "/api/v1/hw/status" and method == "GET": h.send(200, _status()); return True
    if path == "/api/v1/hw/channels" and method == "POST":
        ns = sorted({int(x) for x in q.get("pumps", "").split(",") if x in "12345" and x})
        if not ns: _err(h, msg="pumps: at least one pump"); return True
        fitted(); FIT.update(next=ns, saved=time.time()); h.send(200, {"status": "ok", "restart": True}); return True
    pump = lambda: params.whole(q, "pump", 1, 5, params.REQUIRED) - 1
    if path == "/api/v1/hw/pump/config" and method == "POST":
        i = pump()
        c = dict(CFG[i])
        for k, ck, lo, hi in (("run_ma", "run_ma", 50, 1500), ("hold_ma", "hold_ma", 0, 1500), ("microsteps", "microsteps", 1, 256),
                              ("full_steps", "full_steps", 1, 1000), ("accel", "accel", 0, 10000000), ("vstart", "v_start", 0, 1000000)):
            c[ck] = params.whole(q, k, lo, hi, c[ck])
        c["invert"] = bool(params.whole(q, "invert", 0, 1, c["invert"]))
        if c["microsteps"] not in (1, 2, 4, 8, 16, 32, 64, 128, 256) or c["hold_ma"] > c["run_ma"]:
            raise params.Invalid("Invalid (current 50..1500 mA, hold <= run, microsteps 1..256)")
        spr = c["full_steps"] * c["microsteps"]
        if spr != _spr(i) and E["tier_rpm"][2] > _max_rpm(spr): _too_fast(h, i, spr); return True
        if _raw(i)["running"]: _err(h, "pump_busy", "Pump is running", 409); return True
        CFG[i] = c
        if i == 3: _err(h, "driver_config_failed", "Saved, but driver could not be configured", 502); return True
        h.send(200, {"status": "ok"}); return True
    if path == "/api/v1/hw/pump/run" and method == "POST":
        i = pump()
        steps = params.whole(q, "steps", -300 * _spr(i), 300 * _spr(i), params.REQUIRED)
        sps = params.whole(q, "sps", 1, 2**32 - 1, params.REQUIRED)
        if steps == 0: raise params.Invalid("steps=±1..max_steps required (300 revolutions)")
        if "accel" in q or "vstart" in q: raise params.Invalid("no accel/vstart: the run uses the ramp of the driver configuration")
        force = params.whole(q, "force", 0, 1, 0)
        if sps > min(_spr(i) * 10, 100000): _err(h, "speed_out_of_range", "Speed outside 1..max_sps"); return True
        if i == 3 and not force: _err(h, "driver_unavailable", "Driver not reachable", 409); return True
        if _raw(i)["running"]: _err(h, "pump_busy", "Pump already running", 409); return True
        RAW[i].update(running=True, start=time.time(), steps=steps, sps=sps, pos=0, sg_min=random.randint(150, 200))
        UART[0 if i < 4 else 1]["transfers"] += 40
        h.send(200, {"status": "running"}); return True
    if path == "/api/v1/hw/pump/stop" and method == "POST":
        r = _raw(pump())
        mode = params.word(q, "mode", ("soft", "hard"), "soft")
        if r["running"]: r.update(running=False, steps=r["pos"] if r["steps"] > 0 else -r["pos"])
        h.send(200, {"status": "stopped" if mode == "hard" else "stopping"}); return True
    if path == "/api/v1/hw/rtc/aging" and method == "POST":
        v = params.whole(q, "offset", -128, 127, params.REQUIRED)
        if ntp_on(): _err(h, "ntp_active", "Trimmed automatically from the time server", status=409); return True
        RTC["aging"] = v
        h.send(200, {"status": "ok"}); return True
    if path == "/api/v1/hw/tmc" and method == "GET":
        n = pump() + 1
        names = ["GCONF", "GSTAT", "IFCNT", "IOIN", "TSTEP", "SG_RESULT", "MSCNT", "CHOPCONF", "DRV_STATUS", "PWMCONF", "PWM_SCALE", "PWM_AUTO"]
        vals = [0x1C0, 0, 7, 0x21000040, 0xFFFFF, 0, 8, 0x14000053, 0x80000000, 0xC10D0024, 0x1F, 0x00240000]
        regs = {k: (None if n == 4 else "0x%08x" % v) for k, v in zip(names, vals)}
        h.send(200, {"pump": n, "registers": regs}); return True
    if path == "/api/v1/hw/eeprom/test" and method == "POST":
        h.send(200, {"status": "ok"}); return True
    return False
