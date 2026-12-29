#!/usr/bin/env python3
"""Finds the numbers of packaging/get-codecs.sh for a new engine.

  engine/find-codecs.py                 lists what the newest snap chromium-ffmpeg holds
  engine/find-codecs.py <folder in it>  prints the numbers for that one

The right one has the FFmpeg that Chromium's DEPS names (ffmpeg_revision): its
history shows the "Merge ... into sushi-<date>" that the folder is called after.
The snap is a squashfs image; its files lie in it as xz streams, one after another.
"""
import hashlib
import json
import lzma
import struct
import sys
import urllib.request

INFO = "https://api.snapcraft.io/v2/snaps/info/chromium-ffmpeg?fields=download,revision"


def fetch(url):
    with urllib.request.urlopen(urllib.request.Request(url, headers={"Snap-Device-Series": "16"})) as answer:
        return answer.read()


class Image:
    def __init__(self, data):
        self.data = data
        fields = struct.unpack_from("<IIIIIHHHHHHQQQQQQQQ", data, 0)
        self.block, compression, self.root = fields[3], fields[5], fields[11]
        inodes, folders, end = fields[15:18]
        if fields[0] != 0x73717368 or compression != 4:
            raise SystemExit("not a squashfs image with xz")
        self.inode_start, self.folder_start = inodes, folders
        self.inodes, self.inode_at = self.table(inodes, folders)
        self.folders, self.folder_at = self.table(folders, end)

    def table(self, at, end):
        out, starts = b"", {}
        while at < end:
            starts[at] = len(out)
            head, = struct.unpack_from("<H", self.data, at)
            piece = self.data[at + 2:at + 2 + (head & 0x7fff)]
            out += piece if head & 0x8000 else lzma.decompress(piece)
            at += 2 + len(piece)
        return out, starts

    def inode(self, reference):
        at = self.inode_at[self.inode_start + (reference >> 16)] + (reference & 0xffff)
        return struct.unpack_from("<H", self.inodes, at)[0], at + 16

    def entries(self, reference):
        kind, at = self.inode(reference)
        if kind == 1:
            block, _, size, offset = struct.unpack_from("<IIHH", self.inodes, at)
        else:
            _, size, block, _, _, offset = struct.unpack_from("<IIIIHH", self.inodes, at)
        at = self.folder_at[self.folder_start + block] + offset
        end, found = at + size - 3, {}
        while at < end:
            count, start = struct.unpack_from("<II", self.folders, at)
            at += 12
            for _ in range(count + 1):
                offset, _, _, length = struct.unpack_from("<HhHH", self.folders, at)
                found[self.folders[at + 8:at + 9 + length].decode()] = start << 16 | offset
                at += 9 + length
        return found

    def place(self, path):
        """Where the file begins, how long it is there, and what it is."""
        reference = self.root
        for name in path.split("/"):
            reference = self.entries(reference)[name]
        kind, at = self.inode(reference)
        if kind == 2:
            start, fragment, _, size = struct.unpack_from("<IIII", self.inodes, at)
            at += 16
        else:
            start, size, _, _, fragment = struct.unpack_from("<QQQII", self.inodes, at)
            at += 40
        blocks = struct.unpack_from(f"<{-(-size // self.block)}I", self.inodes, at)
        if fragment != 0xffffffff or any(block & 0x1000000 or not block for block in blocks):
            raise SystemExit("the file does not lie there in one piece of xz")
        length = sum(blocks)
        whole = lzma.decompress(self.data[start:start + length])
        assert len(whole) == size
        return start, length, whole


def newer_glibc(library):
    """Where the flags of what it asks of a glibc after 2.35 are (the .gnu.version_r section)."""
    start, = struct.unpack_from("<Q", library, 40)
    for i in range(struct.unpack_from("<H", library, 60)[0]):
        _, kind, _, _, at, _, link, count = struct.unpack_from("<IIQQQQII", library, start + 64 * i)
        if kind != 0x6ffffffe:
            continue
        names, = struct.unpack_from("<Q", library, start + 64 * link + 24)
        for _ in range(count):
            _, versions, _, first, following = struct.unpack_from("<HHIII", library, at)
            here = at + first
            for _ in range(versions):
                _, _, _, name, more = struct.unpack_from("<IHHII", library, here)
                text = library[names + name:library.index(b"\0", names + name)].decode()
                if text.startswith("GLIBC_2.") and int(text.split(".")[1]) > 35:
                    yield text, here + 4
                here += more
            at += following


def main():
    channel = next(c for c in json.loads(fetch(INFO))["channel-map"] if c["channel"]["architecture"] == "amd64"
                   and c["channel"]["name"] == "stable")
    url = channel["download"]["url"]
    image = Image(fetch(url))
    if len(sys.argv) < 2:
        return print(*(name for name in image.entries(image.root) if name.startswith("chromium-ffmpeg")), sep="\n")
    start, length, library = image.place(f"{sys.argv[1]}/chromium-ffmpeg/libffmpeg.so")
    print(f"url={url}\nfrom={start}\nsize={length}\noriginal={hashlib.sha256(library).hexdigest()}")
    changed = bytearray(library)
    for version, at in newer_glibc(library):
        print(f"flag={at}  # {version}")
        changed[at] = 2
    print(f"final={hashlib.sha256(changed).hexdigest()}")


main()
