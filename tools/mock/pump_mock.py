# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# Mock of the pumps: dosing, filling and emptying (dead man), calibration, schedules, boosts, lock times
# and the engineering parameters that belong to them (mirrors dosing_api and schedule_api). doser.py
# calls all of it with the lock of the server held.
import datetime, time

import eng_mock, hist_mock, params, sys_mock
from eng_mock import ENG, SCH
from sys_mock import err, field

NAMES = ["KH", "Calcium", "Magnesium", "", "Spurenelemente"]
CAP = [2000.0, 2000.0, 1000.0, 0.0, 500.0]
REM = [1312.4, 186.0, 655.0, 0.0, 41.5]
USED = [42.0, 18.5, 6.0, 0.0, 1.2]
P = [{"activity": "idle", "start": 0, "beat": 0, "done": 0.0, "last": {}, "remaining": REM[i], "owner": None} for i in range(5)]
P[1]["last"] = {"result": "fault", "activity": "dosing", "target_ml": 2.5, "done_ml": 0.8, "at": int(time.time()) - 3600}  # driver fault test
DOSE_ALARM = {2: "fault"}  # pump -> why its last dose failed, until one succeeds
P[2]["last"] = {"result": "success", "activity": "dosing", "target_ml": 2.0, "done_ml": 2.0, "at": int(time.time()) - 1800}
for i, p in enumerate(P):
    p.update(mode="auto" if i != 3 else "disabled", tier=1, rset="global" if i == 0 else "off", rrev=0.25, limit=[80.0, 0, 20.0, 0, 5.0][i],
             warn=0, low=0, mlrev=0.37 if i != 3 else 0.0, calat=int(time.time()) - 86400 * (100 if i == 2 else 20) if i != 3 else 0, recal=3,
             pending=False, ptarget=0.0, target=0.0, tube=12.4, newtube=False, total=345.678, kind="",
             onempty="continue", empty_doses=0)
WDN = ["mon", "tue", "wed", "thu", "fri", "sat", "sun"]
D = {"mode": "daily"}
SCHED = [
    {"kind": "spread", "start": "08:00", "end": "20:00", "count": 12, "ml": 60.0, "days": D, "power_loss": "skip_missed", "catch_up_min": 60},
    {"kind": "spread", "start": "09:00", "end": "21:00", "count": 6, "ml": 30.0, "days": D, "power_loss": "skip_missed", "catch_up_min": 60},
    {"kind": "times", "times": [{"time": "10:00", "ml": 5.0}, {"time": "22:00", "ml": 2.5}],
     "days": {"mode": "weekdays", "weekdays": ["mon", "wed", "fri", "sat"]}, "power_loss": "catch_up_window", "catch_up_min": 90},
    {"kind": "none", "days": D, "power_loss": "skip_missed", "catch_up_min": 60},
    {"kind": "times", "times": [{"time": "12:00", "ml": 2.0}], "days": D, "power_loss": "skip_missed", "catch_up_min": 60},
]
# MOCK_DEMO=1: a clean device for the screenshots of the docs (tests/e2e/screenshots.config.js):
# all five pumps set up and calibrated, no fault; only calcium warns that its container runs low
# The pump names follow the device language, as a reef keeper would choose them.
if sys_mock.DEMO:
    NAMES = {"de": ["KH", "Calcium", "Magnesium", "Kalium", "Spurenelemente"]}.get(
        sys_mock.LANG["code"], ["Alkalinity", "Calcium", "Magnesium", "Potassium", "Trace elements"])
    CAP[3] = 1000.0; USED[3] = 3.0
    REM[:] = [1312.4, 186.0, 655.0, 820.0, 412.0]  # calcium: container warning (6 days)
    SCHED[3] = {"kind": "times", "times": [{"time": "11:00", "ml": 3.0}], "days": D, "power_loss": "skip_missed", "catch_up_min": 60}
    for i, p in enumerate(P):
        p.update(remaining=REM[i], last={"result": "success", "activity": "dosing", "target_ml": 2.0, "done_ml": 2.0, "at": int(time.time()) - 1800},
                 calat=int(time.time()) - 86400 * 20, mlrev=0.37, mode="auto")
    P[3]["limit"] = 10.0
    DOSE_ALARM.clear()
BOOST = [None] * 5  # {"total_ml", "remaining_ml", "days", "doses", "start_utc"}
LOCKS = {"manual": "reject", "rules": [{"pumps": [1, 2], "gap_min": 5}]}
if sys_mock.DEMO: LOCKS["rules"][0]["gap_min"] = 30  # alkalinity and calcium half an hour apart
# lock times at run time, as on the device: end of the last dose per pump, and the manual dose
# waiting for the end of a lock time (one per pump: {"ml", "tier", "since"})
LAST_END = [0.0] * 5
QUEUED = [None] * 5
# pumps without a motor (POST /mock/motor?open=3): a dose ends after a second with nothing pumped, as
# on the device, whose driver notices it after some revolutions
NO_MOTOR = set()

def queued_json(i):
    qd = QUEUED[i]
    return {"ml": qd["ml"], "since": qd["since"], "since_local": time.strftime("%Y-%m-%d %H:%M", time.localtime(qd["since"]))} if qd else None

def lock_until(i, now):
    """(end of the lock time for pump index i, index of the pump holding it): None if free,
    inf while the other pump still runs; counted from the full minute in which its dose ended"""
    until, by = None, None
    for r in LOCKS["rules"]:
        if i + 1 not in r["pumps"]: continue
        q = next(x for x in r["pumps"] if x != i + 1) - 1
        if P[q]["activity"] == "dosing": return float("inf"), q
        t = LAST_END[q] - LAST_END[q] % 60 + r["gap_min"] * 60 if LAST_END[q] else 0
        if t > now and (until is None or t > until): until, by = t, q
    return until, by

def start_dose(i, ml, now, tier=None, **note_extra):
    p = P[i]
    if tier is not None: p["tier_dose"] = tier
    p.update(activity="dosing", start=now, done=0.0, target=ml)
    if CAP[i] and p["remaining"] - ml < 0: note_extra["from_empty"] = True  # as the firmware: below 0 ml
    # the mock books it at once
    if i + 1 in NO_MOTOR: return note("dose", i + 1, "fault", target_ml=ml, done_ml=0.0, fault="motor_open", **note_extra)
    note("dose", i + 1, "success", target_ml=ml, done_ml=ml, **note_extra)

def hm(x):
    h, m = x.split(":"); return int(h) * 60 + int(m)

def dnum(d): return (datetime.date.fromisoformat(d) - datetime.date(1970, 1, 1)).days

def active(days, day):
    if days["mode"] == "weekdays": return WDN[(day % 7 + 3) % 7] in days["weekdays"]
    if days["mode"] == "interval": return (day - dnum(days["anchor"])) % days["every"] == 0
    return True

def expand(p, grid=None, least=None):
    """-> (error, entry 1-based or None, [(minute, ul)]); grid, least (minimum dose in ml): others than the current"""
    grid = grid or SCH["grid_min"]
    least = round((least or ENG["min_dose_ml"]) * 1000)
    if p["kind"] == "none": return None, None, []
    if p["power_loss"] == "catch_up_window" and not 1 <= p["catch_up_min"] <= 1440: return "invalid_catch_up", None, []
    if p["days"]["mode"] == "weekdays" and not p["days"].get("weekdays"): return "invalid_days", None, []
    if p["kind"] == "times":
        out = []
        for k, t in enumerate(p["times"]):
            m, u = hm(t["time"]), round(t["ml"] * 1000)
            if m % grid: return "off_grid", k + 1, []
            if out and m == out[-1][0]: return "duplicate_time", k + 1, []
            if u < least: return "dose_too_small", k + 1, []
            out.append((m, u))
        return None, None, out
    ul = round(p["ml"] * 1000)
    st = hm(p["start"])
    if st % grid: return "off_grid", None, []
    n = p["count"]
    if not 1 <= n <= 96: return "invalid_count", None, []
    en = hm(p["end"]) if n > 1 else st
    if n > 1 and en % grid: return "off_grid", None, []
    if n > 1 and en <= st: return "invalid_range", None, []
    base, rest = divmod(ul, n)
    if base < least: return "dose_too_small", None, []
    out = []
    for i in range(n):
        m = st + (2 * i * (en - st) + (n - 1) * grid) // (2 * (n - 1) * grid) * grid if n > 1 else st
        if out and m <= out[-1][0]: return "slots_too_dense", None, []
        out.append((m, base + (1 if i < rest else 0)))
    return None, None, out

def slots_on(i, day, plans=None, grid=None):
    p = (plans or SCHED)[i]
    return sorted(expand(p, grid)[2]) if p["kind"] != "none" and active(p["days"], day) else []

def today_slots(i, plans=None, grid=None): return slots_on(i, dnum(time.strftime("%Y-%m-%d")), plans, grid)

def next_slot(i, now):
    """First slot after now -> (utc, ul) or None; DST ignored. Like the firmware, which looks 31 days
    ahead: every plan has its next slot today or within the next 30 days ("every 30 days")"""
    lt = time.localtime(now); midnight = now - (lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec)
    day0 = dnum(time.strftime("%Y-%m-%d", lt))
    for k in range(31):
        for m, u in slots_on(i, day0 + k):
            if midnight + k * 86400 + m * 60 > now: return midnight + k * 86400 + m * 60, u
    return None

def slots_between(i, a, b):
    """Slot times (utc) of the plan in (a, b]; DST ignored"""
    lt = time.localtime(a); midnight = a - (lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec)
    day0 = dnum(time.strftime("%Y-%m-%d", lt)); out = []
    for k in range(int((b - midnight) // 86400) + 1):
        out += [midnight + k * 86400 + m * 60 for m, _ in slots_on(i, day0 + k) if a < midnight + k * 86400 + m * 60 <= b]
    return out

def next_slots(i, a, count):
    """Times (utc) of the next `count` slots after a; like the firmware it gives up when no slot follows within 31 days"""
    out = []
    while len(out) < count:
        nx = next_slot(i, out[-1] if out else a)
        if not nx: break
        out.append(nx[0])
    return out

def boost_end(b):
    """Days: start + days x 24 h; doses: time of the last of the next `doses` slots (like scheduler boost_until)"""
    if b["days"]: return b["start_utc"] + b["days"] * 86400
    sl = next_slots(BOOST.index(b), b["start_utc"], b["doses"])
    return sl[-1] if sl else b["start_utc"]

def window(q):
    """(days, doses) of a boost, one of them 0 (like window_arg in schedule_api.cpp)"""
    days, doses = params.whole(q, "days", 1, 30, 0), params.whole(q, "doses", 1, 100, 0)
    if bool(days) == bool(doses): raise params.Invalid("days= or doses= required")
    return days, doses

def boost_preview(h, q):
    """GET /api/v1/pumps/boost: the doses a boost started now would get and its end (like scheduler::boost_preview)"""
    n = params.whole(q, "pump", 1, 5, params.REQUIRED)
    days, doses = window(q)
    i, now = n - 1, int(time.time())
    sl = [] if P[i]["mode"] != "auto" else slots_between(i, now, now + days * 86400) if days else next_slots(i, now, doses)
    end = (now + days * 86400 if days else sl[-1]) if sl else None
    loc = time.strftime("%Y-%m-%d %H:%M", time.localtime(end)) if end else None
    return h.send(200, {"pump": n, "doses": len(sl), "end_utc": end, "end_local": loc})

def plan_json(i):
    """The plan in the schedule status: does it run every day, amount and doses of a day it runs"""
    p = SCHED[i]
    if p["kind"] == "none": return None
    sl, d = expand(p)[2], p["days"]
    every = (d["mode"] == "daily" or d["mode"] == "weekdays" and len(set(d.get("weekdays", []))) == 7
             or d["mode"] == "interval" and d.get("every") == 1)
    return {"every_day": every, "day_ml": round(sum(u for _, u in sl) / 1000, 3), "day_doses": len(sl)}

def dose_alarm_json(i):
    """Like scheduler::Status::dose_alarm: only a plan that runs keeps it"""
    if P[i]["mode"] != "auto" or SCHED[i]["kind"] == "none": DOSE_ALARM.pop(i + 1, None)
    return {"level": "critical", "reason": DOSE_ALARM[i + 1]} if i + 1 in DOSE_ALARM else None

def boost_share(i, at=None):
    """Like sched::boost_share: remaining / doses left in the window (the same for every dose)"""
    b = BOOST[i]; now = int(time.time())
    if not b or (at and at > boost_end(b)): return 0
    left = len(slots_between(i, now, boost_end(b)))
    return int(b["remaining_ml"] * 1000 / left) if left else 0

def boost_json(i):
    b = BOOST[i]
    if not b: return None
    now = int(time.time()); end = boost_end(b); share = boost_share(i)
    lt = time.localtime(now); midnight = now - (lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec)
    today = [x for x in slots_between(i, midnight - 1, midnight + 86399) if b["start_utc"] < x <= end]
    loc = lambda u: time.strftime("%Y-%m-%d %H:%M", time.localtime(u))
    return {"active": now <= end and share > 0, "total_ml": b["total_ml"], "remaining_ml": b["remaining_ml"], "days": b["days"], "doses": b["doses"],
            "start": time.strftime("%Y-%m-%d", time.localtime(b["start_utc"])), "doses_left": len(slots_between(i, now, end)),
            "per_dose_ml": round(share / 1000, 3), "today_ml": round(share * len(today) / 1000, 3), "limited": False,
            "start_utc": b["start_utc"], "start_local": loc(b["start_utc"]), "end_utc": end, "end_local": loc(end)}

def remaining_days(i):
    """Like sched::remaining_days: container / average per day over one period of the day rule (7 days, or N
    for "every N days": the same from every day); the rest of a running boost comes off the container first,
    a container that runs dry before the boost ends lasts at both rates together"""
    day0 = dnum(time.strftime("%Y-%m-%d")); days = SCHED[i]["days"]
    period = days["every"] if days["mode"] == "interval" else 7
    per_day = sum(u for k in range(period) for _, u in slots_on(i, day0 + k)) / 1000 / period
    if per_day <= 0: return None
    rest, b, now = P[i]["remaining"], BOOST[i], time.time()
    if rest <= 0: return 0.0
    if b and now <= boost_end(b) and boost_share(i) > 0:  # running, as "active" in boost_json
        boost, window = b["remaining_ml"], max(boost_end(b) - now, 0) / 86400
        if rest < boost + per_day * window: return round(rest / (per_day + boost / window), 1) if window > 0 else 0.0
        rest -= boost
    return round(rest / per_day, 1)

def sched_json(i):
    sl = today_slots(i)
    return {"pump": i + 1, "grid_min": SCH["grid_min"], **SCHED[i], "today": {"date": time.strftime("%Y-%m-%d"), "ml": sum(u for _, u in sl) / 1000,
            "slots": [{"time": "%02d:%02d" % divmod(m, 60), "ml": u / 1000} for m, u in sl]}}

def lock_conflicts(locks, plans, grid):
    """Simplified: today's slots only, start times closer than the gap"""
    out = []
    for r in locks["rules"]:
        a, b = r["pumps"][0] - 1, r["pumps"][1] - 1
        for ma, _ in today_slots(a, plans, grid):
            for mb, _ in today_slots(b, plans, grid):
                if abs(ma - mb) < r["gap_min"]:
                    f, s = ((a, ma), (b, mb)) if ma <= mb else ((b, mb), (a, ma))
                    out.append({"code": "collision_lock", "first": {"pump": f[0] + 1, "time": "%02d:%02d" % divmod(f[1], 60)},
                                "second": {"pump": s[0] + 1, "time": "%02d:%02d" % divmod(s[1], 60)}, "next_day": False, "gap_min": r["gap_min"]})
    return out[:8]

def misfit(plans, locks, grid, least=None):
    """Members of the error answer when plans and lock times do not fit together (like sched::validate), else None"""
    for i, p in enumerate(plans):
        e, k, _ = expand(p, grid, least)
        if e: return {"code": e, "pump": i + 1, **({"entry": k} if k else {}), "grid_min": grid}
    for i, p in enumerate(P):
        if p["limit"] and sum(u for _, u in today_slots(i, plans, grid)) / 1000 > p["limit"]:
            return {"code": "exceeds_daily_limit", "pump": i + 1, "grid_min": grid}
    cf = lock_conflicts(locks, plans, grid)
    return {"code": "conflict", "conflicts": cf, "grid_min": grid} if cf else None

def refuse(h, m, status=None, message=None):
    code = m.pop("code")
    err(h, status or (409 if code in ("conflict", "exceeds_daily_limit") else 400), code, message, **m)

def note(kind, pump, code, **extra):
    """Live history entry (source "manual": the web interface)"""
    hist_mock.add_now(kind, pump, "manual", code, **extra)

def put_sched(h, i, body):
    kind = body.get("kind", "none")
    if kind not in ("none", "spread", "times"): return field(h, "kind")
    new = {"kind": kind, "days": body.get("days") or D,
           "power_loss": body.get("power_loss", "skip_missed"), "catch_up_min": body.get("catch_up_min", 60)}
    if type(new["catch_up_min"]) is not int or not 0 <= new["catch_up_min"] <= 65535:
        return field(h, "catch_up_min")
    if kind == "spread":
        new.update(start=body["start"], count=body["count"], end=body.get("end", body["start"]) if body["count"] > 1 else body["start"], ml=body["ml"])
    if kind == "times":
        if not 1 <= len(body.get("times", [])) <= 24: return field(h, "times")
        new["times"] = sorted(body["times"], key=lambda t: hm(t["time"]))
    m = misfit([*SCHED[:i], new, *SCHED[i + 1:]], LOCKS, SCH["grid_min"])  # all plans together, as on the device
    if m: return refuse(h, m)
    old = SCHED[i]; SCHED[i] = new
    if new == old or kind == old["kind"] == "none": pass   # unchanged: like the device, no entry
    elif kind == "none": note("schedule", i + 1, "cleared")
    else:
        _, _, sl = expand(new)
        note("schedule", i + 1, "set", daily_ml=round(sum(u for _, u in sl) / 1000, 3), doses=len(sl))
    return h.send(200, sched_json(i))

def put_locks(h, body):
    global LOCKS
    if body.get("manual", "reject") not in ("reject", "queue", "ask"):
        return field(h, "manual")
    rules = body.get("rules", [])
    if len(rules) > 10: return field(h, "rules")
    for k, r in enumerate(rules):
        p = r.get("pumps", [])
        if len(p) != 2 or not all(isinstance(x, int) and 1 <= x <= 5 for x in p):
            return err(h, 400, "invalid_param", "pumps", field="pumps", rule=k + 1)
        if p[0] == p[1] or not 1 <= r.get("gap_min", 0) <= 1440:
            return err(h, 400, "invalid_lock", "Invalid lock rule", rule=k + 1)
    new = {"manual": body.get("manual", "reject"), "rules": [{"pumps": r["pumps"], "gap_min": r["gap_min"]} for r in rules]}
    m = misfit(SCHED, new, SCH["grid_min"])
    if m: return refuse(h, m)
    LOCKS = new
    note("locks", 0, "set", rules=len(new["rules"]))
    return h.send(200, LOCKS)

def tick():
    """Moves on what runs, four times a second"""
    now = time.time()
    for i, p in enumerate(P):
        if p["activity"] in ("dosing", "calibrating"):
            if i + 1 in NO_MOTOR:
                if now - p["start"] > 1:
                    if p["activity"] == "dosing": DOSE_ALARM[i + 1] = "fault"
                    p["last"] = {"result": "fault", "fault": "motor_open", "activity": p["activity"], "target_ml": p["target"], "done_ml": 0.0, "at": int(now)}
                    p["activity"] = "idle"
                continue
            rate = [37.0, 74.0, 111.0][p["tier"]] / 60 / 4
            p["done"] = min(p["target"], (now - p["start"]) * rate)
            if p["done"] >= p["target"]:
                act = p["activity"]; p["activity"] = "idle"
                if act == "dosing": LAST_END[i] = now; DOSE_ALARM.pop(i + 1, None)
                if act == "dosing":
                    USED[i] += p["target"]; p["total"] += p["target"]
                    if CAP[i]: take_dose(p, p["target"])
                else:
                    p["pending"] = True; p["ptarget"] = p["target"]
                p["last"] = {"result": "success", "activity": act, "target_ml": p["target"], "done_ml": p["target"], "at": int(now)}
            continue
        if p["activity"] not in HELD:
            if QUEUED[i] and p["activity"] == "idle" and lock_until(i, now)[0] is None:
                qd = QUEUED[i]; QUEUED[i] = None
                start_dose(i, qd["ml"], now, qd["tier"])
            continue
        p["done"] = (now - p["start"]) * 74.0 / 60
        if now - p["beat"] > ENG["prime_heartbeat_ms"] / 1000: end(i, "heartbeat_lost")

def take_dose(p, ml):
    """Like dose::take_dose: below 0 ml the container counts the amount since empty (negative)"""
    r = p["remaining"] - ml
    if r < 0: p["empty_doses"] = min(255, p["empty_doses"] + 1)
    p["remaining"] = round(max(-100000.0, r), 3)

def container_json(i):
    """The content (never below 0) and the amount since the container was empty"""
    p = P[i]; rem = max(0.0, p["remaining"])
    return {"remaining_ml": rem, **({"percent": round(100 * rem / CAP[i], 1)} if CAP[i] else {}),
            "since_empty_ml": round(max(0.0, -p["remaining"]), 2), "since_empty_doses": p["empty_doses"]}

HELD = ("priming", "draining")  # hold to run (dead man)

def end(i, reason):
    p = P[i]; act = p["activity"]; p["activity"] = "idle"; p["owner"] = None
    p["done"] = max(p["done"], (time.time() - p["start"]) * 74.0 / 60)  # up to now, not only up to the last tick
    p["last"] = {"result": reason, "activity": act, "target_ml": 0, "done_ml": round(p["done"], 3), "at": int(time.time())}
    note("drain" if act == "draining" else "prime", i + 1, reason, target_ml=0.0, done_ml=round(p["done"], 3))

def live():
    """The pumps in the status message"""
    out = []
    for i, p in enumerate(P):
        l = {"pump": i + 1, "activity": p["activity"], "phase": "main" if p["activity"] != "idle" else "none"}
        if p["activity"] in HELD:
            l.update(trigger="api", target_ml=0, done_ml=round(p["done"], 3), rpm=200.0, prime_s=round(time.time() - p["start"], 1))
        elif p["activity"] != "idle":
            l.update(trigger="api", target_ml=p["target"], done_ml=round(p["done"], 3), rpm=[100, 200, 300][p["tier"]])
        l.update(container_json(i), used_today_ml=USED[i])
        if p["last"]: l["last"] = {k: v for k, v in p["last"].items() if k != "target_ml"}
        out.append(l)
    return {"pumps": out}

def pump_json(i):
    """A pump in the answer of /api/v1/pumps"""
    p = P[i]; n = i + 1
    d = {"pump": n, "fitted": n in eng_mock.fitted(), "name": NAMES[i], "mode": p["mode"], "direction": "ccw" if eng_mock.CFG[i]["invert"] else "cw", "activity": p["activity"],
         "phase": "main" if p["activity"] != "idle" else "none", "last": dict(p["last"]),
         "calibration": {"calibrated": p["mlrev"] > 0, "ml_per_rev": p["mlrev"] or 0.37, "steps_per_ml": 3200 / (p["mlrev"] or 0.37),
                         "calibrated_at": p["calat"], "remind_months": p["recal"], "tube_changed": p["newtube"],
                         "due": bool(p["mlrev"] and p["recal"] and p["calat"] and time.time() - p["calat"] >= p["recal"] * 2629746),
                         "target_ml": ENG["calib_ml"], "pending": p["pending"],
                         **({"pending_steps": int(p["ptarget"] / 0.37 * 3200), "pending_target_ml": p["ptarget"]} if p["pending"] else {})},
         "speed": {"tier": p["tier"], "tiers": [{"rpm": 100, "ml_min": 37.0}, {"rpm": 200, "ml_min": 74.0}, {"rpm": 300, "ml_min": 111.0}]},
         "retract": (lambda r: {"setting": p["rset"], "global_rev": 0.25, "rev": r, "ml": round(r * 0.37, 3), "steps": int(r * 3200), "pending_rev": r})(0.0 if p["rset"] == "off" else 0.25 if p["rset"] == "global" else p["rrev"]),
         "daily": {"limit_ml": p["limit"], "used_ml": USED[i], "mode": "calendar_day", "time_valid": True},
         "container": {"tracked": CAP[i] > 0, "capacity_ml": CAP[i], "percent": 0, **container_json(i), "on_empty": p["onempty"],
                       "warn_days": p["warn"] or ENG["warn_days"], "low_days": p["low"] or ENG["low_days"],
                       "own_warn_days": p["warn"], "own_low_days": p["low"]},
         "tube": {"hours": p["tube"], "limit_h": ENG["tube_life_h"], "percent": round(100 * p["tube"] / ENG["tube_life_h"], 1)},
         "total_ml": p["total"]}
    if p["activity"] in HELD:
        d.update(trigger="api", target_ml=0, done_ml=p["done"], rpm=200.0, prime_s=time.time() - p["start"])
    elif p["activity"] != "idle":
        d.update(trigger="api", target_ml=p["target"], done_ml=p["done"], rpm=[100, 200, 300][p["tier"]])
    return d

def clear_today():
    """The amounts of today go with the history (dosing::clear_today)"""
    USED[:] = [0.0] * len(USED)
hist_mock.ON_CLEAR.append(clear_today)

def running(): return any(p["activity"] != "idle" for p in P)

def stop_pump(i):
    """Stops what pump i (0-based) does and drops a dose that waits"""
    p = P[i]
    QUEUED[i] = None
    if p["activity"] == "idle": return
    p["last"] = {"result": "aborted", "activity": p["activity"], "target_ml": p["target"], "done_ml": round(p["done"], 3), "at": int(time.time())}
    if p["activity"] == "dosing": LAST_END[i] = time.time()
    p["activity"] = "idle"; p["owner"] = None

def release(client):
    """The connection of this client ended: what it held stops (dead man)"""
    for i, p in enumerate(P):
        if p["owner"] == client and p["activity"] in HELD: end(i, "success")

def connect_motors(but):
    """All pumps have their motor, except this one (1..5); 0: all of them, and their faults are forgotten"""
    NO_MOTOR.clear(); NO_MOTOR.update({but} - {0})
    for i, p in enumerate(P):
        if not but and p["last"].get("fault") == "motor_open": p["last"] = {}; DOSE_ALARM.pop(i + 1, None)

def supply_error():
    """Why no pump starts: the 24 V are missing or too low (dosing::set_start_guard); None: it may"""
    state = sys_mock.supply_state()
    return f"supply_{state}" if state in ("missing", "low") else None

def hold(act, client, m, reply):
    """Filling ("priming") or emptying ("draining") the tube while a button is held, as dosing_api.cpp
    ws_hold: the reply names pump and action once the pump is valid; beat and stop act on their own activity
    only; no "tier", it runs at the pump's speed. Returns an error code or None."""
    pump, action = m.get("pump"), m.get("action")
    if type(pump) is not int or not 1 <= pump <= 5 or "tier" in m: return "invalid_param"
    reply.update(pump=pump, action=action if isinstance(action, str) else "")
    i = pump - 1; p = P[i]; now = time.time()
    if action == "start":
        if p["activity"] == act: p.update(beat=now, owner=client); return None
        if e := supply_error(): return e
        if p["activity"] != "idle": return "pump_busy"
        p.update(activity=act, start=now, beat=now, done=0.0, owner=client)
        return None
    if action not in ("beat", "stop"): return "invalid_param"
    if p["activity"] != act: return "not_" + act
    if action == "beat": p["beat"] = now
    else: end(i, "success")
    return None

def action_of(q, *actions):
    if q.get("action") not in actions: raise params.Invalid("action=" + "|".join(actions))
    return q["action"]

def refuse_tier(q):
    """Filling, emptying and calibrating run at the pump's speed"""
    if "tier" in q: raise params.Invalid("no tier: runs at the pump's speed")

def post_hold(h, n, q, act):
    """hold() over REST, for a page whose WebSocket is down"""
    refuse_tier(q)
    action = action_of(q, "start", "beat", "stop")
    e = hold(act, None, {"pump": n, "action": action}, {})
    if e and action != "stop": return err(h, 409, e)  # nothing to stop: answers ok, as the device
    return h.send(200, {"status": "ok"})

def post_dose(h, n, q):
    # its parameters come first, as on the device
    ml = params.decimal(q, "ml", 0.001, 1000, params.REQUIRED)
    tier = params.whole(q, "tier", 0, 2)
    # lock=queue|override: the choice of the policy "ask", refused with any other policy
    choice = params.word(q, "lock", ("queue", "override"))
    if choice and LOCKS["manual"] != "ask": raise params.Invalid("lock= only with the lock-time policy ask")
    i = n - 1; p = P[i]
    if e := supply_error(): return err(h, 409, e)
    if p["mode"] == "disabled": return err(h, 409, "pump_disabled")
    if CAP[i] and p["onempty"] == "pause" and p["remaining"] <= 0: return err(h, 409, "container_empty")
    if p["activity"] != "idle": return err(h, 409, "pump_busy")
    # lock time to another pump: reject, queue or ask, as on the device
    now = time.time()
    until, by = lock_until(i, now)
    if until is None or choice == "override":
        start_dose(i, ml, now, tier, **({"lock_overridden": by + 1} if until is not None else {}))
        return h.send(200, {"status": "dosing"})
    if choice == "queue" or (choice is None and LOCKS["manual"] == "queue"):
        if QUEUED[i]: return err(h, 409, "queue_full", "A dose is already waiting for the lock time to end")
        QUEUED[i] = {"ml": ml, "tier": tier, "since": int(now)}
        return h.send(202, {"status": "queued"})
    still = until == float("inf")  # the other pump runs
    return err(h, 409, "collision_lock", "Lock time to another pump is running",
               retry_at=None if still else int(until),
               retry_local=None if still else time.strftime("%Y-%m-%d %H:%M", time.localtime(until)),
               ask=LOCKS["manual"] == "ask", pump=by + 1)

def post_calibrate(h, n, q):
    refuse_tier(q)
    i = n - 1; p = P[i]
    action = action_of(q, "start", "apply", "cancel")
    if action == "start":
        target = params.decimal(q, "ml", 1, 200, ENG["calib_ml"])
        if e := supply_error(): return err(h, 409, e)
        if p["activity"] != "idle": return err(h, 409, "pump_busy")
        p.update(activity="calibrating", start=time.time(), done=0.0, target=target)
    if action == "apply":
        m = params.decimal(q, "measured_ml", 0.001, 1000, params.REQUIRED)
        if not p["pending"]: return err(h, 409, "no_calibration_run")
        if p["activity"] != "idle": return err(h, 409, "pump_busy")
        # as the firmware (dosing_core.cpp calibrate): the run turned target / old ml per rev
        # revolutions; the result must lie within a quarter to four times the nominal value
        upr = (p["mlrev"] or ENG["nominal_ml_per_rev"]) * m / p["ptarget"]
        if not (ENG["nominal_ml_per_rev"] / 4 <= upr <= ENG["nominal_ml_per_rev"] * 4): return err(h, 400, "measured_out_of_range")
        p.update(mlrev=round(upr, 4), calat=int(time.time()), newtube=False)
    p["pending"] = False
    return h.send(200, {"status": "ok"})

def post_settings(h, n, q):
    # every parameter is checked before anything changes, as on the device
    i = n - 1; p = P[i]
    name = q.get("name", NAMES[i])
    if len(name.encode()) > 23: raise params.Invalid("name: max. 23 bytes")
    new = {"mode": params.word(q, "mode", ("auto", "manual_only", "disabled"), p["mode"]),
           "tier": params.whole(q, "tier", 0, 2, p["tier"]),
           "limit": params.decimal(q, "daily_limit_ml", 0, 10000, p["limit"]),
           "warn": params.whole(q, "warn_days", 0, 60, p["warn"]), "low": params.whole(q, "low_days", 0, 60, p["low"]),
           "recal": params.whole(q, "remind_months", 0, 24, p["recal"]),
           "onempty": params.word(q, "on_empty", ("continue", "pause"), p["onempty"])}
    if q.get("retract_rev") in ("global", "off"): new["rset"] = q["retract_rev"]
    elif "retract_rev" in q:
        rev = params.decimal(q, "retract_rev", 0, 2)
        new.update({"rset": "own", "rrev": rev} if rev else {"rset": "off"})
    turn = params.word(q, "direction", ("cw", "ccw"))
    # as dose::thresholds_ok: only when one of them changes
    if (new["warn"], new["low"]) != (p["warn"], p["low"]) and (new["low"] or ENG["low_days"]) > (new["warn"] or ENG["warn_days"]):
        raise params.Invalid("low_days")
    if new["mode"] != p["mode"]:
        note("mode", n, "set", mode=new["mode"])
        if new["mode"] == "disabled": stop_pump(i)  # as on the device
    snap = lambda: {"name": NAMES[i], "speed": p["tier"], "retract": (p["rset"], p.get("rrev")),
                    "daily_limit": p["limit"], "thresholds": (p["warn"], p["low"]), "reminder": p["recal"],
                    "direction": eng_mock.CFG[i]["invert"], "on_empty": p["onempty"]}
    before = snap()
    NAMES[i] = name; p.update(new)
    if turn: eng_mock.CFG[i]["invert"] = turn == "ccw"
    after = snap()  # like the firmware: only the groups that really changed, in its order
    changed = [g for g in ("name", "speed", "retract", "daily_limit", "thresholds", "reminder", "direction", "on_empty")
               if before[g] != after[g]]
    if changed: note("settings", n, "set", changed=changed)
    return h.send(200, {"status": "ok"})

def post_container(h, n, q):
    i = n - 1; p = P[i]
    rem, cap = params.decimal(q, "remaining_ml", 0, 100000), params.decimal(q, "capacity_ml", 0, 100000)
    if rem is None and cap is None: raise params.Invalid("remaining_ml or capacity_ml required")
    size = CAP[i] if cap is None else cap
    # at most the container, or 100 l while it is not tracked (like dosing::set_container)
    if rem is not None and rem > (size or 100000): raise params.Invalid("remaining_ml")
    empty = round(max(0.0, -p["remaining"]), 3)
    CAP[i] = size; p.update(remaining=size if rem is None else rem, empty_doses=0)  # a new amount starts the count again
    hist_mock.add_now("container", n, None, "refilled" if rem is None else "set", remaining_ml=p["remaining"], capacity_ml=size,
                      **({"since_empty_ml": empty} if empty else {}))
    return h.send(200, {"status": "ok"})

def post_tube(h, n, q):
    p = P[n - 1]
    p["tube"] = params.whole(q, "hours", 0, 100000, params.REQUIRED); p["newtube"] = p["newtube"] or p["tube"] == 0
    return h.send(200, {"status": "ok"})

def post_boost(h, n, q):
    i = n - 1
    if params.word(q, "action", ("stop",)):
        b = BOOST[i]
        if b: note("boost", n, "cancelled", total_ml=b["total_ml"], done_ml=round(b["total_ml"] - b["remaining_ml"], 3),
                   **({"days": b["days"]} if b["days"] else {"doses": b["doses"]}))
        BOOST[i] = None; return h.send(200, {"status": "ok"})
    ml = params.decimal(q, "ml", 0.02, 10000, params.REQUIRED)
    days, doses = window(q)
    now = int(time.time())
    if P[i]["mode"] != "auto" or not slots_between(i, now, now + (days or 31) * 86400):
        return err(h, 409, "no_slots", "No scheduled doses in the boost period")
    BOOST[i] = {"total_ml": ml, "remaining_ml": round(ml * 0.8, 3) if ml > 20 else ml, "days": days, "doses": doses, "start_utc": now}
    note("boost", n, "started", total_ml=ml, **({"days": days} if days else {"doses": doses}))
    return h.send(200, {"status": "ok"})

def post_eng_dosing(h, q):
    e = dict(ENG)
    for k, lo, hi in (("retract_rev", 0, 2), ("calib_ml", 1, 200), ("min_dose_ml", 0.001, 10)): e[k] = params.decimal(q, k, lo, hi, e[k])
    for k, lo, hi in (("prime_max_s", 5, 600), ("prime_heartbeat_ms", 200, 5000), ("tube_life_h", 10, 65535),
                      ("warn_days", 0, 60), ("low_days", 0, 60)): e[k] = params.whole(q, k, lo, hi, e[k])
    r = e["tier_rpm"] = [params.whole(q, "tier%d_rpm" % (t + 1), 10, 600, ENG["tier_rpm"][t]) for t in range(3)]
    e["limit_mode"] = params.word(q, "limit_mode", ("calendar_day", "rolling_24h"), e["limit_mode"])
    if e["low_days"] > e["warn_days"]: raise params.Invalid("low_days")
    if r[1] < r[0] or r[2] < r[1]: raise params.Invalid("tier_rpm")  # must be ascending
    i = max((n - 1 for n in eng_mock.fitted()), key=eng_mock.steps_per_rev)  # the pump that allows the lowest speeds
    if any(n > eng_mock.max_rpm(eng_mock.steps_per_rev(i)) and n != o for n, o in zip(r, ENG["tier_rpm"])):
        return eng_mock.too_fast(h, i, eng_mock.steps_per_rev(i))
    if e["min_dose_ml"] > ENG["min_dose_ml"]:  # the saved plans must keep their doses, or nothing changes
        m = misfit(SCHED, LOCKS, SCH["grid_min"], e["min_dose_ml"])
        if m and m["code"] == "dose_too_small": return refuse(h, m, 409, "Existing schedules do not fit the new parameters")
    ENG.update(e)
    return h.send(200, ENG)

def post_eng_scheduler(h, q):
    g = params.whole(q, "grid_min", 1, 60, SCH["grid_min"])
    delay = params.whole(q, "max_delay_min", 1, 720, SCH["max_delay_min"])
    if 1440 % g: raise params.Invalid("grid_min")  # must divide a day
    m = misfit(SCHED, LOCKS, g)  # the saved plans must fit, or nothing changes
    if m: return refuse(h, m, 409, "Existing schedules do not fit the new parameters")
    SCH.update(grid_min=g, max_delay_min=delay)
    return h.send(200, SCH)

def status_json():
    """GET /api/v1/schedule/status"""
    now, pumps = int(time.time()), []
    for i in range(5):
        auto = P[i]["mode"] == "auto"
        nx = next_slot(i, now) if auto else None
        bx = boost_share(i, nx[0]) if nx else 0
        pumps.append({"pump": i + 1, "next": {"at": nx[0], "local": time.strftime("%Y-%m-%d %H:%M", time.localtime(nx[0])),
                                              "ml": round((nx[1] + bx) / 1000, 3), **({"boost_ml": round(bx / 1000, 3)} if bx else {})} if nx else None,
                      "delayed": None, "queued": queued_json(i), "skipped": 0, "last_skip": None, "dose_alarm": dose_alarm_json(i), "last_run": None,
                      "plan": plan_json(i), "planned_today_ml": sum(u for _, u in today_slots(i)) / 1000 if auto else 0,
                      "remaining_days": remaining_days(i) if auto and CAP[i] else None, "boost": boost_json(i)})
    return {"clock_valid": True, "now": now, "now_local": time.strftime("%Y-%m-%d %H:%M"), "pumps": pumps}

def route(h, method, path, q, body):
    """Answers a request for the pumps and their schedules; False: it is another one"""
    pump = lambda: params.whole(q, "pump", 1, 5, params.REQUIRED)
    match method, path:
        case "GET", "/api/v1/pumps": h.send(200, {"pumps": [pump_json(i) for i in range(5)]})
        case "POST", "/api/v1/pumps/stop": stop_pump(pump() - 1); h.send(200, {"status": "stopping"})
        case "POST", "/api/v1/pumps/dose": post_dose(h, pump(), q)
        case "POST", "/api/v1/pumps/prime": post_hold(h, pump(), q, "priming")
        case "POST", "/api/v1/pumps/drain": post_hold(h, pump(), q, "draining")
        case "POST", "/api/v1/pumps/calibrate": post_calibrate(h, pump(), q)
        case "POST", "/api/v1/pumps/settings": post_settings(h, pump(), q)
        case "POST", "/api/v1/pumps/container": post_container(h, pump(), q)
        case "POST", "/api/v1/pumps/tube": post_tube(h, pump(), q)
        case "GET", "/api/v1/pumps/boost": boost_preview(h, q)
        case "POST", "/api/v1/pumps/boost": post_boost(h, pump(), q)
        case "GET", "/api/v1/pumps/schedule": h.send(200, sched_json(pump() - 1))
        case "PUT", "/api/v1/pumps/schedule": put_sched(h, pump() - 1, body)
        case "GET", "/api/v1/schedule/locks": h.send(200, LOCKS)
        case "PUT", "/api/v1/schedule/locks": put_locks(h, body)
        case "GET", "/api/v1/schedule/status": h.send(200, status_json())
        case "GET", "/api/v1/engineering/dosing": h.send(200, ENG)
        case "POST", "/api/v1/engineering/dosing": post_eng_dosing(h, q)
        case "GET", "/api/v1/engineering/scheduler": h.send(200, SCH)
        case "POST", "/api/v1/engineering/scheduler": post_eng_scheduler(h, q)
        case _: return False
    return True
