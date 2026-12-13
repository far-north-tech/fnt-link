// The frame layer (spec section 4): packets as base64 lines among text.

import { MARKER, MAX_PACKET } from "./constants.js";

const ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
const VALUES = (() => {
  const v = new Int8Array(256).fill(-1);
  for (let i = 0; i < 64; i++) v[ALPHABET.charCodeAt(i)] = i;
  v[0x3d] = 64; // '='
  return v;
})();

/** Base64 body length of a packet of n bytes. */
export function bodySize(n: number): number {
  return 4 * Math.ceil(n / 3);
}

/** Encodes a packet as a frame: marker, base64 body, LF. */
export function encodeFrame(packet: Uint8Array): Uint8Array {
  const out = new Uint8Array(2 + bodySize(packet.length) + 1);
  out[0] = MARKER[0];
  out[1] = MARKER[1];
  let o = 2;
  let i = 0;
  for (; i + 3 <= packet.length; i += 3) {
    const v = (packet[i]! << 16) | (packet[i + 1]! << 8) | packet[i + 2]!;
    out[o++] = ALPHABET.charCodeAt(v >>> 18);
    out[o++] = ALPHABET.charCodeAt((v >>> 12) & 63);
    out[o++] = ALPHABET.charCodeAt((v >>> 6) & 63);
    out[o++] = ALPHABET.charCodeAt(v & 63);
  }
  const rest = packet.length - i;
  if (rest > 0) {
    const v = (packet[i]! << 16) | (rest === 2 ? packet[i + 1]! << 8 : 0);
    out[o++] = ALPHABET.charCodeAt(v >>> 18);
    out[o++] = ALPHABET.charCodeAt((v >>> 12) & 63);
    out[o++] = rest === 2 ? ALPHABET.charCodeAt((v >>> 6) & 63) : 0x3d;
    out[o++] = 0x3d;
  }
  out[o++] = 0x0a;
  return out;
}

export interface FrameEvents {
  /** Text that is not part of a frame, in order. */
  onText?: (text: Uint8Array) => void;
  /** Each body that decoded. The packet checks of section 5.3 are not made here. */
  onPacket: (packet: Uint8Array) => void;
}

const enum State {
  Text,
  Mark,
  Body,
  Cr,
  Skip,
}

/**
 * The receive state machine of section 4.3, decoding base64 as it goes with the checks of section 4.4. `limit` is
 * the largest packet the receiver accepts: MAX_PACKET for a host.
 */
export class FrameReceiver {
  private state = State.Text;
  private readonly bodyLimit: number;
  private readonly buffer: Uint8Array;
  private length = 0;
  private bodyLength = 0;
  private quadCount = 0;
  private pad = 0;
  private bits = 0;
  private ended = false;
  private bad = false;

  constructor(
    private readonly events: FrameEvents,
    limit: number = MAX_PACKET,
  ) {
    if (!Number.isInteger(limit) || limit < 1) throw new RangeError("limit must be a positive integer");
    this.bodyLimit = bodySize(limit);
    this.buffer = new Uint8Array(3 * Math.ceil(limit / 3));
  }

  push(data: Uint8Array): void {
    let textStart = -1; // start of a run of text within data
    const flush = (end: number) => {
      if (textStart >= 0 && end > textStart) this.events.onText?.(data.subarray(textStart, end));
      textStart = -1;
    };
    const textByte = (i: number) => {
      if (textStart < 0) textStart = i;
    };
    const heldMarker = () => this.events.onText?.(Uint8Array.of(MARKER[0]));

    for (let i = 0; i < data.length; i++) {
      const c = data[i]!;
      switch (this.state) {
        case State.Text:
          if (c === MARKER[0]) {
            flush(i);
            this.state = State.Mark;
          } else {
            textByte(i);
          }
          break;
        case State.Mark:
          if (c === MARKER[1]) {
            this.startBody();
          } else if (c === MARKER[0]) {
            heldMarker();
          } else {
            heldMarker();
            textByte(i);
            this.state = State.Text;
          }
          break;
        case State.Body: {
          const v = VALUES[c]!;
          if (v >= 0) {
            if (++this.bodyLength > this.bodyLimit) this.state = State.Skip;
            else this.bodyChar(v);
          } else if (c === 0x0d) {
            this.state = State.Cr;
          } else if (c === 0x0a) {
            this.endBody();
          } else if (c === MARKER[0]) {
            this.state = State.Mark;
          } else {
            this.state = State.Skip;
          }
          break;
        }
        case State.Cr:
          if (c === 0x0a) this.endBody();
          else this.state = c === MARKER[0] ? State.Mark : State.Skip;
          break;
        case State.Skip:
          if (c === 0x0a) this.state = State.Text;
          else if (c === MARKER[0]) this.state = State.Mark;
          break;
      }
    }
    flush(data.length);
  }

  private startBody(): void {
    this.state = State.Body;
    this.length = 0;
    this.bodyLength = 0;
    this.quadCount = 0;
    this.pad = 0;
    this.bits = 0;
    this.ended = false;
    this.bad = false;
  }

  private output(byte: number): void {
    if (this.length < this.buffer.length) this.buffer[this.length++] = byte;
    else this.bad = true;
  }

  private bodyChar(value: number): void {
    if (this.bad) return;
    if (this.ended) {
      this.bad = true;
      return;
    }
    if (value === 64) {
      if (this.quadCount < 2) {
        this.bad = true;
        return;
      }
      this.pad++;
      value = 0;
    } else if (this.pad > 0) {
      this.bad = true;
      return;
    }
    this.bits = ((this.bits << 6) | value) >>> 0;
    if (++this.quadCount < 4) return;
    const b = this.bits;
    if (this.pad === 0) {
      this.output(b >>> 16);
      this.output((b >>> 8) & 0xff);
      this.output(b & 0xff);
    } else if (this.pad === 1) {
      if ((b & 0xff) !== 0) this.bad = true;
      this.output(b >>> 16);
      this.output((b >>> 8) & 0xff);
      this.ended = true;
    } else {
      if ((b & 0xffff) !== 0) this.bad = true;
      this.output(b >>> 16);
      this.ended = true;
    }
    this.quadCount = 0;
    this.pad = 0;
    this.bits = 0;
  }

  private endBody(): void {
    this.state = State.Text;
    if (this.bad || this.bodyLength === 0 || this.quadCount !== 0) return;
    this.events.onPacket(this.buffer.slice(0, this.length));
  }
}
