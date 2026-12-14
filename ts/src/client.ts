// The host side of the protocol (spec sections 6, 8 and 9): requests, responses, timeouts and the update session.

import {
  Command,
  IDENTIFY_TIMEOUT_MS,
  MAX_PACKET,
  MIN_DEVICE_PACKET,
  Status,
  TYPE_REQUEST,
  TYPE_RESPONSE,
  UpdateState,
  statusName,
} from "./constants.js";
import { encodeFrame, FrameReceiver } from "./frame.js";
import { decodeText, isCompatible, parseIdentify, type DeviceInfo } from "./identify.js";
import { buildPacket, checkPacket } from "./packet.js";

/** Where the client writes frames. The application owns the port and feeds received bytes to `receive`. */
export interface Transport {
  write(bytes: Uint8Array): Promise<void>;
}

export interface ClientOptions {
  /** Text from the device that is not part of a frame (its console output). Untrusted: show it as text. */
  onText?: (text: Uint8Array) => void;
  /** The first sequence number. Default: random (spec section 6.2). */
  firstSeq?: number;
  /** Added to the device's response times for the link's latency. Default 500 ms. */
  latencyMs?: number;
  /** Times a request is repeated after a timeout (spec section 6.3). Default 3. */
  retries?: number;
}

export interface Response {
  status: number;
  payload: Uint8Array;
  /** 1, or more when the request was repeated. */
  attempts: number;
}

export type LinkErrorKind =
  "status" | "timeout" | "closed" | "incompatible" | "unsupported" | "protocol" | "aborted";

export class LinkError extends Error {
  constructor(
    readonly kind: LinkErrorKind,
    readonly command: number,
    message: string,
    /** The device's status, for kind "status". */
    readonly status?: number,
    /** The device's message for people, for kind "status": untrusted, show it as text. */
    readonly deviceMessage?: string,
  ) {
    super(message);
    this.name = "LinkError";
  }
}

export interface UpdateStatus {
  state: number;
  imageSize: number;
  nextOffset: number;
}

export interface UpdateOptions {
  onProgress?: (accepted: number, total: number) => void;
  signal?: AbortSignal;
}

interface Outstanding {
  command: number;
  seq: number;
  frame: Uint8Array;
  timeoutMs: number;
  attempts: number;
  timer: ReturnType<typeof setTimeout> | undefined;
  resolve: (response: Response) => void;
  reject: (error: Error) => void;
}

/** Recoveries in a row, through UPDATE_STATUS, that may leave the transfer no further than it was. */
const MAX_STALLS = 3;

function u32(value: number): Uint8Array {
  const out = new Uint8Array(4);
  new DataView(out.buffer).setUint32(0, value, true);
  return out;
}

function concat(...parts: Uint8Array[]): Uint8Array {
  const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
  let o = 0;
  for (const p of parts) {
    out.set(p, o);
    o += p.length;
  }
  return out;
}

async function sha256(data: Uint8Array): Promise<Uint8Array> {
  return new Uint8Array(await crypto.subtle.digest("SHA-256", new Uint8Array(data)));
}

export class LinkClient {
  /** The device, once `identify()` has found it compatible. */
  info: DeviceInfo | undefined;

  private readonly receiver: FrameReceiver;
  private readonly latencyMs: number;
  private readonly retries: number;
  private seq: number;
  private outstanding: Outstanding | undefined;
  private queue: Promise<unknown> = Promise.resolve();
  private closed = false;
  private identifySent = false;

  constructor(
    private readonly transport: Transport,
    options: ClientOptions = {},
  ) {
    this.receiver = new FrameReceiver(
      { ...(options.onText ? { onText: options.onText } : {}), onPacket: (p) => this.onPacket(p) },
      MAX_PACKET,
    );
    this.latencyMs = options.latencyMs ?? 500;
    this.retries = options.retries ?? 3;
    this.seq = (options.firstSeq ?? Math.floor(Math.random() * 0x10000)) & 0xffff;
  }

  /** Feeds bytes received from the device. */
  receive(bytes: Uint8Array): void {
    this.receiver.push(bytes);
  }

  /** Fails the outstanding request and any later ones. */
  close(): void {
    this.closed = true;
    const o = this.outstanding;
    if (o) {
      this.finish(o);
      o.reject(new LinkError("closed", o.command, "the link was closed"));
    }
  }

  /**
   * Sends one request and waits for its final response, repeating it after timeouts. Resolves with any final
   * status; the named methods below turn error statuses into LinkError. Requests are sent one at a time.
   *
   * The first request on a newly opened link must be IDENTIFY (spec section 6.2): until then the device may take a
   * request for a repeat of an earlier host's and answer it from memory. Other commands are refused with LinkError
   * "incompatible" until an IDENTIFY has been sent. Use one client for each time the link is opened.
   */
  request(command: number, payload: Uint8Array = new Uint8Array(0)): Promise<Response> {
    const run = () => this.send(command, payload);
    const result = this.queue.then(run, run);
    this.queue = result.catch(() => undefined);
    return result;
  }

  private send(command: number, payload: Uint8Array): Promise<Response> {
    if (this.closed) return Promise.reject(new LinkError("closed", command, "the link was closed"));
    if (command !== Command.IDENTIFY && !this.identifySent) {
      return Promise.reject(new LinkError("incompatible", command, "send IDENTIFY first (spec section 6.2)"));
    }
    const limit = this.info?.maxPacket ?? MIN_DEVICE_PACKET;
    const seq = this.seq;
    this.seq = (this.seq + 1) & 0xffff;
    const packet = buildPacket(TYPE_REQUEST, command, seq, 0, payload);
    if (packet.length > limit) {
      return Promise.reject(
        new RangeError(`request of ${packet.length} bytes exceeds the device's ${limit}`),
      );
    }
    const base =
      command === Command.IDENTIFY ? IDENTIFY_TIMEOUT_MS : (this.info?.timeoutMs ?? IDENTIFY_TIMEOUT_MS);
    return new Promise<Response>((resolve, reject) => {
      const o: Outstanding = {
        command,
        seq,
        frame: encodeFrame(packet),
        timeoutMs: base + this.latencyMs,
        attempts: 0,
        timer: undefined,
        resolve,
        reject,
      };
      this.outstanding = o;
      if (command === Command.IDENTIFY) this.identifySent = true;
      this.attempt(o);
    });
  }

  private attempt(o: Outstanding): void {
    o.attempts++;
    this.transport.write(o.frame).catch((error: unknown) => {
      if (this.outstanding !== o) return;
      this.finish(o);
      o.reject(error instanceof Error ? error : new Error(String(error)));
    });
    this.arm(o);
  }

  private arm(o: Outstanding): void {
    clearTimeout(o.timer);
    o.timer = setTimeout(() => {
      if (this.outstanding !== o) return;
      if (o.attempts <= this.retries) {
        this.attempt(o);
      } else {
        this.finish(o);
        o.reject(new LinkError("timeout", o.command, `no response to command 0x${o.command.toString(16)}`));
      }
    }, o.timeoutMs);
  }

  private finish(o: Outstanding): void {
    clearTimeout(o.timer);
    if (this.outstanding === o) this.outstanding = undefined;
  }

  private onPacket(bytes: Uint8Array): void {
    const packet = checkPacket(bytes, MAX_PACKET, TYPE_RESPONSE);
    const o = this.outstanding;
    if (!packet || !o || packet.seq !== o.seq || packet.command !== o.command) return;
    if (packet.status === Status.PENDING) {
      this.arm(o);
      return;
    }
    this.finish(o);
    o.resolve({ status: packet.status, payload: packet.payload, attempts: o.attempts });
  }

  /** Like request, but throws LinkError for any status but OK. */
  private async ok(command: number, payload?: Uint8Array): Promise<Response> {
    this.requireCommand(command);
    const response = await this.request(command, payload);
    if (response.status !== Status.OK) throw this.statusError(command, response);
    return response;
  }

  private statusError(command: number, response: Response): LinkError {
    const message = response.payload.length > 0 ? decodeText(response.payload.subarray(0, 128)) : undefined;
    const name = statusName(response.status);
    return new LinkError(
      "status",
      command,
      message ? `${name}: ${message}` : name,
      response.status,
      ...(message ? [message] : []),
    );
  }

  private requireCommand(command: number): void {
    if (command === Command.IDENTIFY) return;
    if (!this.info) throw new LinkError("incompatible", command, "identify the device first");
    if (!this.info.commands.includes(command)) {
      throw new LinkError(
        "unsupported",
        command,
        `the device does not support command 0x${command.toString(16)}`,
      );
    }
  }

  /**
   * Identifies the device (spec section 8.1). Throws LinkError "incompatible" if its protocol version can't be used
   * (with `info` attached) or its response breaks the rules.
   */
  async identify(): Promise<DeviceInfo> {
    const response = await this.ok(Command.IDENTIFY);
    let info: DeviceInfo;
    try {
      info = parseIdentify(response.payload);
    } catch (error) {
      this.info = undefined;
      throw new LinkError(
        "incompatible",
        Command.IDENTIFY,
        `invalid identify response: ${(error as Error).message}`,
      );
    }
    if (!isCompatible(info.protocol)) {
      this.info = undefined;
      throw Object.assign(
        new LinkError("incompatible", Command.IDENTIFY, `the device implements protocol ${info.protocol}`),
        { info },
      );
    }
    this.info = info;
    return info;
  }

  /** Resets the device (spec section 8.2). The link drops afterwards. */
  async reset(): Promise<void> {
    await this.ok(Command.RESET);
  }

  /** Starts the device's ROM bootloader (spec section 8.3). The link drops afterwards. */
  async enterBootloader(): Promise<void> {
    await this.ok(Command.ENTER_BOOTLOADER);
  }

  async updateStatus(): Promise<UpdateStatus> {
    const { payload } = await this.ok(Command.UPDATE_STATUS);
    if (payload.length !== 12) throw new LinkError("protocol", Command.UPDATE_STATUS, "malformed status");
    const view = new DataView(payload.buffer, payload.byteOffset, payload.byteLength);
    const state = payload[0]!;
    return {
      state: Object.values(UpdateState).includes(state as 0) ? state : UpdateState.IDLE,
      imageSize: view.getUint32(4, true),
      nextOffset: view.getUint32(8, true),
    };
  }

  async abortUpdate(): Promise<void> {
    await this.ok(Command.UPDATE_ABORT);
  }

  /**
   * Transfers an image and marks it to be installed (spec section 9). Does not reset the device: call `reset()` to
   * install it now. On failure after the session began, it asks the device to abort the session.
   */
  async update(image: Uint8Array, options: UpdateOptions = {}): Promise<void> {
    this.requireCommand(Command.UPDATE_BEGIN);
    const info = this.info!;
    const total = image.length;
    if (total < 1 || total > info.update!.capacity) {
      throw new LinkError("status", Command.UPDATE_BEGIN, "TOO_LARGE", Status.TOO_LARGE);
    }
    const checkAbort = () => {
      if (options.signal?.aborted)
        throw new LinkError("aborted", Command.UPDATE_WRITE, "the update was aborted");
    };
    checkAbort();
    const prefix = image.subarray(0, Math.min(total, info.update!.header));
    await this.ok(Command.UPDATE_BEGIN, concat(u32(total), await sha256(image), prefix));

    try {
      const chunk = info.maxPacket - 12 - 4;
      let offset = 0;
      // Recoveries through UPDATE_STATUS in a row that did not move past the furthest offset reached. A device that
      // keeps sending the host back must not keep update() running forever (spec section 10: hosts don't trust it).
      let furthest = 0;
      let stalls = 0;
      options.onProgress?.(0, total);
      while (offset < total) {
        checkAbort();
        const data = image.subarray(offset, Math.min(total, offset + chunk));
        const response = await this.request(Command.UPDATE_WRITE, concat(u32(offset), data));
        if (response.status === Status.OK && response.payload.length === 4) {
          const next = new DataView(response.payload.buffer, response.payload.byteOffset).getUint32(0, true);
          if (next <= offset || next > total) {
            throw new LinkError("protocol", Command.UPDATE_WRITE, `unexpected next offset ${next}`);
          }
          if (next > furthest) stalls = 0;
          offset = next;
        } else if (
          response.status === Status.BAD_OFFSET ||
          (response.status === Status.BAD_STATE && response.attempts > 1)
        ) {
          // Spec sections 6.3 and 9.5: learn where the device is
          const status = await this.updateStatus();
          if (status.state !== UpdateState.RECEIVING || status.imageSize !== total) {
            throw this.statusError(Command.UPDATE_WRITE, response);
          }
          if (status.nextOffset > total) {
            throw new LinkError(
              "protocol",
              Command.UPDATE_STATUS,
              `unexpected next offset ${status.nextOffset}`,
            );
          }
          if (status.nextOffset > furthest) {
            stalls = 0;
          } else if (++stalls > MAX_STALLS) {
            throw new LinkError(
              "protocol",
              Command.UPDATE_WRITE,
              `the device makes no progress at offset ${offset}`,
            );
          }
          offset = status.nextOffset;
        } else {
          throw this.statusError(Command.UPDATE_WRITE, response);
        }
        furthest = Math.max(furthest, offset);
        options.onProgress?.(offset, total);
      }
      checkAbort();
      await this.finishUpdate(total);
    } catch (error) {
      if (!(error instanceof LinkError && (error.kind === "closed" || error.kind === "timeout"))) {
        await this.request(Command.UPDATE_ABORT).catch(() => undefined);
      }
      throw error;
    }
  }

  /**
   * Sends UPDATE_FINISH. When its answer may not be the first attempt's (it timed out, or an error answered a repeat),
   * asks UPDATE_STATUS what happened (spec section 6.3): the device may have installed the image already.
   */
  private async finishUpdate(total: number): Promise<void> {
    let finish: Response;
    try {
      finish = await this.request(Command.UPDATE_FINISH);
    } catch (error) {
      if (!(error instanceof LinkError && error.kind === "timeout")) throw error;
      if (await this.installedImage(total)) return;
      throw error;
    }
    if (finish.status === Status.OK) return;
    if (finish.attempts > 1 && (await this.installedImage(total))) return;
    const failure = this.statusError(Command.UPDATE_FINISH, finish);
    if (finish.attempts > 1) {
      // The first attempt's answer was lost; the device answered the repeat with what it knows now
      throw new LinkError(
        "status",
        Command.UPDATE_FINISH,
        `${failure.message} (in answer to a repeat: the first attempt's answer, which may have said why, was lost)`,
        finish.status,
        ...(failure.deviceMessage !== undefined ? [failure.deviceMessage] : []),
      );
    }
    throw failure;
  }

  /** Whether UPDATE_STATUS reports an installed image of this size. False if it can't be asked. */
  private async installedImage(total: number): Promise<boolean> {
    try {
      const status = await this.updateStatus();
      return status.state === UpdateState.INSTALLED && status.imageSize === total;
    } catch {
      return false;
    }
  }
}
