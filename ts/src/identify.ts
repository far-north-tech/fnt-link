// The IDENTIFY response (spec section 8.1) and compatibility between versions (section 2.4).

import { MAX_PACKET, MIN_DEVICE_PACKET, PROTOCOL_VERSION, UPDATE_COMMANDS } from "./constants.js";

export interface DeviceInfo {
  /** The protocol version the device implements. */
  protocol: string;
  project: string;
  variant?: string;
  /** The firmware's version (Semantic Versioning 2.0.0). */
  version: string;
  serial?: string;
  maxPacket: number;
  timeoutMs: number;
  /** Command codes the device supports, ascending. */
  commands: number[];
  /** Present when the device supports the update commands. */
  update?: { capacity: number; header: number };
  /** Every entry, including project keys (`x_...`) and keys this version does not know. */
  entries: Record<string, string>;
}

export class IdentifyError extends Error {
  constructor(
    readonly reason: string,
    message: string,
  ) {
    super(message);
    this.name = "IdentifyError";
  }
}

const KEY = /^[a-z][a-z0-9_]{0,31}$/;
const ID = /^[a-z0-9][a-z0-9-]{0,31}$/;
const DECIMAL = /^(0|[1-9][0-9]{0,9})$/;
const PROTOCOL = /^(0|[1-9][0-9]{0,9})\.(0|[1-9][0-9]{0,9})\.(0|[1-9][0-9]{0,9})$/;
// semver.org's recommended expression
const SEMVER =
  /^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:-((?:0|[1-9]\d*|\d*[a-zA-Z-][0-9a-zA-Z-]*)(?:\.(?:0|[1-9]\d*|\d*[a-zA-Z-][0-9a-zA-Z-]*))*))?(?:\+([0-9a-zA-Z-]+(?:\.[0-9a-zA-Z-]+)*))?$/;
const SERIAL = /^[\x21-\x7e]{1,64}$/;
const COMMANDS = /^[0-9a-f]{2}(,[0-9a-f]{2})*$/;
const CONTROL = /[\x00-\x1f\x7f]/;
const UTF8 = new TextDecoder("utf-8", { fatal: true, ignoreBOM: true });

function fail(reason: string, message: string): never {
  throw new IdentifyError(reason, message);
}

/** A decimal of section 8.1, within [min, max]. */
function decimal(entries: Record<string, string>, key: string, min: number, max: number): number {
  const text = entries[key]!;
  const value = DECIMAL.test(text) ? Number(text) : NaN;
  if (!(value >= min && value <= max)) fail(key, `${key} is not a decimal from ${min} to ${max}`);
  return value;
}

/** Decodes a value: valid UTF-8 with no C0 control characters or DEL. Returns undefined otherwise. */
export function decodeText(bytes: Uint8Array): string | undefined {
  let text: string;
  try {
    text = UTF8.decode(bytes);
  } catch {
    return undefined;
  }
  return CONTROL.test(text) ? undefined : text;
}

/** Splits the payload into entries, checking the rules on entries, keys and values. */
export function parseEntries(payload: Uint8Array): Record<string, string> {
  const entries: Record<string, string> = Object.create(null);
  let i = 0;
  while (i < payload.length) {
    const keyLength = payload[i++]!;
    if (keyLength < 1 || keyLength > 32 || i + keyLength >= payload.length) fail("entry", "malformed entry");
    const key = String.fromCharCode(...payload.subarray(i, i + keyLength));
    i += keyLength;
    const valueLength = payload[i++]!;
    if (i + valueLength > payload.length) fail("entry", "malformed entry");
    if (!KEY.test(key)) fail("key", "invalid key");
    const value = decodeText(payload.subarray(i, i + valueLength));
    if (value === undefined) fail("value", `invalid value for ${key}`);
    i += valueLength;
    if (Object.prototype.hasOwnProperty.call(entries, key)) fail("duplicate", `duplicate key ${key}`);
    entries[key] = value;
  }
  return entries;
}

/** Parses and checks an IDENTIFY response payload. Throws IdentifyError if it breaks any rule of section 8.1. */
export function parseIdentify(payload: Uint8Array): DeviceInfo {
  const entries = parseEntries(payload);
  for (const key of ["protocol", "project", "version", "max_packet", "timeout_ms", "commands"]) {
    if (entries[key] === undefined) fail("missing", `missing ${key}`);
  }
  const has = (key: string) => entries[key] !== undefined;
  if (!PROTOCOL.test(entries.protocol!) || entries.protocol!.split(".").some((p) => Number(p) > 0xffffffff)) {
    fail("protocol", "invalid protocol version");
  }
  if (!ID.test(entries.project!)) fail("project", "invalid project");
  if (has("variant") && !ID.test(entries.variant!)) fail("variant", "invalid variant");
  if (!SEMVER.test(entries.version!)) fail("version", "invalid version");
  if (has("serial") && !SERIAL.test(entries.serial!)) fail("serial", "invalid serial");
  const maxPacket = decimal(entries, "max_packet", MIN_DEVICE_PACKET, MAX_PACKET);
  const timeoutMs = decimal(entries, "timeout_ms", 100, 60000);

  const commandsText = entries.commands!;
  if (!COMMANDS.test(commandsText)) fail("commands", "invalid commands");
  const commands = commandsText.split(",").map((c) => parseInt(c, 16));
  if (commands[0] !== 0x01 || commands.some((c, i) => i > 0 && c <= commands[i - 1]!)) {
    fail("commands", "commands must start with 01 and ascend");
  }
  const updateCount = UPDATE_COMMANDS.filter((c) => commands.includes(c)).length;
  if (updateCount !== 0 && updateCount !== UPDATE_COMMANDS.length)
    fail("commands", "partial update commands");

  const info: DeviceInfo = {
    protocol: entries.protocol!,
    project: entries.project!,
    version: entries.version!,
    maxPacket,
    timeoutMs,
    commands,
    entries,
  };
  if (has("variant")) info.variant = entries.variant!;
  if (has("serial")) info.serial = entries.serial!;
  if (updateCount > 0) {
    if (!has("update_capacity") || !has("update_header")) fail("update", "missing update keys");
    info.update = {
      capacity: decimal(entries, "update_capacity", 1, 0xffffffff),
      header: decimal(entries, "update_header", 0, maxPacket - 48),
    };
  } else if (has("update_capacity") || has("update_header")) {
    fail("update", "update keys without update commands");
  }
  return info;
}

/** Section 2.4: whether a host implementing `host` may use a device reporting `device`. */
export function isCompatible(device: string, host: string = PROTOCOL_VERSION): boolean {
  const [hm, hn] = host.split(".").map(Number);
  const [dm, dn] = device.split(".").map(Number);
  if (hm === undefined || dm === undefined || hm !== dm) return false;
  return hm >= 1 || hn === dn;
}
