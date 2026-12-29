# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# Mock of the time, network and auth endpoints (test values only)
import os, re, secrets, threading, time

import params

# the languages of the firmware (settings::kLanguages), so the mock offers the same
_SETTINGS_H = os.path.join(os.path.dirname(__file__), "..", "..", "components/lgal_core/include/lgal/settings.h")
LANGUAGES = re.findall(r'"(\w+)"', re.search(r"kLanguages\[\] = \{([^}]*)\}", open(_SETTINGS_H).read()).group(1))

OFFSET = 600  # device clock runs 10 min ahead of the host -> "differs" warning
TIME = {"timezone": "CET-1CEST,M3.5.0,M10.5.0/3", "ntp_server": "pool.ntp.org", "source": "rtc", "valid": True,
        "rtc_ok": True, "last_ntp": time.time() - 3 * 3600}
NET = {"mode": "auto",
       "lan": {"dhcp": True, "ip": "", "netmask": "", "gateway": "", "dns1": "", "dns2": ""},
       "wlan": {"ssid": "HomeNet", "password_set": True, "dhcp": True, "ip": "", "netmask": "", "gateway": "", "dns1": "", "dns2": ""}}
SCAN = {"state": "idle", "t": 0}
TEST = {"state": "idle", "t": 0, "ok": True}
AUTH = {"password": "test-admin-pw", "password_set": True, "session": True}  # without a session only the sign-in and setup are open (webui_server.OPEN)
# MOCK_FACTORY=1: factory state - no admin password, setup not completed, not signed in.
# The device password from the label is then "test-label-pw".
LABEL_PW = "test-label-pw"
SETUP = {"completed": True}
LANG_SET = lambda code: None  # set by webui_server.py (it keeps the language)
if os.environ.get("MOCK_FACTORY") == "1":
    AUTH.update(password="", password_set=False, session=False)
    SETUP["completed"] = False
KEYS = [{"slot": 1, "name": "Home Assistant", "access": "control", "created": int(time.time()) - 86400 * 12}]
MAX_KEYS = 4
# MOCK_STRICT_AUTH=1: sign-in per client like the firmware (session cookie lgal_session or an API
# key in X-API-Key / Authorization: Bearer) instead of one shared state; for tools/acceptance.py.
# The engineering area stays one shared state.
STRICT = os.environ.get("MOCK_STRICT_AUTH") == "1"
SESSIONS = set()
REMEMBERED = set()  # "stay signed in" sessions (strict mode): they outlive a restart
if STRICT:
    AUTH["session"] = False


def session_of(h):
    for part in (h.headers.get("Cookie") or "").split(";"):
        k, _, v = part.strip().partition("=")
        if k == "lgal_session" and v in SESSIONS: return v
    return None


def key_of(h):
    k, a = h.headers.get("X-API-Key") or "", h.headers.get("Authorization") or ""
    if a.startswith("Bearer "): k = a[7:]
    return next((x for x in KEYS if k and x.get("token") == k), None)


ACCESS = ("read", "control", "full")  # of an API key, each step including the ones before it
# What needs "full" (http::authorize_full and authorize_engineering, compared with the firmware by
# tests/tools/test_api_contract.py); of the rest a GET needs "read" and everything else "control"
FULL = {("POST", "/api/v1/ota/firmware"), ("PUT", "/api/v1/ota/settings"), ("POST", "/api/v1/ota/url"),
        ("PUT", "/api/v1/net/settings"), ("POST", "/api/v1/net/wlan/test"),
        ("PUT", "/api/v1/mqtt"), ("PUT", "/api/v1/mqtt/ca"), ("DELETE", "/api/v1/mqtt/ca"),
        ("GET", "/api/v1/system/coredump"), ("DELETE", "/api/v1/system/coredump"),
        ("GET", "/api/v1/backup"), ("POST", "/api/v1/backup"),
        ("DELETE", "/api/v1/history"), ("POST", "/api/v1/history/settings")}


def key_refused(h, method, path):
    """The API key of this request may not do this (auth::check)"""
    if via(h) != "api_key" or path.startswith("/api/v1/auth/"): return False  # those look at the session themselves
    full = (method, path) in FULL or path.startswith(("/api/v1/engineering/", "/api/v1/hw/"))
    return ACCESS.index(key_of(h)["access"]) < (2 if full else 0 if method == "GET" else 1)


def eng_active(h):
    """Engineering area open: unlocked (shared state), or an API key with X-Engineering-Key (tools)"""
    if ENG["until"] > time.time(): return True
    return STRICT and bool(key_of(h)) and h.headers.get("X-Engineering-Key") == ENGKEY


def via(h):
    """How the request is signed in: "session", "api_key" or None"""
    if not STRICT: return "session" if AUTH["session"] else None
    return "session" if session_of(h) else "api_key" if key_of(h) else None
ENGKEY = "test-eng-key"
ENG = {"until": 0}
SYS = {"coredump": True, "boot": time.time(), "down_until": 0, "version": "0.5.0-dev", "partition": "ota_0", "invalid": None,
       "unconfirmed": False}
# MOCK_BOARD_REV=1.1: board with 24 V sense; MOCK_SUPPLY=<volts> (default 24.1) sets the
# measured supply: below 12 V "missing" (dosing answers supply_missing), below 20 V "low"
BOARD_REV = os.environ.get("MOCK_BOARD_REV", "1.0")
SUPPLY_V = float(os.environ.get("MOCK_SUPPLY", "24.1")) if BOARD_REV >= "1.1" else None

def supply_state():
    """None without sense input, else "ok" / "low" / "missing" (lgal/supply_core.h)"""
    if SUPPLY_V is None: return None
    return "missing" if SUPPLY_V < 12 else "low" if SUPPLY_V < 20 else "ok"

LINKS = [{"id": "app", "name": "Web interface", "path": "/"},
         {"id": "setup", "name": "Setup wizard", "path": "/setup"}]

LED = {"enabled": False, "start": "22:00", "end": "07:00", "brightness": 0}
HM = re.compile(r"^([01]\d|2[0-3]):[0-5]\d$")

def led_json():
    lt = time.localtime(time.time() + OFFSET); m = lt.tm_hour * 60 + lt.tm_min
    st = int(LED["start"][:2]) * 60 + int(LED["start"][3:]); en = int(LED["end"][:2]) * 60 + int(LED["end"][3:])
    act = LED["enabled"] and st != en and ((st <= m < en) if st < en else (m >= st or m < en))
    return {"shown": "warning", "idle_brightness": LED["brightness"] if act else 100, "night": {**LED, "active": act}}

def down(): return time.time() < SYS["down_until"]

def uptime():
    """Seconds since the start: the mock begins as if up for 2 days 3 hours, after a restart from 0"""
    return int(max(0, time.time() - SYS["boot"])) + (0 if SYS.get("restarted") else 2 * 86400 + 3 * 3600)

STOP_PUMPS = lambda: None  # set by webui_server.py

def restart(delay=6):
    STOP_PUMPS()  # as main.cpp prepare_restart: running jobs stop first
    SYS["down_until"] = time.time() + delay; SYS["boot"] = time.time() + delay; SYS["restarted"] = True; ENG["until"] = 0
    SESSIONS.intersection_update(REMEMBERED)  # normal sessions live in RAM, remembered ones are stored

# Device name and host name (lgal/device_name.h)
DEVICE = {"name": "", "own": ""}
DEFAULT_HOST = "lgal-doser-e4f5"
_LATIN = {"ä": "ae", "ö": "oe", "ü": "ue", "ß": "ss", "æ": "ae"}

def slug(name):
    import unicodedata
    out, dash = "", False
    for ch in name.lower():
        s = None
        if ch.isascii() and ch.isalnum(): s = ch
        elif ch in _LATIN: s = _LATIN[ch]
        elif "\u00e0" <= ch <= "\u00ff":
            b = unicodedata.normalize("NFD", ch)[0]
            if b.isascii() and b.isalpha(): s = b
        if s is None: dash = True; continue
        if dash and out: out += "-"
        dash = False; out += s
    return out[:32].rstrip("-")

def hostname(): return DEVICE["own"] or slug(DEVICE["name"]) or DEFAULT_HOST

def device_json():
    return {"name": DEVICE["name"], "hostname": hostname(), "own_hostname": DEVICE["own"], "default_hostname": DEFAULT_HOST}

def info_json():
    return {"device": {"vendor": "LG Aquatic Life", "model": "LGAL Doser 5", "board": "d5v1", "hostname": hostname(), "mac": "AA:BB:CC:00:11:22", "setup_completed": True},
            "firmware": {"project": "lgal_doser", "version": SYS["version"], "idf": "v6.1.1", "built": "Nov  7 2026 10:00:00",
                         "partition": SYS["partition"], "ota_state": "PENDING_VERIFY" if SYS["unconfirmed"] else "VALID",
                         "last_invalid_partition": SYS["invalid"]},
            "system": {"uptime_s": uptime(), "reset_reason": "SW", "heap_free": 182000,
                       "heap_min_free": 151000, "heap_largest_block": 98000, "psram_free": 8200000, "coredump": SYS["coredump"]},
            "network": {"active": "lan", "eth_present": True, "eth_link": True, "eth_ip": "192.168.1.50", "wlan": "off", "wlan_ip": None, "ap_active": False, "ap_clients": 0},
            "time": time_json(), "language": "de", "languages": LANGUAGES, "device_name": DEVICE["name"], "links": LINKS,
            "board_rev": BOARD_REV, "eeprom_ok": True, **({"supply": {"state": supply_state(), "volts": SUPPLY_V}} if SUPPLY_V is not None else {})}
IPRE = re.compile(r"^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$")

# URL update: a ".bin" address downloads 1.6 MB in 6 s and restarts, anything else gets HTTP 404 after 2 s
OTA_FACTORY = "https://github.com/example/lgal-doser/releases/latest/download/manifest.json"
OTA = {"allow_http": False, "auto_check": True, "source": OTA_FACTORY, "beta": False,
       "t0": 0, "url": "", "http": False, "rebooted": False, "new_version": "0.5.1-dev"}
# Update source: release 0.6.0 (beta channel: 0.7.0-rc.1), last checked 3 h ago; a check takes 2 s,
# a source not ending in ".json" fails. The channel can be chosen while the source is the factory one.
REL = {"latest": "0.6.0", "checked_at": time.time() - 3 * 3600, "checking_until": 0, "error": None}
# MOCK_DEMO=1: a clean device for the screenshots of the docs (tests/e2e/screenshots.config.js):
# clock in step, no crash report, the release of version.txt (without "-rc.N") and no newer one
DEMO = os.environ.get("MOCK_DEMO") == "1"
if DEMO:
    OFFSET = 0
    _ver = open(os.path.join(os.path.dirname(__file__), "..", "..", "version.txt")).read().strip()
    SYS.update(coredump=False, version=_ver.split("-")[0])
    REL["latest"] = SYS["version"]
_FW0 = ({k: SYS[k] for k in ("coredump", "version", "partition", "invalid")}, dict(OTA), dict(REL))

def reset_firmware(rolledback=False, unconfirmed=False):
    """Tests (POST /mock/firmware): back to the firmware state at start - version, update source and
    channel, crash report; rolledback marks the other slot invalid like a failed update, unconfirmed
    is the first minute after an update"""
    SYS.update(_FW0[0], down_until=0, invalid="ota_1" if rolledback else None, unconfirmed=unconfirmed)
    OTA.update(_FW0[1]); REL.update(_FW0[2])

_TIME0 = dict(TIME)
def reset_time():
    """Tests (POST /mock/time): time zone, time server and clock as at start (10 min ahead, last
    time server sync 3 h ago)"""
    global OFFSET
    TIME.clear(); TIME.update(_TIME0, last_ntp=time.time() - 3 * 3600); OFFSET = 600

def ver_key(v):
    m = re.match(r"^v?(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z.-]+))?", v or "")
    if not m: return None
    return (int(m[1]), int(m[2]), int(m[3]), 0 if m[4] else 1, m[4] or "")

def ota_channel():
    return ("beta" if OTA["beta"] else "stable") if OTA["source"] == OTA_FACTORY else None

def ota_settings():
    return {"source": OTA["source"], "channel": ota_channel(), "auto_check": OTA["auto_check"], "allow_http": OTA["allow_http"]}

def rel_json():
    now = time.time()
    checking = now < REL["checking_until"]
    if REL["checking_until"] and not checking and REL["checked_at"] < REL["checking_until"]:  # check finished
        REL["checked_at"] = REL["checking_until"]
        REL["error"] = None if OTA["source"].endswith(".json") else ("http_status", "HTTP 404")
    REL["latest"] = SYS["version"] if DEMO else "0.7.0-rc.1" if ota_channel() == "beta" else "0.6.0"
    cur, latest = ver_key(SYS["version"]), ver_key(REL["latest"])
    j = {"source": bool(OTA["source"]), "channel": ota_channel(), "board": "d5v1", "variant": "N16R8", "current": SYS["version"], "auto_check": OTA["auto_check"],
         "checking": checking, "checked_at": int(REL["checked_at"]) if REL["checked_at"] else None,
         "latest": REL["latest"] if REL["checked_at"] else None,
         "available": bool(REL["checked_at"] and cur and latest and latest > cur)}
    if j["latest"]: j["notes"] = "https://github.com/example/lgal-doser/releases/tag/v" + REL["latest"]
    if REL["error"] and not checking: j["error"], j["detail"] = REL["error"]
    return j

def ota_status():
    if not OTA["t0"]: return {"state": "idle"}
    dt, total = time.time() - OTA["t0"], 1658880
    s = {"source": "api", "http": OTA["http"], "received": 0, "total": total}
    if OTA["url"] == "no_update": return {"state": "failed", **s, "error": "no_update", "detail": ""}
    if not OTA["url"].lower().endswith(".bin"):
        if dt < 2: return {"state": "running", **s, "received": int(dt * 30000), "total": None}
        return {"state": "failed", **s, "error": "http_status", "detail": "HTTP 404"}
    if dt < 6: return {"state": "running", **s, "received": int(total * dt / 6)}
    if OTA["rebooted"] and time.time() > OTA["rebooted"]:  # the new firmware is up
        OTA["t0"] = 0; return {"state": "idle"}
    if not OTA["rebooted"]:
        OTA["rebooted"] = time.time() + 7
        SYS["version"] = OTA["new_version"]; SYS["partition"] = "ota_1" if SYS["partition"] == "ota_0" else "ota_0"
        threading.Timer(1.0, restart).start()
    return {"state": "rebooting", **s, "received": total}

def update_refused(h):
    """As the core before every update: one at a time, and the last one has to be confirmed first"""
    if ota_status()["state"] == "running": err(h, 409, "ota_in_progress", "An update is already in progress")
    elif SYS["unconfirmed"]: err(h, 409, "ota_unconfirmed", "The last update is still being checked, try again in a minute")
    else: return False
    return True

def time_json():
    now = time.time() + OFFSET
    return {"valid": TIME["valid"], "utc": int(now) if TIME["valid"] else 0,
            "local": time.strftime("%Y-%m-%d %H:%M:%S CET", time.localtime(now)) if TIME["valid"] else "",
            "source": TIME["source"] if TIME["valid"] else "none", "last_ntp_sync": int(TIME["last_ntp"]),
            "rtc_ok": TIME["rtc_ok"], "rtc_lost": False, "timezone": TIME["timezone"], "ntp_server": TIME["ntp_server"]}

def err(h, status, code, msg="x", **extra):
    return h.send(status, {"error": dict(code=code, message=msg, **extra)})

# Failed sign-ins like lgal/auth_core.h Throttle (one client): 5 are free, then the wait doubles
# from 1 s up to 300 s; a successful sign-in resets it
THROTTLE = {"failures": 0, "until": 0}

def failed():
    THROTTLE["failures"] += 1
    n = THROTTLE["failures"] - 6
    if n >= 0: THROTTLE["until"] = time.time() + min(300, 1 << min(n, 9))

def throttled(h):
    wait = THROTTLE["until"] - time.time()
    if wait <= 0: return False
    s = max(1, int(wait + 0.999))
    h.send(429, {"error": {"code": "too_many_attempts", "message": "Too many failed attempts", "retry_after_s": s}})
    return True

def ip_ok(s): return bool(IPRE.match(s)) and all(int(x) < 256 for x in IPRE.match(s).groups())

def check_ip(part, c):
    if c.get("dhcp", True): return None
    for k in ("ip", "netmask"):
        if not ip_ok(c.get(k, "")): return part + "." + k
    for k in ("gateway", "dns1", "dns2"):
        if c.get(k) and not ip_ok(c[k]): return part + "." + k
    return None

def net_status():
    lan = NET["lan"]
    addr = ({"dhcp": True, "ip": "192.168.1.50", "netmask": "255.255.255.0", "gateway": "192.168.1.1", "dns1": "192.168.1.1", "dns2": ""}
            if lan["dhcp"] else dict(lan))
    return {"active": "lan" if NET["mode"] != "wlan" else "wlan", "mode": NET["mode"],
            "lan": {"present": True, "running": NET["mode"] != "wlan", "link": True, "ip": addr["ip"], "address": addr, "down_s": 0},
            "wlan": {"configured": bool(NET["wlan"]["ssid"]), "ssid": NET["wlan"]["ssid"], "state": "off" if NET["mode"] == "auto" else "connected",
                     "ip": "" if NET["mode"] == "auto" else "192.168.1.77", "rssi": -61,
                     "address": None if NET["mode"] == "auto" else {"dhcp": True, "ip": "192.168.1.77", "netmask": "255.255.255.0", "gateway": "192.168.1.1", "dns1": "192.168.1.1", "dns2": ""}},
            "ap": {"active": False, "clients": 0}}

def route(h, method, path, q, body):
    """True when handled"""
    if down() and path.startswith("/api/"):
        h.close_connection = True
        try: h.connection.shutdown(2)
        except OSError: pass
        return True
    import hist_mock
    h._json_body = body
    if hist_mock.route(h, method, path, q, lambda: eng_active(h)): return True
    import mqtt_mock
    if mqtt_mock.route(h, method, path, q, body): return True
    import eng_mock
    if eng_mock.route(h, method, path, q, lambda: eng_active(h)): return True
    if path == "/api/v1/system/info" and method == "GET": h.send(200, info_json()); return True
    if path == "/api/v1/system/device":
        if method == "GET": h.send(200, device_json()); return True
        if method == "PUT":
            name, own = DEVICE["name"], DEVICE["own"]
            if "name" in body:
                name = str(body["name"]).strip(" ")
                if len(name.encode()) > 32 or any(ord(c) < 32 or ord(c) == 127 for c in name) or (name and not name.strip()):
                    err(h, 400, "invalid_param", "name", field="name"); return True
            if "own_hostname" in body:
                own = str(body["own_hostname"]).strip(" ").lower()
                if own and not re.match(r"^[a-z0-9]([a-z0-9-]{0,30}[a-z0-9])?$", own):
                    err(h, 400, "invalid_param", "own_hostname", field="own_hostname"); return True
            DEVICE.update(name=name, own=own); h.send(200, device_json()); return True
    if path == "/api/v1/system/led":
        if method == "GET": h.send(200, led_json()); return True
        if method == "PUT":
            n = body.get("night")
            if not isinstance(n, dict): err(h, 400, "invalid_param", "night", field="night"); return True
            new = dict(LED)
            for k in ("start", "end"):
                if k in n:
                    if not isinstance(n[k], str) or not HM.match(n[k]): err(h, 400, "invalid_param", "night." + k, field="night." + k); return True
                    new[k] = n[k]
            if "brightness" in n:
                if not isinstance(n["brightness"], int) or not 0 <= n["brightness"] <= 100: err(h, 400, "invalid_param", "night.brightness", field="night.brightness"); return True
                new["brightness"] = n["brightness"]
            if "enabled" in n: new["enabled"] = bool(n["enabled"])
            if new["enabled"] and new["start"] == new["end"]: err(h, 400, "invalid_param", "night.end", field="night.end"); return True
            LED.update(new); h.send(200, led_json()); return True
    if path == "/api/v1/system/log" and method == "GET":
        h.send(200, ("I (1234) lgal: boot\nI (1250) net: LAN up 192.168.1.50\nW (5000) dose: pump 2 daily limit near\n" * 30).encode(), "text/plain; charset=utf-8"); return True
    if path == "/api/v1/system/coredump":
        if method == "GET":
            if not SYS["coredump"]: err(h, 404, "no_coredump", "No coredump stored"); return True
            h.send(200, b"\x7fELF-test-dump", "application/octet-stream"); return True
        if method == "DELETE": SYS["coredump"] = False; h.send(200, {"status": "deleted"}); return True
    if path == "/api/v1/system/reboot" and method == "POST": h.send(200, {"status": "rebooting"}); restart(); return True
    if path == "/api/v1/setup" and method == "GET":
        h.send(200, {"completed": SETUP["completed"], "password_set": AUTH["password_set"], "connected": True, "hostname": hostname(),
                     "urls": ["http://" + hostname() + ".local/", "http://" + net_status()["lan"]["ip"] + "/"]}); return True
    if path == "/api/v1/setup/complete" and method == "POST":
        SETUP["completed"] = True
        h.send(200, {"status": "ok", "ap_off_in_s": 20, "urls": ["http://" + hostname() + ".local/", "http://" + net_status()["lan"]["ip"] + "/"]}); return True
    if path == "/api/v1/system/factory_reset" and method == "POST":
        if body.get("password") != AUTH["password"]: err(h, 403, "wrong_password", "Wrong password"); return True
        SYS["coredump"] = False
        h.send(200, {"status": "rebooting"}); restart(); return True  # the mock keeps the rest of its state
    if path == "/api/v1/ota/settings":
        if method == "PUT":
            if ("source" in body or "allow_http" in body) and not eng_active(h):
                err(h, 403, "engineering_locked", "Engineering area is locked"); return True
            for k in ("auto_check", "allow_http"):
                if k in body and not isinstance(body[k], bool): err(h, 400, "invalid_param", k); return True
            if "source" in body:
                src = body["source"]
                if not isinstance(src, str) or (src and (len(src) > 512 or not re.match(r"^https?://[^/\s:?#][^\s]*$", src, re.I))):
                    err(h, 400, "invalid_url", "source"); return True
                if src != OTA["source"]:
                    REL.update(checked_at=0, error=None, checking_until=time.time() + 2 if src else 0)
                    OTA["beta"] = False
                OTA["source"] = src
            if "channel" in body:
                if body["channel"] not in ("stable", "beta"): err(h, 400, "invalid_param", "channel"); return True
                if not ota_channel(): err(h, 409, "no_channel", "No channel to choose (own update source)"); return True
                if (body["channel"] == "beta") != OTA["beta"]:
                    OTA["beta"] = body["channel"] == "beta"
                    REL.update(checked_at=0, error=None, checking_until=time.time() + 2)
            for k in ("auto_check", "allow_http"):
                if k in body: OTA[k] = body[k]
        h.send(200, ota_settings()); return True
    if path == "/api/v1/ota/release" and method == "GET": h.send(200, rel_json()); return True
    if path == "/api/v1/ota/release/check" and method == "POST":
        if not OTA["source"]: err(h, 400, "no_source", "No update source set"); return True
        if time.time() >= REL["checking_until"]: REL["checking_until"] = time.time() + 2
        h.send(202, {"status": "started"}); return True
    if path == "/api/v1/ota/release/install" and method == "POST":
        if not OTA["source"]: err(h, 400, "no_source", "No update source set"); return True
        if update_refused(h): return True
        if not rel_json()["available"]:
            OTA.update(t0=time.time() - 3, url="no_update", http=False, rebooted=False); h.send(202, {"status": "started"}); return True
        OTA.update(t0=time.time(), url="https://example.com/lgal_doser-d5v1-N16R8.bin", http=False, rebooted=False, new_version=REL["latest"])
        h.send(202, {"status": "started"}); return True
    if path == "/api/v1/ota/status" and method == "GET": h.send(200, ota_status()); return True
    if path == "/api/v1/ota/url" and method == "POST":
        if not eng_active(h): err(h, 403, "engineering_locked", "Engineering area is locked"); return True
        u = str(body.get("url", "")).strip()
        if not re.match(r"^https?://[^/\s:?#][^\s]*$", u, re.I) or len(u) > 512: err(h, 400, "invalid_url", "Invalid URL"); return True
        if u.lower().startswith("http://") and not OTA["allow_http"]: err(h, 400, "http_not_allowed", "Plain http is not allowed"); return True
        if update_refused(h): return True
        OTA.update(t0=time.time(), url=u, http=u.lower().startswith("http://"), rebooted=False, new_version="0.5.1-dev")
        h.send(202, {"status": "started"}); return True
    if path == "/api/v1/ota/firmware" and method == "POST":
        if update_refused(h): return True
        data = body if isinstance(body, bytes) else b""
        if len(data) < 32: err(h, 400, "file_too_short", "File too short"); return True
        if data[0] != 0xE9: err(h, 400, "not_esp_image", "Not an ESP image"); return True
        time.sleep(1.0)
        SYS["version"] = "0.5.1-dev"; SYS["partition"] = "ota_1" if SYS["partition"] == "ota_0" else "ota_0"
        h.send(200, {"status": "ok", "reboot": True}); restart(); return True
    if path == "/api/v1/auth/engineering":
        if method == "POST":
            if body.get("key") != ENGKEY: err(h, 403, "wrong_key", "Wrong engineering key"); return True
            ENG["until"] = time.time() + 15 * 60; h.send(200, {"status": "ok"}); return True
        if method == "DELETE": ENG["until"] = 0; h.send(200, {"status": "ok"}); return True
    if path == "/api/v1/system/time":
        if method == "GET": h.send(200, time_json()); return True
        if method == "PUT":
            if "timezone" in body and (not body["timezone"] or len(body["timezone"]) > 63 or not re.match(r"^[A-Za-z<]", body["timezone"])):
                err(h, 400, "invalid_param", "timezone", field="timezone"); return True
            if "ntp_server" in body and (len(body["ntp_server"]) > 63 or " " in body["ntp_server"]):
                err(h, 400, "invalid_param", "ntp_server", field="ntp_server"); return True
            if "utc" in body and not 1735689600 <= body["utc"] <= 4102444799:  # 2025..2099
                err(h, 400, "invalid_param", "utc", field="utc"); return True
            if "local" in body:
                m = re.match(r"^(\d{4}-\d{2}-\d{2})[T ](\d{2}:\d{2})(:\d{2})?$", str(body["local"]))
                try:
                    if "utc" in body or not m: raise ValueError
                    lt = time.strptime(m.group(1) + " " + m.group(2) + (m.group(3) or ":00"), "%Y-%m-%d %H:%M:%S")
                    if not 2025 <= lt.tm_year <= 2099: raise ValueError
                    body["utc"] = int(time.mktime(lt))  # mock: host time zone stands in for the device's
                except ValueError:
                    err(h, 400, "invalid_param", "local", field="local"); return True
            for k in ("timezone", "ntp_server"):
                if k in body: TIME[k] = body[k]
            if "utc" in body:
                global OFFSET
                OFFSET = body["utc"] - time.time(); TIME["valid"] = True; TIME["source"] = "manual"
            h.send(200, time_json()); return True
    if path == "/api/v1/net/status" and method == "GET": h.send(200, net_status()); return True
    if path == "/api/v1/net/settings":
        if method == "GET": h.send(200, NET); return True
        if method == "PUT":
            # as net_config::parse: what the body leaves out is kept, null or "" clears an address
            mode = body.get("mode", NET["mode"])
            if mode not in ("auto", "lan", "wlan"): err(h, 400, "invalid_param", "mode", field="mode"); return True
            def merged(part):
                c = dict(NET[part]); new = body.get(part) or {}
                for k in ("ip", "netmask", "gateway", "dns1", "dns2"):
                    if k in new: c[k] = new[k] or ""
                if "dhcp" in new: c["dhcp"] = new["dhcp"]
                return c
            lan, wlan = merged("lan"), merged("wlan")
            f = check_ip("lan", lan) or check_ip("wlan", wlan)
            if f: err(h, 400, "invalid_param", f, field=f); return True
            w = body.get("wlan") or {}
            if "password" in w and w["password"] and len(w["password"]) < 8: err(h, 400, "invalid_param", "wlan.password", field="wlan.password"); return True
            if "ssid" in w: wlan["ssid"] = w["ssid"] or ""
            pw_set = bool(w["password"]) if "password" in w else NET["wlan"]["password_set"]
            wlan["password_set"] = pw_set and bool(wlan["ssid"])  # no network, no password
            if mode == "wlan" and not wlan["ssid"]: err(h, 400, "wlan_not_configured", "Wi-Fi only needs a network"); return True
            NET.update(mode=mode, lan=lan, wlan=wlan)
            h.send(200, NET); return True
    if path == "/api/v1/net/scan":
        if method == "POST":
            if SCAN["state"] == "running": err(h, 409, "busy", "Scan already running"); return True
            SCAN.update(state="running", t=time.time()); h.send(202, {"state": "running"}); return True
        if method == "GET":
            if SCAN["state"] == "running" and time.time() - SCAN["t"] > 1.5: SCAN["state"] = "done"
            nets = [{"ssid": "HomeNet", "rssi": -58, "channel": 6, "secure": True}, {"ssid": "HomeNet-Guest", "rssi": -66, "channel": 6, "secure": True},
                    {"ssid": "Nachbar 5G", "rssi": -82, "channel": 11, "secure": True}, {"ssid": "Cafe Open", "rssi": -88, "channel": 1, "secure": False}]
            if DEMO: nets = [n for n in nets if n["ssid"] != "Nachbar 5G"]  # three networks fit the setup card
            h.send(200, {"state": SCAN["state"], "networks": nets if SCAN["state"] == "done" else []}); return True
    if path == "/api/v1/net/wlan/test":
        if method == "POST":
            f = check_ip("wlan", body)
            if f: err(h, 400, "invalid_param", f, field=f); return True
            TEST.update(state="running", t=time.time(), ok=body.get("ssid") != "Nachbar 5G" and body.get("password") != "wrongpass1")
            h.send(202, {"state": "running"}); return True
        if method == "GET":
            if TEST["state"] == "running" and time.time() - TEST["t"] > 2: TEST["state"] = "ok" if TEST["ok"] else "failed"
            r = {"state": TEST["state"]}
            if r["state"] == "ok": r["ip"] = "192.168.1.77"
            if r["state"] == "failed": r.update(reason="wrong_password", reason_id=15)
            h.send(200, r); return True
    if path == "/api/v1/system/language" and method == "GET" and down():
        return True
    if path == "/api/v1/auth/status" and method == "GET":
        h.send(200, {"logged_in": via(h) is not None, "via": via(h), "password_set": AUTH["password_set"], "setup_completed": SETUP["completed"],
                     "engineering": ENG["until"] > time.time(), "engineering_left_s": int(max(0, ENG["until"] - time.time())), "recovery": False, "device": hostname(),
                     "remember": (session_of(h) in REMEMBERED) if STRICT else AUTH.get("remember", False),
                     "remembered": len(REMEMBERED) if STRICT else int(AUTH.get("remember", False) and AUTH["session"]),
                     **({"access": key_of(h)["access"]} if via(h) == "api_key" else {})}); return True
    if path == "/api/v1/auth/password" and method == "POST":
        if AUTH["password_set"] and body.get("current") != AUTH["password"]: err(h, 403, "wrong_password", "Current password is wrong"); return True
        n = body.get("new", "")
        if len(n) < 8: err(h, 400, "password_too_short", "Password too short"); return True
        if len(n) > 64: err(h, 400, "password_too_long", "Password too long"); return True
        AUTH.update(password=n, password_set=True); h.send(200, {"status": "ok"}); return True
    if path == "/api/v1/auth/claim" and method == "POST":
        if AUTH["password_set"]: err(h, 409, "password_already_set", "An admin password is already set"); return True
        if body.get("device_password") != LABEL_PW: err(h, 403, "wrong_password", "Wrong device password"); return True
        n = body.get("new", "")
        if len(n) < 8: err(h, 400, "password_too_short", "Password too short"); return True
        if len(n) > 64: err(h, 400, "password_too_long", "Password too long"); return True
        AUTH.update(password=n, password_set=True, session=False)
        if body.get("language") in ("en", "de"): LANG_SET(body["language"])
        h.send(200, {"status": "ok"}); return True
    if path == "/api/v1/auth/recover" and method == "POST":  # the mock is never reached through the setup Wi-Fi
        err(h, 403, "recovery_unavailable", "Only via the setup Wi-Fi (hold the button for 3 s)"); return True
    if path == "/api/v1/auth/logout_all" and method == "POST":
        if not via(h) == "session": err(h, 401, "unauthorized", "Login required"); return True
        SESSIONS.clear(); REMEMBERED.clear(); AUTH.update(session=False, remember=False)
        h.send(200, {"status": "ok"}, headers=[("Set-Cookie", "lgal_session=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0")]); return True
    if path == "/api/v1/auth/logout" and method == "POST":
        if STRICT: SESSIONS.discard(session_of(h)); REMEMBERED.discard(session_of(h))
        else: AUTH.update(session=False, remember=False)
        h.send(200, {"status": "ok"}, headers=[("Set-Cookie", "lgal_session=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0")]); return True
    if path == "/api/v1/auth/login" and method == "POST":
        if not AUTH["password_set"]: err(h, 409, "password_not_set", "Choose the admin password in the setup first"); return True
        if throttled(h): return True
        if body.get("password") != AUTH["password"]: failed(); err(h, 403, "wrong_password", "Wrong password"); return True
        THROTTLE.update(failures=0, until=0)
        remember = body.get("remember") is True
        AUTH.update(session=True, remember=remember)
        cookie = []
        if STRICT:
            t = secrets.token_hex(16); SESSIONS.add(t)
            if remember: REMEMBERED.add(t)
            age = "; Max-Age=7776000" if remember else ""  # 90 days, like the firmware
            cookie = [("Set-Cookie", f"lgal_session={t}; Path=/; HttpOnly; SameSite=Lax{age}")]
        h.send(200, {"status": "ok", "password_set": AUTH["password_set"]}, headers=cookie); return True
    if path == "/api/v1/auth/keys":
        # managing keys needs a session, an API key cannot list or make keys (auth.cpp)
        if STRICT and not session_of(h): err(h, 401, "unauthorized", "Login required"); return True
        if method == "GET": h.send(200, {"max": MAX_KEYS, "keys": [{k: v for k, v in x.items() if k != "token"} for x in KEYS]}); return True
        if method == "POST":
            name, access = (body.get("name") or "").strip(), body.get("access") or "control"
            if not name or len(name) > 23: err(h, 400, "invalid_param", "name (1..23 characters)"); return True
            if access not in ACCESS: err(h, 400, "invalid_param", "access=read|control|full"); return True
            if len(KEYS) >= MAX_KEYS: err(h, 409, "too_many_keys", "All key slots are in use"); return True
            slot = min(set(range(1, MAX_KEYS + 1)) - {k["slot"] for k in KEYS})
            token = "lgal_test_" + secrets.token_hex(16)
            KEYS.append({"slot": slot, "name": name, "access": access, "created": int(time.time()), "token": token}); KEYS.sort(key=lambda k: k["slot"])
            h.send(200, {"slot": slot, "name": name, "access": access, "key": token}); return True
        if method == "DELETE":
            s = params.whole(q, "slot", 1, MAX_KEYS, params.REQUIRED)
            KEYS[:] = [k for k in KEYS if k["slot"] != s]; h.send(200, {"status": "ok"}); return True
    return False
