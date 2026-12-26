#!/usr/bin/env python3
"""Stands in for the phone, and for the relay between it and the browser.

  tests/phone.py PORT        a relay (the part of ntfy that is used) on its own
"""
import base64
import hashlib
import http.server
import json
import os
import re
import socket
import struct
import sys
import threading
import time
import urllib.request
import zlib

ABOUT = b"thuthi-browser link 1"


# ---- XChaCha20-Poly1305, which Python does not have

def _rounds(state):
    x = list(state)

    def quarter(a, b, c, d):
        for to, by, turn, left in ((a, b, d, 16), (c, d, b, 12), (a, b, d, 8), (c, d, b, 7)):
            x[to] = (x[to] + x[by]) & 0xffffffff
            mixed = x[turn] ^ x[to]
            x[turn] = (mixed << left | mixed >> (32 - left)) & 0xffffffff
    for _ in range(10):
        for column in range(4):
            quarter(column, 4 + column, 8 + column, 12 + column)
        for i in range(4):
            quarter(i, 4 + (i + 1) % 4, 8 + (i + 2) % 4, 12 + (i + 3) % 4)
    return x


_WORDS = struct.unpack("<4I", b"expand 32-byte k")


def _block(key, nonce, counter):
    state = (*_WORDS, *struct.unpack("<8I", key), counter, *struct.unpack("<3I", nonce))
    return struct.pack("<16I", *((a + b) & 0xffffffff for a, b in zip(_rounds(state), state)))


def _keys(key, nonce):
    x = _rounds((*_WORDS, *struct.unpack("<8I", key), *struct.unpack("<4I", nonce[:16])))
    return struct.pack("<8I", *x[:4], *x[12:]), bytes(4) + nonce[16:]


def _xor(key, nonce, data):
    stream = b"".join(_block(key, nonce, 1 + i) for i in range((len(data) + 63) // 64))
    return bytes(a ^ b for a, b in zip(data, stream))


def _mac(key, nonce, cipher):
    one_time = _block(key, nonce, 0)
    r = int.from_bytes(one_time[:16], "little") & 0x0ffffffc0ffffffc0ffffffc0fffffff
    s = int.from_bytes(one_time[16:32], "little")
    pad = lambda data: data + bytes(-len(data) % 16)
    text = pad(ABOUT) + pad(cipher) + struct.pack("<QQ", len(ABOUT), len(cipher))
    total = 0
    for i in range(0, len(text), 16):
        total = (total + int.from_bytes(text[i:i + 16] + b"\1", "little")) * r % (2 ** 130 - 5)
    return ((total + s) % 2 ** 128).to_bytes(16, "little")


def seal(key, plain):
    nonce = os.urandom(24)
    sub = _keys(key, nonce)
    cipher = _xor(*sub, plain)
    return nonce + _mac(*sub, cipher) + cipher


def unseal(key, sealed):
    sub = _keys(key, sealed[:24])
    assert _mac(*sub, sealed[40:]) == sealed[24:40], "not from the browser"
    return _xor(*sub, sealed[40:])


# ---- the relay

class Relay(http.server.BaseHTTPRequestHandler):
    topics = {}
    news = threading.Condition()

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"])).decode()
        if self.server.refuse:
            self.server.refused += 1
            return self.send_error(self.server.refuse)
        assert len(body) <= 4096
        with Relay.news:
            event = {"id": base64.b32encode(os.urandom(10)).decode(), "time": int(time.time()),
                     "event": "message", "topic": self.path[1:], "message": body}
            Relay.topics.setdefault(self.path[1:], []).append(event)
            Relay.news.notify_all()
        answer = json.dumps(event).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(answer)))
        self.end_headers()
        self.wfile.write(answer)

    def do_GET(self):
        found = re.fullmatch(r"/(\w+)/json\?(poll=1&)?since=(\w+)", self.path)
        if not found or self.server.refuse:
            return self.send_error(self.server.refuse or 404)
        topic, poll, since = found.groups()
        self.send_response(200)
        self.send_header("Content-Type", "application/x-ndjson")
        self.end_headers()
        say = lambda event: (self.wfile.write(json.dumps(event).encode() + b"\n"), self.wfile.flush())
        with Relay.news:
            events = Relay.topics.setdefault(topic, [])
            at = next((i + 1 for i, e in enumerate(events) if e["id"] == since), 0)
        try:
            if not poll:
                say({"id": "x", "event": "open", "topic": topic})
            quiet = time.monotonic()
            while not self.server.refuse:
                with Relay.news:
                    if at >= len(events) and not poll:
                        Relay.news.wait(1)
                    new = events[at:]
                for event in new:
                    say(event)
                    at += 1
                if poll:
                    return
                if time.monotonic() - quiet > 20:
                    quiet = time.monotonic()
                    say({"id": "x", "event": "keepalive", "topic": topic})
        except OSError:
            pass  # it hung up

    def log_message(self, *args):
        pass


# ---- the app at the phone's Tailscale address

class Door:
    """Waits for the computer to knock. |answer| is what the user presses."""
    def __init__(self, port, answer):
        self.answer, self.heard, self.code = answer, [], None
        self.socket = socket.create_server(("127.0.0.1", port))
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        try:
            while True:
                guest = self.socket.accept()[0]
                with guest, guest.makefile("rw") as talk:
                    say = lambda what: (talk.write(json.dumps({"k": what}) + "\n"), talk.flush())
                    self.heard.append(json.loads(talk.readline()))
                    say("wait")
                    self.answer.wait()
                    say(self.answer.what)
                    line = talk.readline()
                    if line:
                        self.code = json.loads(line)["code"]
        except OSError:
            pass

    def close(self):
        self.socket.close()


class Answer(threading.Event):
    def give(self, what):
        self.what = what
        self.set()


# ---- the phone

class Phone:
    def __init__(self, code):
        found = re.fullmatch(r"THB1((?:-[A-Z2-7]{4}){7})(?: (\S+))?", code.strip())
        assert found, f"no code: {code!r}"
        raw = base64.b32decode(found[1].replace("-", "") + "====")
        self.secret, check = raw[:16], raw[16:17]
        assert hashlib.blake2b(self.secret, digest_size=1).digest() == check
        self.relay = found[2] or "https://ntfy.sh"
        self.seen, self.parts = set(), {}
        self.got = []

    def sub(self, use, size=32):
        return hashlib.blake2b(use.encode(), key=self.secret, digest_size=size).digest()

    def send(self, message, message_id=None, at=None):
        message = {**message, "at": at or int(time.time() * 1000)}
        plain = json.dumps(message).encode()
        whole = struct.pack(">I", len(plain)) + zlib.compress(plain)
        message_id = message_id or os.urandom(8)
        parts = [whole[i:i + 2990] for i in range(0, len(whole), 2990)]
        for i, part in enumerate(parts):
            sealed = seal(self.sub("key to computer"), message_id + bytes([i, len(parts)]) + part)
            self.post(base64.b64encode(sealed))
        return message_id

    def post(self, body):
        topic = "thb" + self.sub("topic to computer", 16).hex()
        urllib.request.urlopen(urllib.request.Request(f"{self.relay}/{topic}", body), timeout=5)

    def receive(self):
        """What came since the last time, as (id, message)."""
        topic = "thb" + self.sub("topic to phone", 16).hex()
        new = []
        with urllib.request.urlopen(f"{self.relay}/{topic}/json?poll=1&since=all", timeout=5) as answer:
            for line in answer:
                event = json.loads(line)
                if event["event"] != "message" or event["id"] in self.seen:
                    continue
                self.seen.add(event["id"])
                plain = unseal(self.sub("key to phone"), base64.b64decode(event["message"]))
                parts = self.parts.setdefault(plain[:8], {})
                parts[plain[8]] = plain[10:]
                if len(parts) == plain[9]:
                    whole = b"".join(parts[i] for i in range(plain[9]))
                    new.append((plain[:8].hex(), json.loads(zlib.decompress(whole[4:]))))
        self.got += new
        return new

    def expect(self, kind, seconds=8):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            for item in self.got:
                if item[1]["k"] == kind:
                    self.got.remove(item)
                    return item
            self.receive()
            time.sleep(.1)
        raise AssertionError(f"the phone waits for {kind!r}, got {[m['k'] for _, m in self.got]}")


def favorites_hash(items):
    """Of what goes over the wire: [{t, u?, p?}]."""
    paths, text = [""], ""
    for item in items:
        path = paths[item.get("p", 0)]
        text += f"{path}\n{item['t']}\n{item.get('u', '')}\n"
        paths.append(path + item["t"] + "\x1f" if "u" not in item else path)
    return hashlib.blake2b(text.encode(), digest_size=16).hexdigest()


def serve(port=0):
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), Relay)
    server.daemon_threads = True
    server.refuse = 0  # a status to answer with instead
    server.refused = 0
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


if __name__ == "__main__":
    print(serve(int(sys.argv[1])).server_port, flush=True)
    threading.Event().wait()
