// The packet layer (spec section 5).

import { CRC_SIZE, HEADER_SIZE, MAX_PACKET, MIN_PACKET } from "./constants.js";
import { crc32 } from "./crc32.js";

export interface Packet {
  type: number;
  command: number;
  seq: number;
  status: number;
  flags: number;
  payload: Uint8Array;
}

/** The checks of section 5.3, in order. Returns the packet, or undefined when it is dropped. */
export function checkPacket(data: Uint8Array, limit: number, expectedType: number): Packet | undefined {
  const n = data.length;
  if (n < MIN_PACKET || n > limit || n > MAX_PACKET) return undefined;
  const view = new DataView(data.buffer, data.byteOffset, data.byteLength);
  const length = view.getUint16(6, true);
  if (n !== HEADER_SIZE + length + CRC_SIZE) return undefined;
  if (crc32(data.subarray(0, n - CRC_SIZE)) !== view.getUint32(n - CRC_SIZE, true)) return undefined;
  if (data[0] !== expectedType) return undefined;
  return {
    type: data[0],
    command: data[1]!,
    seq: view.getUint16(2, true),
    status: data[4]!,
    flags: data[5]!,
    payload: data.slice(HEADER_SIZE, HEADER_SIZE + length),
  };
}

/** Builds a packet. Throws if it would be longer than MAX_PACKET. */
export function buildPacket(
  type: number,
  command: number,
  seq: number,
  status: number,
  payload: Uint8Array = new Uint8Array(0),
): Uint8Array {
  const n = HEADER_SIZE + payload.length + CRC_SIZE;
  if (n > MAX_PACKET) throw new RangeError(`packet of ${n} bytes is longer than ${MAX_PACKET}`);
  const out = new Uint8Array(n);
  const view = new DataView(out.buffer);
  out[0] = type;
  out[1] = command;
  view.setUint16(2, seq, true);
  out[4] = status;
  out[5] = 0;
  view.setUint16(6, payload.length, true);
  out.set(payload, HEADER_SIZE);
  view.setUint32(HEADER_SIZE + payload.length, crc32(out.subarray(0, HEADER_SIZE + payload.length)), true);
  return out;
}
