#!/usr/bin/env python3
"""Drives thuthi_browser_views with a real mouse and keyboard (Linux/X11).

Each test gets its own Xvfb display, window manager, profile and sockets, so it
neither sees nor disturbs a browser that is already running.

  tests/ui_test.py [--binary PATH] [--jobs N] [name ...]

Needs: Xvfb, xdotool, xfwm4, xwininfo, dbus-run-session.
"""
import argparse
import base64
import concurrent.futures
import http.client
import http.server
import json
import os
import pathlib
import random
import shutil
import signal
import socket
import subprocess
import tempfile
import threading
import time
import traceback

ROOT = pathlib.Path(__file__).resolve().parent.parent
BINARY = ROOT / "build/host/poc/Release/thuthi_browser_views"

PAGES = {
    "/a.html": "<title>a</title><h1>a</h1>",
    "/b.html": "<title>b</title><h1>b</h1>",
    # The title mirrors what the page received.
    "/type.html": "<title>type</title><input id=i autofocus style='width:900px'>"
                  "<p>apple banana apple</p>"
                  "<script>i.oninput=()=>document.title='v:'+i.value</script>",
    "/size.html": "<title>size</title><body><script>"
                  "const f=()=>document.title=[innerHeight,Math.round(devicePixelRatio*100)];"
                  "f();onresize=f</script>",
    "/pop.html": "<title>pop</title><style>body{margin:0}a,button{display:block;width:300px;"
                 "height:50px;margin:0 0 10px}</style>"
                 "<a href=b.html target=_blank>blank</a>"
                 "<button onclick=\"window.open('child.html')\">open</button>"
                 "<button onclick=\"navigator.geolocation.getCurrentPosition(()=>0,"
                 "e=>document.title='geo:'+e.code)\">geo</button>"
                 "<a href=file.bin download>download</a>"
                 "<a href=slow.bin download>slow</a>",
    "/login.html": "<title>welcome</title>",
    "/moves.html": "<title>moves</title><script>"
                   "setTimeout(()=>history.replaceState(0,'','?moved'),1500)</script>",
    "/saves.html": "<title>saves</title><input id=i autofocus><a id=a href=file.bin download></a>"
                   "<script>i.oninput=()=>{document.title='v:'+i.value;"
                   "if(i.value=='abc')a.click()};"
                   "if(location.search)setTimeout(()=>a.click(),2000)</script>",
    "/asks.html": "<title>asks</title><input id=i autofocus><script>let g='-';"
                  "const f=()=>document.title=g+i.value;i.oninput=f;i.onkeydown=e=>{"
                  "if(i.value=='abc')navigator.geolocation.getCurrentPosition("
                  "()=>{g='yes';f()},e=>{g='no';f()})}</script>",
    "/child.html": "<title>child</title><body onclick='window.close()'>"
                   "<script>document.title='child:'+(opener?'opener':'none')</script>",
    "/autopop.html": "<title>autopop</title><script>"
                     "setTimeout(()=>{if(!window.open('child.html'))document.title='blocked'},500)"
                     "</script>",
    "/alive.html": "<title>alive</title><script>"
                   "setInterval(()=>fetch('/ping'+location.search),200)</script>",
}
PINGS = {}
SHOTS = None


class Pages(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        path = self.path.split("?")[0]
        if path == "/slow.bin":
            return self.slow_file()
        if path == "/login.html" and self.headers.get("Authorization") != \
                "Basic " + base64.b64encode(b"me:pw 1").decode():
            self.send_response(401)
            self.send_header("WWW-Authenticate", 'Basic realm="here"')
            self.send_header("Content-Length", "6")
            self.end_headers()
            return self.wfile.write(b"locked")
        if path == "/ping":
            PINGS[self.path] = time.monotonic()
        body = b"x" * 300000 if path == "/file.bin" else PAGES.get(path, "").encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream"
                         if path == "/file.bin" else "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        try:
            self.wfile.write(body)
        except OSError:
            pass  # the page is gone already

    def slow_file(self):
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", "1000000")
        self.end_headers()
        try:
            for _ in range(100):
                self.wfile.write(b"x" * 10000)
                time.sleep(.2)
        except OSError:
            pass  # cancelled

    def log_message(self, *args):
        pass


class UnixConnection(http.client.HTTPConnection):
    def __init__(self, path):
        super().__init__("localhost", timeout=5)
        self.path = path

    def connect(self):
        self.sock = socket.socket(socket.AF_UNIX)
        self.sock.settimeout(5)
        self.sock.connect(self.path)


class Cdp:
    """The least of a DevTools client: enough to stand in for an agent."""

    def __init__(self, path):
        self.socket = socket.socket(socket.AF_UNIX)
        self.socket.settimeout(5)
        self.socket.connect(path)
        self.socket.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\n"
                            b"Connection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
                            b"Sec-WebSocket-Key: AAAAAAAAAAAAAAAAAAAAAA==\r\n\r\n")
        self.file = self.socket.makefile("rb")
        while self.file.readline().strip():
            pass
        self.id = 0

    def read(self):
        size = self.file.read(2)[1] & 127
        if size > 125:
            size = int.from_bytes(self.file.read(2 if size == 126 else 8), "big")
        return json.loads(self.file.read(size))

    def call(self, method, **params):
        self.id += 1
        data = json.dumps({"id": self.id, "method": method, "params": params}).encode()
        size = bytes([128 | len(data)]) if len(data) < 126 else \
            bytes([128 | 126]) + len(data).to_bytes(2, "big")
        self.socket.sendall(b"\x81" + size + bytes(4) + data)  # masked with zeros
        while (answer := self.read()).get("id") != self.id:
            pass
        assert "error" not in answer, answer
        return answer["result"]

    def event(self, method):
        while (event := self.read()).get("method") != method:
            pass
        return event["params"]


class Browser:
    """One browser in its own display. Window is 1200x800 at (100, 50)."""

    running = set()

    def __init__(self, binary, web, urls, env={}):
        self.binary, self.web = binary, web
        self.helpers, self.process = [], None
        Browser.running.add(self)
        try:
            self.set_up(urls, env)
        except BaseException:
            self.close()
            raise

    def set_up(self, urls, env):
        self.dir = pathlib.Path(tempfile.mkdtemp(prefix="thb-ui-"))
        while True:
            self.display = random.randint(3000, 9000)
            if not os.path.exists(f"/tmp/.X11-unix/X{self.display}"):
                break
        self.env = dict(
            os.environ, DISPLAY=f":{self.display}", HOME=str(self.dir),
            DBUS_SESSION_BUS_ADDRESS="disabled:",
            XDG_DATA_HOME=str(self.dir / ".local/share"),
            CB_CONTROL_SOCKET=str(self.dir / "ctl"), CB_CDP_SOCKET=str(self.dir / "cdp"),
            PATH=f"{self.dir}/bin:{os.environ['PATH']}", **env)
        # Stands in for the desktop, and notes what it is asked to open.
        (self.dir / "bin").mkdir()
        opener = self.dir / "bin/xdg-open"
        opener.write_text(f'#!/bin/sh\necho "$1" >> "{self.dir}/opened"\n')
        opener.chmod(0o755)
        quiet = dict(env=self.env, cwd=self.dir, stdout=subprocess.DEVNULL,
                     stderr=subprocess.DEVNULL, start_new_session=True)
        self.helpers = [subprocess.Popen(
            ["Xvfb", self.env["DISPLAY"], "-screen", "0", "1400x900x24", "-nolisten", "tcp"],
            **quiet)]
        self.wait(lambda: self.run("xprop", "-root", "_NET_SUPPORTED"), "Xvfb", 15)
        # Now and then it cannot reach the display yet and gives up at once.
        for _ in range(3):
            self.helpers.append(subprocess.Popen(
                ["dbus-run-session", "--", "xfwm4", "--compositor=off"], **quiet))
            self.wait(lambda: self.managed() or self.helpers[-1].poll() is not None, "xfwm4", 15)
            if self.managed():
                break
        self.start(*["--open=" + ",".join(self.url(u) for u in urls)] if urls else [])

    def managed(self):
        return "FULLSCREEN" in self.run("xprop", "-root", "_NET_SUPPORTED")

    def url(self, path):
        return path if "://" in path else f"{self.web}/{path}"

    def run(self, *command):
        return subprocess.run(command, env=self.env, cwd=self.dir, text=True,
                              capture_output=True, timeout=20).stdout

    def start(self, *args):
        self.log = open(self.dir / "browser.log", "ab")
        self.process = subprocess.Popen([self.binary, *args], env=self.env, cwd=self.dir,
                                        stdout=self.log, stderr=self.log, start_new_session=True)
        self.wait(lambda: self.tabs() and self.window(), "the browser", 20)
        self.wait(lambda: not any(t["loading"] for t in self.tabs() if t["active"]), "the page", 15)
        time.sleep(1)

    def quit(self, how=None):
        """Ends the browser and returns its exit code."""
        (how or (lambda: self.process.send_signal(signal.SIGTERM)))()
        return self.process.wait(timeout=10)

    def kill(self):
        # Without its display the window manager ends, and dbus-run-session then
        # takes the bus and everything on it down. Killing it would leave those.
        for process in (self.process, *self.helpers[:1]):
            try:
                if process:
                    os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass

    def close(self):
        self.kill()
        for process in (self.process, *self.helpers):
            if process:
                process.wait(timeout=10)
        shutil.rmtree(self.dir, ignore_errors=True)
        Browser.running.discard(self)

    def children(self):
        """(pid, command line) of every process below the browser."""
        children = {}
        for entry in pathlib.Path("/proc").glob("[0-9]*"):
            try:
                parent = int((entry / "stat").read_text().rsplit(")", 1)[1].split()[1])
                children.setdefault(parent, []).append(
                    (int(entry.name), (entry / "cmdline").read_bytes()))
            except (OSError, IndexError):
                pass
        found, queue = [], [self.process.pid]
        while queue:
            below = children.get(queue.pop(), [])
            found += below
            queue += [pid for pid, _ in below]
        return found

    def command_lines(self):
        return [command_line for _, command_line in self.children()]

    # What the browser says
    def api(self, method, path, body=None):
        connection = UnixConnection(self.env["CB_CONTROL_SOCKET"])
        try:
            connection.request(method, path, json.dumps(body) if body is not None else None)
            return json.loads(connection.getresponse().read())
        finally:
            connection.close()

    def tabs(self):
        try:
            return self.api("GET", "/tabs")["tabs"]
        except (OSError, ValueError, http.client.HTTPException):
            return []

    def active(self):
        return next((t for t in self.tabs() if t["active"]), {"id": 0, "url": "", "title": ""})

    def names(self):
        """'a *b' for tabs a.html and b.html with b in front."""
        return " ".join(("*" if t["active"] else "") +
                        t["url"].split("/")[-1].split("?")[0].replace(".html", "")
                        for t in self.tabs())

    def window(self):
        out = self.run("xdotool", "search", "--onlyvisible", "--class", "thuthi-browser").split()
        return out[-1] if out else ""

    def geometry(self):
        out = self.run("xdotool", "getwindowgeometry", "--shell", self.window())
        values = dict(line.split("=") for line in out.split() if "=" in line)
        return tuple(int(values[k]) for k in ("X", "Y", "WIDTH", "HEIGHT"))

    def shot(self, path):
        self.run("ffmpeg", "-loglevel", "error", "-y", "-f", "x11grab", "-video_size", "1400x900",
                 "-i", self.env["DISPLAY"], "-frames:v", "1", str(path))

    # What the user does, at human speed
    def key(self, *keys):
        for key in keys:
            self.run("xdotool", "key", key)
            time.sleep(.15)

    def type(self, text, delay=30):
        self.run("xdotool", "type", "--delay", str(delay), text)

    def click(self, x, y, button=1, hold=.09):
        self.run("xdotool", "mousemove", str(x), str(y))
        time.sleep(.06)
        self.run("xdotool", "mousedown", str(button))
        time.sleep(hold)
        self.run("xdotool", "mouseup", str(button))

    def drag(self, x, y, dx, dy):
        self.run("xdotool", "mousemove", str(x), str(y))
        time.sleep(.1)
        self.run("xdotool", "mousedown", "1")
        for step in range(1, 9):
            self.run("xdotool", "mousemove", str(x + dx * step // 8), str(y + dy * step // 8))
            time.sleep(.03)
        time.sleep(.1)
        self.run("xdotool", "mouseup", "1")
        time.sleep(.4)

    def wait(self, check, what, seconds=4.0):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if check():
                return
            time.sleep(.05)
        raise AssertionError(f"timed out waiting for {what}")

    def expect(self, what, get, want, seconds=4.0):
        end = time.monotonic() + seconds
        while (got := get()) != want and time.monotonic() < end:
            time.sleep(.05)
        assert got == want, f"{what}: got {got!r}, want {want!r}"


TESTS = {}


def test(*urls, **env):
    def register(function):
        TESTS[function.__name__.removeprefix("test_")] = (function, urls, env)
        return function
    return register


@test("a.html")
def test_new_tab_typing(b):
    for i in range(10):
        b.key("ctrl+t")
        b.type(f"{b.web[7:]}/b.html?{i}")
        b.key("Return")
        b.expect("address", lambda: b.active()["url"], f"{b.web}/b.html?{i}")
    for _ in range(10):
        b.key("ctrl+w")
    b.expect("tabs", b.names, "*a")


@test("a.html", "type.html")
def test_typing_reaches_the_page(b):
    b.type("abc")
    b.expect("typed", lambda: b.active()["title"], "v:abc")
    b.click(220, 70)
    b.click(440, 70)
    b.type("def")
    b.expect("typed after switching tabs", lambda: b.active()["title"], "v:abcdef")
    text = "0123456789" * 6
    opener = threading.Thread(target=lambda: [
        (b.api("POST", "/tabs", {"url": b.url("b.html")}), time.sleep(.4)) for _ in range(3)])
    opener.start()
    b.type(text)
    opener.join()
    b.expect("typed while tabs open behind", lambda: b.active()["title"], "v:abcdef" + text)


@test("a.html", "type.html", "b.html")
def test_drafts_survive_switching_tabs(b):
    title = lambda: b.active()["title"]
    b.key("ctrl+2")
    b.type("draft")
    b.expect("typed", title, "v:draft")
    want = "v:draft"
    for number, there_and_back in enumerate((
            ("ctrl+1", "ctrl+2"), ("ctrl+Tab", "ctrl+shift+Tab"), ("ctrl+t", "ctrl+w"),
            ("ctrl+3", "ctrl+w"), ("ctrl+l", "Escape"), ("ctrl+f", "Escape"),
            ("F11", "F11"))):
        for key in there_and_back:
            b.key(key)
            time.sleep(.4)
        b.expect(f"back with {there_and_back[1]}", b.names,
                 "a *type b" if number < 3 else "a *type")
        b.type(str(number))
        want += str(number)
        b.expect(f"typed after {there_and_back}", title, want)


@test("a.html", "type.html")
def test_shortcuts(b):
    for keys, want in (("ctrl+Tab", "*a type"), ("ctrl+2", "a *type"), ("ctrl+1", "*a type"),
                       ("ctrl+9", "a *type"), ("ctrl+w", "*a"), ("ctrl+shift+t", "a *type")):
        b.key(keys)
        b.expect(keys, b.names, want)
    b.key("ctrl+l")
    b.type(f"{b.web[7:]}/b.html")
    b.key("Return")
    b.expect("address bar", b.names, "a *b")
    b.key("alt+Left")
    b.expect("alt+Left", b.names, "a *type")
    b.key("alt+Right")
    b.expect("alt+Right", b.names, "a *b")


@test("type.html")
def test_address_bar(b):
    b.key("ctrl+l")
    b.type("two words + more")
    b.key("Return")
    b.expect("search", lambda: "q=two%20words%20%2B%20more" in b.active()["url"], True, 8)
    b.key("ctrl+l")
    b.type(f"localhost:{b.web.split(':')[-1]}/type.html")
    b.key("Return")
    b.expect("localhost", b.names, "*type", 8)
    b.key("ctrl+l")
    b.type(f"{b.web[7:]}/moves.html")
    b.key("Return")
    b.expect("page", b.names, "*moves")
    b.key("ctrl+l")
    b.expect("its address changes meanwhile", lambda: b.active()["url"][-6:], "?moved")
    time.sleep(.2)
    b.type(f"{b.web[7:]}/type.html")
    b.key("Return")
    b.expect("typed address", b.names, "*type")
    time.sleep(.5)
    b.key("ctrl+l")
    b.type("junk")
    b.key("Escape", "Escape")
    b.type("ok")
    b.expect("Esc gives the page its focus back", lambda: b.active()["title"], "v:ok")


@test("type.html")
def test_find(b):
    b.key("ctrl+f")
    b.type("apple")
    b.key("Escape")
    b.type("Q")
    b.expect("typing after find", lambda: b.active()["title"], "v:Q")


@test("size.html")
def test_zoom_and_fullscreen(b):
    height = lambda: int(b.active()["title"].split(",")[0])
    percent = lambda: b.active()["title"].split(",")[1]
    normal = height()
    b.key("ctrl+equal", "ctrl+equal")
    b.expect("zoom in", percent, "125")
    b.key("ctrl+minus")
    b.expect("zoom out", percent, "110")
    b.key("ctrl+0")
    b.expect("zoom reset", percent, "100")
    b.key("F11")
    b.expect("F11", height, 900)
    b.key("F11")
    b.expect("F11 again", height, normal)


@test("a.html", "b.html")
def test_tab_clicks(b):
    for i in range(16):
        front = b.names()
        b.click(220 if front == "a *b" else 440, 70, hold=(.06, .12, .2, .3)[i % 4])
        b.expect("tab click", b.names, "*a b" if front == "a *b" else "a *b", 1.5)


@test("a.html", "b.html")
def test_closing_tabs_with_the_mouse(b):
    for i in range(10):
        b.api("POST", "/tabs", {"url": b.url("b.html")})
        time.sleep(.4)
        if i % 2:
            b.click(645, 70, button=2)
        else:
            b.click(746, 70)
        b.expect("close", lambda: len(b.tabs()), 2, 1.5)


@test("a.html")
def test_closed_tabs_stop_running(b):
    for i in range(4):
        b.api("POST", "/tabs", {"url": b.url(f"alive.html?{b.display}-{i}")})
    alive = lambda: sum(time.monotonic() - seen < 1 for path, seen in list(PINGS.items())
                        if f"?{b.display}-" in path)
    b.expect("running pages", alive, 4, 8)
    for tab in b.tabs()[1:]:
        b.api("POST", "/tabs/close", {"id": tab["id"]})
    b.expect("running pages after closing them", alive, 0, 6)


@test("b.html", "type.html", "a.html", CB_TAB_DISCARD_MS="1500")
def test_unused_tabs_sleep(b):
    asleep = lambda: [t["url"].split("/")[-1] for t in b.tabs() if t["discarded"]]
    b.key("ctrl+2")
    b.expect("page", lambda: (b.active()["title"], b.active()["loading"]), ("type", False))
    time.sleep(.6)  # it may have been asleep already
    b.type("draft")
    b.expect("typed", lambda: b.active()["title"], "v:draft")
    b.key("ctrl+1")
    time.sleep(.3)
    b.key("ctrl+3")
    b.expect("asleep", asleep, ["b.html"], 6)
    time.sleep(2)
    assert asleep() == ["b.html"], "a tab with typed text must stay awake"
    b.click(220, 70)
    b.expect("woken up", lambda: (b.names(), b.active()["title"]), ("*b type a", "b"))
    b.expect("the next one", asleep, ["a.html"], 6)
    b.key("ctrl+2")
    b.type("!")
    b.expect("typed text", lambda: b.active()["title"], "v:draft!")
    for _ in range(3):
        b.key("ctrl+w")
        time.sleep(.3)
    assert b.process.wait(timeout=5) == 0


@test("a.html")
def test_menu(b):
    # Whichever way it was closed before, one click opens it again.
    for close in (lambda: b.key("Escape"), lambda: b.click(1272, 117),
                  lambda: b.click(500, 600)):
        for _ in range(2):
            b.click(1272, 117)
            time.sleep(.4)
            close()
            time.sleep(.3)
            b.key("Down", "Return")
            assert b.names() == "*a", "a closed menu must not take keys"
    b.click(1272, 117)
    time.sleep(.4)
    b.key("Down", "Return")  # the first entry is "new tab"
    b.expect("menu entry", b.names, "a *newtab")


@test("a.html")
def test_window_edges_and_title_bar(b):
    x, y, w, h = b.geometry()
    b.drag(x + 1, y + 400, -50, 0)
    b.expect("left edge", b.geometry, (x - 50, y, w + 50, h))
    b.drag(x + w - 2, y + 400, 50, 0)
    b.expect("right edge", b.geometry, (x - 50, y, w + 100, h))
    b.drag(x + 600, y + h - 2, 0, 30)
    b.expect("bottom edge", b.geometry, (x - 50, y, w + 100, h + 30))
    b.drag(x + 700, y + 20, -40, -30)
    assert b.geometry()[2:] == (w + 100, h + 30), "moving must not resize"
    assert b.geometry()[0] < x - 50, "title bar drag"
    before = b.geometry()
    for want in ((0, 0, 1400, 900), before):
        time.sleep(.6)
        b.run("xdotool", "mousemove", "900", str(b.geometry()[1] + 20), "click", "--repeat", "2",
              "--delay", "90", "1")
        b.expect("double click", b.geometry, want)


@test("pop.html")
def test_popups(b):
    b.click(200, 165)
    b.expect("target=_blank", b.names, "pop *b")
    b.key("ctrl+w")
    b.expect("back to the opener", b.names, "*pop")
    b.click(200, 225)
    b.expect("window.open", lambda: b.active()["title"], "child:opener")
    time.sleep(.6)  # a page takes no clicks before it has been painted
    b.click(400, 400)
    b.expect("window.close", b.names, "*pop")
    b.click(200, 165, button=2)
    b.expect("middle click", b.names, "*pop b")


@test("autopop.html")
def test_popups_without_a_click(b):
    b.expect("allowed", b.names, "autopop *child")
    b.expect("opener", lambda: b.active()["title"], "child:opener")
    b.quit()
    saved = b.dir / ".local/share/thuthi-browser/thuthi-ui.json"
    state = json.loads(saved.read_text())
    assert state["settings"]["blockPopups"] is False
    state["settings"]["blockPopups"] = True
    state["session"] = {}
    saved.write_text(json.dumps(state))
    b.start("--open=" + b.url("autopop.html"))
    b.expect("blocked", lambda: b.active()["title"], "blocked")
    b.key("ctrl+l")
    b.type(b.url("pop.html"))
    b.key("Return")
    b.expect("next page", lambda: b.active()["title"], "pop")
    time.sleep(.6)
    b.click(200, 225)
    b.expect("a click still opens one", lambda: b.active()["title"], "child:opener")


@test("a.html")
def test_taking_over_from_an_agent(b):
    agent = Cdp(b.env["CB_CDP_SOCKET"])
    agent.call("Target.createTarget", url=b.url("pop.html"))
    b.expect("behind", b.names, "*a pop")
    tab = b.tabs()[1]["id"]
    tell = lambda state: agent.call("ThuthiBrowser.setAgentSession", id="s1", name="job",
                                    color="blue", status="busy", state=state, tabIds=[tab])
    asked = lambda: agent.event("ThuthiBrowser.controlRequested")
    button = (1139, 117)
    tell("working")
    b.key("ctrl+2")
    b.expect("in front", b.names, "a *pop")
    time.sleep(.6)
    b.click(200, 285)
    time.sleep(.6)
    b.key("Escape")
    time.sleep(.3)
    assert b.active()["title"] == "pop", "the user was asked for an agent"
    b.click(*button)
    assert asked() == {"id": "s1", "user": True}
    tell("taken")
    b.key("F5")
    b.expect("reload", lambda: b.active()["title"], "pop")
    time.sleep(.6)
    b.click(200, 285)
    time.sleep(1)
    assert b.active()["title"] == "pop", "answered without asking the user"
    b.key("Escape")
    b.expect("the user is asked", lambda: b.active()["title"], "geo:1")
    b.click(200, 225)
    b.expect("popup in front", lambda: b.active()["title"], "child:opener")
    b.key("ctrl+w")
    b.expect("back", b.names, "a *pop")
    time.sleep(.4)
    b.click(*button)
    assert asked() == {"id": "s1", "user": False}


@test("pop.html")
def test_permission_and_download(b):
    b.click(200, 285)
    time.sleep(.8)
    b.key("Escape")
    b.expect("denied permission", lambda: b.active()["title"], "geo:1")
    b.click(200, 345)
    b.expect("download", lambda: [(f.name, f.stat().st_size)
                                  for f in (b.dir / "Downloads").glob("*")], [("file.bin", 300000)])


@test("a.html")
def test_login_prompt(b):
    title = lambda: b.active()["title"]
    b.key("ctrl+l")
    b.type(f"{b.web[7:]}/login.html")
    b.key("Return")
    time.sleep(1)
    b.type("me")
    b.key("Tab")
    b.type("pw 1")
    b.key("Return")
    b.expect("logged in", title, "welcome")


@test("asks.html")
def test_permission_while_typing(b):
    title = lambda: b.active()["title"]
    b.type("abcdefghijklmnopqrstuvwxyz", 70)
    b.key("Return")
    b.expect("typed around the question", title, "-abcdefghijklmnopqrstuvwxyz")
    b.key("Escape")
    b.expect("denied", title, "noabcdefghijklmnopqrstuvwxyz")
    b.type("!")
    b.expect("typed after it", title, "noabcdefghijklmnopqrstuvwxyz!")


@test("saves.html")
def test_download_while_typing(b):
    b.type("abcdefghijklmnopqrstuvwxyz", 70)
    b.expect("typed around it", lambda: b.active()["title"], "v:abcdefghijklmnopqrstuvwxyz")
    assert (b.dir / "Downloads/file.bin").exists()
    b.key("ctrl+l")
    b.type(f"{b.web[7:]}/saves.html?later")
    b.key("Return")
    time.sleep(.5)
    b.key("ctrl+l")
    b.type(f"{b.web[7:]}/b.html?typed_in_the_address_bar_meanwhile", 70)
    b.expect("second download", lambda: len(list((b.dir / "Downloads").glob("*"))), 2)
    b.key("Return")
    b.expect("address", lambda: b.active()["url"],
             f"{b.web}/b.html?typed_in_the_address_bar_meanwhile")


@test("pop.html")
def test_download_panel(b):
    opened = lambda: (b.dir / "opened").read_text().split() if (b.dir / "opened").exists() else []
    folder = b.dir / "Downloads"
    b.click(200, 345)
    b.expect("download", lambda: (folder / "file.bin").exists(), True)
    time.sleep(.8)  # the panel opens by itself
    b.click(1100, 217)
    b.expect("open the file", opened, [str(folder / "file.bin")])
    b.click(1261, 217)
    b.expect("open the folder", lambda: len(opened()), 2)
    assert opened()[1].rstrip("/").endswith("Downloads"), opened()
    b.key("Escape")
    b.click(200, 405)
    time.sleep(1)
    b.click(1261, 217)  # the newest is on top
    b.expect("cancel", lambda: [f.name for f in folder.glob("*")], ["file.bin"])


@test("a.html", "b.html")
def test_typing_in_a_panel(b):
    b.click(1236, 117)
    time.sleep(.6)
    b.click(1000, 297)
    b.type("my space")
    b.key("Return")
    saved = lambda: [(w["name"], len(w["urls"])) for w in json.loads(
        (b.dir / ".local/share/thuthi-browser/thuthi-ui.json").read_text()).get("workspaces", [])]
    b.expect("workspace", saved, [("my space", 2)])


@test("a.html", "b.html")
def test_tabs_on_the_left(b):
    b.api("POST", "/settings/tabs-position", {"position": "left"})
    time.sleep(1.2)
    for want in ("*a b", "a *b", "*a b", "a *b"):
        b.click(200, 152 if want == "*a b" else 188)
        b.expect("click", b.names, want, 1.5)
    b.drag(200, 152, 0, 50)
    b.expect("drag", b.names, "b *a")
    b.click(200, 116)
    b.expect("new tab", b.names, "b a *newtab")
    b.type(f"{b.web[7:]}/type.html")
    b.key("Return")
    b.expect("address", b.names, "b a *type")
    time.sleep(.6)  # until the page has put the caret into its field
    b.type("x")
    b.expect("typing", lambda: b.active()["title"], "v:x")
    b.click(302, 224)
    b.expect("close button", b.names, "b *a")
    b.click(200, 152, button=2)
    b.expect("middle click", b.names, "*a")
    b.click(125, 76)
    time.sleep(1.2)
    b.click(360, 70)
    b.expect("back on top", b.names, "a *newtab")


@test("a.html", "b.html", "type.html")
def test_session_survives(b):
    b.api("POST", "/groups", {"title": "work", "color": "green", "tabIds": [1, 2]})
    b.key("ctrl+2")
    b.expect("before", b.names, "a *b type")
    for how, code in ((lambda: b.key("ctrl+shift+w"), 0), (None, 0),
                      (lambda: b.process.kill(), -9)):
        time.sleep(1.5)
        assert b.quit(how) == code
        b.start()
        b.expect("tabs", b.names, "a *b type")
        groups = [(g["title"], g["color"], len(g["tabIds"])) for g in b.api("GET", "/groups")["groups"]]
        assert groups == [("work", "green", 2)], groups


@test("a.html")
def test_second_start_opens_a_tab(b):
    second = subprocess.run([b.binary, b.url("b.html")], env=b.env, cwd=b.dir, timeout=20,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    assert second.returncode == 0, second.returncode
    b.expect("tabs", b.names, "a *b")


@test("a.html", "b.html")
def test_hurried_user(b):
    """Focus moves are queued in CEF; views must not vanish underneath them."""
    def press(*keys):
        for key in keys:
            b.run("xdotool", "key", key)
            time.sleep(random.random() * .08)

    end = time.monotonic() + 8
    while time.monotonic() < end:
        # Enough to spare: a key pressed in such a hurry may go unheard.
        while len(b.tabs()) < 6:
            b.api("POST", "/tabs", {"url": b.url("b.html")})
        press("ctrl+t", "ctrl+t", "ctrl+t", "ctrl+w", "ctrl+w", "ctrl+w")
        press("alt+f", "ctrl+t", "ctrl+h", "ctrl+w", "ctrl+f", "x", "ctrl+t", "ctrl+w", "Escape")
        ids = [b.api("POST", "/tabs", {"url": b.url("b.html"), "activate": i == 1})["id"]
               for i in range(3)]
        for id in ids:
            b.api("POST", "/tabs/close", {"id": id})
        assert b.process.poll() is None, "it crashed"
    renderers = lambda: sum(b"--type=renderer" in p for p in b.command_lines())
    time.sleep(2)
    before = renderers()
    for position in ("left", "top") * 4:
        b.api("POST", "/settings/tabs-position", {"position": position})
        time.sleep(.5)
    time.sleep(2)
    assert renderers() <= before + 1, f"{before} renderers became {renderers()}"


@test("a.html", "type.html")
def test_crashed_pages_recover(b):
    """Every page process dies at once, that of the tab strip included."""
    for pid, command_line in b.children():
        if b"--type=renderer" in command_line:
            os.kill(pid, signal.SIGKILL)
    b.expect("crash page", b.names, "error *error", 6)
    time.sleep(1)
    b.key("F5")
    b.expect("reload", b.names, "error *type", 6)
    b.click(220, 70)  # the tab strip died as well
    b.expect("tab click", b.names, "*error type")


def run(name, binary, web):
    function, urls, env = TESTS[name]
    browser = None
    started = time.monotonic()
    try:
        browser = Browser(binary, web, urls, env)
        function(browser)
        if browser.process.poll() not in (None, 0):
            raise AssertionError(f"the browser ended with {browser.process.returncode}")
        return name, None, time.monotonic() - started
    except Exception as error:  # one broken test must not stop the others
        if browser and SHOTS:
            browser.shot(SHOTS / f"{name}.png")
        where = traceback.extract_tb(error.__traceback__)
        line = next((f.lineno for f in reversed(where) if f.name.startswith("test_")), 0)
        ended = browser and browser.process and browser.process.poll()
        if ended is not None and ended is not False:
            error = f"{error} (the browser had ended with {ended})"
        return name, f"line {line}: {error}", time.monotonic() - started
    finally:
        if browser:
            browser.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--binary", type=pathlib.Path, default=BINARY)
    parser.add_argument("--jobs", type=int, default=max(1, min(4, (os.cpu_count() or 2) // 2)))
    parser.add_argument("names", nargs="*", help=", ".join(TESTS))
    parser.add_argument("--shots", type=pathlib.Path,
                        help="folder for screenshots of failed tests (needs ffmpeg)")
    options = parser.parse_args()
    if options.shots:
        global SHOTS
        SHOTS = options.shots.resolve()
        SHOTS.mkdir(parents=True, exist_ok=True)
    if unknown := set(options.names) - set(TESTS):
        parser.error(f"no such test: {', '.join(sorted(unknown))}")

    def interrupted(*_):
        # No waiting here: the threads may hold the locks that takes.
        for browser in list(Browser.running):
            browser.kill()
        time.sleep(.3)
        for browser in list(Browser.running):
            shutil.rmtree(browser.dir, ignore_errors=True)
        os._exit(130)

    signal.signal(signal.SIGTERM, interrupted)
    signal.signal(signal.SIGINT, interrupted)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Pages)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    web = f"http://127.0.0.1:{server.server_port}"
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(options.jobs) as pool:
        jobs = [pool.submit(run, name, options.binary.resolve(), web)
                for name in options.names or TESTS]
        for job in concurrent.futures.as_completed(jobs):
            name, error, seconds = job.result()
            failed += error is not None
            print(f"{'FAIL' if error else 'ok  '} {name} ({seconds:.0f}s)" +
                  (f"\n     {error}" if error else ""), flush=True)
    print(f"{len(jobs) - failed}/{len(jobs)} passed")
    raise SystemExit(1 if failed else 0)


if __name__ == "__main__":
    main()
