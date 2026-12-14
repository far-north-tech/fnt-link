#!/usr/bin/env python3
"""Writes the fnt-link test vectors: JSON files in vectors/ for the TypeScript tests, and c/tests/vectors.h for the C
tests. Standard library only. Run from anywhere:

    python3 vectors/generate.py           # write the files
    python3 vectors/generate.py --check   # fail if any file differs from what would be written

The frame and packet expectations come from a direct transcription of the specification's rules (spec/protocol.md
sections 4 and 5), below. The update session expectations are written out by hand from sections 6 to 9.
"""

import base64
import hashlib
import json
import re
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VECTORS = ROOT / "vectors"
C_HEADER = ROOT / "c" / "tests" / "vectors.h"

MARKER = b"\x02\x7e"
MAX_PACKET = 1024
REQUEST, RESPONSE = 0x01, 0x02

CMD = {"IDENTIFY": 0x01, "RESET": 0x02, "ENTER_BOOTLOADER": 0x03, "UPDATE_BEGIN": 0x10, "UPDATE_WRITE": 0x11,
       "UPDATE_FINISH": 0x12, "UPDATE_ABORT": 0x13, "UPDATE_STATUS": 0x14}
ST = {"OK": 0x00, "PENDING": 0x01, "UNSUPPORTED": 0x10, "BAD_REQUEST": 0x11, "BAD_STATE": 0x12, "BUSY": 0x13,
      "BAD_OFFSET": 0x20, "TOO_LARGE": 0x21, "REJECTED": 0x22, "NOT_NEWER": 0x23, "STORAGE_ERROR": 0x24,
      "VERIFY_FAILED": 0x25, "INTERNAL_ERROR": 0x7F}
IDLE, RECEIVING, INSTALLED = 0, 1, 2


# ---------------------------------------------------------------------------------------------------------------------
# Reference model of sections 4 and 5

def packet(type_, command, seq, status=0, payload=b"", flags=0):
    head = struct.pack("<BBHBBH", type_, command, seq, status, flags, len(payload)) + payload
    return head + struct.pack("<I", zlib.crc32(head))


def frame(pkt, cr=False):
    return MARKER + base64.b64encode(pkt) + (b"\r\n" if cr else b"\n")


B64_ALPHABET = set(b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=")


def decode_body(body):
    """Section 4.4: strict, canonical base64. Returns the bytes or None."""
    if len(body) == 0 or len(body) % 4:
        return None
    stripped = body.rstrip(b"=")
    if len(body) - len(stripped) > 2 or b"=" in stripped:
        return None
    try:
        data = base64.b64decode(body, validate=True)
    except ValueError:
        return None
    return data if base64.b64encode(data) == body else None


def receive(data, limit):
    """Section 4.3. Returns events: ("text", bytes) with adjacent text merged, and ("packet", bytes) for each body that
    decoded. A held 0x02 at the end of the input is not emitted."""
    body_limit = 4 * ((limit + 2) // 3)
    events = []

    def text(b):
        if events and events[-1][0] == "text":
            events[-1][1].extend(b)
        else:
            events.append(("text", bytearray(b)))

    def finish(body):
        decoded = decode_body(bytes(body))
        if decoded is not None:
            events.append(("packet", bytearray(decoded)))

    state, body = "TEXT", bytearray()
    for c in data:
        if state == "TEXT":
            if c == 0x02:
                state = "MARK"
            else:
                text([c])
        elif state == "MARK":
            if c == 0x7E:
                body, state = bytearray(), "BODY"
            elif c == 0x02:
                text([0x02])
            else:
                text([0x02, c])
                state = "TEXT"
        elif state == "BODY":
            if c in B64_ALPHABET:
                body.append(c)
                if len(body) > body_limit:
                    state = "SKIP"
            elif c == 0x0D:
                state = "CR"
            elif c == 0x0A:
                finish(body)
                state = "TEXT"
            elif c == 0x02:
                state = "MARK"
            else:
                state = "SKIP"
        elif state == "CR":
            if c == 0x0A:
                finish(body)
                state = "TEXT"
            elif c == 0x02:
                state = "MARK"
            else:
                state = "SKIP"
        elif state == "SKIP":
            if c == 0x0A:
                state = "TEXT"
            elif c == 0x02:
                state = "MARK"
    return [(kind, bytes(value)) for kind, value in events]


def check_packet(data, limit, expected_type):
    """Section 5.3. Returns None when the packet is accepted, else the name of the first check that fails."""
    n = len(data)
    if n < 12 or n > limit:
        return "size"
    length = struct.unpack_from("<H", data, 6)[0]
    if n != 8 + length + 4:
        return "length"
    if zlib.crc32(data[:-4]) != struct.unpack_from("<I", data, n - 4)[0]:
        return "crc"
    if data[0] != expected_type:
        return "type"
    return None


def hx(b):
    return bytes(b).hex()


# ---------------------------------------------------------------------------------------------------------------------
# crc32, sha256, base64

def crc32_vectors():
    inputs = [("check", b"123456789"), ("empty", b""), ("zero", b"\x00"), ("ff", b"\xff"),
              ("header", bytes.fromhex("0101010000000000")), ("ramp-1024", bytes(i & 0xFF for i in range(1024)))]
    return [{"id": name, "input": hx(data), "crc": zlib.crc32(data)} for name, data in inputs]


def sha256_vectors():
    # FIPS 180-4 examples (NIST CSRC "SHA256.pdf", "SHA2_Additional.pdf"), plus block-boundary lengths
    inputs = [("empty", b""), ("abc", b"abc"),
              ("448-bit", b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
              ("896-bit", b"abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqr"
                          b"lmnopqrsmnopqrstnopqrstu"),
              ("55-bytes", b"a" * 55), ("56-bytes", b"a" * 56), ("64-bytes", b"a" * 64),
              ("ramp-1000", bytes(i & 0xFF for i in range(1000)))]
    vectors = [{"id": name, "input": hx(data), "repeat": 1, "sha256": hashlib.sha256(data).hexdigest()}
               for name, data in inputs]
    vectors.append({"id": "million-a", "input": hx(b"a"), "repeat": 1000000,
                    "sha256": hashlib.sha256(b"a" * 1000000).hexdigest()})
    return vectors


def base64_vectors():
    bodies = [
        ("one-byte", b"AA=="), ("two-bytes", b"AAA="), ("three-bytes", b"AAAA"), ("all-ones", b"////"),
        ("plus-slash", b"+/+/"), ("identify-request", base64.b64encode(packet(REQUEST, 1, 1))),
        ("empty", b""), ("one-char", b"A"), ("two-chars", b"AA"), ("three-chars", b"AAA"), ("five-chars", b"AAAAA"),
        ("pad-bits-one-byte", b"AB=="), ("pad-bits-two-bytes", b"AAB="), ("three-pads", b"A==="),
        ("four-pads", b"===="), ("pad-first", b"=AAA"), ("pad-inside", b"AA=A"), ("pad-group-then-more", b"AA==AAAA"),
        ("pad-group-twice", b"AA==AA=="), ("pad-mid-group", b"AAAA====")]
    out = []
    for name, body in bodies:
        decoded = decode_body(body)
        out.append({"id": name, "body": body.decode(), "valid": decoded is not None,
                    **({"decoded": hx(decoded)} if decoded is not None else {})})
    return out


# ---------------------------------------------------------------------------------------------------------------------
# frames

def frame_vectors():
    ident = packet(REQUEST, 1, 1)
    resp = packet(RESPONSE, 1, 7, 0, b"\x01a\x00")
    big = packet(RESPONSE, 0x80, 1, 0, bytes(i & 0xFF for i in range(MAX_PACKET - 12)))
    body = base64.b64encode(ident)
    cases = [
        ("frame-only", "4.1", 64, frame(ident)),
        ("frame-cr-lf", "4.1", 64, frame(ident, cr=True)),
        ("text-only", "4.3", 64, b"boot 1.2.0\r\nready\r\n"),
        ("text-frame-text", "4.2", 64, b"log line\r\n" + frame(ident) + b"after\r\n"),
        ("frame-mid-line", "4.3", 64, b"partial " + frame(ident) + b"\r\n"),
        ("two-frames", "4.3", 64, frame(ident) + frame(resp)),
        ("stx-in-text", "4.3", 64, b"a\x02b\r\n"),
        ("stx-stx-marker", "4.3", 64, b"\x02" + frame(ident)),
        ("stx-at-end", "4.3", 64, b"text\x02"),
        ("stx-tilde-text", "4.3", 64, b"x\x02y~\r\n"),
        ("truncated-then-frame", "4.3", 64, MARKER + body[:6] + frame(ident)),
        ("truncated-by-text", "4.3", 64, MARKER + body[:6] + b" lost text\nkept\n"),
        ("invalid-char", "4.3", 64, MARKER + body[:4] + b"!" + body[4:] + b"\nnext\n"),
        ("cr-then-other", "4.3", 64, MARKER + body + b"\rX\nnext\n"),
        ("cr-then-marker", "4.3", 64, MARKER + body + b"\r" + frame(ident)),
        ("empty-body", "4.4", 64, MARKER + b"\nnext\n"),
        ("bad-length-body", "4.4", 64, MARKER + body[:-1] + b"\n"),
        ("non-canonical-body", "4.4", 64, MARKER + b"AB==\n"),
        ("lf-cr-order", "4.1", 64, MARKER + body + b"\n\r"),
        ("not-checked-here", "4.3", 64, frame(ident[:-1] + b"\x00")),
        ("at-device-limit", "4.3", 64, frame(packet(REQUEST, 0x80, 1, 0, bytes(52)))),
        ("over-device-limit-body", "4.3", 64, frame(packet(REQUEST, 0x80, 1, 0, bytes(56))) + b"next\n"),
        ("decodes-over-limit", "4.3", 64, frame(packet(REQUEST, 0x80, 1, 0, bytes(53)))),
        ("host-max", "4.3", MAX_PACKET, frame(big)),
        ("host-over-max", "4.3", MAX_PACKET, frame(big + b"\x00\x00\x00") + b"next\n"),
        ("binary-text", "4.3", 64, bytes([0x00, 0xFF, 0x7E, 0x0D, 0x0A, 0x01])),
        ("skip-then-marker", "4.3", 64, MARKER + body[:4] + b"!junk" + frame(ident)),
        ("tilde-in-body", "4.3", 64, MARKER + body[:4] + b"~" + body[4:] + b"\nnext\n"),
        ("brace-in-body", "4.3", 64, MARKER + body[:4] + b"{" + body[4:] + b"\nnext\n"),
        ("long-text", "4.3", 64, (b"0123456789abcdef" * 13) + b"\r\n" + frame(ident) + b"z" * 70),
    ]
    out = []
    for name, section, limit, data in cases:
        events = receive(data, limit)
        out.append({"id": name, "section": section, "limit": limit, "input": hx(data),
                    "events": [{kind: hx(value)} for kind, value in events]})
    return out


# ---------------------------------------------------------------------------------------------------------------------
# packets

def packet_vectors():
    ident = packet(REQUEST, 1, 1)
    resp = packet(RESPONSE, 1, 0xBEEF, 0x22, b"no")
    cases = [
        ("request-ok", "device", 64, ident),
        ("response-ok", "host", MAX_PACKET, resp),
        ("flags-ignored", "device", 64, packet(REQUEST, 1, 2, 0, b"", flags=0xFF)),
        ("max-device", "device", 64, packet(REQUEST, 0x80, 1, 0, bytes(52))),
        ("over-device", "device", 64, packet(REQUEST, 0x80, 1, 0, bytes(53))),
        ("max-host", "host", MAX_PACKET, packet(RESPONSE, 0x80, 1, 0, bytes(MAX_PACKET - 12))),
        ("over-host", "host", MAX_PACKET, packet(RESPONSE, 0x80, 1, 0, bytes(MAX_PACKET - 11))),
        ("empty", "device", 64, b""),
        ("eleven-bytes", "device", 64, ident[:11]),
        ("length-says-more", "device", 64, (lambda p: p[:6] + b"\x01\x00" + p[8:])(ident)),
        ("length-says-less", "device", 64, (lambda p: p[:6] + b"\x00\x00" + p[8:])(packet(REQUEST, 1, 1, 0, b"x"))),
        ("length-huge", "device", 64, (lambda p: p[:6] + b"\xff\xff" + p[8:])(ident)),
        ("bad-crc", "device", 64, ident[:-1] + bytes([ident[-1] ^ 1])),
        ("bad-crc-header", "device", 64, bytes([ident[0]]) + b"\x02" + ident[2:]),
        ("response-to-device", "device", 64, resp),
        ("request-to-host", "host", MAX_PACKET, ident),
        ("type-zero", "device", 64, packet(0x00, 1, 1)),
        ("type-three", "host", MAX_PACKET, packet(0x03, 1, 1)),
    ]
    out = []
    for name, role, limit, data in cases:
        failure = check_packet(data, limit, REQUEST if role == "device" else RESPONSE)
        case = {"id": name, "role": role, "limit": limit, "bytes": hx(data), "valid": failure is None}
        if failure is None:
            type_, command, seq, status, flags, length = struct.unpack_from("<BBHBBH", data)
            case["header"] = {"type": type_, "command": command, "seq": seq, "status": status, "flags": flags,
                              "length": length}
            case["payload"] = hx(data[8:8 + length])
        else:
            case["failure"] = failure
        out.append(case)
    return out


# ---------------------------------------------------------------------------------------------------------------------
# identify payloads (host side, section 8.1) and compatibility (section 2.4)

def kv(entries):
    out = b""
    for key, value in entries:
        k = key.encode() if isinstance(key, str) else key
        v = value.encode() if isinstance(value, str) else value
        out += bytes([len(k)]) + k + bytes([len(v)]) + v
    return out


BASE = [("protocol", "0.1.0"), ("project", "example"), ("version", "1.2.0"), ("max_packet", "256"),
        ("timeout_ms", "1000"), ("commands", "01,02")]
UPDATE = [("commands", "01,02,10,11,12,13,14"), ("update_capacity", "65536"), ("update_header", "64")]


def with_(changes, remove=(), base=BASE):
    entries = [(k, v) for k, v in base if k not in remove and k not in dict(changes)]
    return entries + list(changes)


def identify_vectors():
    upd = with_(UPDATE)
    cases = [
        ("minimal", with_([]), None),
        ("all-standard", with_(UPDATE + [("variant", "v2"), ("serial", "0042-ABCD")]), None),
        ("project-keys", with_([("x_mode", "1"), ("x_build", "")]), None),
        ("unknown-key-ignored", with_([("later_key", "anything")]), None),
        ("any-order", list(reversed(with_([]))), None),
        ("version-prerelease", with_([("version", "2.0.0-rc.1+build.5")]), None),
        ("utf8-value", with_([("x_name", "Größe ✓ 測試")]), None),
        ("protocol-major-1", with_([("protocol", "1.4.2")]), None),
        ("max-packet-bounds", with_([("max_packet", "64"), ("timeout_ms", "60000")]), None),
        ("update-header-max", with_([("max_packet", "256"), ("update_header", "208")], base=upd), None),
        ("project-commands", with_([("commands", "01,80,ff")]), None),
        ("empty", [], "missing"),
        ("missing-protocol", with_([], remove=["protocol"]), "missing"),
        ("missing-project", with_([], remove=["project"]), "missing"),
        ("missing-version", with_([], remove=["version"]), "missing"),
        ("missing-max-packet", with_([], remove=["max_packet"]), "missing"),
        ("missing-timeout", with_([], remove=["timeout_ms"]), "missing"),
        ("missing-commands", with_([], remove=["commands"]), "missing"),
        ("duplicate-key", with_([]) + [("project", "other")], "duplicate"),
        ("key-uppercase", with_([("Project2", "x")]), "key"),
        ("key-digit-first", with_([("2key", "x")]), "key"),
        ("key-too-long", with_([("k" * 33, "x")]), "entry"),
        ("key-empty", with_([]) + [(b"", b"x")], "entry"),
        ("truncated-entry", None, "entry"),
        ("value-control-char", with_([("x_a", "a\tb")]), "value"),
        ("value-del", with_([("x_a", "a\x7fb")]), "value"),
        ("value-bad-utf8", with_([("x_a", b"\xc3\x28")]), "value"),
        ("protocol-leading-zero", with_([("protocol", "0.01.0")]), "protocol"),
        ("protocol-two-parts", with_([("protocol", "1.0")]), "protocol"),
        ("protocol-prerelease", with_([("protocol", "1.0.0-rc.1")]), "protocol"),
        ("protocol-too-big", with_([("protocol", "4294967296.0.0")]), "protocol"),
        ("project-uppercase", with_([("project", "Example")]), "project"),
        ("project-leading-dash", with_([("project", "-example")]), "project"),
        ("project-too-long", with_([("project", "a" * 33)]), "project"),
        ("variant-bad", with_([("variant", "v 2")]), "variant"),
        ("version-not-semver", with_([("version", "1.2")]), "version"),
        ("version-leading-zero", with_([("version", "1.02.0")]), "version"),
        ("serial-empty", with_([("serial", "")]), "serial"),
        ("serial-space", with_([("serial", "AB CD")]), "serial"),
        ("serial-too-long", with_([("serial", "A" * 65)]), "serial"),
        ("max-packet-low", with_([("max_packet", "63")]), "max_packet"),
        ("max-packet-high", with_([("max_packet", "1025")]), "max_packet"),
        ("max-packet-leading-zero", with_([("max_packet", "0256")]), "max_packet"),
        ("max-packet-sign", with_([("max_packet", "+256")]), "max_packet"),
        ("timeout-low", with_([("timeout_ms", "99")]), "timeout_ms"),
        ("timeout-high", with_([("timeout_ms", "60001")]), "timeout_ms"),
        ("commands-no-identify", with_([("commands", "02")]), "commands"),
        ("commands-unsorted", with_([("commands", "02,01")]), "commands"),
        ("commands-duplicate", with_([("commands", "01,01")]), "commands"),
        ("commands-uppercase", with_([("commands", "01,FF")]), "commands"),
        ("commands-space", with_([("commands", "01, 02")]), "commands"),
        ("commands-empty", with_([("commands", "")]), "commands"),
        ("update-partial", with_([("commands", "01,10,11")]), "commands"),
        ("update-keys-missing", with_([("commands", "01,02,10,11,12,13,14")]), "update"),
        ("update-keys-without-update", with_([("update_capacity", "1"), ("update_header", "0")]), "update"),
        ("update-capacity-zero", with_([("update_capacity", "0")], base=upd), "update"),
        ("update-capacity-too-big", with_([("update_capacity", "4294967296")], base=upd), "update"),
        ("update-header-too-big", with_([("max_packet", "256"), ("update_header", "209")], base=upd), "update"),
    ]
    out = []
    for name, entries, failure in cases:
        if name == "truncated-entry":
            payload = kv(BASE)[:-1]
        else:
            payload = kv(entries)
        case = {"id": name, "payload": hx(payload), "valid": failure is None}
        if failure is None:
            case["entries"] = {k: v for k, v in entries}
        else:
            case["failure"] = failure
        out.append(case)
    return out


def compat_vectors():
    pairs = [("0.1.0", "0.1.0", True), ("0.1.0", "0.1.7", True), ("0.1.3", "0.1.0", True), ("0.1.0", "0.2.0", False),
             ("0.2.0", "0.1.0", False), ("1.0.0", "1.9.3", True), ("1.9.3", "1.0.0", True), ("1.0.0", "2.0.0", False),
             ("1.0.0", "0.1.0", False), ("0.1.0", "1.0.0", False)]
    return [{"host": h, "device": d, "compatible": c} for h, d, c in pairs]


# ---------------------------------------------------------------------------------------------------------------------
# Update sessions against the reference device (vectors/README.md describes it)

REFERENCE_CONFIG = {
    "project": "example", "variant": "dev", "version": "1.0.0", "serial": "0042-ABCD", "max_packet": 64,
    "timeout_ms": 1000, "update_capacity": 64, "update_header": 4, "write_size": 8, "erased_value": 0xFF,
    "project_commands": [0x80], "project_keys": [["x_example", "1"]],
}
REFERENCE_IDENTIFY = kv([
    ("protocol", "0.1.0"), ("project", "example"), ("variant", "dev"), ("version", "1.0.0"), ("serial", "0042-ABCD"),
    ("max_packet", "64"), ("timeout_ms", "1000"), ("commands", "01,02,03,10,11,12,13,14,80"),
    ("update_capacity", "64"), ("update_header", "4"), ("x_example", "1")])

IMAGE = b"\x5a\x02" + bytes(range(0x10, 0x22))   # 20 bytes: magic, version 2, then data
IMAGE_SHA = hashlib.sha256(IMAGE).digest()


class Script:
    def __init__(self, name, section, description):
        self.name, self.section, self.description, self.seq, self.steps = name, section, description, 0, []

    def request(self, command, payload=b"", responses=(), events=(), seq=None, raw=None):
        """Sends a request. responses: (status, payload) pairs the device answers with, in order."""
        if seq is None:
            self.seq += 1
            seq = self.seq
        req = raw if raw is not None else packet(REQUEST, command, seq, 0, payload)
        command = req[1]
        resps = [packet(RESPONSE, command, seq, status, body) for status, body in responses]
        self.steps.append({"request": hx(req), "responses": [hx(r) for r in resps], "events": list(events)})
        return self

    def repeat(self, responses=None):
        """Sends the last request again, unchanged (section 6.3). By default the device answers with the final response
        it sent to it, and nothing else."""
        last = next(step for step in reversed(self.steps) if "request" in step)
        if responses is None:
            resps = last["responses"][-1:]
        else:
            req = bytes.fromhex(last["request"])
            seq = struct.unpack_from("<H", req, 2)[0]
            resps = [hx(packet(RESPONSE, req[1], seq, status, body)) for status, body in responses]
        self.steps.append({"request": last["request"], "responses": resps, "events": []})
        return self

    def set(self, **flags):
        self.steps.append({"set": flags})
        return self

    def advance(self, ms):
        self.steps.append({"advance_ms": ms})
        return self

    def poll(self):
        self.steps.append({"poll": True})
        return self

    def check(self, installed, storage=None):
        step = {"check": {"installed": installed}}
        if storage is not None:
            step["check"]["storage"] = hx(storage)
        self.steps.append(step)
        return self

    # Shorthands
    def begin(self, status="OK", size=len(IMAGE), sha=IMAGE_SHA, prefix=None, message=b""):
        if prefix is None:
            prefix = IMAGE[:min(size, 4)]
        return self.request(CMD["UPDATE_BEGIN"], struct.pack("<I", size) + sha + prefix, [(ST[status], message)])

    def write(self, offset, data, status="OK", next_offset=None):
        body = struct.pack("<I", next_offset) if status == "OK" else b""
        return self.request(CMD["UPDATE_WRITE"], struct.pack("<I", offset) + data, [(ST[status], body)])

    def finish(self, status="OK"):
        return self.request(CMD["UPDATE_FINISH"], b"", [(ST[status], b"")])

    def abort(self):
        return self.request(CMD["UPDATE_ABORT"], b"", [(ST["OK"], b"")])

    def status(self, state, size=0, offset=0):
        return self.request(CMD["UPDATE_STATUS"], b"",
                            [(ST["OK"], struct.pack("<B3xII", state, size, offset))])

    def to_json(self):
        return {"id": self.name, "section": self.section, "description": self.description, "steps": self.steps}


def session_vectors():
    s = []
    padded = IMAGE + b"\xff" * 4

    s.append(Script("identify", "8.1", "IDENTIFY, also with flags set, a bad CRC and a response-type packet ignored")
             .request(CMD["IDENTIFY"], b"", [(0, REFERENCE_IDENTIFY)])
             .request(0, raw=packet(REQUEST, 1, 2, 0, b"", flags=0xFF), seq=2,
                      responses=[(0, REFERENCE_IDENTIFY)])
             .request(0, raw=packet(REQUEST, 1, 3)[:-1] + b"\x00", seq=3)
             .request(0, raw=packet(RESPONSE, 1, 4), seq=4)
             .request(0, raw=packet(REQUEST, 1, 5, 0, b"x"), seq=5, responses=[(0, REFERENCE_IDENTIFY)]))
    s[-1].seq = 5

    s.append(Script("full-update", "9", "A whole update, FINISH repeated, IDENTIFY during the session, then RESET")
             .status(IDLE)
             .begin()
             .status(RECEIVING, 20, 0)
             .write(0, IMAGE[:16], next_offset=16)
             .request(CMD["IDENTIFY"], b"", [(0, REFERENCE_IDENTIFY)])
             .write(16, IMAGE[16:], next_offset=20)
             .finish()
             .check(True, padded)
             .status(INSTALLED, 20, 20)
             .finish()
             .request(CMD["RESET"], b"", [(0, b"")], events=["reset"]))

    s.append(Script("small-writes", "9.5", "Writes smaller than and across the write size, then one byte at a time")
             .begin()
             .write(0, IMAGE[:3], next_offset=3)
             .write(3, IMAGE[3:11], next_offset=11)
             .write(11, IMAGE[11:17], next_offset=17)
             .write(17, IMAGE[17:18], next_offset=18)
             .write(18, IMAGE[18:19], next_offset=19)
             .write(19, IMAGE[19:20], next_offset=20)
             .finish()
             .check(True, padded))

    s.append(Script("repeated-writes", "9.5", "Repeats acknowledged without storing; overlap and gaps are BAD_OFFSET")
             .begin()
             .write(0, IMAGE[:16], next_offset=16)
             .write(0, IMAGE[:16], next_offset=16)
             .write(8, IMAGE[8:16], next_offset=16)
             .write(0, b"\x00" * 4, next_offset=16)
             .write(12, IMAGE[12:20], status="BAD_OFFSET")
             .write(17, IMAGE[17:20], status="BAD_OFFSET")
             .status(RECEIVING, 20, 16)
             .write(16, IMAGE[16:], next_offset=20)
             .write(16, IMAGE[16:], next_offset=20)
             .finish()
             .check(True, padded))

    s.append(Script("prefix-mismatch", "9.5", "Bytes under the prefix must match it; the state does not change")
             .begin()
             .write(0, b"\x5a\x02\x10\x99" + IMAGE[4:16], status="REJECTED")
             .status(RECEIVING, 20, 0)
             .write(0, IMAGE[:2], next_offset=2)
             .write(2, b"\x11", status="REJECTED")
             .write(2, IMAGE[2:], next_offset=20)
             .finish())

    s.append(Script("verify-failed", "9.6", "A SHA-256 that does not match the stored image")
             .begin(sha=hashlib.sha256(b"other").digest())
             .write(0, IMAGE, next_offset=20)
             .finish("VERIFY_FAILED")
             .check(False)
             .status(IDLE)
             .finish("BAD_STATE"))

    s.append(Script("abort", "9.7", "ABORT in every state, and after INSTALLED the image is not installed")
             .abort()
             .begin()
             .write(0, IMAGE[:8], next_offset=8)
             .abort()
             .status(IDLE)
             .write(8, IMAGE[8:16], status="BAD_STATE")
             .begin()
             .write(0, IMAGE, next_offset=20)
             .finish()
             .check(True)
             .abort()
             .check(False)
             .status(IDLE))

    s.append(Script("begin-checks", "9.4", "UPDATE_BEGIN's checks, in order, and which ones end a session")
             .request(CMD["UPDATE_BEGIN"], struct.pack("<I", 20) + IMAGE_SHA + IMAGE[:3], [(ST["BAD_REQUEST"], b"")])
             .request(CMD["UPDATE_BEGIN"], struct.pack("<I", 20) + IMAGE_SHA + IMAGE[:5], [(ST["BAD_REQUEST"], b"")])
             .request(CMD["UPDATE_BEGIN"], struct.pack("<I", 0) + IMAGE_SHA, [(ST["BAD_REQUEST"], b"")])
             .request(CMD["UPDATE_BEGIN"], b"\x14\x00", [(ST["BAD_REQUEST"], b"")])
             .begin("TOO_LARGE", size=65, prefix=IMAGE[:4])
             .begin(size=64, prefix=IMAGE[:4])
             .begin(size=2, prefix=IMAGE[:2])
             .begin(size=1, prefix=IMAGE[:1])
             .begin()
             .write(0, IMAGE[:8], next_offset=8)
             .begin("TOO_LARGE", size=1000)
             .status(RECEIVING, 20, 8)
             .set(busy=True)
             .begin("BUSY")
             .status(RECEIVING, 20, 8)
             .set(busy=False)
             .begin("REJECTED", prefix=b"\x00\x02\x10\x11", message=b"bad magic")
             .status(IDLE)
             .begin()
             .begin("NOT_NEWER", prefix=b"\x5a\x01\x10\x11", message=b"not newer")
             .status(IDLE))

    s.append(Script("begin-restarts", "9.2", "UPDATE_BEGIN over a session, also over INSTALLED, starts a new one")
             .begin()
             .write(0, IMAGE[:16], next_offset=16)
             .begin()
             .status(RECEIVING, 20, 0)
             .write(0, IMAGE, next_offset=20)
             .finish()
             .check(True)
             .begin()
             .check(False)
             .status(RECEIVING, 20, 0))

    s.append(Script("write-checks", "9.5", "UPDATE_WRITE's checks, in order")
             .write(0, IMAGE[:4], status="BAD_STATE")
             .request(CMD["UPDATE_WRITE"], b"\x00\x00\x00", [(ST["BAD_REQUEST"], b"")])
             .begin()
             .request(CMD["UPDATE_WRITE"], b"\x00\x00\x00\x00", [(ST["BAD_REQUEST"], b"")])
             .write(16, IMAGE[16:] + b"\x00", status="BAD_REQUEST")
             .write(0xFFFFFFFF, b"\x00", status="BAD_REQUEST")
             .write(4, IMAGE[4:8], status="BAD_OFFSET")
             .finish("BAD_STATE")
             .write(0, IMAGE, next_offset=20)
             .finish()
             .write(0, IMAGE[:4], status="BAD_STATE"))

    s.append(Script("idle-timeout", "9.2", "A receiving session ends after SESSION_IDLE_MS without update requests")
             .begin()
             .advance(29999).poll()
             .status(RECEIVING, 20, 0)
             .advance(29999).poll()
             .request(CMD["IDENTIFY"], b"", [(0, REFERENCE_IDENTIFY)])
             .advance(1).poll()
             .status(IDLE)
             .write(0, IMAGE[:4], status="BAD_STATE")
             .begin()
             .write(0, IMAGE, next_offset=20)
             .finish()
             .advance(120000).poll()
             .status(INSTALLED, 20, 20))

    s.append(Script("idle-after-erase", "9.2", "The idle time counts from the final response, not from the request")
             .set(erase_ms=1500)
             .request(CMD["UPDATE_BEGIN"], struct.pack("<I", 20) + IMAGE_SHA + IMAGE[:4],
                      [(ST["PENDING"], b"")] * 3 + [(ST["OK"], b"")])
             .advance(29999).poll()
             .status(RECEIVING, 20, 0)
             .advance(20000).poll()
             .repeat()
             .advance(29999).poll()
             .status(RECEIVING, 20, 0)
             .advance(30000).poll()
             .status(IDLE))

    r = (Script("repeats", "6.3", "A repeat of the last request is answered from memory; anything else is handled")
         .set(erase_ms=1500)
         .request(CMD["UPDATE_BEGIN"], struct.pack("<I", 20) + IMAGE_SHA + IMAGE[:4],
                  [(ST["PENDING"], b"")] * 3 + [(ST["OK"], b"")])
         .repeat()
         .set(erase_ms=0)
         .write(0, IMAGE[:4], next_offset=4)
         .repeat()
         .set(fail_write=True)
         .write(4, IMAGE[4:8], status="STORAGE_ERROR")
         .repeat()
         .status(IDLE)
         .repeat()
         .set(fail_write=False)
         .begin(sha=hashlib.sha256(b"other").digest())
         .write(0, IMAGE, next_offset=20)
         .finish("VERIFY_FAILED")
         .repeat())
    finish_seq = r.seq
    # IDENTIFY makes the device forget the last request: the same FINISH again is then handled as a new request
    s.append(r.request(CMD["IDENTIFY"], b"", [(0, REFERENCE_IDENTIFY)])
             .repeat()
             .request(CMD["UPDATE_FINISH"], b"", [(ST["BAD_STATE"], b"")], seq=finish_seq))

    s.append(Script("same-seq-new-payload", "6.3", "A request with the last seq but another payload is a new request")
             .begin()
             .write(0, IMAGE[:8], next_offset=8)
             .request(CMD["UPDATE_WRITE"], struct.pack("<I", 8) + IMAGE[8:16], [(ST["OK"], struct.pack("<I", 16))],
                      seq=3)
             .status(RECEIVING, 20, 16))
    s[-1].seq = 3

    s.append(Script("pending", "6.3", "A slow erase sends PENDING every timeout_ms / 2, then the final response")
             .set(erase_ms=1500)
             .request(CMD["UPDATE_BEGIN"], struct.pack("<I", 20) + IMAGE_SHA + IMAGE[:4],
                      [(ST["PENDING"], b"")] * 3 + [(ST["OK"], b"")])
             .set(erase_ms=400)
             .begin())

    s.append(Script("storage-error", "9.2", "A failed write ends the session")
             .begin()
             .write(0, IMAGE[:4], next_offset=4)
             .set(fail_write=True)
             .write(4, IMAGE[4:8], status="STORAGE_ERROR")
             .status(IDLE)
             .set(fail_write=False)
             .set(fail_erase=True)
             .begin("STORAGE_ERROR")
             .status(IDLE))

    s.append(Script("commands", "6.4", "RESET, ENTER_BOOTLOADER, BUSY, unknown and project-defined commands")
             .request(0x04, b"", [(ST["UNSUPPORTED"], b"")])
             .request(0x00, b"", [(ST["UNSUPPORTED"], b"")])
             .request(0x7F, b"", [(ST["UNSUPPORTED"], b"")])
             .request(0x81, b"", [(ST["UNSUPPORTED"], b"")])
             .request(0x80, b"echo me", [(ST["OK"], b"echo me")])
             .set(busy=True)
             .request(CMD["RESET"], b"", [(ST["BUSY"], b"")])
             .request(CMD["ENTER_BOOTLOADER"], b"", [(ST["BUSY"], b"")])
             .request(CMD["IDENTIFY"], b"", [(0, REFERENCE_IDENTIFY)])
             .set(busy=False)
             .request(CMD["RESET"], b"x", [(ST["BAD_REQUEST"], b"")])
             .request(CMD["UPDATE_STATUS"], b"x", [(ST["BAD_REQUEST"], b"")])
             .request(CMD["ENTER_BOOTLOADER"], b"", [(ST["OK"], b"")], events=["bootloader"]))

    return [script.to_json() for script in s]


# ---------------------------------------------------------------------------------------------------------------------
# Output

def c_bytes(hexstr):
    data = bytes.fromhex(hexstr)
    if not data:
        return '""', 0
    return '"' + "".join(f"\\x{b:02x}" for b in data) + '"', len(data)


def c_string(s):
    return json.dumps(s, ensure_ascii=True)


def events_blob(events):
    """Frame events as one byte string: 'T' or 'P', u16 little-endian length, bytes; adjacent text merged."""
    out = b""
    for event in events:
        (kind, value), = event.items()
        data = bytes.fromhex(value)
        out += (b"T" if kind == "text" else b"P") + struct.pack("<H", len(data)) + data
    return out


def c_header(data):
    lines = ["/* Generated by vectors/generate.py from the same data as the JSON files in vectors/. Do not edit. */",
             "#ifndef FNT_LINK_TEST_VECTORS_H", "#define FNT_LINK_TEST_VECTORS_H", "", "#include <stddef.h>",
             "#include <stdint.h>", "",
             "typedef struct { const char *id; const char *bytes; size_t length; uint32_t crc; } crc32_vector_t;",
             "typedef struct { const char *id; const char *bytes; size_t length; uint32_t repeat; const char *sha256; }"
             " sha256_vector_t;",
             "typedef struct { const char *id; const char *body; int valid; const char *decoded; size_t decoded_length; }"
             " base64_vector_t;",
             "/* events: 'T' (text) or 'P' (packet), u16 little-endian length, the bytes; adjacent text merged */",
             "typedef struct { const char *id; size_t limit; const char *input; size_t input_length; const char *events;"
             " size_t events_length; } frame_vector_t;",
             "typedef struct { const char *id; int device; size_t limit; const char *bytes; size_t length; int valid; }"
             " packet_vector_t;",
             "/* kind: 'R' request (bytes: the packet; responses: each 'P' u16 length packet; events: 'r' reset, 'b'"
             " bootloader), 'S' set (name, value), 'A' advance (value ms), 'L' poll, 'C' check (value installed,"
             " bytes: storage or none) */",
             "typedef struct { char kind; const char *bytes; size_t length; const char *responses;"
             " size_t responses_length; const char *events; const char *name; uint32_t value; } session_step_t;",
             "typedef struct { const char *id; const session_step_t *steps; size_t count; } session_vector_t;", ""]

    lines.append("static const crc32_vector_t crc32_vectors[] = {")
    for v in data["crc32"]:
        b, n = c_bytes(v["input"])
        lines.append(f'    {{ {c_string(v["id"])}, {b}, {n}, 0x{v["crc"]:08x}u }},')
    lines += ["};", ""]

    lines.append("static const sha256_vector_t sha256_vectors[] = {")
    for v in data["sha256"]:
        b, n = c_bytes(v["input"])
        lines.append(f'    {{ {c_string(v["id"])}, {b}, {n}, {v["repeat"]}u, "{v["sha256"]}" }},')
    lines += ["};", ""]

    lines.append("static const base64_vector_t base64_vectors[] = {")
    for v in data["base64"]:
        b, n = c_bytes(v.get("decoded", ""))
        lines.append(f'    {{ {c_string(v["id"])}, {c_string(v["body"])}, {int(v["valid"])}, {b}, {n} }},')
    lines += ["};", ""]

    lines.append("static const frame_vector_t frame_vectors[] = {")
    for v in data["frames"]:
        b, n = c_bytes(v["input"])
        e, en = c_bytes(events_blob(v["events"]).hex())
        lines.append(f'    {{ {c_string(v["id"])}, {v["limit"]}u, {b}, {n}, {e}, {en} }},')
    lines += ["};", ""]

    lines.append("static const packet_vector_t packet_vectors[] = {")
    for v in data["packets"]:
        b, n = c_bytes(v["bytes"])
        lines.append(f'    {{ {c_string(v["id"])}, {int(v["role"] == "device")}, {v["limit"]}u, {b}, {n},'
                     f' {int(v["valid"])} }},')
    lines += ["};", ""]

    names = []
    for i, script in enumerate(data["sessions"]):
        name = f"session_{i}_steps"
        names.append((script["id"], name, len(script["steps"])))
        lines.append(f"static const session_step_t {name}[] = {{")
        for step in script["steps"]:
            if "request" in step:
                b, n = c_bytes(step["request"])
                blob = b"".join(b"P" + struct.pack("<H", len(bytes.fromhex(r))) + bytes.fromhex(r)
                                for r in step["responses"])
                r, rn = c_bytes(blob.hex())
                ev = "".join("r" if e == "reset" else "b" for e in step["events"])
                lines.append(f"    {{ 'R', {b}, {n}, {r}, {rn}, {c_string(ev)}, NULL, 0 }},")
            elif "set" in step:
                for key, value in step["set"].items():
                    lines.append(f"    {{ 'S', NULL, 0, NULL, 0, NULL, {c_string(key)}, {int(value)}u }},")
            elif "advance_ms" in step:
                lines.append(f"    {{ 'A', NULL, 0, NULL, 0, NULL, NULL, {step['advance_ms']}u }},")
            elif "poll" in step:
                lines.append("    { 'L', NULL, 0, NULL, 0, NULL, NULL, 0 },")
            elif "check" in step:
                b, n = c_bytes(step["check"].get("storage", ""))
                b = b if n else "NULL"
                lines.append(f"    {{ 'C', {b}, {n}, NULL, 0, NULL, NULL, {int(step['check']['installed'])}u }},")
        lines += ["};", ""]
    lines.append("static const session_vector_t session_vectors[] = {")
    for script_id, name, _ in names:
        lines.append(f"    {{ {c_string(script_id)}, {name}, sizeof({name}) / sizeof({name}[0]) }},")
    lines += ["};", ""]

    cfg = data["reference"]
    lines.append("/* The reference device's configuration (vectors/README.md) */")
    for key in ("project", "variant", "version", "serial"):
        lines.append(f"#define REFERENCE_{key.upper()} {c_string(cfg[key])}")
    for key in ("max_packet", "timeout_ms", "update_capacity", "update_header", "write_size", "erased_value"):
        lines.append(f"#define REFERENCE_{key.upper()} {cfg[key]}u")
    lines += ["", "#endif /* FNT_LINK_TEST_VECTORS_H */", ""]
    return "\n".join(lines)


def build():
    data = {"crc32": crc32_vectors(), "sha256": sha256_vectors(), "base64": base64_vectors(),
            "frames": frame_vectors(), "packets": packet_vectors(), "identify": identify_vectors(),
            "compat": compat_vectors(), "sessions": session_vectors(), "reference": REFERENCE_CONFIG}
    files = {VECTORS / f"{name}.json": json.dumps(value, indent=2, ensure_ascii=False) + "\n"
             for name, value in data.items()}
    files[C_HEADER] = c_header(data)
    return files


def main():
    check = "--check" in sys.argv[1:]
    stale = []
    for path, content in build().items():
        current = path.read_text(encoding="utf-8") if path.exists() else None
        if current == content:
            continue
        if check:
            stale.append(path.relative_to(ROOT))
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content, encoding="utf-8")
            print(f"wrote {path.relative_to(ROOT)}")
    if stale:
        print("Out of date (run python3 vectors/generate.py): " + ", ".join(map(str, stale)), file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
