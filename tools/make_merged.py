#!/usr/bin/env python3
"""make_merged.py — build a single "merged" flash image (what M5Burner / Launcher
entries ship) from the arduino build outputs, for the StickS3 layout in
firmware/ds_host/partitions.csv:

    0x00000  bootloader.bin
    0x08000  partitions.bin
    0x0e000  boot_app0.bin (arduino's otadata blob)
    0x20000  app.bin

gap bytes are 0xFF (erased flash). No flash-params are rewritten (unlike
`esptool merge-bin`, which patches the bootloader's flash settings and
bootloops this board) — regions are just written where they belong.
"""
import os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
B = os.path.join(ROOT, "docs")

LAYOUT = [(0x0, "bootloader.bin"), (0x8000, "partitions.bin"), (0xE000, "boot_app0.bin"), (0x20000, "app.bin")]

def main():
    boot_app0 = os.path.join(HERE, "boot_app0.bin")
    if not os.path.exists(boot_app0):
        sys.exit("missing tools/boot_app0.bin (copy from arduino core tools/partitions/boot_app0.bin)")
    parts = [(off, os.path.join(B, name) if name != "boot_app0.bin" else boot_app0) for off, name in LAYOUT]
    end = max(off + os.path.getsize(p) for off, p in parts)
    img = bytearray(b"\xff") * end
    for off, p in parts:
        data = open(p, "rb").read()
        img[off:off + len(data)] = data
        print(f"  {off:#07x} {len(data):9d}  {os.path.basename(p)}")
    out = os.path.join(ROOT, "release", "stick-dlplay-sticks3-merged.bin")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    open(out, "wb").write(img)
    print(f"wrote {out}: {len(img)} bytes")

if __name__ == "__main__":
    main()
