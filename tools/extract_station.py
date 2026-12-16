#!/usr/bin/env python3
"""extract_station.py — turn *your own* DS Download Station cart dump into its
multiboot demo .nds files.

    usage: extract_station.py "DS Download Station - Volume 1 (USA).nds" outdir/

What it does
  * parses the NitroFS FAT from the DS cart header (0x40..0x4C)
  * every file that starts with the "LZOn" magic is a 16-byte header + raw
    lzo1x stream (the format the station uses for compressed multiboots):
        0x00 "LZOn" | 0x04 0x002FF171 | 0x08 u32 BE decompressed size
        0x0C u32 BE compressed size   | 0x10 lzo1x stream
  * decompresses with liblzo2 (lzo1x_decompress_safe via ctypes), zero pads to
    the declared size and writes it as an .nds (named after the banner title)
  * skips non-LZOn entries (the station's own program, icons, server, ...)

Needs liblzo2 (macOS: `brew install lzo`; Linux: package liblzo2-2 / lzo-dev).
This script contains no Nintendo content and works only on a file you supply.
"""
import ctypes
import ctypes.util
import os
import re
import struct
import sys


def find_lzo():
    for cand in ("/opt/homebrew/lib/liblzo2.dylib", "/usr/local/lib/liblzo2.dylib",
                 "/usr/lib/x86_64-linux-gnu/liblzo2.so.2", "/usr/lib/aarch64-linux-gnu/liblzo2.so.2",
                 ctypes.util.find_library("lzo2")):
        if cand and os.path.exists(cand):
            return ctypes.CDLL(cand)
    raise SystemExit("liblzo2 not found — install lzo / liblzo2")


LZO = find_lzo()
LZO.lzo1x_decompress_safe.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
                                       ctypes.POINTER(ctypes.c_size_t), ctypes.c_void_p]
LZO.lzo1x_decompress_safe.restype = ctypes.c_int


def decompress_lzon(blob):
    if blob[:4] != b"LZOn":
        return None
    decsz, compsz = struct.unpack_from(">II", blob, 8)
    src = blob[0x10:]
    out = ctypes.create_string_buffer(decsz + 0x10000)
    olen = ctypes.c_size_t(decsz + 0x10000)
    r = LZO.lzo1x_decompress_safe(src, len(src), out, ctypes.byref(olen), None)
    raw = out.raw[:olen.value]
    if r != 0 and len(raw) < decsz - 16:
        raise ValueError(f"lzo failed ({r}), got {len(raw)} of {decsz}")
    return raw.ljust(decsz, b"\0")          # tool pads the lzo tail with zeros


def banner_title(nds):
    icon_off = struct.unpack_from("<I", nds, 0x68)[0]
    if not icon_off or icon_off + 0x440 > len(nds):
        return ""
    b = nds[icon_off:icon_off + 0xA40]
    t = b[0x240:0x340].decode("utf-16le", "ignore").split("\x00")[0]
    return " / ".join(x.strip() for x in t.split("\n") if x.strip())


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    rom = open(sys.argv[1], "rb").read()
    outdir = sys.argv[2]
    os.makedirs(outdir, exist_ok=True)
    fat_off, fat_size = struct.unpack_from("<II", rom, 0x48)
    n = fat_size // 8
    found = 0
    for i in range(n):
        start, end = struct.unpack_from("<II", rom, fat_off + 8 * i)
        if end <= start or end > len(rom):
            continue
        blob = rom[start:end]
        if blob[:4] != b"LZOn":
            continue
        try:
            nds = decompress_lzon(blob)
        except Exception as e:
            print(f"[{i}] skip: {e}")
            continue
        title = banner_title(nds) or f"demo{i}"
        slug = re.sub(r"[^A-Za-z0-9]+", "_", title).strip("_")[:32] or f"demo{i}"
        path = os.path.join(outdir, f"{i}_{slug}.nds")
        open(path, "wb").write(nds)
        found += 1
        print(f"[{i}] {title!r:45s} {len(nds):8d} bytes -> {path}")
    print(f"{found} demos written to {outdir}/")


if __name__ == "__main__":
    main()
