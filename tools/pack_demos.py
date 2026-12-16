#!/usr/bin/env python3
"""pack_demos.py — pack a set of extracted DL-Play demos into one blob for the
esp32 `demos` data partition.

usage:  pack_demos.py [label=path.nds ...]        (default set below)
output: firmware/ds_host/demos.bin (or ../ds_host/demos.bin)

layout:
    0x00  4s   magic b"KDS1"
    0x04  u32  count
    0x08  count * 32 bytes: { char name[24]; u32 offset; u32 size; }
    ...   blobs, 16-byte aligned
"""
import os
import struct
import sys

DEFAULT = [
    ("MK DS",        "demos/AMCEdemo.nds"),
    ("TROZEI",       "demos/APTEdemo.nds"),
    ("TETRIS DS",    "demos/ATTEdemo.nds"),
    ("DK PUSH",      "demos/ATTEpush.nds"),
]
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = (os.path.join(HERE, "..", "firmware", "ds_host", "demos.bin")
       if os.path.isdir(os.path.join(HERE, "..", "firmware", "ds_host"))
       else os.path.join(HERE, "..", "ds_host", "demos.bin"))
MAX_PART = 0x660000


def main():
    items = DEFAULT
    if len(sys.argv) > 1:
        items = []
        for a in sys.argv[1:]:
            label, _, path = a.partition("=")
            items.append((label, path))
    blobs = [(label, open(os.path.join(HERE, p) if not os.path.isabs(p) else p, "rb").read())
             for label, p in items]
    hdr_size = 8 + 32 * len(blobs)
    off = (hdr_size + 15) & ~15
    table = b""
    for label, data in blobs:
        table += struct.pack("<24sII", label.encode()[:23], off, len(data))
        off += (len(data) + 15) & ~15
    if off > MAX_PART:
        sys.exit(f"too big: {off} > {MAX_PART} ({off / 1048576:.2f} MB)")
    out = bytearray()
    out += b"KDS1" + struct.pack("<I", len(blobs))
    out += table
    out += b"\0" * (((hdr_size + 15) & ~15) - len(out))
    for label, data in blobs:
        out += data
        pad = (-len(data)) % 16
        out += b"\0" * pad
    open(OUT, "wb").write(out)
    print(f"wrote {OUT}: {len(out)} bytes / {MAX_PART} ({100 * len(out) / MAX_PART:.1f}%)")
    for i, (label, data) in enumerate(blobs):
        print(f"  {i} {label:12s} {len(data):9d}  {struct.unpack_from('<I', out, 8 + i * 32 + 24)[0]:#x}")


if __name__ == "__main__":
    main()
