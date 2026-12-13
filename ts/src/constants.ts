// Constants, command codes and status codes of the specification (spec/protocol.md sections 3, 7 and 8).

export const PROTOCOL_VERSION = "0.1.0";

export const MARKER = [0x02, 0x7e] as const;
export const HEADER_SIZE = 8;
export const CRC_SIZE = 4;
export const MIN_PACKET = 12;
export const MAX_PACKET = 1024;
export const MIN_DEVICE_PACKET = 64;
export const MAX_FRAME_BODY = 1368;
export const IDENTIFY_TIMEOUT_MS = 500;
export const ACTION_DELAY_MS = 1000;
export const SESSION_IDLE_MS = 30000;

export const TYPE_REQUEST = 0x01;
export const TYPE_RESPONSE = 0x02;

export const Command = {
  IDENTIFY: 0x01,
  RESET: 0x02,
  ENTER_BOOTLOADER: 0x03,
  UPDATE_BEGIN: 0x10,
  UPDATE_WRITE: 0x11,
  UPDATE_FINISH: 0x12,
  UPDATE_ABORT: 0x13,
  UPDATE_STATUS: 0x14,
} as const;

export const UPDATE_COMMANDS: readonly number[] = [0x10, 0x11, 0x12, 0x13, 0x14];

export const Status = {
  OK: 0x00,
  PENDING: 0x01,
  UNSUPPORTED: 0x10,
  BAD_REQUEST: 0x11,
  BAD_STATE: 0x12,
  BUSY: 0x13,
  BAD_OFFSET: 0x20,
  TOO_LARGE: 0x21,
  REJECTED: 0x22,
  NOT_NEWER: 0x23,
  STORAGE_ERROR: 0x24,
  VERIFY_FAILED: 0x25,
  INTERNAL_ERROR: 0x7f,
} as const;

/** The name of a status code, or `UNKNOWN_0x..` for codes this version does not define. */
export function statusName(status: number): string {
  for (const [name, code] of Object.entries(Status)) if (code === status) return name;
  return `UNKNOWN_0x${status.toString(16).padStart(2, "0")}`;
}

export const UpdateState = { IDLE: 0x00, RECEIVING: 0x01, INSTALLED: 0x02 } as const;
