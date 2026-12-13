#!/usr/bin/env python3
"""Writes seed inputs for the fuzz targets from the shared vectors, in each target's input format (see the comments at
the top of fuzz_frame.c and fuzz_device.c). Standard library only.

    python3 c/fuzz/seeds.py <output directory>    # writes <output>/fuzz_frame and <output>/fuzz_device
"""

import hashlib
import json
import struct
import sys
from pathlib import Path

VECTORS = Path(__file__).resolve().parents[2] / "vectors"


def load(name):
    return json.loads((VECTORS / f"{name}.json").read_text(encoding="utf-8"))


def frame_seeds():
    """fuzz_frame: a limit byte ((limit - 12) / 4), a read-size byte, then the bytes"""
    for case in load("frames"):
        limit_byte = min(255, max(0, (case["limit"] - 12) // 4))
        for step in (0, 6):
            yield f"{case['id']}-{step}", bytes([limit_byte, step]) + bytes.fromhex(case["input"])
    for case in load("base64"):
        yield f"base64-{case['id']}", bytes([253, 0]) + b"\x02~" + case["body"].encode() + b"\n"


def device_seeds():
    """fuzz_device: operations. Each session script becomes requests (operation 1: command, length, payload) and its
    other steps the matching operations; plus a few whole updates (operation 5)."""
    for script in load("sessions"):
        ops = b""
        for step in script["steps"]:
            if "request" in step:
                packet = bytes.fromhex(step["request"])
                payload = packet[8:-4]
                if len(payload) > 255:
                    continue
                ops += bytes([1, packet[1], len(payload)]) + payload
            elif "advance_ms" in step:
                ops += bytes([2]) + struct.pack("<H", min(step["advance_ms"], 0xFFFF))
            elif "poll" in step:
                ops += bytes([3])
            elif "set" in step:
                flags = step["set"]
                ops += bytes([4, (1 if flags.get("busy") else 0) | (2 if flags.get("fail_write") else 0)
                              | (4 if flags.get("fail_erase") else 0)])
        yield f"session-{script['id']}", ops
    for size, chunk in ((2, 1), (40, 7), (200, 47), (255, 48)):
        image = bytes((i * 13) & 0xFF for i in range(size))
        yield f"update-{size}", bytes([5, size, chunk - 1]) + image
    # An UPDATE_BEGIN whose SHA-256 and prefix are right, as a starting point for writes
    image = b"\x5a\x02" + bytes(30)
    begin = struct.pack("<I", len(image)) + hashlib.sha256(image).digest() + image[:16]
    yield "begin-raw", bytes([1, 0x10, len(begin)]) + begin


def main():
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    out = Path(sys.argv[1])
    for target, seeds in (("fuzz_frame", frame_seeds()), ("fuzz_device", device_seeds())):
        directory = out / target
        directory.mkdir(parents=True, exist_ok=True)
        count = 0
        for name, data in seeds:
            (directory / f"seed-{name}").write_bytes(data)
            count += 1
        print(f"{directory}: {count} seeds")
    return 0


if __name__ == "__main__":
    sys.exit(main())
