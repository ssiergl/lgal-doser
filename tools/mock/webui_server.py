# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# Local mock of the device for the web UI (Python stdlib only, localhost).
#
#   python3 tools/mock/webui_server.py [project dir] [port]   -> http://localhost:8767/
#
# Serves components/webui/www and the shared part of the web UI in components/lgal_core/www
# straight from the working tree (reload the page after an edit) and simulates the REST API and
# the WebSocket /api/v1/ws with in-memory state: pumps, dosing, priming and draining (dead-man
# heartbeat), schedules, history, network, auth, MQTT, backup and the engineering area. Test
# values only: admin password "test-admin-pw", engineering key "test-eng-key".
# Modules: sys_mock (time, network, auth, system), hist_mock (history, backup),
# mqtt_mock (MQTT), eng_mock (engineering, hardware test endpoints), params (query parameters).
import base64, hashlib, itertools, json, os, socket, struct, sys, threading, time
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler

import params

ROOT = sys.argv[1] if len(sys.argv) > 1 else os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.append(ROOT + "/components/lgal_core/tools")
import csp

PORT = int(sys.argv[2]) if len(sys.argv) > 2 else 8767
LANG = {"v": "de"}
ENG = {"retract_rev": 0.25, "calib_ml": 10.0, "tier_rpm": [100, 200, 300], "prime_max_s": 60, "prime_heartbeat_ms": 4000,
       "min_dose_ml": 0.02, "tube_life_h": 1000, "limit_mode": "calendar_day", "warn_days": 7, "low_days": 4, "nominal_ml_per_rev": 0.27, "max_rpm": 600}
LOCK = threading.Lock()
NAMES = ["KH", "Calcium", "Magnesium", "", "Spurenelemente"]
CAP = [2000.0, 2000.0, 1000.0, 0.0, 500.0]
REM = [1312.4, 186.0, 655.0, 0.0, 41.5]
USED = [42.0, 18.5, 6.0, 0.0, 1.2]
PLAN = [60.0, 30.0, 10.0, 0.0, 2.0]
P = [{"activity": "idle", "start": 0, "beat": 0, "done": 0.0, "last": {}, "remaining": REM[i], "owner": None} for i in range(5)]
P[1]["last"] = {"result": "fault", "activity": "dosing", "target_ml": 2.5, "done_ml": 0.8, "at": int(time.time()) - 3600}  # driver fault test
DOSE_ALARM = {2: "fault"}  # pump -> why its last dose failed, until one succeeds
P[2]["last"] = {"result": "success", "activity": "dosing", "target_ml": 2.0, "done_ml": 2.0, "at": int(time.time()) - 1800}
for i, p in enumerate(P):
    p.update(mode="auto" if i != 3 else "disabled", tier=1, rset="global" if i == 0 else "off", rrev=0.25, limit=[80.0, 0, 20.0, 0, 5.0][i],
             warn=0, low=0, mlrev=0.37 if i != 3 else 0.0, calat=int(time.time()) - 86400 * (100 if i == 2 else 20) if i != 3 else 0, recal=3,
             pending=False, ptarget=0.0, target=0.0, tube=12.4, newtube=False, total=345.678, kind="",
             onempty="continue", empty_doses=0)
GRID = 5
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
DEMO_NAMES = {}
if os.environ.get("MOCK_DEMO") == "1":
    DEMO_NAMES = {"en": ["Alkalinity", "Calcium", "Magnesium", "Potassium", "Trace elements"],
                  "de": ["KH", "Calcium", "Magnesium", "Kalium", "Spurenelemente"]}
    NAMES[:] = DEMO_NAMES["de"]; CAP[3] = 1000.0; USED[3] = 3.0; PLAN[3] = 3.0
    REM[:] = [1312.4, 186.0, 655.0, 820.0, 412.0]  # calcium: container warning (6 days)
    SCHED[3] = {"kind": "times", "times": [{"time": "11:00", "ml": 3.0}], "days": D, "power_loss": "skip_missed", "catch_up_min": 60}
    for i, p in enumerate(P):
        p.update(remaining=REM[i], last={"result": "success", "activity": "dosing", "target_ml": 2.0, "done_ml": 2.0, "at": int(time.time()) - 1800},
                 calat=int(time.time()) - 86400 * 20, mlrev=0.37, mode="auto")
    P[3]["limit"] = 10.0
    DOSE_ALARM.clear()
BOOST = [None] * 5  # {"total_ml", "remaining_ml", "days", "doses", "start_utc"}
LOCKS = {"manual": "reject", "rules": [{"pumps": [1, 2], "gap_min": 5}]}
if DEMO_NAMES: LOCKS["rules"][0]["gap_min"] = 30  # alkalinity and calcium half an hour apart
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

def dnum(d):
    import datetime; return (datetime.date.fromisoformat(d) - datetime.date(1970, 1, 1)).days

def active(days, day):
    if days["mode"] == "weekdays": return WDN[(day % 7 + 3) % 7] in days["weekdays"]
    if days["mode"] == "interval": return (day - dnum(days["anchor"])) % days["every"] == 0
    return True

def expand(p, grid=None, least=None):
    """-> (error, entry 1-based or None, [(minute, ul)]); grid, least (minimum dose in ml): others than the current"""
    grid = grid or GRID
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
    return {"pump": i + 1, "grid_min": GRID, **SCHED[i], "today": {"date": time.strftime("%Y-%m-%d"), "ml": sum(u for _, u in sl) / 1000,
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
    status = status or (409 if m["code"] in ("conflict", "exceeds_daily_limit") else 400)
    return h.send(status, {"error": {"code": m["code"], "message": message or m["code"], **m}})

def note(kind, pump, code, **extra):
    """Live history entry (source "manual": the web interface)"""
    import hist_mock
    hist_mock.add_now(kind, pump, "manual", code, **extra)

def put_sched(h, i, body):
    kind = body.get("kind", "none")
    if kind not in ("none", "spread", "times"): return h.send(400, {"error": {"code": "invalid_param", "message": "kind", "field": "kind"}})
    new = {"kind": kind, "days": body.get("days") or D,
           "power_loss": body.get("power_loss", "skip_missed"), "catch_up_min": body.get("catch_up_min", 60)}
    if type(new["catch_up_min"]) is not int or not 0 <= new["catch_up_min"] <= 65535:
        return h.send(400, {"error": {"code": "invalid_param", "message": "catch_up_min", "field": "catch_up_min"}})
    if kind == "spread":
        new.update(start=body["start"], count=body["count"], end=body.get("end", body["start"]) if body["count"] > 1 else body["start"], ml=body["ml"])
    if kind == "times":
        if not 1 <= len(body.get("times", [])) <= 24: return h.send(400, {"error": {"code": "invalid_param", "message": "times", "field": "times"}})
        new["times"] = sorted(body["times"], key=lambda t: hm(t["time"]))
    m = misfit([*SCHED[:i], new, *SCHED[i + 1:]], LOCKS, GRID)  # all plans together, as on the device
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
        return h.send(400, {"error": {"code": "invalid_param", "message": "manual", "field": "manual"}})
    rules = body.get("rules", [])
    if len(rules) > 10: return h.send(400, {"error": {"code": "invalid_param", "message": "rules", "field": "rules"}})
    for k, r in enumerate(rules):
        p = r.get("pumps", [])
        if len(p) != 2 or not all(isinstance(x, int) and 1 <= x <= 5 for x in p):
            return h.send(400, {"error": {"code": "invalid_param", "message": "pumps", "field": "pumps", "rule": k + 1}})
        if p[0] == p[1] or not 1 <= r.get("gap_min", 0) <= 1440:
            return h.send(400, {"error": {"code": "invalid_lock", "message": "x", "rule": k + 1}})
    new = {"manual": body.get("manual", "reject"), "rules": [{"pumps": r["pumps"], "gap_min": r["gap_min"]} for r in rules]}
    m = misfit(SCHED, new, GRID)
    if m: return refuse(h, m)
    LOCKS = new
    note("locks", 0, "set", rules=len(new["rules"]))
    return h.send(200, LOCKS)

CLIENTS = {}  # id -> socket
CIDS = itertools.count(1)  # client ids, never reused
LOG = []

def log(*a):
    LOG.append(" ".join(str(x) for x in a)); print(*a, flush=True)

def tick():
    now = time.time()
    with LOCK:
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
                    log("pump", i + 1, "queued dose of", qd["ml"], "ml starts")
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
    note("drain" if act == "draining" else "prime", i + 1, reason.split(" ")[0], target_ml=0.0, done_ml=round(p["done"], 3))
    log("pump", i + 1, act, "ended:", reason, "%.2f ml" % p["done"])

def live():
    out = []
    with LOCK:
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

def full(i):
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

def err(h, code, msg="x", status=400, **extra):
    return h.send(status, {"error": dict(code=code, message=msg, **extra)})

def stop_pump(i):
    """Stops what pump i (0-based) does and drops a dose that waits; with LOCK held"""
    p = P[i]
    QUEUED[i] = None
    if p["activity"] == "idle": return
    p["last"] = {"result": "aborted", "activity": p["activity"], "target_ml": p["target"], "done_ml": round(p["done"], 3), "at": int(time.time())}
    if p["activity"] == "dosing": LAST_END[i] = time.time()
    p["activity"] = "idle"; p["owner"] = None

def stop_pumps(n):
    """Stop button of pump n (1..5); 0 = all of them, before a restart (sys_mock.restart)"""
    with LOCK:
        for i in range(len(P)):
            if n == 0 or n == i + 1: stop_pump(i)

def pumps_post(h, path, q):
    n = params.whole(q, "pump", 1, 5, params.REQUIRED)
    if path == "/api/v1/pumps/stop":
        stop_pumps(n)
        return h.send(200, {"status": "stopped"})
    i = n - 1; p = P[i]
    if path == "/api/v1/pumps/boost":
        if params.word(q, "action", ("stop",)):
            b = BOOST[i]
            if b: note("boost", n, "cancelled", total_ml=b["total_ml"], done_ml=round(b["total_ml"] - b["remaining_ml"], 3),
                       **({"days": b["days"]} if b["days"] else {"doses": b["doses"]}))
            BOOST[i] = None; return h.send(200, {"status": "ok"})
        ml = params.decimal(q, "ml", 0.02, 10000, params.REQUIRED)
        days, doses = window(q)
        now = int(time.time())
        if p["mode"] != "auto" or not slots_between(i, now, now + (days or 31) * 86400): return err(h, "no_slots", "No scheduled doses")
        BOOST[i] = {"total_ml": ml, "remaining_ml": round(ml * 0.8, 3) if ml > 20 else ml, "days": days, "doses": doses, "start_utc": now}
        note("boost", n, "started", total_ml=ml, **({"days": days} if days else {"doses": doses}))
        return h.send(200, {"status": "ok"})
    if path == "/api/v1/pumps/dose":  # its parameters come first, as on the device
        ml = params.decimal(q, "ml", 0.001, 1000, params.REQUIRED)
        tier = params.whole(q, "tier", 0, 2)
        # lock=queue|override: the choice of the policy "ask", refused with any other policy
        choice = params.word(q, "lock", ("queue", "override"))
        if choice and LOCKS["manual"] != "ask": raise params.Invalid("lock= only with the lock-time policy ask")
    # filling, emptying and calibrating run at the pump's speed: a tier is refused, as on the device
    if path in ("/api/v1/pumps/prime", "/api/v1/pumps/drain", "/api/v1/pumps/calibrate") and "tier" in q:
        return err(h, "invalid_param", "no tier: runs at the pump's speed")
    # 24 V supply (MOCK_BOARD_REV=1.1, MOCK_SUPPLY): every start is blocked like on the device
    sup = sys_mock.supply_state()
    starts = path == "/api/v1/pumps/dose" or (path in ("/api/v1/pumps/prime", "/api/v1/pumps/drain", "/api/v1/pumps/calibrate") and q.get("action") == "start")
    if starts and sup in ("missing", "low"): return err(h, "supply_" + sup, status=409)
    if path in ("/api/v1/pumps/prime", "/api/v1/pumps/drain"):  # prime() takes the lock itself
        e = prime(None, {"pump": n, "action": q.get("action")}, act="draining" if path.endswith("drain") else "priming")
        if e in ("not_priming", "not_draining") and q.get("action") == "stop": e = None  # the firmware: nothing to stop = ok
        return err(h, e, status=409) if e else h.send(200, {"status": "ok"})
    with LOCK:
        if path == "/api/v1/pumps/dose":
            if p["mode"] == "disabled": return err(h, "pump_disabled", status=409)
            if CAP[i] and p["onempty"] == "pause" and p["remaining"] <= 0: return err(h, "container_empty", status=409)
            if p["activity"] != "idle": return err(h, "pump_busy", status=409)
            # lock time to another pump: reject, queue or ask, as on the device
            now = time.time()
            until, by = lock_until(i, now)
            over = {}
            if until is not None and choice == "override":
                over["lock_overridden"] = by + 1
                log("pump", n, "dose over the lock time of pump", by + 1)
            elif until is not None:
                if choice == "queue" or (choice is None and LOCKS["manual"] == "queue"):
                    if QUEUED[i]: return err(h, "queue_full", "A dose is already waiting for the lock time to end", 409)
                    QUEUED[i] = {"ml": ml, "tier": tier, "since": int(now)}
                    return h.send(202, {"status": "queued"})
                running = until == float("inf")
                return err(h, "collision_lock", "Lock time to another pump is running", 409,
                           retry_at=None if running else int(until),
                           retry_local=None if running else time.strftime("%Y-%m-%d %H:%M", time.localtime(until)),
                           ask=LOCKS["manual"] == "ask", pump=by + 1)
            start_dose(i, ml, now, tier, **over)
            return h.send(200, {"status": "dosing"})
        if path == "/api/v1/pumps/calibrate":
            a = q.get("action")
            if a == "start":
                target = params.decimal(q, "ml", 1, 200, ENG["calib_ml"])
                if p["activity"] != "idle": return err(h, "pump_busy", status=409)
                p.update(activity="calibrating", start=time.time(), done=0.0, target=target, pending=False)
                return h.send(200, {"status": "calibrating"})
            if a == "apply":
                m = params.decimal(q, "measured_ml", 0.001, 1000, params.REQUIRED)
                if not p["pending"]: return err(h, "no_calibration_run", status=409)
                if p["activity"] != "idle": return err(h, "pump_busy", status=409)
                # as the firmware (dosing_core.cpp calibrate): the run turned target / old ml per rev
                # revolutions; the result must lie within a quarter to four times the nominal value
                upr = (p["mlrev"] or ENG["nominal_ml_per_rev"]) * m / p["ptarget"]
                if not (ENG["nominal_ml_per_rev"] / 4 <= upr <= ENG["nominal_ml_per_rev"] * 4): return err(h, "measured_out_of_range")
                p["mlrev"] = round(upr, 4); p["calat"] = int(time.time()); p["pending"] = False; p["newtube"] = False
                return h.send(200, {"status": "ok"})
            if a == "cancel": p["pending"] = False; return h.send(200, {"status": "ok"})
            return err(h, "invalid_param", "action")
        if path == "/api/v1/pumps/settings":
            # every parameter is checked before anything changes, as on the device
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
        if path == "/api/v1/pumps/container":
            rem, cap = params.decimal(q, "remaining_ml", 0, 100000), params.decimal(q, "capacity_ml", 0, 100000)
            if rem is None and cap is None: raise params.Invalid("remaining_ml or capacity_ml required")
            size = CAP[i] if cap is None else cap
            # at most the container, or 100 l while it is not tracked (like dosing::set_container)
            if rem is not None and rem > (size or 100000): raise params.Invalid("remaining_ml")
            CAP[i], p["remaining"] = size, size if rem is None else rem
            # a new amount starts the count again. No history entry: the browsers of one e2e run share
            # this state, and the history tests count the container entries of the last days
            p["empty_doses"] = 0
            return h.send(200, {"status": "ok"})
        if path == "/api/v1/pumps/tube":
            p["tube"] = params.whole(q, "hours", 0, 100000, params.REQUIRED); p["newtube"] = p["newtube"] or p["tube"] == 0
            return h.send(200, {"status": "ok"})
    return h.no_route()

def frame(text):
    b = text.encode(); n = len(b)
    h = bytes([0x81]) + (bytes([n]) if n < 126 else bytes([126]) + struct.pack(">H", n) if n < 65536 else bytes([127]) + struct.pack(">Q", n))
    return h + b

def recv_exact(s, n):
    buf = b""
    while len(buf) < n:
        c = s.recv(n - len(buf))
        if not c: raise ConnectionError
        buf += c
    return buf

def prime(cid, m, reply=None, act="priming"):
    # as dosing_api.cpp ws_hold (priming or draining): the reply names pump and action once the pump is valid;
    # beat and stop act on their own activity only; no "tier", it runs at the pump's speed
    pump, action = m.get("pump"), m.get("action")
    if not isinstance(pump, int) or not 1 <= pump <= 5: return "invalid_param"
    if "tier" in m: return "invalid_param"
    if reply is not None: reply.update(pump=pump, action=action if isinstance(action, str) else "")
    i = pump - 1; p = P[i]; now = time.time()
    with LOCK:
        if action == "start":
            if p["activity"] == act: p["beat"] = now; p["owner"] = cid; return None
            if p["activity"] != "idle": return "pump_busy"
            p.update(activity=act, start=now, beat=now, done=0.0, owner=cid); log("pump", pump, act, "started by client", cid)
            return None
        if action == "beat":
            if p["activity"] != act: return "not_" + act
            p["beat"] = now; return None
        if action == "stop":
            if p["activity"] != act: return "not_" + act
            end(i, "success"); return None
    return "invalid_param"

import eng_mock, sys_mock
sys_mock.LANG_SET = lambda code: LANG.update(v=code)
sys_mock.STOP_PUMPS = lambda: stop_pumps(0)
import hist_mock
hist_mock.ON_CLEAR.append(lambda: USED.__setitem__(slice(None), [0.0] * len(USED)))  # history cleared

def sysr(h, method, body=None):
    return sys_mock.route(h, method, h.path.split("?")[0], params.query(h.path), body or {})

# As on the device: without a session only the sign-in, the setup and the files they need are open
OPEN = {("GET", "/login"), ("GET", "/setup"), ("GET", "/i18n.js"), ("GET", "/flags.js"),
        ("GET", "/api/v1/auth/status"), ("GET", "/api/v1/system/language"),
        ("POST", "/api/v1/auth/login"), ("POST", "/api/v1/auth/claim"), ("POST", "/api/v1/auth/recover")}

# MOCK_PREFIX=/proxy/d1/: the pages only under this path, as behind a proxy (Home Assistant shows them
# under /api/lg_aquatic_life/ui/<id>/); every other address answers 404, so a page that names an
# address from the root fails (tests/e2e/specs/proxy.spec.js)
PREFIX = os.environ.get("MOCK_PREFIX", "")

def web_file(path):
    """The file behind an address below /ui/, as CMakeLists.txt of the core packs them"""
    if path.startswith("core/"): return ROOT + "/components/lgal_core/www/ui/" + path[5:]
    if path in ("icon.svg", "apple-touch-icon.png"): return ROOT + "/components/lgal_core/www/" + path
    return ROOT + "/components/webui/www/" + path

def checked(handler):
    """A parameter refused anywhere in the handler: 400 invalid_param (like lgal::http::optional_int)"""
    def run(self):
        try: handler(self)
        except params.Invalid as e: err(self, "invalid_param", str(e))
    return run

class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def parse_request(self):
        if not super().parse_request(): return False
        if PREFIX:
            if not self.path.startswith(PREFIX):
                self.send_error(404, "Outside the proxy path"); return False
            self.path = "/" + self.path[len(PREFIX):]
        return True
    def locked(self, method):
        """True when the request was answered: a change from a foreign page gets 403 (like
        http::same_origin), pages redirect to the sign-in, API calls get 401"""
        p = self.path.split("?")[0]
        origin, host = self.headers.get("Origin"), self.headers.get("Host") or ""
        if method != "GET" and origin is not None and origin.lower() not in ("http://" + host.lower(), "https://" + host.lower()):
            n = int(self.headers.get("Content-Length", 0) or 0)
            if n: self.rfile.read(n)
            self.send(403, {"error": {"code": "forbidden_origin", "message": "Changes only from the device's own pages"}})
            return True
        if sys_mock.key_refused(self, method, p):
            n = int(self.headers.get("Content-Length", 0) or 0)
            if n: self.rfile.read(n)
            self.send(403, {"error": {"code": "key_not_allowed", "message": "This API key may not do this"}})
            return True
        if sys_mock.via(self) or (method, p) in OPEN or p.startswith(("/ui/", "/mock/")) or p in ("/favicon.ico", "/apple-touch-icon.png", "/apple-touch-icon-precomposed.png"): return False
        if p == "/" and not sys_mock.SETUP["completed"]: return False  # factory state: redirect to /setup first
        n = int(self.headers.get("Content-Length", 0) or 0)
        if n: self.rfile.read(n)
        if "text/html" in (self.headers.get("Accept") or ""):
            from urllib.parse import quote
            # relative, as the firmware (auth::login_location): also behind a proxy path
            up = "../" * self.path.split("?")[0].split("#")[0][1:].count("/")
            self.send_response(302); self.send_header("Location", up + "login?next=" + quote(self.path[1:], safe="/-_.~"))
            self.send_header("Content-Length", "0"); self.send_header("Cache-Control", "no-store"); self.end_headers()
        else:
            self.send(401, {"error": {"code": "unauthorized", "message": "Login required"}})
        return True
    def send(self, code, body, ctype="application/json", headers=()):
        b = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code); self.send_header("Content-Type", ctype); self.send_header("Content-Length", str(len(b))); self.send_header("Cache-Control", "no-store")
        for k, v in headers: self.send_header(k, v)
        self.end_headers(); self.wfile.write(b)
    def page(self, name):
        """A page of the core with the headers of http::page_headers"""
        www = ROOT + "/components/lgal_core/www/"
        policy = csp.policy([open(f"{www}{n}.html", encoding="utf-8").read() for n in ("index", "login", "recovery", "setup")])
        self.send(200, open(f"{www}{name}.html", "rb").read(), "text/html; charset=utf-8",
                  [("Content-Security-Policy", policy), ("Referrer-Policy", "same-origin")])
    def no_route(self):
        """As the device answers an unknown address; the header marks it for tests/tools/test_api_contract.py"""
        self.send(404, {"error": {"code": "not_found", "message": "Not found"}}, headers=[("X-Mock-No-Route", "1")])
    @checked
    def do_GET(self):
        if self.locked("GET"): return
        p = self.path.split("?")[0]
        if p == "/api/v1/ws": return self.ws()
        if sysr(self, "GET"): return
        if p in ("/login", "/setup", "/recovery"): return self.page(p[1:])
        if p == "/" and not sys_mock.SETUP["completed"]:  # factory state: the start page is the setup
            self.send_response(302); self.send_header("Location", "setup"); self.send_header("Content-Length", "0"); self.end_headers(); return
        if p == "/": return self.page("index")
        if p == "/favicon.ico":  # as webfiles.cpp of the core: browsers ask for it on their own
            self.send_response(301); self.send_header("Location", "ui/icon.svg"); self.send_header("Content-Length", "0"); self.end_headers(); return
        if p in ("/apple-touch-icon.png", "/apple-touch-icon-precomposed.png"):  # as webfiles.cpp: Safari asks for them on its own
            return self.send(200, open(ROOT + "/components/lgal_core/www/apple-touch-icon.png", "rb").read(), "image/png")
        if p in ("/ui/licenses/gpl-3.0.txt", "/ui/licenses/third-party.txt"):
            return self.send(200, open(ROOT + ("/LICENSE" if "gpl" in p else "/THIRD-PARTY-NOTICES.txt"), "rb").read(), "text/plain; charset=utf-8")
        if p == "/ui/logo.svg":  # from the brand submodule, as in the firmware
            return self.send(200, open(ROOT + "/brand/logo/lgal-plaque.svg", "rb").read(), "image/svg+xml")
        if p == "/ui/lgal.css":  # shared web design from the brand submodule
            return self.send(200, open(ROOT + "/brand/web/lgal.css", "rb").read(), "text/css; charset=utf-8")
        if p == "/ui/lib/reef.js":
            return self.send(200, open(ROOT + "/brand/web/reef.js", "rb").read(), "text/javascript")
        if p.startswith("/ui/"):
            ext = p.rsplit(".", 1)[-1]
            ct = {"js": "text/javascript", "mjs": "text/javascript", "css": "text/css", "svg": "image/svg+xml", "html": "text/html", "json": "application/json", "png": "image/png"}.get(ext, "application/octet-stream")
            try: return self.send(200, open(web_file(p[4:]), "rb").read(), ct + "; charset=utf-8")
            except OSError: return self.send(404, {"error": {"code": "not_found", "message": "x"}})
        if p == "/api/v1/pumps/schedule":
            return self.send(200, sched_json(int(self.path.split("pump=")[1][0]) - 1))
        if p == "/api/v1/pumps/boost":
            return boost_preview(self, params.query(self.path))
        if p == "/api/v1/schedule/locks":
            return self.send(200, LOCKS)
        if p == "/api/v1/schedule/status":
            now = int(time.time())
            pumps = []
            for i in range(5):
                auto = P[i]["mode"] == "auto"
                PLAN[i] = sum(u for _, u in today_slots(i)) / 1000 if auto else 0
                rd = remaining_days(i) if auto and CAP[i] else None
                nx = next_slot(i, now) if auto else None
                bx = boost_share(i, nx[0]) if nx else 0
                pumps.append({"pump": i + 1, "next": {"at": nx[0], "local": time.strftime("%Y-%m-%d %H:%M", time.localtime(nx[0])),
                                                      "ml": round((nx[1] + bx) / 1000, 3), **({"boost_ml": round(bx / 1000, 3)} if bx else {})} if nx else None,
                              "delayed": None, "queued": queued_json(i), "skipped": 0, "last_skip": None, "dose_alarm": dose_alarm_json(i), "last_run": None,
                              "plan": plan_json(i), "planned_today_ml": PLAN[i], "remaining_days": rd, "boost": boost_json(i)})
            return self.send(200, {"clock_valid": True, "now": now, "now_local": time.strftime("%Y-%m-%d %H:%M"), "pumps": pumps})
        if p == "/api/v1/system/info":
            return self.send(200, {"device": {"hostname": "lgal-doser-e4f5", "setup_completed": True},
                                   "firmware": {"version": "0.5.0-dev", "partition": "ota_0"}, "time": {"valid": True}})
        if p == "/i18n.js":  # as on the device: the base of lgal_core, then the doser's texts (sysapi::add_i18n)
            return self.send(200, open(ROOT + "/components/lgal_core/www/i18n.js", "rb").read() + b"\n"
                             + open(ROOT + "/components/webui/core_i18n.js", "rb").read(), "text/javascript")
        if p == "/flags.js": return self.send(200, open(ROOT + "/brand/web/flags.js", "rb").read(), "text/javascript")
        if p == "/api/v1/system/language": return self.send(200, {"language": LANG["v"], "languages": sys_mock.LANGUAGES})
        if p == "/api/v1/engineering/dosing": return self.send(200, ENG)
        if p == "/api/v1/pumps":
            with LOCK: return self.send(200, {"pumps": [full(i) for i in range(5)]})
        if p == "/mock/log": return self.send(200, LOG)
        self.no_route()
    @checked
    def do_PUT(self):
        if self.locked("PUT"): return
        n = int(self.headers.get("Content-Length", 0))
        if self.path.startswith("/api/v1/mqtt/ca"):  # PEM text, not JSON
            import mqtt_mock
            if mqtt_mock.route(self, "PUT", "/api/v1/mqtt/ca", {}, self.rfile.read(n).decode("utf-8", "replace")): return
        body = json.loads(self.rfile.read(n) or b"{}")
        if sysr(self, "PUT", body): return
        if self.path.startswith("/api/v1/pumps/schedule"): return put_sched(self, int(self.path.split("pump=")[1][0]) - 1, body)
        if self.path.startswith("/api/v1/schedule/locks"): return put_locks(self, body)
        self.no_route()
    @checked
    def do_DELETE(self):
        if self.locked("DELETE"): return
        if sysr(self, "DELETE"): return
        self.no_route()
    @checked
    def do_POST(self):
        if self.locked("POST"): return
        p = self.path
        n = int(self.headers.get("Content-Length", 0) or 0)
        if not p.startswith("/api/v1/pumps/"):
            raw = self.rfile.read(n) if n else b""
            if p.startswith("/api/v1/ota/firmware"): pb = raw
            else:
                try: pb = json.loads(raw or b"{}")
                except ValueError: pb = {}
            if sysr(self, "POST", pb): return
        if p.startswith(("/api/v1/system/language", "/mock/language")):  # /mock/: also signed out (screenshots)
            lang = params.query(p).get("lang")
            if lang not in sys_mock.LANGUAGES: return err(self, "invalid_param", "lang: unsupported language")
            LANG["v"] = lang
            if DEMO_NAMES: NAMES[:] = DEMO_NAMES.get(lang, DEMO_NAMES["en"])
            return self.send(200, {"language": LANG["v"], "languages": sys_mock.LANGUAGES})
        if p.startswith("/mock/firmware"):  # tests: firmware state as at start (?rolledback=1: failed update,
            # ?unconfirmed=1: the last update is still being checked)
            sys_mock.reset_firmware("rolledback=1" in p, "unconfirmed=1" in p); return self.send(200, {"status": "ok"})
        if p.startswith("/mock/time"):  # tests: time settings and clock as at start
            sys_mock.reset_time(); return self.send(200, {"status": "ok"})
        if p.startswith("/mock/motor"):  # tests: no motor at this pump; 0: all connected, their faults forgotten
            n = params.whole(params.query(p), "open", 0, 5, params.REQUIRED)
            with LOCK:
                NO_MOTOR.clear(); NO_MOTOR.update({n} - {0})
                for i, q in enumerate(P):
                    if not n and q["last"].get("fault") == "motor_open": q["last"] = {}; DOSE_ALARM.pop(i + 1, None)
            return self.send(200, {"status": "ok"})
        if p.startswith("/mock/locks"):  # tests: no dose ended yet, nothing queued
            with LOCK: LAST_END[:] = [0.0] * 5; QUEUED[:] = [None] * 5
            return self.send(200, {"status": "ok"})
        if p.startswith("/mock/kill"):  # drop all WebSocket connections (connection loss)
            for s in list(CLIENTS.values()):
                try: s.shutdown(socket.SHUT_RDWR)
                except OSError: pass
            return self.send(200, {"status": "ok"})
        if p.startswith("/api/v1/pumps/"):
            return pumps_post(self, p.split("?")[0], params.query(p))
        self.no_route()
    def ws(self):
        origin, host = self.headers.get("Origin"), self.headers.get("Host")
        if origin is not None and origin.lower() not in ("http://" + host.lower(), "https://" + host.lower()):
            return self.send(403, {"error": {"code": "forbidden_origin", "message": "x"}})
        key = self.headers["Sec-WebSocket-Key"]
        acc = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        self.send_response(101); self.send_header("Upgrade", "websocket"); self.send_header("Connection", "Upgrade")
        self.send_header("Sec-WebSocket-Accept", acc); self.end_headers(); self.wfile.flush()
        s = self.connection
        may_control = not sys_mock.key_refused(self, "POST", "/api/v1/ws")  # an API key that only reads
        hello = frame(json.dumps(dict(type="status", seq=0, utc=int(time.time()), time_valid=True, **live())))
        # under the lock: the pusher must not write into the middle of this frame
        with LOCK: cid = next(CIDS); CLIENTS[cid] = s; s.sendall(hello)
        log("client", cid, "connected")
        try:
            while True:
                b0, b1 = recv_exact(s, 2); op = b0 & 15; n = b1 & 127
                if n == 126: n = struct.unpack(">H", recv_exact(s, 2))[0]
                elif n == 127: n = struct.unpack(">Q", recv_exact(s, 8))[0]
                mask = recv_exact(s, 4) if b1 & 128 else b"\0\0\0\0"
                data = bytes(c ^ mask[k % 4] for k, c in enumerate(recv_exact(s, n)))
                if op == 8: break
                if op != 1: continue
                # as ws.cpp: a broken message or an unknown type gets an "error" reply without the id
                try: m = json.loads(data)
                except ValueError: m = None
                t = m.get("type") if isinstance(m, dict) else None
                if not isinstance(t, str) or t not in ("prime", "drain", "ping"):
                    r = {"type": "error", "ok": False, "error": "unknown_type" if isinstance(t, str) else "invalid_json"}
                    with LOCK: s.sendall(frame(json.dumps(r)))
                    continue
                r = {"type": t}
                if isinstance(m.get("id"), int): r["id"] = m["id"]
                if t == "ping": e = None
                elif may_control: e = prime(cid, m, r, "draining" if t == "drain" else "priming")
                else: e = "key_not_allowed"
                r["ok"] = e is None
                if e: r["error"] = e
                with LOCK: s.sendall(frame(json.dumps(r)))
        except (ConnectionError, OSError, ValueError) as e:
            log("ws error", repr(e))
        with LOCK:
            CLIENTS.pop(cid, None)
            for i, p in enumerate(P):
                if p["owner"] == cid and p["activity"] in HELD: end(i, "success (connection closed)")
        log("client", cid, "disconnected")
        self.close_connection = True

def pusher():
    last, sent, seq = None, 0, 0
    while True:
        time.sleep(0.25); tick()
        body = live(); h = json.dumps(body, sort_keys=True)
        if h == last and time.time() - sent < 10: continue
        last, sent, seq = h, time.time(), seq + 1
        msg = frame(json.dumps(dict(type="status", seq=seq, utc=int(time.time()), time_valid=True, **body)))
        with LOCK:
            for s in list(CLIENTS.values()):
                try: s.sendall(msg)
                except OSError: pass

threading.Thread(target=pusher, daemon=True).start()
print("LGAL doser mock on http://localhost:%d/ (project %s)" % (PORT, ROOT), flush=True)
ThreadingHTTPServer(("127.0.0.1", PORT), H).serve_forever()
