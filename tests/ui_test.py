#!/usr/bin/env python3
"""Drives thuthi_browser_views with a real mouse and keyboard (Linux/X11).

Each test gets its own Xvfb display, window manager, profile and sockets, so it
neither sees nor disturbs a browser that is already running.

  tests/ui_test.py [--binary PATH] [--jobs N] [name ...]

Needs: Xvfb, xdotool, xfwm4, xwininfo, dbus-run-session, node,
DejaVu Sans and Noto Sans CJK (clicks go to fixed places, and other fonts move the buttons).
"""
import argparse
import base64
import concurrent.futures
import contextlib
import hashlib
import http.client
import http.server
import json
import math
import os
import pathlib
import random
import re
import shutil
import signal
import socket
import sqlite3
import struct
import subprocess
import tempfile
import threading
import time
import traceback
import urllib.parse

import phone

ROOT = pathlib.Path(__file__).resolve().parent.parent
BINARY = ROOT / "build/host/poc/Release/thuthi_browser_views"


def tone(seconds, rate=8000):
    """A sound as a data: address."""
    samples = b"".join(struct.pack("<h", int(9000 * math.sin(i * 440 * 2 * math.pi / rate)))
                       for i in range(int(rate * seconds)))
    head = (b"RIFF" + struct.pack("<I", 36 + len(samples)) + b"WAVEfmt " +
            struct.pack("<IHHIIHH", 16, 1, 1, rate, rate * 2, 2, 16) +
            b"data" + struct.pack("<I", len(samples)))
    return "data:audio/wav;base64," + base64.b64encode(head + samples).decode()


WAV = tone(2)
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
    "/theme.html": "<title>?</title><script>const m=matchMedia('(prefers-color-scheme: dark)');"
                   "const f=()=>document.title=m.matches?'dark':'light';f();m.onchange=f</script>",
    "/moving.html": "<title>moving</title><button onclick=\"i.animate([{width:0},{width:'900px'}],"
                    "2000)\">go</button><div id=i style='height:80px;background:red'></div>",
    "/guide.html": "<title>Guide to apples</title><h1>guide</h1>",
    "/script.html": "<title>no script</title>"
                    "<script>setTimeout(()=>document.title='script ran',300)</script>",
    "/store.html": "<title>store</title><script>if(!location.search){"
                   "document.cookie='c=1;max-age=9999';localStorage.x=1;indexedDB.open('d')}"
                   "setTimeout(async()=>document.title=`cookies ${document.cookie?1:0}, "
                   "local ${localStorage.length}, "
                   "databases ${(await indexedDB.databases()).length}`,700)</script>",
    "/sound.html": "<title>sound</title><style>body{margin:0}button{display:block;width:300px;"
                   "height:50px;margin:0 0 10px}</style>"
                   "<button onclick='new Audio(WAV).play()'>element</button>"
                   "<button onclick='c=new AudioContext;o=c.createOscillator();"
                   "o.connect(c.destination);o.start();setTimeout(()=>c.close(),2000)'>"
                   f"oscillator</button><script>WAV='{WAV}'</script>",
    "/signin.html": "<title>signin</title><form action=welcome.html style='padding:40px'>"
                    "<input id=u name=u autocomplete=username><br>"
                    "<input id=p name=p type=password><br><button>Log in</button></form><script>"
                    "u.oninput=p.oninput=()=>document.title=u.value+':'+p.value</script>",
    "/welcome.html": "<title>welcome</title>",
    "/session.html": "<script>document.title=document.cookie</script>",
    "/english.html": "<html lang=en><title>Spring weather</title><h1>The weather in spring</h1>"
                     "<p id=p1>Click <a href=a.html>here</a> to <b>continue</b> reading the "
                     "article about the weather.</p><p id=p2>The committee said on Monday that "
                     "<a href=b.html>the new library</a> would call <code>code()</code>.</p>",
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
    "/links.html": "<title>links</title><style>body{margin:0}a,p{display:block;width:300px;"
                   "height:50px;margin:0 0 10px;font-size:30px}</style>"
                   "<a href=b.html>One link</a><a href='guide.html?%EA%B0%80 b'>two</a>"
                   "<p>words</p><div style='height:3000px'></div>",
    "/paste.html": "<title>paste</title><input id=i autofocus style='width:900px'><script>"
                   "addEventListener('paste',async e=>{const f=e.clipboardData.files[0];if(!f)return;"
                   "const p=await createImageBitmap(f);document.title=`${p.width}x${p.height}`})"
                   "</script>",
    "/picture.html": "<title>picture</title><style>body{margin:0}</style>"
                     "<img src='data:image/svg+xml,<svg xmlns=\"http://www.w3.org/2000/svg\" "
                     "width=\"320\" height=\"200\"><rect width=\"320\" height=\"200\" "
                     "fill=\"red\"/></svg>'>",
    "/video.html": "<title>video</title><style>body{margin:0}</style><canvas id=c width=320 "
                   "height=200 hidden></canvas><video id=v width=320 height=200 muted></video>"
                   "<script>const g=c.getContext('2d');setInterval(()=>g.fillRect(0,0,9,9),40);"
                   "v.srcObject=c.captureStream();v.play();setInterval(()=>document.title="
                   "[v.loop,v.controls,!!document.pictureInPictureElement],100)</script>",
    "/child.html": "<title>child</title><body onclick='window.close()'>"
                   "<script>document.title='child:'+(opener?'opener':'none')</script>",
    "/autopop.html": "<title>autopop</title><script>"
                     "setTimeout(()=>{if(!window.open('child.html'))document.title='blocked'},500)"
                     "</script>",
    "/alive.html": "<title>alive</title><script>"
                   "setInterval(()=>fetch('/ping'+location.search),200)</script>",
}
PINGS = {}
ASKED = []  # what the search engine was asked
SHOTS = None


class Pages(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        path = self.path.split("?")[0]
        if path == "/cookies.html":  # its title is what the browser sent
            asked = dict(urllib.parse.parse_qsl(self.path.partition("?")[2]))
            has = [c for c in (self.headers["Cookie"] or "").split("; ") if c]
            self.send_response(200)
            if "set" in asked:
                self.send_header("Set-Cookie", asked["set"] + "; Path=/; HttpOnly; Max-Age=99999")
                has = [c for c in has if c.split("=")[0] != asked["set"].split("=")[0]] + [asked["set"]]
            if "drop" in asked:
                self.send_header("Set-Cookie", asked["drop"] + "=; Path=/; Max-Age=0")
                has = [c for c in has if c.split("=")[0] != asked["drop"]]
            body = f"<title>{'; '.join(has) or 'nobody'}</title><h1>cookies</h1>".encode()
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if path == "/slow.bin":
            return self.slow_file()
        if path == "/login.html" and self.headers.get("Authorization") != \
                "Basic " + base64.b64encode(b"me:pw 1").decode():
            self.send_response(401)
            self.send_header("WWW-Authenticate", 'Basic realm="here"')
            self.send_header("Content-Length", "6")
            self.end_headers()
            return self.wfile.write(b"locked")
        if path == "/complete":  # as the search engine answers
            asked = urllib.parse.parse_qs(self.path.split("?")[1], keep_blank_values=True)["q"][0]
            ASKED.append(asked)
            answer = json.dumps([asked, [asked + " pie", asked + " tree", "https://x.example/"],
                                 [], [], {"google:suggesttype": ["QUERY", "QUERY", "NAVIGATION"]}])
            self.send_response(200)
            self.send_header("Content-Length", str(len(answer)))
            self.end_headers()
            return self.wfile.write(answer.encode())
        if path == "/ping":
            PINGS[self.path] = time.monotonic()
        if path.startswith("/to/"):
            self.send_response(302)
            self.send_header("Location", self.path[len("/to/"):])
            self.send_header("Content-Length", "0")
            return self.end_headers()
        if path.startswith("/video/"):
            name = path.removeprefix("/video/") or "index.html"
            body = (pathlib.Path(__file__).parent / "video" / pathlib.Path(name).name).read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", {"html": "text/html", "mp4": "video/mp4",
                                              "m4a": "audio/mp4"}[name.rsplit(".")[-1]])
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            return self.wfile.write(body)
        sandboxed = path.startswith("/sandboxed/")
        path = path.removeprefix("/sandboxed")
        body = b"x" * 300000 if path == "/file.bin" else PAGES.get(path, "").encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream"
                         if path == "/file.bin" else "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        if sandboxed:
            self.send_header("Content-Security-Policy", "sandbox allow-scripts allow-forms")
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

    def call(self, method, session=None, **params):
        self.id += 1
        message = {"id": self.id, "method": method, "params": params}
        if session:
            message["sessionId"] = session
        data = json.dumps(message).encode()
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

    def __init__(self, binary, web, urls, env={}, files={}):
        self.binary, self.web, self.files = binary, web, files
        self.helpers, self.process = [], None
        Browser.running.add(self)
        try:
            self.set_up(urls, env)
        except BaseException:
            self.close()
            raise

    def set_up(self, urls, env):
        self.dir = pathlib.Path(tempfile.mkdtemp(prefix="thb-ui-"))
        self.profile = self.dir / ".local/share/thuthi-browser"
        for name, content in self.files.items():
            (self.dir / name).parent.mkdir(parents=True, exist_ok=True)
            if callable(content):
                content(self.dir / name, self.web)
            else:
                (self.dir / name).write_text(json.dumps(content))
        while True:
            self.display = random.randint(3000, 9000)
            if not os.path.exists(f"/tmp/.X{self.display}-lock"):
                break
        # Of the browsers from one folder only one looks after updates, which shows
        # in the settings. The lock for that is a temporary file.
        (self.dir / "tmp").mkdir()
        self.env = dict(
            os.environ, DISPLAY=f":{self.display}", HOME=str(self.dir),
            TMPDIR=str(self.dir / "tmp"),
            DBUS_SESSION_BUS_ADDRESS="disabled:",
            XDG_CONFIG_HOME=str(self.dir / ".config"),
            XDG_CACHE_HOME=str(self.dir / ".cache"),
            XDG_DATA_HOME=str(self.dir / ".local/share"),
            XDG_STATE_HOME=str(self.dir / ".local/state"),
            CB_CONTROL_SOCKET=str(self.dir / "ctl"), CB_CDP_SOCKET=str(self.dir / "cdp"),
            # Not the user's own daemon of the parallel-browser plugin.
            PB_RELAY_URL="ws://127.0.0.1:1/ext", PC_CTRL_PORT="1",
            # No real updates; Releases below stands in for them.
            CB_UPDATE_URL="http://127.0.0.1:1/update.json",
            # Nobody is asked how what the tests type may go on.
            CB_SUGGEST_URL="http://127.0.0.1:1/?q=",
            PATH=f"{self.dir}/bin:{os.environ['PATH']}") | {
                name: value.replace("{web}", self.web) for name, value in env.items()}
        # Stands in for the desktop, and notes what it is asked to open.
        (self.dir / "bin").mkdir()
        opener = self.dir / "bin/xdg-open"
        opener.write_text(f'#!/bin/sh\necho "$1" >> "{self.dir}/opened"\n')
        opener.chmod(0o755)
        # And for Tailscale, so that no real phone is asked for anything.
        tailscale = self.dir / "bin/tailscale"
        tailscale.write_text(f'#!/bin/sh\ncat "{self.dir}/tailscale.json" 2>/dev/null || echo "{{}}"\n')
        tailscale.chmod(0o755)
        quiet = dict(env=self.env, cwd=self.dir, stdout=subprocess.DEVNULL,
                     stderr=subprocess.DEVNULL, start_new_session=True)
        # Without a socket file, only the abstract one: there are programs that look
        # for displays there and keep all their clipboards the same. That mixes up
        # the tests, and what they copy ends up with the user.
        self.helpers = [subprocess.Popen(
            ["Xvfb", self.env["DISPLAY"], "-screen", "0", "1400x900x24", "-nolisten", "tcp",
             "-nolisten", "unix"],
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

    def windows(self):
        """names() of each window."""
        windows = {}
        for tab in self.tabs():
            windows.setdefault(tab["windowId"], []).append(
                ("*" if tab["active"] else "") +
                tab["url"].split("/")[-1].split("?")[0].replace(".html", ""))
        return [" ".join(names) for _, names in sorted(windows.items())]

    def data(self, name="thuthi-ui.json"):
        """What the browser has saved."""
        path = self.profile / name
        return json.loads(path.read_text()) if path.exists() else {}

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

    def pixels(self, x, y, width, height):
        """That part of the screen, three bytes each."""
        return subprocess.run(
            ["ffmpeg", "-loglevel", "error", "-f", "x11grab", "-draw_mouse", "0",
             "-video_size", f"{width}x{height}", "-i", f"{self.env['DISPLAY']}+{x},{y}",
             "-frames:v", "1", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"],
            env=self.env, capture_output=True, timeout=20).stdout

    def point(self, x, y):
        self.run("xdotool", "mousemove", str(x), str(y))
        time.sleep(.15)

    def carry(self, *places):
        """Presses at the first place, moves over the others and lets go at the last."""
        self.point(*places[0])
        self.run("xdotool", "mousedown", "1")
        time.sleep(.1)
        for (x, y), (to_x, to_y) in zip(places, places[1:]):
            for step in range(1, 9):
                self.run("xdotool", "mousemove", str(x + (to_x - x) * step // 8),
                         str(y + (to_y - y) * step // 8))
                time.sleep(.05)
            time.sleep(.3)
        self.run("xdotool", "mouseup", "1")
        time.sleep(.4)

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


ONLINE = set()  # need the internet, and run only when named


def test(*urls, FILES={}, ONLINE=False, **env):
    """FILES are put into the home folder first, as JSON or by a function that gets
    the path and the address of PAGES. Everything else is environment, where
    {web} is the address of PAGES."""
    def register(function):
        name = function.__name__.removeprefix("test_")
        TESTS[name] = (function, urls, env, FILES)
        if ONLINE:
            globals()["ONLINE"].add(name)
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


@test("video/")
def test_video_plays(b):
    b.expect("H.264 and AAC", lambda: b.active()["title"],
             "plays: video file ok, video pieces ok, sound file ok, sound pieces ok", 15)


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
def test_the_command_for_agents(b):
    """parallel-browser as the browser carries it, from switching it on."""
    command = b.dir / ".local/bin/parallel-browser"
    guide = b.dir / ".claude/skills/parallel-browser/SKILL.md"
    guide.parent.parent.mkdir(parents=True)
    command.parent.mkdir(parents=True)
    command.write_text("another one")

    def run(*args):
        done = subprocess.run([command, *args], env=dict(b.env, PB_OWNER_PID=str(os.getpid())),
                              cwd=b.dir, capture_output=True, text=True, timeout=30)
        return done.stdout + done.stderr

    def bridge():
        return next(pid for pid, line in b.children() if b"bridge.mjs" in line)

    b.key("ctrl+l")
    b.type("thb://chrome/settings.html#agent\n")
    time.sleep(1.5)
    b.click(1106, 456)
    time.sleep(1.5)
    install = (1100, 556)  # stays in the button when a line comes up beside it
    b.click(*install)
    time.sleep(.6)
    assert command.read_text() == "another one" and not guide.exists()
    command.unlink()
    b.click(*install)
    b.wait(guide.exists, "the command and its guide")

    script = "const s = await session(%r); %s; out(await s.title())"
    said = run("nodejs", "-e", script % ("work", f"await s.goto('{b.web}/type.html')"))
    handle = re.search(r"pb-[0-9a-f]{8}-[0-9a-f]{32}", said)
    assert handle and "type" in said.splitlines(), said
    b.expect("behind the user's tab", b.names, "*settings#agent type")

    # No port, in no process of the browser.
    sockets = set()
    for pid in [b.process.pid, *(pid for pid, _ in b.children())]:
        for entry in pathlib.Path(f"/proc/{pid}/fd").glob("*"):
            try:
                sockets.add(os.readlink(entry))
            except OSError:
                pass
    lines = [line.split() for name in ("tcp", "tcp6")
             for line in pathlib.Path(f"/proc/net/{name}").read_text().splitlines()[1:]]
    ports = [line[1] for line in lines if line[3] == "0A" and f"socket:[{line[9]}]" in sockets]
    assert sockets and not ports, ports

    # The session is still there when the bridge had to start again.
    os.kill(bridge(), signal.SIGKILL)
    assert "type" in run("nodejs", "-e", script % (handle[0], "")).splitlines()
    assert "not your session" in run("nodejs", "-e", script % (handle[0][:12] + "0" * 32, ""))
    run("stop", handle[0])
    b.expect("its tab is closed", b.names, "*settings#agent")
    b.click(*install)
    b.wait(lambda: not command.exists() and not guide.parent.exists(), "both to be removed")


@test("a.html", "type.html", CB_PARALLEL_BROWSER="1")
def test_recording_keeps_time_and_size(b):
    if not shutil.which("ffmpeg"):
        return
    # Something moves for two seconds, then nothing does for one. Meanwhile the user is at work.
    script = f"""const s = await session('film'); await s.setViewport(1500, 700);
        await s.goto('{b.web}/moving.html'); await s.startRecording('{b.dir}/film');
        await s.click('button'); await sleep(3000);
        const {{ events }} = await s.stopRecording('{b.dir}/film.mp4');
        out('sizes ' + events.filter(e => e.type == 'size').map(e => e.width + 'x' + e.height))"""
    command = b.profile / "agent/parallel-browser.mjs"
    b.wait(command.exists, "the command")
    time.sleep(1)
    window = b.window()
    film = subprocess.Popen(["node", command, "nodejs", "-e", script], cwd=b.dir, text=True,
                            env=dict(b.env, PB_OWNER_PID=str(os.getpid())),
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    time.sleep(1.2)
    b.run("xdotool", "windowsize", window, "900", "640")
    b.key("ctrl+shift+a")
    time.sleep(.3)
    b.run("xdotool", "windowsize", window, "1200", "800")
    said = film.communicate(timeout=30)[0]
    assert "sizes 1500x700" in said.splitlines(), said
    times = sorted(float(line.strip(",")) for line in subprocess.run(
        ["ffprobe", "-v", "error", "-show_entries", "packet=pts_time", "-of", "csv=p=0",
         b.dir / "film.mp4"], capture_output=True, text=True).stdout.split())
    assert len(times) > 30, times
    still = max(b - a for a, b in zip(times[10:], times[11:]))
    assert .6 < still < 1.5 and 2.8 < times[-1] < 4, (still, times[-1])


AGENTS = (1164, 117)  # the button in the toolbar


def shown(b):
    """'a *b | c *d': tabs of the user | tabs in the panel, * what is on the screen."""
    part = lambda agent: " ".join(
        ("*" if t["inFront"] else "") + t["url"].split("/")[-1].replace(".html", "")
        for t in b.tabs() if t["agent"] == agent)
    return f"{part(False)} | {part(True)}"


@test("a.html", "type.html")
def test_panel_of_agent_tabs(b):
    see = lambda what, want: b.expect(what, lambda: shown(b), want)
    titles = lambda: [t["title"] for t in b.tabs()]
    agent = Cdp(b.env["CB_CDP_SOCKET"])
    b.click(300, 158)
    b.type("mine ")
    for page in ("type.html", "b.html"):
        agent.call("Target.createTarget", url=b.url(page))
    see("out of the way", "a *type | type b")
    b.click(*AGENTS)
    see("opened", "a *type | *type b")
    time.sleep(.6)
    b.click(500, 248)
    b.type("its")
    b.expect("typed into the panel", titles, ["a", "v:mine", "v:its", "b"])
    b.key("Escape")
    see("closed", "a *type | type b")
    time.sleep(.3)
    b.type("own ")
    b.expect("typing goes on", titles, ["a", "v:mine own", "v:its", "b"])
    b.key("ctrl+shift+a")
    see("by the keyboard", "a *type | *type b")
    time.sleep(.4)
    b.click(620, 167)
    see("the other tab", "a *type | type *b")
    b.key("ctrl+l")
    b.type(b.web[7:] + "/guide.html\n")
    see("its address field", "a *type | type *guide")
    b.key("ctrl+w")
    see("only its tab is closed", "a *type | *type")
    b.click(120, 500)
    see("a click beside it", "a *type | type")
    time.sleep(.3)
    b.click(300, 158)
    b.type("again")
    b.expect("and typing", titles, ["a", "v:mine own again", "v:its"])
    b.click(*AGENTS)
    see("opened again", "a *type | *type")
    b.click(200, 77)
    see("another tab of the user", "*a type | type")
    time.sleep(.3)
    b.key("ctrl+w")
    see("one left", "*type | type")
    time.sleep(.3)
    b.key("ctrl+w")
    see("the agent keeps the window", "*newtab | type")


@test("a.html")
def test_taking_over_from_an_agent(b):
    agent = Cdp(b.env["CB_CDP_SOCKET"])
    agent.call("Target.createTarget", url=b.url("pop.html"))
    b.expect("behind", lambda: shown(b), "*a | pop")
    tab = b.tabs()[1]["id"]
    tell = lambda state: agent.call("ThuthiBrowser.setAgentSession", id="s1", name="job",
                                    color="blue", status="busy", state=state, tabIds=[tab])
    asked = lambda: agent.event("ThuthiBrowser.controlRequested")
    title = lambda: next(t["title"] for t in b.tabs() if t["id"] == tab)
    button, bring, popup, place = (1207, 205), (1263, 205), (300, 298), (300, 358)
    tell("working")
    b.click(*AGENTS)
    b.expect("in the panel", lambda: shown(b), "*a | *pop")
    time.sleep(.6)
    b.click(*place)
    time.sleep(.8)
    assert title() == "pop", "the user was asked for an agent"
    b.click(*button)
    assert asked() == {"id": "s1", "user": True}
    tell("taken")
    b.key("F5")
    b.expect("reload", title, "pop")
    time.sleep(.6)
    b.click(*place)
    time.sleep(1)
    assert title() == "pop", "answered without asking the user"
    b.key("Escape")
    b.expect("the user is asked", title, "geo:1")
    b.click(*popup)
    b.expect("popup in front", lambda: shown(b), "*a | pop *child")
    time.sleep(.5)
    b.click(*bring)
    b.expect("moved to the user's tabs", lambda: shown(b), "a *child | pop")
    b.key("ctrl+w")
    b.expect("back", lambda: shown(b), "*a | pop")
    b.key("ctrl+shift+a")
    b.expect("open again", lambda: shown(b), "*a | *pop")
    time.sleep(.4)
    b.click(*button)
    assert asked() == {"id": "s1", "user": False}
    tell("handed")
    b.key("Escape")
    time.sleep(.5)
    b.click(1100, 117)  # the button is wider now and says why
    b.expect("opened from the message", lambda: shown(b), "*a | *pop")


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


def visited(path, web):
    path.write_text(json.dumps([{"title": name, "url": f"{web}/{name}.html", "time": int(time.time() * 1000) - i * 1000}
                                for i, name in enumerate(("guide", "b", "type", "links"), 1)]))


@test("a.html", FILES={".local/share/thuthi-browser/thuthi-history.json": visited})
def test_history(b):
    kept = lambda: [h["title"] for h in b.data("thuthi-history.json")]
    b.key("ctrl+h")
    time.sleep(.7)
    for row in range(1, 4):  # the pages opened behind do not move the list
        b.click(1000, 258 + 44 * row, button=2)
        time.sleep(.4)
    b.expect("opened behind", b.names, "*a guide b type")
    b.key("Escape", "ctrl+h")
    time.sleep(.7)
    b.type("guide")
    time.sleep(.6)
    b.click(1000, 258)
    b.expect("found and opened by the first click", b.names, "*guide guide b type")
    time.sleep(.3)
    b.key("ctrl+h")
    time.sleep(.7)
    b.type("html")
    time.sleep(.6)
    b.expect("all of them", lambda: len(kept()), 9, 6)
    b.click(1261, 258)
    time.sleep(.3)
    b.click(1261, 258)
    b.expect("two entries deleted", lambda: len(kept()), 7, 6)
    b.key("Escape", "ctrl+l")
    b.type(b.url("file.bin\n"))
    b.expect("a file", lambda: (b.dir / "Downloads/file.bin").exists(), True)
    b.expect("leaves the page and its address", lambda: b.active()["url"], b.url("guide.html"))


@test("a.html")
def test_many_tabs(b):
    for _ in range(20):
        b.key("ctrl+t")
        time.sleep(.15)
    b.expect("opened", lambda: len(b.tabs()), 21)
    time.sleep(.6)
    b.click(1029, 77)
    b.expect("the last one is all in view, with its X", lambda: len(b.tabs()), 20)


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


@test("a.html", "type.html")
def test_windows(b):
    b.key("ctrl+n")
    b.expect("a second window", b.windows, ["a *type", "*newtab"])
    time.sleep(.8)
    b.type(f"{b.web[7:]}/b.html\n")
    b.expect("typing goes to the new window", b.windows, ["a *type", "*b"])
    b.quit()
    b.start()
    b.expect("both come back", b.windows, ["a *type", "*b"])
    time.sleep(.5)
    b.key("ctrl+shift+w")
    b.expect("one closed", lambda: len(b.windows()), 1)
    time.sleep(.6)
    b.key("ctrl+shift+t")
    b.expect("and opened again", lambda: len(b.windows()), 2)


@test("a.html")
def test_private_window(b):
    b.key("ctrl+shift+n")
    private = lambda: [w["private"] for w in b.api("GET", "/windows")["windows"]].count(True)
    b.expect("a private window", private, 1)
    time.sleep(1)
    b.type(f"{b.web[7:]}/signin.html?marker\n")
    time.sleep(1.2)
    b.click(230, 200)
    b.type("marker\tmarker\n")  # logs in
    time.sleep(3.2)  # everything is saved by then
    b.expect("scripts do not see it", b.windows, ["*a"])
    traces = lambda: b.run("grep", "-rl", "marker", str(b.dir / ".local"))
    assert not traces(), f"left on disk: {traces()}"
    b.key("ctrl+shift+w")
    b.expect("closed", private, 0)
    b.quit()
    assert not traces(), f"left on disk: {traces()}"


@test("a.html", "b.html", "type.html")
def test_pinning_and_tearing_off(b):
    b.key("ctrl+2", "ctrl+m")
    state = lambda name: [t["title"] for t in b.tabs() if t[name]]
    b.expect("muted", lambda: state("muted"), ["b"])
    b.click(440, 70, button=3)
    time.sleep(.5)
    b.key("Down", "Down", "Down", "Down", "Return")
    b.expect("pinned", lambda: state("pinned"), ["b"])
    b.expect("pinned tabs come first", b.names, "*b a type")
    time.sleep(.4)
    b.drag(420, 70, 30, 260)
    b.expect("torn off", b.windows, ["b *a", "*type"])
    time.sleep(1)
    b.type("abc")
    b.expect("typing in the torn off tab", lambda: "v:abc" in [t["title"] for t in b.tabs()], True)


@test("sound.html", "a.html")
def test_tabs_with_sound(b):
    audible = lambda: [t["title"] for t in b.tabs() if t["audible"]]
    b.key("ctrl+1")
    time.sleep(.4)
    for y, what in ((160, "an element"), (220, "an oscillator")):
        b.click(200, y)
        b.expect(what, audible, ["sound"])
        b.expect(f"{what} has ended", audible, [], 8)


@test("guide.html", "b.html")
def test_suggestions(b):
    b.key("ctrl+t")
    time.sleep(.6)
    b.type("127.0")
    time.sleep(.5)
    b.key("Return")
    b.expect("the host is completed", lambda: b.active()["url"], b.web + "/")
    b.key("ctrl+l")
    b.type("apples")
    time.sleep(.5)
    b.key("Down", "Return")
    b.expect("goes to the open tab", lambda: b.active()["title"], "Guide to apples")
    b.key("ctrl+w")
    time.sleep(.5)
    b.key("ctrl+t")
    time.sleep(.5)
    b.type("guide")
    time.sleep(.6)
    b.click(400, 197)
    b.expect("a click on a visited page", lambda: b.active()["title"], "Guide to apples")
    b.key("ctrl+l")
    b.type(b.web[7:] + "/a.html\n", delay=5)
    b.expect("typed quickly", lambda: b.active()["url"], b.web + "/a.html")


@test("pop.html", "guide.html")
def test_the_wheel_opens_tabs(b):
    """Behind the one in front, wherever something can be opened."""
    b.click(1000, 500)
    b.key("ctrl+l")
    b.type(b.url("a.html\n"), delay=5)
    b.expect("a page to go back from", b.names, "pop *a")
    b.click(130, 116, button=2)
    b.expect("back", b.names, "pop *a guide")
    b.click(200, 116, button=2)
    b.expect("the same page again", b.names, "pop *a guide a")
    b.key("alt+Left")
    b.expect("went back", b.names, "pop *guide guide a")
    b.run("xdotool", "keydown", "ctrl")
    b.click(165, 116)
    b.run("xdotool", "keyup", "ctrl")
    b.expect("forward, with Ctrl", b.names, "pop *guide guide a a")
    b.key("ctrl+h")
    time.sleep(.8)
    for _ in range(2):  # it stays open for more
        b.click(1000, 258, button=2)
        time.sleep(.4)
    b.expect("history", b.names, "pop *guide guide a a a a")
    b.key("Escape", "ctrl+l")
    b.type("guide to")
    time.sleep(.6)
    b.click(400, 197, button=2)
    b.expect("suggestion", b.names, "pop *guide guide a a a a guide")
    b.key("Escape", "Escape")
    count = len(b.tabs())
    b.key("ctrl+w", "ctrl+1")
    b.expect("the first tab", lambda: b.active()["title"], "pop")
    b.run("xdotool", "keydown", "shift")
    b.click(200, 165)
    b.run("xdotool", "keyup", "shift")
    b.expect("a window, with Shift", lambda: (len(b.windows()), len(b.tabs())), (2, count))


@test("a.html")
def test_searches_with_google(b):
    def engine():
        return b.data()["settings"]["searchEngine"]

    def search():
        b.key("ctrl+l")
        b.type("some words\n")
        time.sleep(.3)
        return b.active()["url"]
    b.expect("by default", lambda: "//www.google.com/" in search(), True, 6)
    b.quit()
    # Bing had been the default, and was saved without being chosen.
    saved = b.profile / "thuthi-ui.json"
    state = json.loads(saved.read_text())
    assert state["settings"]["searchEngine"] == "google"
    state["settings"]["searchEngine"] = "bing"
    saved.write_text(json.dumps(state))
    b.start("--open=" + b.url("a.html"))
    b.expect("chosen Bing stays", lambda: "//www.bing.com/" in search(), True, 6)
    b.quit()
    state = json.loads(saved.read_text())
    assert state["settings"]["searchEngine"] == "bing"
    del state["version"]
    saved.write_text(json.dumps(state))
    b.start("--open=" + b.url("a.html"))
    b.expect("Bing of an older version", lambda: "//www.google.com/" in search(), True, 6)


@test("a.html", "b.html", "links.html")
def test_dropping_links(b):
    link, words = (250, 160), (120, 275)
    b.expect("the tabs", b.names, "a b *links")
    b.carry(link, (330, 90), (340, 72))  # between the first two
    b.expect("a link between two tabs", b.names, "a *b b links")
    b.key("ctrl+4")
    time.sleep(.4)
    b.carry((250, 220), (240, 90), (200, 72))  # onto the first
    b.expect("a link on a tab", b.names, "*guide b b links")
    b.key("ctrl+4")
    time.sleep(.4)
    b.carry(link, (1000, 72))
    b.expect("a link behind the tabs", b.names, "guide b b links *b")
    b.key("ctrl+w", "ctrl+4")
    time.sleep(.4)
    b.carry(link, (1080, 300), (1080, 72))  # where the window is moved by
    b.expect("a link beside the tabs", b.names, "guide b b links *b")
    b.key("ctrl+w", "ctrl+4")
    time.sleep(.4)
    b.click(*words)  # a double click selects the word
    b.click(*words)
    time.sleep(.3)
    b.carry(words, (600, 116))
    b.expect("a word on the address bar", lambda: "words" in b.active()["url"], True, 6)
    b.key("ctrl+l")
    b.type(b.url("links.html\n"), delay=5)
    b.key("ctrl+shift+b")
    time.sleep(1)
    b.carry((250, 194), (400, 150))
    b.expect("a link on the favorites bar",
             lambda: [(f["title"], f["url"]) for f in b.data()["favorites"]],
             [("One link", b.url("b.html"))])


@test("a.html", FILES={".local/share/thuthi-browser/thuthi-ui.json":
                       {"settings": {"theme": "dark"}}})
def test_pages_are_white(b):
    def color():
        return b.pixels(700, 600, 1, 1).hex()

    b.key("ctrl+t")
    b.expect("our own page is dark", lambda: color() < "404040", True)
    b.type(b.url("b.html\n"), delay=5)
    b.expect("a page that names no colour", color, "ffffff")
    b.key("alt+Home")
    b.expect("our own again", lambda: color() < "404040", True)
    b.key("alt+Left")
    b.expect("and back", color, "ffffff")


@test("a.html", "links.html")
def test_window_is_moved_by_the_strip(b):
    def place():
        return b.run("xdotool", "getactivewindow", "getwindowgeometry", "--shell").split()[1:3]

    before = place()
    b.carry((250, 160), (800, 300))  # a link, let go in the page it is in
    b.expect("nothing came of it", b.names, "a *links")
    b.carry((1000, 72), (1040, 112))
    b.expect("the window moves", lambda: place() != before, True)


@test("links.html", "a.html")
def test_address_of_a_link(b):
    corner, right = (104, 822, 200, 20), (1100, 822, 190, 20)
    b.key("ctrl+1")
    b.point(600, 500)
    empty, far = b.pixels(*corner), b.pixels(*right)
    assert len(empty) == 200 * 20 * 3 and len(set(empty)) == 1, "the page is not empty there"
    b.point(250, 160)
    b.expect("shown for a link", lambda: b.pixels(*corner) != empty, True)
    first = b.pixels(*corner)
    b.point(250, 220)
    b.expect("another for the next", lambda: b.pixels(*corner) not in (first, empty), True)
    b.point(600, 500)
    b.expect("gone after it", lambda: b.pixels(*corner) == empty, True)
    b.type("x")  # it has taken no focus
    b.point(250, 160)
    b.expect("shown again", lambda: b.pixels(*corner) == first, True)
    b.point(180, 832)
    b.expect("it makes way", lambda: b.pixels(*right) != far or b.pixels(*corner) == empty, True)
    b.point(250, 160)
    time.sleep(.4)
    b.key("ctrl+2")
    b.expect("gone with the tab", lambda: b.pixels(*corner) == empty, True)


@test("a.html")
def test_where_back_leads(b):
    for page in ("b.html", "guide.html", "type.html"):
        b.key("ctrl+l")
        b.type(b.url(page + "\n"), delay=5)
        b.expect(page, lambda: b.active()["url"], b.url(page))
        time.sleep(.3)
    b.click(130, 116, hold=.7)
    time.sleep(.5)
    b.key("Down", "Down", "Return")
    b.expect("held down, the second line", lambda: b.active()["title"], "b")
    b.click(165, 116, button=3)
    time.sleep(.5)
    b.click(250, 184)
    b.expect("right button, the second line", lambda: b.active()["title"], "type")
    b.type("abc")
    b.expect("typing goes to the page", lambda: b.active()["title"], "v:abc")
    b.click(130, 116, hold=.7)
    time.sleep(.5)
    b.click(250, 152, button=2)
    b.expect("the wheel button", b.names, "*type guide")
    b.key("Escape")
    b.click(130, 116)
    b.expect("a short click goes back", lambda: b.active()["title"], "Guide to apples")


@test("a.html", "b.html", "guide.html", "type.html")
def test_closing_many_tabs(b):
    def menu(*keys):
        b.click(480, 70, button=3)  # the second tab
        time.sleep(.5)
        b.key(*["Up"] * keys[0], "Return")
    menu(3)
    b.expect("those behind it", b.names, "a *b")
    b.key("ctrl+shift+t", "ctrl+shift+t")
    b.expect("back in their places", b.names, "a b guide *type")
    menu(4)
    b.expect("all others", b.names, "*b")
    b.key("ctrl+shift+t", "ctrl+shift+t", "ctrl+shift+t")
    b.expect("and back again", b.names, "a b guide *type")
    b.key("ctrl+3", "ctrl+w")
    b.expect("closed", b.names, "a b *type")
    b.click(480, 70, button=3)
    time.sleep(.5)
    b.key("Up", "Up", "Up", "Return")
    b.expect("from the menu", b.names, "a b *guide type")
    b.key("ctrl+shift+d")
    time.sleep(.8)
    b.key("Escape")
    b.expect("all as favorites", lambda: [f["title"] for f in b.data()["favorites"]][1:],
             ["a", "b", "Guide to apples", "type"])
    b.key("ctrl+shift+Prior")
    b.expect("moved by keyboard", b.names, "a *guide b type")
    b.key("ctrl+shift+Next", "ctrl+shift+Next", "ctrl+shift+Next")
    b.expect("to the end", b.names, "a b type *guide")


@test("a.html", "guide.html", "type.html")
def test_looking_for_a_tab(b):
    b.key("ctrl+shift+e")
    time.sleep(.5)
    b.type("apples")
    time.sleep(.3)
    b.key("Return")
    b.expect("found by its title", lambda: b.active()["title"], "Guide to apples")
    b.key("ctrl+w", "ctrl+1")
    b.click(1140, 74)
    time.sleep(.5)
    b.type("gui")
    time.sleep(.3)
    b.key("Return")
    b.expect("a closed one", b.names, "a *guide type")
    b.key("ctrl+n")
    time.sleep(1)
    b.key("ctrl+shift+e")
    time.sleep(.5)
    b.type("type")
    time.sleep(.3)
    b.key("Return")
    b.expect("one in the other window", lambda: b.active()["title"], "type")
    time.sleep(.5)
    b.type("abc")
    b.expect("typing goes there", lambda: b.active()["title"], "v:abc")


@test("a.html", CB_SUGGEST_URL="{web}/complete?q=")
def test_searches_that_are_proposed(b):
    ASKED.clear()
    b.key("ctrl+t")
    time.sleep(.6)
    b.type("apple")
    b.expect("asked", lambda: ASKED[-1:], ["apple"])
    time.sleep(.4)
    b.key("Down", "Down", "Return")
    b.expect("the second proposal", lambda: "q=apple%20tree" in b.active()["url"].replace("+", "%20"),
             True, 6)
    ASKED.clear()
    b.key("ctrl+l")
    for text in ("127.0.0.1:1/x", "user@site", "http://apple", "secret.example/path"):
        b.type(text)
        time.sleep(.4)
        b.key("ctrl+a")
    left = [a for a in ASKED if any(c in a for c in "./@:")]
    assert not left, f"parts of addresses were sent: {left}"
    b.key("Escape", "Escape", "ctrl+shift+n")
    time.sleep(1.2)
    ASKED.clear()
    b.type("private words")
    time.sleep(.6)
    assert not ASKED, f"sent from a private window: {ASKED}"
    b.key("ctrl+shift+w")
    time.sleep(.5)
    b.key("ctrl+t")
    time.sleep(.6)
    b.type("apple")
    b.expect("asked again", lambda: ASKED[-1:], ["apple"])


@test("guide.html", "a.html")
def test_more_in_the_address_bar(b):
    b.key("ctrl+k")
    b.type("example")
    time.sleep(.3)
    b.key("ctrl+Return")
    b.expect("completed with Ctrl", lambda: "://www.example.com/" in b.active()["url"], True, 6)
    b.key("ctrl+1", "ctrl+t")
    time.sleep(.5)
    b.type(b.url("b.html\n"), delay=5)
    b.expect("visited", lambda: b.active()["title"], "b")
    b.key("ctrl+w", "ctrl+t")
    time.sleep(.5)
    visits = lambda: [h["url"] for h in b.data("thuthi-history.json")].count(b.url("b.html"))
    b.expect("noted", visits, 1)
    b.type("b.html")
    time.sleep(.5)
    b.key("Down", "Down", "shift+Delete")
    b.expect("forgotten", visits, 0)
    b.key("Escape", "Escape")
    # Copied from the page, pasted with the menu.
    b.key("ctrl+l")
    b.type(b.url("type.html"), delay=5)
    b.key("ctrl+a", "ctrl+x")
    b.click(600, 116, button=3)
    time.sleep(.5)
    b.key("Down", "Down", "Down")
    b.key("Return")
    b.expect("pasted and gone to", lambda: b.active()["title"], "type")
    time.sleep(.4)  # the title is there before the field
    b.type("abc")
    b.expect("typing goes to the page", lambda: b.active()["title"], "v:abc")
    b.key("alt+Home")
    b.expect("the new tab page", lambda: b.active()["url"], "thb://chrome/newtab.html")
    b.type("a word")
    time.sleep(.3)
    b.key("ctrl+a", "ctrl+x", "ctrl+l")


@test()
def test_shortcuts_of_the_new_tab(b):
    names = lambda: [s["title"] for s in b.data()["shortcuts"]]
    usual = ["YouTube", "NAVER", "GitHub", "위키백과", "Gmail", "Google"]
    b.click(410, 540)  # add
    time.sleep(.5)
    b.type("not an address\n")
    time.sleep(.5)
    b.key("ctrl+a")
    b.type(b.web[7:] + "/guide.html")
    b.key("Return")
    b.expect("added under its address", names, usual + ["127.0.0.1"])
    time.sleep(.5)
    b.point(410, 540)
    time.sleep(.3)
    b.click(452, 520)
    time.sleep(.5)
    b.key("ctrl+a")
    b.type("Guide\n")
    b.expect("renamed", names, usual + ["Guide"])
    time.sleep(.5)
    b.carry((419, 535), (650, 440), (642, 435))
    b.expect("moved", names, ["YouTube", "NAVER", "Guide", "GitHub", "위키백과", "Gmail", "Google"])
    b.click(642, 435)
    b.expect("opened", lambda: b.active()["title"], "Guide to apples")
    b.key("ctrl+t")
    time.sleep(.8)
    b.click(675, 417)
    time.sleep(.5)
    b.click(574, 552)
    b.expect("removed", names, usual)


@test("links.html", "paste.html")
def test_capturing_and_saving(b):
    downloads = b.dir / "Downloads"
    files = lambda: sorted(f.name for f in downloads.glob("*")) if downloads.exists() else []
    size = lambda name: struct.unpack(">II", (downloads / name).read_bytes()[16:24])
    b.key("ctrl+1", "ctrl+shift+s")
    time.sleep(.5)
    b.key("Down", "Return")
    b.expect("what can be seen", files, ["links.png"])
    time.sleep(.5)
    width, height = size("links.png")
    assert width == 1192 and 650 < height < 760, f"the picture is {width}x{height}"
    b.key("ctrl+2")
    time.sleep(.4)
    b.expect("copied as well", lambda: b.key("ctrl+v") or b.active()["title"],
             f"{width}x{height}")
    b.key("ctrl+1", "ctrl+shift+s")
    time.sleep(.5)
    b.key("Down", "Down", "Return")
    b.expect("all of it", files, ["links (1).png", "links.png"])
    time.sleep(.5)
    assert size("links (1).png")[1] > 3000, f"the long picture is {size('links (1).png')}"
    b.key("ctrl+s")
    b.expect("the page", lambda: "links.mhtml" in files(), True)
    time.sleep(.5)
    assert b"One link" in (downloads / "links.mhtml").read_bytes()
    b.key("ctrl+l")
    b.type(f"{downloads}/links.mhtml\n", delay=5)
    b.expect("it opens again", lambda: b.active()["title"], "links", 6)


@test("picture.html", "paste.html", "video.html")
def test_menus_of_pictures_and_videos(b):
    b.key("ctrl+1")
    time.sleep(.3)
    b.click(250, 220, button=3)
    time.sleep(.5)
    b.key("Down", "Down", "Down", "Return")
    time.sleep(.6)
    b.key("ctrl+2")
    time.sleep(.4)
    b.key("ctrl+v")
    b.expect("a copied picture", lambda: b.active()["title"], "320x200")
    b.key("ctrl+3")
    state = lambda: b.active()["title"]
    b.expect("a video", state, "false,false,false")
    for line, want in ((1, "true,false,false"), (2, "true,true,false"), (3, "true,true,true")):
        b.click(250, 180, button=3)
        time.sleep(.5)
        b.key(*["Down"] * line, "Return")
        b.expect(f"line {line} of its menu", state, want)


@test("pop.html")
def test_pausing_a_download(b):
    slow = lambda: b.dir / "Downloads/slow.bin"
    got = lambda: sum(f.stat().st_size for f in (b.dir / "Downloads").glob("*"))
    b.click(200, 400)
    time.sleep(1.5)
    b.click(1220, 217)
    time.sleep(.8)
    before = got()
    time.sleep(1.2)
    assert got() == before, "it goes on while paused"
    b.click(1220, 217)
    time.sleep(1.2)
    b.expect("it goes on", lambda: got() > before, True)
    b.click(1260, 217)
    b.expect("cancelled", got, 0)
    time.sleep(.5)
    b.click(1220, 217)
    b.expect("started again", lambda: got() > 0, True)


@test("a.html", "b.html", "type.html")
def test_tab_into_another_window(b):
    b.key("ctrl+n")
    time.sleep(1.2)
    b.key("ctrl+l")
    b.type(b.url("guide.html\n"), delay=5)
    b.expect("two windows", b.windows, ["a b *type", "*guide"])
    # Side by side.
    one, two = [w for w in b.run("xdotool", "search", "--onlyvisible", "--class", "thuthi").split()][:2]
    if "Guide" in b.run("xdotool", "getwindowname", one):
        one, two = two, one
    for window, x in ((one, 0), (two, 700)):
        b.run("xdotool", "windowsize", "--sync", window, "690", "600")
        b.run("xdotool", "windowmove", window, str(x), "100")
        time.sleep(.6)
    b.run("xdotool", "windowactivate", "--sync", one)
    time.sleep(.5)
    b.carry((100, 122), (300, 300), (800, 122))
    b.expect("moved over", b.windows, ["b *type", "*a guide"])
    time.sleep(.8)
    b.key("ctrl+w")
    b.expect("the one that came has the focus", b.windows, ["b *type", "*guide"])


@test("type.html", ONLINE=True)
def test_spelling(b):
    b.key("ctrl+t")
    time.sleep(.5)
    b.type(b.url("type.html\n"), delay=5)
    time.sleep(1)
    b.type("helllo ")
    time.sleep(12)  # the dictionary comes from the internet
    b.key("ctrl+a", "BackSpace")
    b.type("helllo ")
    time.sleep(2)
    b.click(125, 157, button=3)
    time.sleep(.6)
    b.key("Down", "Return")
    b.expect("corrected", lambda: b.active()["title"].strip(), "v:hello")


BOOKMARKS = {"roots": {"bookmark_bar": {"type": "folder", "name": "bar", "children": [
    {"type": "url", "name": "Imported", "url": "https://a.example/"},
    {"type": "folder", "name": "Work", "children": [
        {"type": "url", "name": "Inner", "url": "https://b.example/"}]}]}}}


@test("a.html", "type.html", FILES={".config/microsoft-edge/Default/Bookmarks": BOOKMARKS})
def test_favorites(b):
    def favorites():
        all_ = b.data()["favorites"]
        names = {f["id"]: f["title"] for f in all_}
        return sorted((names.get(f.get("parent"), ""), f["title"]) for f in all_)
    b.key("ctrl+1")
    time.sleep(.4)
    b.key("ctrl+d")
    b.expect("added", favorites, [("", "a")])
    time.sleep(.5)
    b.click(1140, 213)
    b.key("ctrl+a")
    b.type("Renamed\n")
    b.expect("renamed", favorites, [("", "Renamed")])
    time.sleep(.3)
    b.key("ctrl+shift+b")
    time.sleep(.6)
    b.click(400, 155, button=3)
    time.sleep(.5)
    b.key("Down", "Down", "Return")
    time.sleep(.7)
    b.key("Return")
    b.expect("a folder", favorites, [("", "Renamed"), ("", "새 폴더")])
    time.sleep(.4)
    b.drag(150, 155, 90, 1)
    b.expect("dropped into it", favorites, [("", "새 폴더"), ("새 폴더", "Renamed")])
    b.key("ctrl+2")
    time.sleep(.4)
    b.click(150, 155)
    time.sleep(.6)
    b.key("Down", "Return")
    b.expect("opened from the folder", lambda: b.active()["url"], b.web + "/a.html")
    b.key("ctrl+l")
    b.type("thb://chrome/settings.html#import\n")
    time.sleep(1.5)
    b.click(1100, 240)
    time.sleep(.5)
    b.click(454, 358)  # no passwords, which would need a vault
    b.click(1095, 464)
    b.expect("imported", lambda: [t for _, t in favorites() if t in ("Imported", "Work", "Inner")],
             ["Imported", "Work", "Inner"])


def sealed(text):
    """As Edge encrypts on a computer without a keyring."""
    key = hashlib.pbkdf2_hmac("sha1", b"peanuts", b"saltysalt", 1, 16)
    return b"v10" + subprocess.run(
        ["openssl", "enc", "-aes-128-cbc", "-K", key.hex(), "-iv", (b" " * 16).hex()],
        input=text, stdout=subprocess.PIPE, check=True).stdout


def edge_time(ago=0):
    return int((time.time() - ago + 11644473600) * 1000000)


def edge_database(*lines):
    def write(path, web):
        with contextlib.closing(sqlite3.connect(path)) as db:
            for line, *values in lines:
                db.execute(line.replace("{web}", web), values)
            db.commit()
    return write


EDGE = ".config/microsoft-edge/Default/"
EDGE_FILES = {
    EDGE + "Bookmarks": BOOKMARKS,
    EDGE + "History": edge_database(
        ("CREATE TABLE urls (id INTEGER PRIMARY KEY, url TEXT, title TEXT, hidden INTEGER)",),
        ("CREATE TABLE visits (id INTEGER PRIMARY KEY, url INTEGER, visit_time INTEGER, transition INTEGER)",),
        ("INSERT INTO urls VALUES (1, 'https://first.example/', 'First', 0), "
         "(2, 'https://second.example/', '두 번째', 0), (3, 'https://frame.example/', 'Frame', 0), "
         "(4, 'edge://settings/', 'Settings', 0)",),
        # A link, typed twice on one day, a frame, and a page of Edge itself.
        ("INSERT INTO visits VALUES (1, 1, ?, 0x30000000), (2, 2, ?, 0x30000001), "
         "(3, 2, ?, 0x30000001), (4, 3, ?, 0x30000003), (5, 4, ?, 0x30000001)",
         edge_time(9e6), edge_time(3), edge_time(2), edge_time(1), edge_time())),
    EDGE + "Login Data": edge_database(
        ("CREATE TABLE logins (origin_url TEXT, signon_realm TEXT, username_value TEXT, password_value BLOB, "
         "date_created INTEGER, date_password_modified INTEGER, blacklisted_by_user INTEGER, scheme INTEGER)",),
        ("INSERT INTO logins VALUES ('https://shop.example/in', 'https://shop.example/', 'hong', ?, 1, 1, 0, 0), "
         "('http://127.0.0.1/', '{web}/', 'edge@example.com', ?, 1, 1, 0, 0), "
         "('http://127.0.0.1/', '{web}/', 'other@example.com', ?, 1, 1, 0, 0), "
         "('http://open.example/', 'http://open.example/', 'hong', ?, 1, 1, 0, 0), "
         "('https://never.example/', 'https://never.example/', '', X'', 1, 1, 1, 0)",
         sealed(b"p1"), sealed("비밀 pw".encode()), sealed(b"p3"), sealed(b"p4"))),
    EDGE + "Cookies": edge_database(
        ("CREATE TABLE meta (key TEXT, value TEXT)",), ("INSERT INTO meta VALUES ('version', '24')",),
        ("CREATE TABLE cookies (host_key TEXT, name TEXT, value TEXT, encrypted_value BLOB, path TEXT, "
         "creation_utc INTEGER, expires_utc INTEGER, has_expires INTEGER, is_secure INTEGER, is_httponly INTEGER, "
         "last_access_utc INTEGER, priority INTEGER, samesite INTEGER, top_frame_site_key TEXT)",),
        ("INSERT INTO cookies VALUES ('127.0.0.1', 'session', '', ?, '/', ?, ?, 1, 0, 0, ?, 1, 1, ''), "
         "('.wide.example', 'id', '', ?, '/', ?, ?, 1, 1, 1, ?, 1, 0, ''), "
         "('old.example', 'id', '', ?, '/', 1, 2, 1, 1, 1, 1, 1, 0, '')",
         sealed(hashlib.sha256(b"127.0.0.1").digest() + b"signed-in"), edge_time(9), edge_time(-9e6), edge_time(9),
         sealed(hashlib.sha256(b".wide.example").digest() + b"7"), edge_time(9), edge_time(-9e6), edge_time(9),
         sealed(b"x"))),
}


@test("a.html", FILES=EDGE_FILES)
def test_import_from_edge(b):
    title = lambda: b.active()["title"]
    b.key("ctrl+l")
    b.type("thb://chrome/settings.html#import\n")
    time.sleep(1.5)
    b.click(1095, 214)
    time.sleep(.5)
    b.click(1095, 429)
    time.sleep(.8)
    b.type(f"{VAULT}\t{VAULT}\n")  # the passwords need a vault, and then it goes on
    b.expect("a vault", (b.profile / "thuthi-vault.json").exists, True, 10)
    b.expect("visits", lambda: [v["title"] for v in b.data("thuthi-history.json")],
             ["a", "두 번째", "First"], 6)
    b.expect("favorites", lambda: [f["title"] for f in b.data()["favorites"]], ["Imported", "Work", "Inner"])
    b.key("ctrl+l")
    b.type(b.web + "/session.html\n")
    b.expect("signed in there", title, "session=signed-in")
    b.key("ctrl+l")
    b.type(b.web + "/signin.html\n")
    b.expect("the form", title, "signin")
    b.click(230, 232)
    time.sleep(.6)
    b.key("Down", "Return")
    b.expect("a password", title, "edge@example.com:비밀 pw")
    b.key("ctrl+a", "BackSpace", "shift+Tab", "ctrl+a", "BackSpace")
    b.type("o")
    time.sleep(.6)
    b.click(230, 267)
    b.expect("the other one", title, "other@example.com:p3")


@test("theme.html", FILES={".local/share/thuthi-browser/thuthi-ui.json":
                           {"settings": {"theme": "dark"}}})
def test_dark_theme(b):
    title = lambda: b.active()["title"]
    b.expect("pages are told", title, "dark")
    b.key("ctrl+t")
    time.sleep(.5)
    b.type("thb://chrome/settings.html\n")
    time.sleep(1.5)
    b.click(1040, 277)  # light
    b.expect("saved", lambda: b.data()["settings"]["theme"], "light")
    b.key("ctrl+1")
    b.expect("pages are told of a change", title, "light")


@test("a.html")
def test_clearing_data(b):
    title = lambda: b.active()["title"]
    history = lambda: len(b.data("thuthi-history.json"))

    def clear(*boxes):
        b.key("ctrl+shift+Delete")
        time.sleep(.7)
        for y in boxes:
            b.click(949, y)
        b.click(1250, 382)

    b.key("ctrl+l")
    b.type(f"{b.web}/store.html\n")
    b.expect("stored", title, "cookies 1, local 1, databases 1")
    b.expect("history", history, 2)
    clear()
    b.expect("the history is gone", history, 0)
    b.key("ctrl+l")
    b.type(f"{b.web}/store.html?look\n")
    b.expect("the rest is not", title, "cookies 1, local 1, databases 1")
    clear(329)
    time.sleep(1.5)
    b.key("ctrl+r")
    b.expect("now it is", title, "cookies 0, local 0, databases 0")


@test("store.html")
def test_clearing_one_site(b):
    title = lambda: b.active()["title"]
    other = b.web.replace("127.0.0.1", "localhost")
    for page in ("store.html", "store.html?look"):
        b.key("ctrl+t")
        b.type(f"{other}/{page}\n")
        b.expect("stored", title, "cookies 1, local 1, databases 1")
    b.click(241, 117)
    time.sleep(.8)
    b.click(511, 692)
    b.expect("its data is gone", title, "cookies 0, local 0, databases 0")
    b.key("ctrl+l")
    b.type(f"{b.web}/store.html?look\n")
    b.expect("the other site keeps its data", title, "cookies 1, local 1, databases 1")


@test("script.html", "autopop.html")
def test_site_permissions(b):
    title = lambda: b.active()["title"]

    def choose(y, *keys):
        b.click(241, 117)
        time.sleep(.7)
        b.click(560, y)
        time.sleep(.5)
        b.key(*keys)
        time.sleep(.3)
        b.key("Escape", "ctrl+r")

    b.expect("popups are fine", b.names, "script autopop *child")
    b.key("ctrl+w", "ctrl+2")
    time.sleep(.4)
    choose(526, "Down", "Down", "Return")
    b.expect("popups are blocked", title, "blocked")
    b.expect("on this site", b.names, "script *autopop")
    choose(526, "Up", "Up", "Return")
    b.key("ctrl+1")
    time.sleep(.4)
    b.expect("scripts run", title, "script ran")
    choose(628, "Down", "Down", "Return")
    b.expect("scripts are off", title, "no script")
    choose(628, "Up", "Up", "Return")
    b.expect("scripts are on again", title, "script ran")


@test("pop.html")
def test_download_folder(b):
    (b.dir / "else").mkdir()
    b.key("ctrl+t")
    b.type("thb://chrome/settings.html#downloads\n")
    time.sleep(1.5)
    b.click(1106, 223)
    time.sleep(2)
    b.type(str(b.dir / "else"))
    time.sleep(.6)
    b.key("Return")
    b.expect("chosen", lambda: b.data()["settings"].get("downloadDir"), str(b.dir / "else"))
    time.sleep(.6)  # the dialog goes away
    b.click(1112, 276)  # ask every time
    b.expect("asks", lambda: b.data()["settings"].get("askDownload"), True)
    b.click(1112, 276)
    b.key("ctrl+1")
    b.click(200, 340)
    b.expect("saved there", (b.dir / "else/file.bin").exists, True)
    b.key("ctrl+2")
    time.sleep(6)  # the list of downloads goes away
    b.click(1112, 276)
    b.key("ctrl+1")
    b.click(200, 340)
    time.sleep(2)
    b.key("ctrl+a")
    b.type(f"{b.dir}/named.bin")
    time.sleep(.6)
    b.key("Return")
    b.expect("saved where asked", (b.dir / "named.bin").exists, True)


VAULT = "correct horse 9"


def log_in(b, user, password):
    b.key("ctrl+l")
    b.type(b.web + "/signin.html\n")
    b.expect("the form", lambda: b.active()["title"], "signin")
    time.sleep(.6)
    b.click(230, 200)
    b.type(f"{user}\t{password}\n")
    b.expect("logged in", lambda: b.active()["title"], "welcome")
    time.sleep(1.6)


def make_vault(b):
    log_in(b, "hong@example.com", "s3cret-pw")
    b.click(1140, 334)
    b.type(f"{VAULT}\t{VAULT}\n")
    b.expect("a vault", (b.profile / "thuthi-vault.json").exists, True, 10)
    time.sleep(.8)


@test("a.html")
def test_passwords(b):
    title = lambda: b.active()["title"]
    # Like the bridge of parallel-browser: there, but not using the user's tabs.
    bridge = Cdp(b.env["CB_CDP_SOCKET"])
    bridge.call("Target.setAutoAttach", autoAttach=True, waitForDebuggerOnStart=False,
                flatten=True)
    make_vault(b)
    saved = (b.profile / "thuthi-vault.json").read_text()
    assert (b.profile / "thuthi-vault.json").stat().st_mode & 0o777 == 0o600
    for word in ("hong", "s3cret", "127.0.0.1", "correct"):
        assert word not in saved, f"{word} can be read in the file"
    b.key("ctrl+l")
    b.type(b.web + "/signin.html\n")
    time.sleep(2)
    b.expect("nothing by itself", title, "signin")
    b.click(230, 200)
    time.sleep(.6)
    b.key("Escape")
    time.sleep(.4)
    b.click(230, 235)
    b.expect("only a list, and that is closed", title, "signin")
    b.click(230, 200)
    time.sleep(.6)
    b.type("other")
    time.sleep(.4)
    b.click(230, 235)
    b.expect("nobody of that name", title, "other:")
    b.click(230, 200)
    b.key("ctrl+a", "BackSpace")
    time.sleep(.6)
    b.click(230, 235)
    b.expect("filled in by a click", title, "hong@example.com:s3cret-pw")
    b.key("Return")
    b.expect("Enter logs in", title, "welcome")
    log_in(b, "hong@example.com", "newer-pw")
    b.click(1245, 279)  # save the changed one
    time.sleep(.6)
    b.quit()
    b.start()
    b.key("ctrl+l")
    b.type(b.web + "/signin.html\n")
    b.expect("after a restart", title, "signin")
    time.sleep(1)
    b.click(230, 200)
    time.sleep(.6)
    b.key("Down", "Return")  # opens the vault first
    time.sleep(.6)
    b.type("wrong password\n")
    time.sleep(2)
    b.key("Down", "Return")
    b.expect("a wrong password opens nothing", title, "signin")
    b.type(VAULT + "\n")
    b.expect("the right one does", title, "hong@example.com:newer-pw")


def evaluate(client, session, expression):
    return client.call("Runtime.evaluate", session=session, returnByValue=True,
                       awaitPromise=True, expression=expression)["result"].get("value")


def attach(client, target):
    return client.call("Target.attachToTarget", targetId=target, flatten=True)["sessionId"]


def refused(function, *args, **params):
    try:
        answer = function(*args, **params)
    except AssertionError:
        return True
    raise AssertionError(f"{args} {params} got {answer}")


@test("a.html")
def test_passwords_stay_with_the_user(b):
    """What programs on the CDP socket and web pages must not get to."""
    title = lambda: b.active()["title"]
    make_vault(b)
    agent = Cdp(b.env["CB_CDP_SOCKET"])

    # The settings: neither attached to, nor opened, nor prepared from a tab.
    b.api("POST", "/tabs", {"url": "thb://chrome/settings.html", "activate": True})
    time.sleep(1.2)
    settings = b.active()["targetId"]
    refused(agent.call, "Target.attachToTarget", targetId=settings, flatten=True)
    listed = [t["targetId"] for t in agent.call("Target.getTargets")["targetInfos"]]
    assert settings not in listed and listed, listed
    refused(agent.call, "Target.createTarget", url="thb://chrome/settings.html")
    b.key("ctrl+w")
    time.sleep(.5)

    # Other pages, the browser's own windows among them, by way of a web page.
    page = attach(agent, b.active()["targetId"])
    for method in ("Target.getTargets", "Target.createTarget", "Target.attachToBrowserTarget",
                   "Target.exposeDevToolsProtocol", "Browser.setPermission", "Tethering.bind"):
        refused(agent.call, method, session=page, url="about:blank", port=1)
    ask = ("fetch('thb://chrome/api/%s',{method:'POST',body:'{}'})"
           ".then(r=>r.text(),()=>'refused')")
    for path in ("state", "action?op=vaultLogins", "action?op=vaultPassword"):
        assert evaluate(agent, page, ask % path) == "refused"

    # That tab has been driven: nothing is filled in, and what the program left
    # there gets nowhere with our pages either.
    b.key("ctrl+l")
    b.type(b.web + "/signin.html\n")
    b.expect("the form", title, "signin")
    time.sleep(1)
    b.click(230, 221)
    time.sleep(.6)
    b.click(230, 256)
    b.expect("no list", title, "signin")
    b.key("ctrl+shift+l")
    time.sleep(.6)
    b.key("Return")
    time.sleep(.4)
    b.expect("not filled in", title, "signin")
    b.key("Escape")
    agent.call("Page.navigate", session=page, url="thb://chrome/newtab.html")
    time.sleep(1)
    for op in ("vaultLogins", "vaultPassword", "vaultCopy", "vaultLock", "vaultDestroy",
               "clearData", "setPermission"):
        answer = json.loads(evaluate(agent, page, ask % f"action?op={op}"))
        assert not answer["ok"] and "logins" not in answer, f"{op}: {answer}"
    assert json.loads(evaluate(agent, page, ask % "state"))["vault"] == {"state": "hidden"}
    before = b.active()["id"]
    b.key("ctrl+l")
    b.type("thb://chrome/settings.html\n")
    b.expect("the settings open in a clean tab",
             lambda: b.active()["title"] == "설정" and b.active()["id"] != before, True)


@test("a.html", "type.html")
def test_keys_of_programs_stay_in_the_page(b):
    title = lambda: b.active()["title"]
    client = Cdp(b.env["CB_CDP_SOCKET"])
    page = attach(client, b.active()["targetId"])

    def press(code, native, key, modifiers=0, **more):
        for kind in ("keyDown" if more else "rawKeyDown", "keyUp"):
            client.call("Input.dispatchKeyEvent", session=page, type=kind, key=key,
                        modifiers=modifiers, windowsVirtualKeyCode=code,
                        nativeVirtualKeyCode=native, **more)
        time.sleep(.3)

    press(65, 38, "a", text="a")
    b.expect("the page gets them", title, "v:a")
    for native in (0, 84, 28):
        press(84, native, "t", 2)
        press(87, native, "w", 2)
    b.expect("no shortcut of the browser", b.names, "a *type")
    b.key("ctrl+shift+Delete")  # the user has a menu open
    time.sleep(.7)
    visits = len(b.data("thuthi-history.json"))
    press(13, 36, "Enter")
    time.sleep(1.5)
    assert len(b.data("thuthi-history.json")) == visits, "Enter went to the menu"


@test("a.html")
def test_web_sites_and_the_vault(b):
    title = lambda: b.active()["title"]
    make_vault(b)
    vault = b.profile / "thuthi-vault.json"
    # A redirect of a web site, while a page of ours is still shown.
    for target in ("api/action?op=vaultDestroy", "settings.html", "chrome.html"):
        b.key("ctrl+t")
        time.sleep(.5)
        b.type(f"{b.web}/to/thb://chrome/{target}\n")
        time.sleep(1.2)
        assert vault.exists(), "a web site erased the vault"
        assert title() not in ("설정", "thuthi-browser"), f"redirected to {target}"
        b.key("ctrl+w")
        time.sleep(.3)
    # A page with the address of its site that is not trusted by it.
    b.key("ctrl+l")
    b.type(b.web + "/sandboxed/signin.html\n")
    b.expect("the form", title, "signin")
    time.sleep(1.5)
    b.key("ctrl+shift+l")
    time.sleep(.6)
    b.key("Return")
    time.sleep(.5)
    b.expect("not filled in", title, "signin")


@test("a.html")
def test_vault_file_survives(b):
    title = lambda: b.active()["title"]
    make_vault(b)
    b.key("ctrl+l")
    b.type("thb://chrome/settings.html#passwords\n")
    time.sleep(1.5)

    def change(old, new):
        b.click(989, 346)
        time.sleep(.6)
        b.type(f"{old}\t{new}\t{new}\n")

    def opens_with(password):
        b.start()
        b.key("ctrl+l")
        b.type(b.web + "/signin.html\n")
        b.expect("the form", title, "signin")
        time.sleep(1)
        b.key("ctrl+shift+l")
        time.sleep(.6)
        b.type(password + "\n")
        time.sleep(2.2)
        b.key("Down", "Return")
        b.expect(f"opened with {password}", title, "hong@example.com:s3cret-pw")

    old_file = (b.profile / "thuthi-vault.json").read_text()
    change(VAULT, "battery staple 7")
    time.sleep(1.2)  # in the middle of it
    os.killpg(b.process.pid, signal.SIGKILL)
    b.process.wait()
    now = VAULT if (b.profile / "thuthi-vault.json").read_text() == old_file \
        else "battery staple 7"
    opens_with(now)
    b.quit()
    # A file that cannot be read is not thrown away.
    (b.profile / "thuthi-vault.json").write_text(old_file[:200])
    b.start()
    log_in(b, "hong@example.com", "s3cret-pw")
    b.click(1140, 375)  # below the note about the damaged file
    b.type(f"{VAULT}\t{VAULT}\n")
    kept = lambda: [p.read_text() for p in b.profile.glob("thuthi-vault.json.old-*")]
    b.expect("the damaged file is kept", kept, [old_file[:200]], 10)


def free_port():
    with socket.create_server(("127.0.0.1", 0)) as s:
        return s.getsockname()[1]


def tailnet(phone_online=True):
    def node(name, system, address, user=7, **more):
        return {"ID": name, "HostName": name, "OS": system, "UserID": user, "Online": True,
                "TailscaleIPs": [address], **more}
    return {"BackendState": "Running", "Self": node("desk", "linux", "127.0.0.1"), "Peer": {
        "a": node("my phone", "android", "127.0.0.1", Online=phone_online),
        # Not the user's own: nobody may knock there.
        "b": node("theirs", "android", "127.0.0.2", user=8),
        "c": node("shared", "android", "127.0.0.3", ShareeNode=True),
        "d": node("tagged", "android", "127.0.0.4", Tags=["tag:x"]),
        "e": node("laptop", "windows", "100.64.0.3", Active=True, CurAddr="192.0.2.1:1")}}


def with_phone():
    return {"FILES": {"tailscale.json": tailnet()}, "CB_PHONE_PORT": str(free_port()), "CB_LINK_PORT": str(free_port())}


def link_phone(b):
    """The settings open in a tab of their own, and a phone that said yes."""
    answer = phone.Answer()
    answer.give("yes")
    door = phone.Door(int(b.env["CB_PHONE_PORT"]), answer)
    b.key("ctrl+t")
    time.sleep(.5)
    b.type("thb://chrome/settings.html#phone\n")
    b.expect("the settings", lambda: b.active()["title"], "설정")
    b.wait(lambda: door.key, "the key", 20)
    door.close()
    other = phone.Phone(door.key)
    assert other.port == int(b.env["CB_LINK_PORT"]), door.key
    assert other.call("Phone 1")["name"]
    time.sleep(.5)
    return other


@test("type.html", "a.html", **with_phone())
def test_phone(b):
    other = link_phone(b)
    b.key("ctrl+2")
    titles = lambda: [f["title"] for f in b.data().get("favorites", [])]
    b.click(1236, 117)
    other.expect("askTabs")
    other.send({"k": "tabs", "tabs": [{"t": "bad", "u": "javascript:alert(1)"},
                                      {"t": "from the phone", "u": b.url("b.html")}]})
    time.sleep(.6)
    b.click(1000, 209)  # send this page
    sent, page = other.expect("page")
    assert page["url"] == b.url("a.html"), page
    b.click(1000, 255)  # open the phone's tab
    b.expect("the phone's tab", b.names, "type a settings#phone *b")

    # What others write, and what was here before, does nothing.
    body = {"k": "page", "url": b.url("guide.html"), "title": "guide"}
    first = other.send(body)
    other.expect("ack")
    b.expect("a page behind this one", b.names, "type a settings#phone *b guide")
    other.send(body, first)
    other.send({**body, "url": "file:///etc/passwd"})
    other.expect("ack")
    # Whoever does not know the key gets nothing, not even a word.
    strangers = [b"nonsense", b"GET / HTTP/1.1\r\n\r", b"x" * 5000]
    for line in strangers:
        stranger = phone.Phone({"k": "link", "secret": base64.b64encode(bytes(16)), "port": other.port})
        stranger.call(None)
        stranger.say(line)
        assert stranger.hung_up() and not stranger.got, line
    stranger.call(None)
    stranger.send({"k": "hello", "name": "stranger"})
    assert stranger.hung_up() and not stranger.got
    stranger.secret = other.secret
    stranger.call(None)
    stranger.send({"k": "hello", "name": "from long ago"}, at=1)
    assert stranger.hung_up() and not stranger.got
    stranger.call(None)
    stranger.send({"k": "askTabs"})  # the right key, but no hello
    assert stranger.hung_up() and not stranger.got
    other.say(b"")
    other.expect("still here")
    other.send({"k": "askTabs"})
    tabs = [t["u"].split("/")[-1] for t in other.expect("tabs")[1]["tabs"]]
    assert tabs == ["type.html", "a.html", "b.html", "guide.html"], tabs

    # Favorites come together, and then follow what either side does.
    b.expect("its title", lambda: b.active()["title"], "b")
    b.key("ctrl+d")
    time.sleep(.5)
    b.key("Escape")
    wire = [{"t": "News"}, {"t": "one", "u": "https://one.example/", "p": 1},
            {"t": "two", "u": "https://two.example/"}]
    start = phone.favorites_hash(wire)
    other.send({"k": "favorites", "from": [], "items": wire})
    merged = other.expect("favorites")[1]
    assert merged["from"][0] == start, merged
    assert sorted(i["t"] for i in merged["items"]) == ["News", "b", "one", "two"], merged
    b.expect("them here", lambda: sorted(titles()), ["News", "b", "one", "two"])
    now = phone.favorites_hash(merged["items"])
    # At the same time one is renamed there and another added here.
    wire = [dict(i, t="uno") if i["t"] == "one" else i for i in merged["items"]]
    b.key("ctrl+2", "ctrl+d")
    other.send({"k": "favorites", "from": [now], "items": wire})
    b.expect("both changes", lambda: sorted(titles()), ["News", "a", "b", "two", "uno"], 6)
    b.key("Escape")
    renamed = phone.favorites_hash(wire)
    wire = [i for i in wire if i["t"] != "two"]
    other.send({"k": "favorites", "from": [renamed], "items": wire})
    b.expect("two is gone", lambda: sorted(titles()), ["News", "a", "b", "uno"], 6)
    time.sleep(1)
    other.forget()
    # A phone that lost everything takes nothing away.
    other.send({"k": "favorites", "from": [phone.favorites_hash(wire)], "items": []})
    assert len(other.expect("favorites")[1]["items"]) == 4
    assert len(titles()) == 4

    # It stays linked over a restart. What is sent while the phone is away
    # stays here until it comes back, and until it says that it has it.
    b.quit()
    assert other.hung_up()
    b.start()
    time.sleep(1)
    b.click(1236, 117)
    time.sleep(.6)
    b.click(1000, 209)
    time.sleep(.5)
    waiting = json.loads((b.profile / "thuthi-link.json").read_text())["outbox"]
    assert [o["message"]["k"] for o in waiting] == ["page"], waiting
    other.got.clear()
    other.call()
    other.expect("page")
    outbox = lambda: json.loads((b.profile / "thuthi-link.json").read_text())["outbox"]
    b.expect("nothing is left to send", outbox, [])
    # The newer of two connections is the phone.
    again = phone.Phone({"k": "link", "secret": base64.b64encode(other.secret), "port": other.port})
    again.call()
    assert other.hung_up()
    again.send({"k": "bye"})
    b.expect("the end", lambda: (b.profile / "thuthi-link.json").exists(), False)
    try:
        socket.create_connection(("127.0.0.1", other.port), timeout=2).close()
        raise AssertionError("the port is still open")
    except ConnectionRefusedError:
        pass


@test("type.html", **{**with_phone(), "FILES": {"tailscale.json": tailnet(False)}})
def test_phone_over_tailscale(b):
    """Nothing to type: only a yes on the phone."""
    first = phone.Answer()
    door = phone.Door(int(b.env["CB_PHONE_PORT"]), first)
    b.key("ctrl+t")
    time.sleep(.5)
    b.type("thb://chrome/settings.html#phone\n")
    time.sleep(2)
    assert not door.heard, "the phone is not there yet"
    (b.dir / "tailscale.json").write_text(json.dumps(tailnet()))
    switch = lambda: b.click(1108, 230)
    setting = lambda: b.data().get("settings", {}).get("linkPhone", True)
    switch()
    b.expect("off", setting, False)
    switch()
    b.expect("on again", setting, True)
    b.expect("a knock", lambda: len(door.heard), 1, 8)
    assert door.heard[0]["app"] == "thuthi-browser" and door.heard[0]["name"], door.heard
    first.give("no")
    b.expect("no is no", setting, False)
    time.sleep(1)
    assert len(door.heard) == 1

    door.answer = second = phone.Answer()
    second.give("yes")
    switch()
    b.wait(lambda: door.key, "the key", 8)
    other = phone.Phone(door.key)
    assert other.call()["favorites"]
    b.expect("the link", lambda: (b.profile / "thuthi-link.json").exists(), True)
    other.send({"k": "askTabs"})
    told = other.expect("tabs")[1]
    assert [t["u"].split("/")[-1] for t in told["tabs"]] == ["type.html"], told
    assert told["tailnet"]["name"] == "desk", told
    assert {(d["name"], d["path"]) for d in told["tailnet"]["devices"]} == {("my phone", ""), ("laptop", "direct")}, told
    # Unlinked on purpose, it does not come back by itself.
    knocks = len(door.heard)
    other.send({"k": "bye"})
    b.expect("the end", lambda: (b.profile / "thuthi-link.json").exists(), False)
    b.expect("off with it", setting, False)
    time.sleep(1)
    assert len(door.heard) == knocks
    door.close()


@test("a.html", **with_phone())
def test_logins_with_the_phone(b):
    title = lambda: b.active()["title"]
    def go(page):
        b.key("ctrl+l")
        b.type(b.web + page + "\n")
    cookie = lambda n, v, host="127.0.0.1", only=True, **more: {
        "n": n, "v": v, "h": host, "p": "/", "s": False, "o": only, "e": int(time.time() * 1000) + 10 ** 9, **more}
    offer = lambda site, *cookies: (other.send({"k": "logins", "sites": [{"s": site, "c": list(cookies)}]}),
                                    other.expect("ack"), time.sleep(.8))
    kept = lambda: json.loads((b.profile / "thuthi-link.json").read_text())

    go("/cookies.html?set=sid=mine")
    b.expect("logged in here", title, "sid=mine")
    other = link_phone(b)
    b.key("ctrl+1")
    other.send({"k": "askTabs"})
    sites = {s["s"]: s["c"] for s in other.expect("logins")[1]["sites"]}
    assert [(c["n"], c["v"], c["h"], c["o"]) for c in sites["127.0.0.1"]] == [("sid", "mine", "127.0.0.1", True)], sites
    # What the phone has already is not sent again.
    time.sleep(.6)
    other.forget()
    other.send({"k": "askTabs"})
    other.expect("tabs")
    time.sleep(1)
    other.receive()
    assert not [m for _, m in other.got if m["k"] == "logins"], other.got

    # Whoever is logged in stays that, whatever the phone has.
    offer("127.0.0.1", cookie("sid", "theirs"))
    offer("127.0.0.1", cookie("seen", "1"))
    offer("127.0.0.1", cookie("open", "1", only=False))
    go("/cookies.html?1")
    b.expect("still mine", title, "sid=mine")
    # Nor does it say one site and mean another.
    offer("other.example", cookie("evil", "1"))
    go("/cookies.html?2")
    b.expect("nothing else", title, "sid=mine")
    go("/cookies.html?drop=sid")
    b.expect("logged out", title, "nobody")
    full = (cookie("sid", "phone"), cookie("theme", "dark", only=False))
    offer("127.0.0.1", *full)
    go("/cookies.html?3")
    b.expect("logged in by the phone", lambda: sorted(title().split("; ")), ["sid=phone", "theme=dark"])
    # Logging out here lasts, though the phone still has it.
    go("/cookies.html?drop=sid")
    b.expect("logged out again", title, "theme=dark")
    offer("127.0.0.1", *full)
    go("/cookies.html?4")
    b.expect("it does not come back", title, "theme=dark")
    # Switched off, nothing comes or goes. No values in our own file.
    other.send({"k": "sync", "favorites": True, "logins": False})
    other.expect("ack")
    offer("127.0.0.1", cookie("sid", "late"))
    go("/cookies.html?set=sid=again")
    b.expect("again", lambda: "sid=again" in title(), True)
    other.forget()
    other.send({"k": "askTabs"})
    other.expect("tabs")
    time.sleep(1)
    other.receive()
    assert not [m for _, m in other.got if m["k"] == "logins"], other.got
    assert kept()["logins"] is False and "phone" not in json.dumps(kept()["loginsSeen"])


@test("type.html", **with_phone())
def test_vault_to_the_phone(b):
    make_vault(b)
    b.key("ctrl+l")
    b.type(b.url("type.html") + "\n")
    time.sleep(1)
    other = link_phone(b)
    assert not [m for _, m in other.got if m["k"] == "vault"]
    b.key("ctrl+2")
    time.sleep(.6)
    b.click(1100, 430)
    _, message = other.expect("vault")
    mine = json.loads((b.profile / "thuthi-vault.json").read_text())
    assert json.loads(message["file"]) == mine and set(mine) >= {"kdf", "key", "data"}
    b.click(1093, 224)  # unlink
    other.expect("bye")
    b.expect("the key is gone", lambda: (b.profile / "thuthi-link.json").exists(), False)


@test("english.html", ONLINE=True)
def test_translation(b):
    """Downloads the translation model, so it only runs when asked for by name."""
    time.sleep(1.5)
    b.click(1129, 117)
    time.sleep(.7)
    b.key("Return")
    b.expect("the title is Korean", lambda: any("가" <= c <= "힣" for c in b.active()["title"]),
             True, 60)
    time.sleep(1.5)
    page = Cdp(b.env["CB_CDP_SOCKET"])
    session = page.call("Target.attachToTarget", targetId=b.active()["targetId"],
                        flatten=True)["sessionId"]

    def text(expression):
        return page.call("Runtime.evaluate", session=session, returnByValue=True,
                         expression=expression)["result"].get("value")

    before = "Click here to continue reading the article about the weather."
    links = "[...document.links].map(a=>a.pathname).join()"
    assert text("p1.innerText") != before
    assert text(links) == "/a.html,/b.html", text(links)
    assert "code()" in text("p2.innerText")
    b.click(1129, 117)
    time.sleep(.7)
    b.click(1190, 331)  # show the original
    b.expect("the original is back", lambda: text("p1.innerText"), before)
    b.expect("and its title", lambda: b.active()["title"], "Spring weather")


ABOUT_BUTTON, UPDATE_BUTTON, RESTART_BUTTON = (1093, 644), (1209, 117), (1238, 285)


class Releases:
    """Stands in for GitHub: says what the latest version is, and has it.

    The next version is this browser with another number in it. The large files
    are links, so it is made in no time."""

    def __init__(self, b, version=None):
        self.app = b.dir / "programs/thuthi-browser"
        self.copy(b.binary, self.app)
        self.key = b.dir / "update.pem"
        subprocess.run(["openssl", "genpkey", "-algorithm", "ed25519", "-out", self.key], check=True)
        public = subprocess.run(["openssl", "pkey", "-in", self.key, "-pubout", "-outform", "DER"],
                                check=True, capture_output=True).stdout[-32:]
        self.version = version or "9" + (ROOT / "VERSION").read_text().strip()[1:]
        later = b.dir / "later/thuthi-browser"
        self.copy(b.binary, later)
        program = (later / "thuthi_browser_views").read_bytes()
        words = b"thuthi-browser version " + (ROOT / "VERSION").read_text().strip().encode()
        assert program.count(words) == 1
        (later / "thuthi_browser_views").write_bytes(
            program.replace(words, b"thuthi-browser version " + self.version.encode()))
        archive = b.dir / "later.tar.gz"
        subprocess.run(["tar", "czf", archive, "-C", later.parent, later.name], check=True)
        self.archive = archive.read_bytes()
        self.asked = []       # paths, and where in the file to start
        self.breaks_at = 0    # bytes after which the connection ends
        self.answers = {}
        releases = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                body = releases.answers.get(self.path)
                start = int((self.headers["Range"] or "bytes=0-")[6:-1])
                releases.asked.append((self.path, start))
                if body is None:
                    return self.send_error(404)
                self.send_response(206 if start else 200)
                self.send_header("Content-Length", str(len(body) - start))
                if start:
                    self.send_header("Content-Range", f"bytes {start}-{len(body) - 1}/{len(body)}")
                self.end_headers()
                end = len(body)
                if releases.breaks_at and self.path == "/new.tar.gz":
                    end, releases.breaks_at = releases.breaks_at, 0
                self.wfile.write(body[start:end])

            def log_message(self, *args):
                pass

        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.web = f"http://127.0.0.1:{self.server.server_port}"
        b.env.update(CB_UPDATE_URL=self.web + "/update.json",
                     CB_UPDATE_KEY=base64.b64encode(public).decode())
        b.binary = self.app / "thuthi_browser_views"

    @staticmethod
    def copy(binary, into):
        into.mkdir(parents=True)
        for file in binary.resolve().parent.iterdir():
            if file.name not in (binary.name, "cef_poc"):
                (into / file.name).symlink_to(file)
        shutil.copy(binary, into / "thuthi_browser_views")

    def offer(self, archive=None, version=None, key=None):
        """Publishes |archive| but says it is the good one."""
        data = json.dumps({
            "version": version or self.version, "page": self.web + "/notes",
            "files": {"linux-x64": {"url": self.web + "/new.tar.gz", "size": len(self.archive),
                                    "sha256": hashlib.sha256(self.archive).hexdigest()}}})
        text = self.key.with_name("data")
        text.write_text(data)
        signature = subprocess.run(["openssl", "pkeyutl", "-sign", "-inkey", key or self.key, "-rawin",
                                    "-in", text], check=True, capture_output=True).stdout
        self.answers = {"/new.tar.gz": archive or self.archive,
                        "/update.json": json.dumps({
                            "data": data, "signature": base64.b64encode(signature).decode()}).encode()}


def update(b):
    try:
        return b.api("GET", "/version")["update"]
    except OSError:  # between two browsers
        return {"state": "gone"}


def running(app):
    """The browser itself, not the processes of its pages."""
    for entry in pathlib.Path("/proc").glob("[0-9]*"):
        try:
            if os.readlink(entry / "exe") == str(app / "thuthi_browser_views") and \
                    b"--type=" not in (entry / "cmdline").read_bytes():
                return int(entry.name)
        except OSError:
            pass
    return None


@test("a.html")
def test_update(b):
    b.quit()
    releases = Releases(b)
    # Somebody else's key.
    other = b.dir / "other.pem"
    subprocess.run(["openssl", "genpkey", "-algorithm", "ed25519", "-out", other], check=True)
    releases.offer(key=other)
    b.start(b.url("b.html"))
    b.expect("looked", lambda: releases.asked, [("/update.json", 0)])
    time.sleep(.5)
    assert update(b)["state"] == "current" and "next" not in update(b), update(b)

    b.key("ctrl+t")
    b.type("thb://chrome/settings.html#about\n")
    time.sleep(1.5)


    def press_until(what, state):
        """Presses the button, which asks the server for something."""
        time.sleep(1.2)  # the page looks once a second
        asked = len(releases.asked)
        b.click(*ABOUT_BUTTON)
        b.expect(what, lambda: len(releases.asked) > asked and update(b)["state"], state, 15)

    press_until("refused again", "failed")
    # The right key, but another file.
    releases.offer(archive=releases.archive[:-9] + b"x" * 9)
    press_until("not the file that was signed", "failed")
    assert "올바르지" in update(b)["error"], update(b)
    assert not (releases.app.parent / ".thuthi-browser.update/thuthi-browser").exists()
    # The connection ends in the middle.
    releases.offer()
    releases.breaks_at = len(releases.archive) // 2
    press_until("broken off", "failed")
    press_until("fetched and unpacked", "ready")
    assert releases.asked[-1] == ("/new.tar.gz", len(releases.archive) // 2), releases.asked
    assert b.names().split()[-1].endswith("settings#about"), b.names()

    # The toolbar offers it. The tabs come back even if the user does not want
    # that otherwise.
    b.api("GET", "/tabs")
    b.click(*UPDATE_BUTTON)
    time.sleep(.6)
    before = running(releases.app)
    b.click(*RESTART_BUTTON)
    b.expect("the next version runs", lambda: update(b).get("version"), releases.version, 20)
    assert running(releases.app) != before
    b.expect("with the tabs", b.names, "a b *settings#about", 10)
    b.expect("nothing is left behind",
             lambda: [f.name for f in releases.app.parent.iterdir()], ["thuthi-browser"], 10)
    assert update(b)["state"] == "current", update(b)
    b.expect("its window has the keyboard", lambda: b.window() != "" and
             b.run("xdotool", "getactivewindow").strip() == b.window(), True)
    time.sleep(1)
    b.key("ctrl+t")
    b.type("again\n")
    b.expect("typed", lambda: len(b.tabs()), 4)
    os.kill(running(releases.app), signal.SIGTERM)
    b.expect("ended", lambda: running(releases.app), None, 10)


@test("a.html")
def test_update_on_closing(b):
    b.quit()
    releases = Releases(b)
    releases.offer()
    b.start()
    b.expect("fetched by itself", lambda: update(b)["state"], "ready", 15)
    assert b.quit() == 0
    b.expect("only the new one is there", lambda: (releases.app / "thuthi_browser_views").read_bytes().count(
        releases.version.encode()) > 0, True)
    b.start()
    b.expect("the next version", lambda: update(b)["version"], releases.version)
    # Without the wish for it, it only says that there is one.
    b.quit()
    state = b.data()
    state["settings"]["autoUpdate"] = False
    (b.profile / "thuthi-ui.json").write_text(json.dumps(state))
    releases.offer(version="10.0.0")
    fetched = len(releases.asked)
    b.start()
    b.expect("found", lambda: update(b)["state"], "found")
    time.sleep(1)
    assert [path for path, _ in releases.asked[fetched:]] == ["/update.json"], releases.asked
    # An older one is none.
    releases.offer(version="0.0.1")
    b.quit()
    b.start()
    time.sleep(1)
    assert update(b)["state"] == "current" and "next" not in update(b), update(b)
    # A folder that belongs to somebody else is left alone.
    releases.offer(version="10.0.0")
    b.quit()
    releases.app.parent.chmod(0o555)
    b.start()
    b.expect("only told", lambda: update(b)["state"], "manual")
    releases.app.parent.chmod(0o755)


def run(name, binary, web):
    function, urls, env, files = TESTS[name]
    browser = None
    started = time.monotonic()
    try:
        browser = Browser(binary, web, urls, env, files)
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
                for name in options.names or [n for n in TESTS if n not in ONLINE]]
        for job in concurrent.futures.as_completed(jobs):
            name, error, seconds = job.result()
            failed += error is not None
            print(f"{'FAIL' if error else 'ok  '} {name} ({seconds:.0f}s)" +
                  (f"\n     {error}" if error else ""), flush=True)
    print(f"{len(jobs) - failed}/{len(jobs)} passed")
    raise SystemExit(1 if failed else 0)


if __name__ == "__main__":
    main()
