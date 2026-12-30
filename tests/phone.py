#!/usr/bin/env python3
"""Stands in for the phone: its door at the Tailscale address, and the app."""
import base64
import hashlib
import json
import os
import select
import socket
import struct
import threading
import time
import zlib

ABOUT = b"thuthi-browser link 2"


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


# ---- the app at the phone's Tailscale address

class Door:
    """Waits for the computer to knock. |answer| is what the user presses."""
    def __init__(self, port, answer):
        self.answer, self.heard, self.key = answer, [], None
        self.version = 2
        self.socket = socket.create_server(("127.0.0.1", port))
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        try:
            while True:
                guest = self.socket.accept()[0]
                with guest, guest.makefile("rw") as talk:
                    say = lambda what, **more: (talk.write(json.dumps({"k": what, **more}) + "\n"), talk.flush())
                    self.heard.append(json.loads(talk.readline()))
                    say("wait", v=self.version)
                    self.answer.wait()
                    say(self.answer.what)
                    line = talk.readline()
                    if line:
                        self.key = json.loads(line)
        except (OSError, ValueError):
            pass

    def close(self):
        self.socket.close()


class Answer(threading.Event):
    def give(self, what):
        self.what = what
        self.set()


# ---- the phone

class Phone:
    """Has the key of a link and calls the computer."""
    def __init__(self, key):
        assert key["k"] == "link", key
        self.secret, self.port = base64.b64decode(key["secret"]), key["port"]
        self.got, self.buffer = [], b""

    def sub(self, use):
        return hashlib.blake2b(use.encode(), key=self.secret, digest_size=32).digest()

    def call(self, name="my phone"):
        self.socket = socket.create_connection(("127.0.0.1", self.port), timeout=5)
        self.buffer = b""
        if name:
            self.send({"k": "hello", "name": name, "logins": True})
            return self.expect("hello")[1]

    def hang_up(self):
        self.socket.close()

    def send(self, message, message_id=None, at=None):
        plain = json.dumps({**message, "at": at or int(time.time() * 1000)}).encode()
        message_id = message_id or os.urandom(8)
        self.say(base64.b64encode(seal(self.sub("key to computer"),
                                       message_id + struct.pack(">I", len(plain)) + zlib.compress(plain))))
        return message_id

    def say(self, line):
        self.socket.sendall(line + b"\n")

    def receive(self, seconds=.2):
        """Reads one line, if there is one. False once the computer has hung up."""
        if b"\n" not in self.buffer:
            if not select.select([self.socket], [], [], seconds)[0]:
                return True
            data = self.socket.recv(1 << 16)
            if not data:
                return False
            self.buffer += data
            if b"\n" not in self.buffer:
                return True
        line, self.buffer = self.buffer.split(b"\n", 1)
        if line.strip():
            plain = unseal(self.sub("key to phone"), base64.b64decode(line))
            message = json.loads(zlib.decompress(plain[12:]))
            self.got.append((plain[:8].hex(), message))
            if message["k"] in ("page", "vault", "favorites", "sync", "logins"):
                self.send({"k": "ack", "of": plain[:8].hex()})
        else:
            self.got.append(("", {"k": "still here"}))
        return True

    def forget(self):
        """Everything that has come so far."""
        while self.buffer or select.select([self.socket], [], [], .2)[0]:
            self.receive()
        self.got.clear()

    def hung_up(self, seconds=3):
        end = time.monotonic() + seconds
        try:
            while time.monotonic() < end:
                if not self.receive():
                    return True
        except OSError:
            return True
        return False

    def expect(self, kind, seconds=8):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            for item in self.got:
                if item[1]["k"] == kind:
                    self.got.remove(item)
                    return item
            if not self.receive():
                break
        raise AssertionError(f"the phone waits for {kind!r}, got {[m['k'] for _, m in self.got]}")


def favorites_hash(items):
    """Of what goes over the wire: [{t, u?, p?}]."""
    paths, text = [""], ""
    for item in items:
        path = paths[item.get("p", 0)]
        text += f"{path}\n{item['t']}\n{item.get('u', '')}\n"
        paths.append(path + item["t"] + "\x1f" if "u" not in item else path)
    return hashlib.blake2b(text.encode(), digest_size=16).hexdigest()
