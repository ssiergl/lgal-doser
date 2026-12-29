# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# Contract between the firmware, the web pages and the mock (tools/mock): the end-to-end tests run
# against the mock only, so a mock that drifts from the firmware lets them pass while the device
# fails. These tests read the routes, field names and error codes from the firmware sources and
# check the pages and the mock against them:
#   - every API path and method the pages call exists in the firmware,
#   - the mock answers every firmware route (not its "no such route" fallback),
#   - the mock knows no API path the firmware does not have,
#   - every field the mock answers and every error code it sends is a name the firmware uses,
#   - both refuse malformed optional parameters instead of ignoring them,
#   - every API route asks for the sign-in, and both want the same access of an API key for it.
# The check of the names is loose on purpose (the name occurs in the firmware as a string), but it
# catches a renamed or invented field. The WebSocket (/api/v1/ws) gets the same check for its status frame and
# its replies, and the reply shape of ws.cpp (an "error" reply without the id for a broken message).
import base64
import contextlib
import http.cookiejar
import json
import os
import pathlib
import re
import socket
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.request

import pytest

ROOT = pathlib.Path(__file__).resolve().parents[2]
MOCK = ROOT / "tools" / "mock"


def _read(paths):
    return "\n".join(p.read_text(encoding="utf-8", errors="replace") for p in paths)


# Firmware sources without the web files (they are the other side of the contract) and without the
# tests of the core (its build check has a route of its own)
SOURCES = [p for d in ("components", "main") for p in sorted((ROOT / d).rglob("*"))
           if p.suffix in (".cpp", ".h", ".c") and not {"www", "tests"} & set(p.relative_to(ROOT).parts)]
FIRMWARE = _read(SOURCES)
PAGES = _read(p for d in ("components/webui/www", "components/lgal_core/www")
              for p in sorted((ROOT / d).rglob("*"))
              if p.suffix in (".js", ".html") and "vendor" not in p.parts)
MOCKS = {p.name: p.read_text(encoding="utf-8") for p in sorted(MOCK.glob("*.py"))}

# http::route(server, "/path", HTTP_GET, fn) and reg(server, ...); the two raw handlers set uri/method/handler
ROUTE = re.compile(r'\b(?:route|reg)\(\s*server,\s*"([^"]+)",\s*HTTP_([A-Z]+),\s*(\w+)|'
                   r'\.uri\s*=\s*"([^"]+)";\s*\w+\.method\s*=\s*HTTP_([A-Z]+);\s*\w+\.handler\s*=\s*(\w+)')


def _routes(text):
    """(path, method, handler) of every route a source file registers"""
    return [m[:3] if m[0] else m[3:] for m in ROUTE.findall(text)]


ROUTES = {(path, method) for path, method, _ in _routes(FIRMWARE)}
PATHS = {p for p, _ in ROUTES}
# Every name in quotes, also inside printf formats (\"heap_free\":%u)
NAMES = set(re.findall(r'\\?"([A-Za-z0-9_]+)\\?"', FIRMWARE))


def test_firmware_routes_found():
    # guards the patterns above: when the firmware registers routes differently, they find nothing
    assert len(ROUTES) > 80
    assert {("/api/v1/ws", "GET"), ("/api/v1/ota/firmware", "POST"), ("/ui/*", "GET")} <= ROUTES


def test_pages_call_firmware_routes():
    # the pages name the API relative to their start page ("api/v1/...": also behind a proxy path)
    paths = {"/" + p for p in re.findall(r"""['"`](api/v1/[^'"`?$\s]*)""", PAGES)}
    assert len(paths) > 50
    assert sorted(paths - PATHS) == []
    calls = {(m, "/" + p) for m, p in re.findall(r"""\(\s*'(GET|PUT|POST|DELETE)',\s*['"`](api/v1/[^'"`?$\s]*)""", PAGES)}
    assert len(calls) > 50
    assert sorted((p, m) for m, p in calls if (p, m) not in ROUTES) == []


def test_pages_use_relative_paths():
    """No page names an address from the root ("/api/...", "/ui/...", "/login"): behind a proxy path
    (Home Assistant) that would leave the device"""
    absolute = re.findall(r"""['"`(]/(?:api|ui|login|setup|recovery|flags\.js|i18n\.js)\b[^'"`)\s]*""", PAGES)
    assert absolute == []


def test_mock_paths_exist_in_firmware():
    found = {(name, p) for name, text in MOCKS.items()
             for p in re.findall(r'"(/api/v1/[^"?\s]*)', text)}
    # a path ending in "/" is a prefix (startswith)
    wrong = sorted((name, p) for name, p in found
                   if not (p in PATHS or p.endswith("/") and any(q.startswith(p) for q in PATHS)))
    assert wrong == []


def test_mock_error_codes_exist_in_firmware():
    codes = set()
    for name, text in MOCKS.items():
        for c in re.findall(r'\b_?err\(\s*(?:h|self),\s*(?:\d+,\s*)?(?:code=)?"([a-z_]+)"', text):
            codes.add((name, c))
        for c in re.findall(r'"code":\s*"([a-z_]+)"', text):
            codes.add((name, c))
    assert len(codes) > 30
    # "supply_" + state: a prefix
    wrong = sorted((name, c) for name, c in codes
                   if not (c in NAMES or c.endswith("_") and any(n.startswith(c) for n in NAMES)))
    assert wrong == []


def test_firmware_refuses_malformed_optional_parameters():
    """http::query_str/-int/-decimal answer "no" for a missing parameter and for a malformed one alike,
    so they are for the required ones, where both are refused: every call is checked with "!". An
    optional one is read with http::optional_*, or a typing error would pass as "not given"."""
    calls = re.findall(r"(\S*)http::query_(?:str|int|decimal)\(", FIRMWARE)
    assert len(calls) > 10
    assert [c for c in calls if not c.endswith("!")] == []
    assert len(re.findall(r"http::optional_(?:str|int|decimal|word)\(", FIRMWARE)) > 40


# --- What an API key may do -----------------------------------------------------------------------

# These look at the session themselves (auth.cpp) or answer everybody; the WebSocket has a test of its own
OWN_CHECK = {("/api/v1/system/language", "GET"), ("/api/v1/ws", "GET")}


def _check_of(text, handler):
    """The check a handler makes first, also through a helper of its file it hands the request to:
    "" (http::authorize), "_full" or "_engineering"; None without one"""
    head = re.search(rf"^(?:\w+ )+{handler}\(httpd_req_t\* req\b[^)]*\) \{{", text, re.M)
    if not head:
        return None
    line = text[head.end():text.index("\n", head.end())]
    code = line if line.endswith("}") else text[head.end():text.index("\n}", head.end())]
    for name, end in re.findall(r"\b(\w+?)(_full|_engineering)?\(req\b", code):
        found = end if name == "authorize" else _check_of(text, name + end) if name + end != handler else None
        if found is not None:
            return found
    return None


def _needs():
    """(path, method) of the API -> access a key needs for it, None without a check"""
    needs = {}
    for text in (p.read_text(encoding="utf-8", errors="replace") for p in SOURCES):
        for path, method, handler in _routes(text):
            if path.startswith("/api/"):
                check = _check_of(text, handler)
                needs[path, method] = (None if check is None else "full" if check
                                       else "read" if method == "GET" else "control")
    return needs


def test_every_api_route_asks_for_the_sign_in():
    needs = _needs()
    assert needs.keys() == {r for r in ROUTES if r[0].startswith("/api/")}
    assert {r for r, access in needs.items() if access is None and not r[0].startswith("/api/v1/auth/")} == OWN_CHECK
    # one of each kind, or the search above finds the wrong lines
    assert needs["/api/v1/pumps", "GET"] == "read" and needs["/api/v1/pumps/drain", "POST"] == "control"
    assert needs["/api/v1/mqtt", "PUT"] == "full" and needs["/api/v1/hw/status", "GET"] == "full"


def test_mock_refuses_keys_like_the_firmware(monkeypatch):
    monkeypatch.syspath_prepend(str(MOCK))
    import sys_mock
    monkeypatch.setattr(sys_mock, "via", lambda h: "api_key")
    wrong = []
    for (path, method), need in _needs().items():
        for access in sys_mock.ACCESS:
            monkeypatch.setattr(sys_mock, "key_of", lambda h, access=access: {"access": access})
            refused = sys_mock.key_refused(None, method, path)
            if need and refused != (sys_mock.ACCESS.index(access) < sys_mock.ACCESS.index(need)):
                wrong.append(f"{method} {path}: a key for {access} is {'refused' if refused else 'accepted'}, it needs {need}")
    assert wrong == []


# --- The mock as it runs --------------------------------------------------------------------------

def _free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def _key(pattern):
    m = re.search(pattern, MOCKS["sys_mock.py"])
    assert m, f"sys_mock.py no longer matches {pattern}"
    return m[1]


class Client:
    def __init__(self, port):
        self.base = f"http://127.0.0.1:{port}"
        self.port = port
        self.jar = http.cookiejar.CookieJar()
        self.op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(self.jar))

    def login(self):
        status, _, _ = self.call("POST", "/api/v1/auth/login", {"password": _key(r'AUTH = \{"password": "([^"]+)"')})
        assert status == 200

    def call(self, method, path, body=None, ctype="application/json", headers=None):
        data = body if isinstance(body, bytes) else None if body is None else json.dumps(body).encode()
        req = urllib.request.Request(self.base + path, method=method, data=data, headers={"Content-Type": ctype, **(headers or {})})
        try:
            with self.op.open(req, timeout=10) as r:
                return r.status, dict(r.headers), r.read()
        except urllib.error.HTTPError as e:
            return e.code, dict(e.headers), e.read()


@contextlib.contextmanager
def running_mock(**env):
    """The mock with these settings (MOCK_...) as a process of its own; gives a signed-in client. Board
    1.1: the answers include the 24 V supply fields as well."""
    port = _free_port()
    proc = subprocess.Popen([sys.executable, str(MOCK / "webui_server.py"), str(ROOT), str(port)],
                            env=dict(os.environ, MOCK_BOARD_REV="1.1", **env),
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    c = Client(port)
    try:
        for _ in range(100):
            try:
                c.call("GET", "/api/v1/auth/status")
                break
            except OSError:
                time.sleep(0.1)
        c.login()
        yield c
    finally:
        proc.terminate()
        proc.wait(10)


@pytest.fixture(scope="module")
def mock():
    with running_mock() as c:
        status, _, _ = c.call("POST", "/api/v1/auth/engineering", {"key": _key(r'ENGKEY = "([^"]+)"')})
        assert status == 200
        yield c


class WebSocket:
    """Just enough of RFC 6455 for text frames: masked frames out, unmasked frames in."""

    def __init__(self, client, headers=None):
        self.s = socket.create_connection(("127.0.0.1", client.port), timeout=5)
        cookie = "; ".join(f"{c.name}={c.value}" for c in client.jar)
        more = "".join(f"{k}: {v}\r\n" for k, v in (headers or {}).items())
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall((f"GET /api/v1/ws HTTP/1.1\r\nHost: 127.0.0.1:{client.port}\r\nUpgrade: websocket\r\n"
                        f"Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n"
                        f"Cookie: {cookie}\r\n{more}\r\n").encode())
        head = b""
        while b"\r\n\r\n" not in head:
            head += self.s.recv(1)
        assert head.startswith(b"HTTP/1.1 101"), head

    def _exact(self, n):
        buf = b""
        while len(buf) < n:
            c = self.s.recv(n - len(buf))
            assert c, "connection closed"
            buf += c
        return buf

    def send(self, text):
        b, mask = text.encode(), os.urandom(4)
        n = len(b)
        head = bytes([0x81, 0x80 | n]) if n < 126 else bytes([0x81, 0xFE]) + struct.pack(">H", n)
        self.s.sendall(head + mask + bytes(c ^ mask[i % 4] for i, c in enumerate(b)))

    def recv(self, skip_status=True):
        while True:
            b0, b1 = self._exact(2)
            n = b1 & 127
            if n == 126:
                n = struct.unpack(">H", self._exact(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", self._exact(8))[0]
            m = json.loads(self._exact(n))
            if not (skip_status and m.get("type") == "status"):
                return m

    def close(self):
        self.s.close()


def _unknown_fields(value):
    found = set()
    _fields(value, found)
    return sorted(f"{k} ({where})" for k, where in found if k not in NAMES and not k.isdigit())


def test_websocket_frames(mock):
    ws = WebSocket(mock)
    try:
        # the first frame is the status, with the head ws_core.cpp writes
        hello = ws.recv(skip_status=False)
        assert hello["type"] == "status"
        assert {"seq", "utc", "time_valid"} <= hello.keys()
        assert _unknown_fields(hello) == []
        replies = []
        for msg in ({"type": "ping", "id": 1},
                    {"type": "prime", "id": 2, "pump": 9, "action": "start"},
                    {"type": "prime", "id": 3, "pump": 1, "action": "start", "tier": 1},
                    {"type": "prime", "id": 4, "pump": 1, "action": "stop"},
                    {"type": "prime", "id": 5, "pump": 1, "action": "spin"},
                    {"type": "drain", "id": 7, "pump": 1, "action": "stop"},
                    {"type": "dance", "id": 6}):
            ws.send(json.dumps(msg))
            replies.append(ws.recv())
        ws.send("{not json")
        replies.append(ws.recv())
    finally:
        ws.close()
    assert replies == [
        {"type": "ping", "id": 1, "ok": True},
        {"type": "prime", "id": 2, "ok": False, "error": "invalid_param"},
        {"type": "prime", "id": 3, "ok": False, "error": "invalid_param"},
        {"type": "prime", "id": 4, "pump": 1, "action": "stop", "ok": False, "error": "not_priming"},
        {"type": "prime", "id": 5, "pump": 1, "action": "spin", "ok": False, "error": "invalid_param"},
        {"type": "drain", "id": 7, "pump": 1, "action": "stop", "ok": False, "error": "not_draining"},
        {"type": "error", "ok": False, "error": "unknown_type"},
        {"type": "error", "ok": False, "error": "invalid_json"},
    ]
    assert [f for r in replies for f in _unknown_fields(r)] == []
    assert sorted({r["error"] for r in replies if "error" in r} - NAMES) == []


def test_access_of_api_keys():
    with running_mock(MOCK_STRICT_AUTH="1") as browser:
        def create(**access):
            status, _, body = browser.call("POST", "/api/v1/auth/keys", {"name": "test", **access})
            return status, json.loads(body)
        status, body = create(access="all")
        assert status == 400 and body["error"]["code"] == "invalid_param"
        keys = {}
        for access in ("read", "control", "full"):
            status, body = create(**({} if access == "control" else {"access": access}))  # control is the default
            assert (status, body["access"]) == (200, access)
            keys[access] = {"X-API-Key": body["key"]}
        listed = json.loads(browser.call("GET", "/api/v1/auth/keys")[2])["keys"]
        assert [k["access"] for k in listed if k["name"] == "test"] == ["read", "control", "full"]

        app = Client(browser.port)  # without the session, which would count before the key

        def ask(access, method, path, body=None, **headers):
            status, _, answer = app.call(method, "/api/v1/" + path, body, headers={**keys[access], **headers})
            return status if status < 400 else json.loads(answer)["error"]["code"]
        for access in keys:
            assert json.loads(app.call("GET", "/api/v1/auth/status", headers=keys[access])[2])["access"] == access
            assert ask(access, "GET", "pumps") == 200
        eng = {"X-Engineering-Key": _key(r'ENGKEY = "([^"]+)"')}
        no = "key_not_allowed"
        assert ask("read", "POST", "pumps/dose?pump=3&ml=1", {}) == no
        assert ask("control", "POST", "pumps/dose?pump=3&ml=1", {}) == 200
        assert ask("control", "POST", "pumps/stop?pump=3", {}) == 200
        assert [ask(a, "PUT", "mqtt", {}) for a in keys] == [no, no, 200]
        assert [ask(a, "GET", "hw/status") for a in keys] == [no, no, "engineering_locked"]
        assert [ask(a, "GET", "hw/status", **eng) for a in keys] == [no, no, 200]

        # over the WebSocket a key that only reads gets the live values, but cannot move a pump
        for access, answer in (("read", no), ("control", "not_priming")):
            ws = WebSocket(app, keys[access])
            try:
                assert ws.recv(skip_status=False)["type"] == "status"
                ws.send('{"type":"ping","id":1}')
                assert ws.recv() == {"type": "ping", "id": 1, "ok": True}
                ws.send('{"type":"prime","id":2,"pump":1,"action":"stop"}')
                reply = ws.recv()
                assert (reply["type"], reply["id"], reply["ok"], reply["error"]) == ("prime", 2, False, answer)
            finally:
                ws.close()


def test_rest_priming(mock):
    # the page primes over REST when the WebSocket is down: start, heartbeat, stop
    def prime(action):
        status, _, body = mock.call("POST", f"/api/v1/pumps/prime?pump=1&action={action}", {})
        return status, json.loads(body or b"{}")
    status, body = prime("beat")
    assert status == 409 and body["error"]["code"] == "not_priming"
    assert prime("stop")[0] == 200  # nothing to stop: answers ok, as on the device
    assert prime("start")[0] == 200
    assert prime("beat")[0] == 200
    assert prime("stop")[0] == 200
    assert mock.call("POST", "/api/v1/pumps/prime?pump=9&action=start", {})[0] == 400
    # the stop ends priming only: one that comes after the device ended priming leaves a dose
    # that started since alone (pump 3: no lock time rule)
    assert mock.call("POST", "/api/v1/pumps/dose?pump=3&ml=2", {})[0] == 200
    assert mock.call("POST", "/api/v1/pumps/prime?pump=3&action=stop", {})[0] == 200
    assert json.loads(mock.call("GET", "/api/v1/pumps")[2])["pumps"][2]["activity"] == "dosing"
    assert mock.call("POST", "/api/v1/pumps/stop?pump=3", {})[0] == 200
    # one pump at a time, as in the web UI: no "all"
    assert mock.call("POST", "/api/v1/pumps/stop?pump=0", {})[0] == 400


def test_rest_draining(mock):
    # draining runs like priming; a beat or stop of priming leaves it alone
    def call(path, action):
        return mock.call("POST", f"/api/v1/pumps/{path}?pump=5&action={action}", {})[0]
    def activity():
        return json.loads(mock.call("GET", "/api/v1/pumps")[2])["pumps"][4]["activity"]
    assert call("drain", "beat") == 409  # not_draining
    assert call("drain", "start") == 200
    assert call("drain", "beat") == 200
    assert call("prime", "start") == 409  # pump_busy
    assert call("prime", "beat") == 409  # not_priming
    assert call("prime", "stop") == 200  # nothing of its own to stop
    assert activity() == "draining"
    time.sleep(0.2)
    assert call("drain", "stop") == 200
    assert activity() == "idle"
    assert call("prime", "start") == 200
    time.sleep(0.2)
    assert call("prime", "stop") == 200


def test_speed_only_for_a_dose(mock):
    # as in the web UI: filling, emptying and calibrating run at the pump's speed and refuse a tier
    for path in ("prime", "drain", "calibrate"):
        assert mock.call("POST", f"/api/v1/pumps/{path}?pump=5&action=start&tier=1", {})[0] == 400
    # a manual dose takes one, but no invalid one (it used to run at the pump's speed then)
    for tier in ("3", "-1", "x"):
        assert mock.call("POST", f"/api/v1/pumps/dose?pump=5&ml=1&tier={tier}", {})[0] == 400
    assert json.loads(mock.call("GET", "/api/v1/pumps")[2])["pumps"][4]["activity"] == "idle"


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


def test_mock_refuses_malformed_optional_parameters(mock):
    def state():
        pumps = json.loads(mock.call("GET", "/api/v1/pumps")[2])["pumps"]
        paths = ("/api/v1/engineering/dosing", "/api/v1/engineering/scheduler")
        return [(p["name"], p["mode"], p["activity"], p["daily"]["limit_ml"], p["container"], p["tube"], p["direction"])
                for p in pumps] + [json.loads(mock.call("GET", p)[2]) for p in paths]
    before, wrong = state(), []
    for request, queries in REFUSED.items():
        method, path = request.split(" ")
        for q in queries:
            status, _, body = mock.call(method, path + ("&" if "?" in path else "?") + q, {} if method == "POST" else None)
            if status != 400 or json.loads(body)["error"]["code"] != "invalid_param":
                wrong.append(f"{request} {q} -> {status}")
    assert wrong == []
    assert state() == before  # a refused request changes nothing


def test_thresholds_checked_on_change(mock):
    # new service values can put the alarm threshold of a pump above its own warning one: its other
    # settings stay usable, the thresholds only change to a valid pair
    def post(path):
        return mock.call("POST", "/api/v1/" + path, {})[0]
    assert post("pumps/settings?pump=5&warn_days=5") == 200
    assert post("engineering/dosing?warn_days=10&low_days=8") == 200
    assert post("pumps/settings?pump=5&daily_limit_ml=6") == 200
    assert post("pumps/settings?pump=5&daily_limit_ml=6&warn_days=6") == 400
    assert post("pumps/settings?pump=5&daily_limit_ml=5&warn_days=0") == 200
    assert post("engineering/dosing?warn_days=7&low_days=4") == 200


def test_min_dose_fits_saved_plans(mock):
    # a higher minimum dose that a saved plan has smaller doses than is refused, naming the pump; nothing changes
    def post(q):
        status, _, body = mock.call("POST", "/api/v1/engineering/dosing?" + q, {})
        return status, json.loads(body)
    plan = {"kind": "times", "times": [{"time": "08:00", "ml": 3}, {"time": "20:00", "ml": 0.5}]}
    before = json.loads(mock.call("GET", "/api/v1/pumps/schedule?pump=4")[2])
    assert mock.call("PUT", "/api/v1/pumps/schedule?pump=4", plan)[0] == 200
    status, body = post("min_dose_ml=0.6&prime_max_s=61")
    assert status == 409 and body["error"]["code"] == "dose_too_small"
    assert (body["error"]["pump"], body["error"]["entry"]) == (4, 2)
    eng = json.loads(mock.call("GET", "/api/v1/engineering/dosing")[2])
    assert eng["min_dose_ml"] == 0.02 and eng["prime_max_s"] != 61
    assert post("min_dose_ml=0.5")[0] == 200
    plan["times"][1]["ml"] = 0.4  # and the other way round
    assert mock.call("PUT", "/api/v1/pumps/schedule?pump=4", plan)[0] == 400
    assert mock.call("PUT", "/api/v1/pumps/schedule?pump=4", before)[0] == 200
    assert post("min_dose_ml=0.02")[0] == 200


def test_speeds_fit_microsteps(mock):
    # the step clocks have an end: refused is what a pump cannot reach, with its highest speed, either way
    def post(path):
        status, _, body = mock.call("POST", "/api/v1/" + path, {})
        return status, json.loads(body).get("error")
    status, err = post("hw/pump/config?pump=3&microsteps=256")
    assert (status, err["code"], err["pump"], err["max_rpm"]) == (409, "speed_too_high", 3, 117)
    assert post("hw/pump/config?pump=3&microsteps=64")[0] == 200
    status, err = post("engineering/dosing?tier3_rpm=500&prime_max_s=61")
    assert (status, err["code"], err["pump"], err["max_rpm"]) == (409, "speed_too_high", 3, 468)
    eng = json.loads(mock.call("GET", "/api/v1/engineering/dosing")[2])
    assert eng["tier_rpm"] == [100, 200, 300] and eng["prime_max_s"] != 61
    hw = json.loads(mock.call("GET", "/api/v1/hw/status")[2])
    assert [p["config"]["max_sps"] for p in hw["pumps"]] == [32000, 32000, 100000, 32000, 32000]
    assert post("hw/pump/config?pump=3&microsteps=16")[0] == 200
    assert post("engineering/dosing?tier3_rpm=600")[0] == 200
    assert post("engineering/dosing?tier3_rpm=300")[0] == 200


def test_boost_preview(mock):
    # before a boost starts, the page asks how many scheduled doses its window holds and when it ends
    def preview(q):
        status, _, body = mock.call("GET", "/api/v1/pumps/boost?" + q)
        return status, json.loads(body)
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
    pumps = json.loads(mock.call("GET", "/api/v1/schedule/status")[2])["pumps"]
    assert pumps[0]["plan"] == {"every_day": True, "day_ml": 60.0, "day_doses": 12}
    assert pumps[2]["plan"] == {"every_day": False, "day_ml": 7.5, "day_doses": 2}
    assert pumps[3]["plan"] is None


# Routes that end the session or restart the device go last (the mock then is "down" for a few
# seconds, so the reboot is the very last); the routes after a sign-out need a new sign-in
# (RELOGIN); the WebSocket needs an upgrade
LAST = [("/api/v1/auth/engineering", "DELETE"), ("/api/v1/system/factory_reset", "POST"),
        ("/api/v1/auth/logout_all", "POST"), ("/api/v1/auth/logout", "POST"), ("/api/v1/system/reboot", "POST")]
RELOGIN = {("/api/v1/auth/logout", "POST"), ("/api/v1/system/reboot", "POST")}
SKIP = {("/api/v1/ws", "GET")}
QUERY = {"/api/v1/pumps/schedule": "?pump=1", "/api/v1/pumps/boost": "?pump=1&days=3", "/api/v1/hw/tmc": "?pump=1"}


def _probe_order():
    rest = sorted(r for r in ROUTES if r not in SKIP and r not in LAST)
    return rest + [r for r in LAST if r in ROUTES]


def _fields(value, out, where=""):
    if isinstance(value, dict):
        for k, v in value.items():
            out.add((k, where or "/"))
            _fields(v, out, f"{where}.{k}")
    elif isinstance(value, list):
        for v in value:
            _fields(v, out, where + "[]")


def test_mock_answers_firmware_routes(mock):
    unknown, fields = [], {}
    for path, method in _probe_order():
        url = "/ui/app.js" if path == "/ui/*" else path + QUERY.get(path, "")
        if (path, method) in RELOGIN:
            mock.login()
        try:
            if path == "/api/v1/ota/firmware":
                status, headers, body = mock.call(method, url, b"\0" * 64, "application/octet-stream")
            elif path == "/api/v1/mqtt/ca" and method == "PUT":
                status, headers, body = mock.call(method, url, b"x", "text/plain")
            else:
                status, headers, body = mock.call(method, url, {} if method in ("POST", "PUT") else None)
        except OSError as e:  # the mock broke off (an error in the mock)
            unknown.append(f"{method} {path} -> {e}")
            continue
        if headers.get("X-Mock-No-Route") or status == 401:
            unknown.append(f"{method} {path} -> {status}")
            continue
        if headers.get("Content-Type", "").startswith("application/json"):
            found = set()
            _fields(json.loads(body), found)
            for k, where in found:
                if k not in NAMES and not k.isdigit():
                    fields.setdefault(f"{method} {path}", []).append(f"{k} ({where})")
    # field names the firmware never writes
    wrong = [f"{r}: {', '.join(sorted(f))}" for r, f in sorted(fields.items())]
    assert not unknown and not wrong, "\n".join(["the mock does not answer:", *unknown, "fields not in the firmware:", *wrong])
