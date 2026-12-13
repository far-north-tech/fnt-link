import { describe, expect, it } from "vitest";
import {
  FrameReceiver,
  TYPE_REQUEST,
  TYPE_RESPONSE,
  buildPacket,
  checkPacket,
  crc32,
  encodeFrame,
  isCompatible,
  parseIdentify,
} from "../src/index.js";
import { bytes, hex, vectors } from "./vectors.js";

type Event = { text: string } | { packet: string };

/** Runs input through a receiver in chunks of `chunk` bytes (0: all at once); adjacent text merged. */
function receive(input: Uint8Array, limit: number, chunk = 0): Event[] {
  const events: Event[] = [];
  const rx = new FrameReceiver(
    {
      onText: (t) => {
        const last = events.at(-1);
        if (last && "text" in last) last.text += hex(t);
        else events.push({ text: hex(t) });
      },
      onPacket: (p) => events.push({ packet: hex(p) }),
    },
    limit,
  );
  const step = chunk || Math.max(1, input.length);
  for (let i = 0; i < input.length; i += step) rx.push(input.subarray(i, i + step));
  return events;
}

describe("crc32", () => {
  for (const v of vectors<{ id: string; input: string; crc: number }[]>("crc32")) {
    it(v.id, () => {
      const data = bytes(v.input);
      expect(crc32(data)).toBe(v.crc);
      const half = data.length >> 1;
      expect(crc32(data.subarray(half), crc32(data.subarray(0, half)))).toBe(v.crc);
    });
  }
});

describe("base64 bodies", () => {
  for (const v of vectors<{ id: string; body: string; valid: boolean; decoded?: string }[]>("base64")) {
    it(v.id, () => {
      const line = new Uint8Array([0x02, 0x7e, ...new TextEncoder().encode(v.body), 0x0a]);
      expect(receive(line, 1024)).toEqual(v.valid ? [{ packet: v.decoded }] : []);
    });
  }
});

describe("frames", () => {
  for (const v of vectors<{ id: string; limit: number; input: string; events: Event[] }[]>("frames")) {
    it(v.id, () => {
      for (const chunk of [0, 1, 2, 3, 7, 64])
        expect(receive(bytes(v.input), v.limit, chunk)).toEqual(v.events);
    });
  }

  it("encodes every length so that it decodes back", () => {
    for (let n = 1; n <= 1024; n += n < 40 ? 1 : 97) {
      const packet = Uint8Array.from({ length: n }, (_, k) => (k * 31 + n) & 0xff);
      const frame = encodeFrame(packet);
      expect(frame.length).toBe(2 + 4 * Math.ceil(n / 3) + 1);
      expect(receive(frame, 1024)).toEqual([{ packet: hex(packet) }]);
    }
  });
});

describe("packets", () => {
  type V = { id: string; role: string; limit: number; bytes: string; valid: boolean; payload?: string };
  for (const v of vectors<V[]>("packets")) {
    it(v.id, () => {
      const type = v.role === "device" ? TYPE_REQUEST : TYPE_RESPONSE;
      const p = checkPacket(bytes(v.bytes), v.limit, type);
      expect(p !== undefined).toBe(v.valid);
      if (p) {
        expect(hex(p.payload)).toBe(v.payload);
        if (p.flags === 0)
          expect(hex(buildPacket(p.type, p.command, p.seq, p.status, p.payload))).toBe(v.bytes);
      }
    });
  }

  it("refuses to build a packet over MAX_PACKET", () => {
    expect(buildPacket(1, 1, 1, 0, new Uint8Array(1012)).length).toBe(1024);
    expect(() => buildPacket(1, 1, 1, 0, new Uint8Array(1013))).toThrow(RangeError);
  });
});

describe("identify", () => {
  type V = { id: string; payload: string; valid: boolean; entries?: Record<string, string> };
  for (const v of vectors<V[]>("identify")) {
    it(v.id, () => {
      if (v.valid) {
        const info = parseIdentify(bytes(v.payload));
        expect({ ...info.entries }).toEqual(v.entries);
      } else {
        expect(() => parseIdentify(bytes(v.payload))).toThrow();
      }
    });
  }
});

describe("compatibility", () => {
  for (const v of vectors<{ host: string; device: string; compatible: boolean }[]>("compat")) {
    it(`host ${v.host}, device ${v.device}`, () => expect(isCompatible(v.device, v.host)).toBe(v.compatible));
  }
});
