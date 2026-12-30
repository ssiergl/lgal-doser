# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# Engineering menu mock: hw status/config, raw test, telemetry and resets (mirrors hwtest_api and
# engineering_api). The engineering parameters are here as well, pump_mock.py changes them: the saved
# plans must fit to them. Every route needs the unlocked engineering area, doser.py checks that.
import random, time

import params, sys_mock
from sys_mock import err

ENG = {"retract_rev": 0.25, "calib_ml": 10.0, "tier_rpm": [100, 200, 300], "prime_max_s": 60, "prime_heartbeat_ms": 4000,
       "min_dose_ml": 0.02, "tube_life_h": 1000, "limit_mode": "calendar_day", "warn_days": 7, "low_days": 4, "nominal_ml_per_rev": 0.27, "max_rpm": 600}
SCH = {"grid_min": 5, "max_delay_min": 30}
CFG = [{"run_ma": 650, "hold_ma": 0, "microsteps": 16, "full_steps": 200, "invert": False, "accel": 64000, "v_start": 1066} for _ in range(5)]
RAW = [{"running": False, "start": 0.0, "steps": 0, "sps": 1, "pos": 0, "sg_min": 0} for _ in range(5)]
RTC = {"aging": 0}
ntp_on = lambda: bool(sys_mock.TIME["ntp_server"])
FIT = {"now": [1, 2, 3, 4, 5], "next": [1, 2, 3, 4, 5], "saved": 0.0}  # channel population (hwconfig)

def fitted():
    """Pumps fitted now: a saved population takes effect with the next restart"""
    if FIT["saved"] and sys_mock.SYS["boot"] > FIT["saved"]: FIT["now"] = list(FIT["next"]); FIT["saved"] = 0.0
    return FIT["now"]

UART = [{"transfers": 18234, "timeouts": 2, "crc_errors": 0, "echo_errors": 0}, {"transfers": 4521, "timeouts": 0, "crc_errors": 0, "echo_errors": 0}]

def steps_per_rev(i): return CFG[i]["full_steps"] * CFG[i]["microsteps"]
def max_rpm(spr): return min(600, 100000 * 60 // spr)  # the step clocks do 100000 steps/s

def too_fast(h, i, spr):
    err(h, 409, "speed_too_high", "The step clocks cannot reach this speed with the microsteps of the pump", pump=i + 1, max_rpm=max_rpm(spr))

def _raw(i):
    r = RAW[i]
    if r["running"]:
        done = int((time.time() - r["start"]) * r["sps"])
        if done >= abs(r["steps"]): r.update(running=False, pos=abs(r["steps"]))
        else: r["pos"] = done
    return r

def running(): return any(_raw(i)["running"] for i in range(5))

def _pump(i):
    c, r = CFG[i], _raw(i)
    spr = steps_per_rev(i)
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
    return {"board": {"id": "d5v1", "rev": sys_mock.DEV.board_rev, "model": "LGAL Doser 5", "pumps": 5},
            "drivers_enabled": any(r["running"] for r in RAW), "locked": False, "fitted": fitted(), "fitted_next": FIT["next"], "fitted_factory": [1, 2, 3, 4, 5], "pumps": [_pump(i) for i in range(5)],
            "rtc": {"present": True, "utc": int(time.time()), "time_lost": False, "temp_c": 24.75, "aging": RTC["aging"],
                    "battery_warning": False, "trim": {"automatic": ntp_on(), "measuring": ntp_on(), **({"since": int(time.time()) - 15 * 3600,
                    "start_offset_ms": 4, "offset_ms": 9, "measured_at": int(time.time()) - 600} if ntp_on() else {}),
                    "last": {"at": int(time.time()) - 39 * 3600, "ppm": 1.84, "from": 0, "to": 18}}},
            "eeprom": {"present": True}, "time": {"valid": True, "utc": int(time.time()), "source": "ntp", "timezone": sys_mock.TIME["timezone"]},
            "uart": [{"bus": "A (TX GPIO38, RX GPIO4, pumps 1-4)" if b == 0 else "B (TX GPIO39, RX GPIO5, pump 5)", **u} for b, u in enumerate(UART)]}

def route(h, method, path, q):
    if path == "/api/v1/engineering/telemetry" and method == "GET":
        ht = 337 * 1024; free = random.randint(150, 160) * 1024
        h.send(200, {"uptime_s": sys_mock.uptime(), "reset_reason": "SW", "tasks": 27,
                     "chip_temp_c": round(41 + random.random() * 2, 1),
                     "heap": {"free": free, "min_free": 121 * 1024, "largest_block": 96 * 1024, "total": ht,
                              "fragmentation_pct": round(100 * (1 - 96 * 1024 / free), 1)},
                     "psram": {"free": 8_100_000, "total": 8_388_608},
                     "nvs": {"used_entries": 412, "free_entries": 1604, "total_entries": 2016, "namespaces": 11},
                     "storage": {"total": 6_029_312, "used": 155_648, "history_days": 23, "history_bytes": 98_304, "history_dropped": 0},
                     "stacks": [{"task": n, "free": f} for n, f in (
                         ("ipc0", 412), ("httpd", 1208), ("motion", 1636), ("dosing", 2124), ("tiT", 2240), ("sched", 2592),
                         ("history", 2680), ("ws_push", 2716), ("ha", 3420), ("wifi", 3784), ("IDLE0", 864))]})
        return True
    if path == "/api/v1/engineering/reset" and method == "POST":
        w = q.get("what")
        if w == "network": h.send(200, {"status": "ok"}); return True
        err(h, 400, "invalid_param", "what=network"); return True
    if path == "/api/v1/hw/status" and method == "GET": h.send(200, _status()); return True
    if path == "/api/v1/hw/channels" and method == "POST":
        ns = sorted({int(x) for x in q.get("pumps", "").split(",") if x in "12345" and x})
        if not ns: raise params.Invalid("pumps: at least one pump")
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
        if spr != steps_per_rev(i) and ENG["tier_rpm"][2] > max_rpm(spr): too_fast(h, i, spr); return True
        if _raw(i)["running"]: err(h, 409, "pump_busy", "Pump is running"); return True
        CFG[i] = c
        if i == 3: err(h, 502, "driver_config_failed", "Saved, but driver could not be configured"); return True
        h.send(200, {"status": "ok"}); return True
    if path == "/api/v1/hw/pump/run" and method == "POST":
        i = pump()
        steps = params.whole(q, "steps", -300 * steps_per_rev(i), 300 * steps_per_rev(i), params.REQUIRED)
        sps = params.whole(q, "sps", 1, 2**32 - 1, params.REQUIRED)
        if steps == 0: raise params.Invalid("steps=±1..max_steps required (300 revolutions)")
        if "accel" in q or "vstart" in q: raise params.Invalid("no accel/vstart: the run uses the ramp of the driver configuration")
        force = params.whole(q, "force", 0, 1, 0)
        if sps > min(steps_per_rev(i) * 10, 100000): err(h, 400, "speed_out_of_range", "Speed outside 1..max_sps"); return True
        if i == 3 and not force: err(h, 409, "driver_unavailable", "Driver not reachable"); return True
        if _raw(i)["running"]: err(h, 409, "pump_busy", "Pump already running"); return True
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
        if ntp_on(): err(h, 409, "ntp_active", "Trimmed automatically from the time server"); return True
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
