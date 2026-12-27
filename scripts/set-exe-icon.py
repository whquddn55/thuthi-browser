#!/usr/bin/env python3
"""Gives a Windows program another icon (Windows only).

Usage: set-exe-icon.py <program.exe> <icon.ico>
"""
import ctypes
import struct
import sys
from ctypes import wintypes

RT_ICON, RT_GROUP_ICON, ENGLISH = 3, 14, 0x409
exe, ico = sys.argv[1:3]
k = ctypes.WinDLL("kernel32", use_last_error=True)
ENUM_NAMES = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HMODULE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p)
ENUM_LANGS = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HMODULE, ctypes.c_void_p, ctypes.c_void_p, wintypes.WORD, ctypes.c_void_p)
k.LoadLibraryExW.restype = wintypes.HMODULE
k.LoadLibraryExW.argtypes = [wintypes.LPCWSTR, wintypes.HANDLE, wintypes.DWORD]
k.FreeLibrary.argtypes = [wintypes.HMODULE]
k.EnumResourceNamesW.argtypes = [wintypes.HMODULE, ctypes.c_void_p, ENUM_NAMES, ctypes.c_void_p]
k.EnumResourceLanguagesW.argtypes = [wintypes.HMODULE, ctypes.c_void_p, ctypes.c_void_p, ENUM_LANGS, ctypes.c_void_p]
k.BeginUpdateResourceW.restype = wintypes.HANDLE
k.BeginUpdateResourceW.argtypes = [wintypes.LPCWSTR, wintypes.BOOL]
k.UpdateResourceW.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, wintypes.WORD, ctypes.c_char_p, wintypes.DWORD]
k.EndUpdateResourceW.argtypes = [wintypes.HANDLE, wintypes.BOOL]


def check(ok):
    if not ok:
        raise ctypes.WinError(ctypes.get_last_error())
    return ok


# The icons that are there. A name is a number or a text.
old, texts = [], []
module = check(k.LoadLibraryExW(exe, None, 0x22))  # as a data file


def on_name(_, kind, name, __):
    if name >> 16:
        texts.append(ctypes.create_unicode_buffer(ctypes.wstring_at(name)))
        kept = ctypes.addressof(texts[-1])
    else:
        kept = name

    @ENUM_LANGS
    def on_lang(_, __, ___, lang, ____):
        old.append((kind, kept, lang))
        return True

    k.EnumResourceLanguagesW(module, kind, name, on_lang, None)
    return True


callback = ENUM_NAMES(on_name)
for kind in (RT_GROUP_ICON, RT_ICON):
    k.EnumResourceNamesW(module, kind, callback, None)
k.FreeLibrary(module)

data = open(ico, "rb").read()
count = struct.unpack_from("<HHH", data)[2]
update = check(k.BeginUpdateResourceW(exe, False))
for kind, name, lang in old:
    check(k.UpdateResourceW(update, kind, name, lang, None, 0))
group = struct.pack("<HHH", 0, 1, count)
for i in range(count):
    head = data[6 + 16 * i:22 + 16 * i]
    size, at = struct.unpack_from("<II", head, 8)
    group += head[:12] + struct.pack("<H", i + 1)
    check(k.UpdateResourceW(update, RT_ICON, i + 1, ENGLISH, data[at:at + size], size))
check(k.UpdateResourceW(update, RT_GROUP_ICON, 1, ENGLISH, group, len(group)))
check(k.EndUpdateResourceW(update, False))
print(f"{exe}: {len(old)} old icon entries replaced with {count}")
