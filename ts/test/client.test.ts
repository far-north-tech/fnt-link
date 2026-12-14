import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import {
  Command,
  FrameReceiver,
  LinkClient,
  LinkError,
  Status,
  TYPE_REQUEST,
  TYPE_RESPONSE,
  buildPacket,
  checkPacket,
  encodeFrame,
  type ClientOptions,
  type Packet,
} from "../src/index.js";

const enc = new TextEncoder();

function kv(entries: Record<string, string>): Uint8Array {
  const parts: number[] = [];
  for (const [k, v] of Object.entries(entries)) {
    const key = enc.encode(k);
    const value = enc.encode(v);
    parts.push(key.length, ...key, value.length, ...value);
  }
  return Uint8Array.from(parts);
}

const IDENTITY = {
  protocol: "0.1.0",
  project: "example",
  version: "1.0.0",
  max_packet: "64",
  timeout_ms: "1000",
  commands: "01,02,10,11,12,13,14",
  update_capacity: "4096",
  update_header: "4",
};

/** A scripted device: `handle` returns the responses (status, payload) to a request, or null to stay silent. */
class Device {
  requests: Packet[] = [];
  handle: (p: Packet, count: number) => [number, Uint8Array?][] | null = () => null;
  private readonly rx: FrameReceiver;
  client: LinkClient;

  constructor(options: ClientOptions = {}) {
    this.rx = new FrameReceiver({
      onPacket: (bytes) => {
        const p = checkPacket(bytes, 1024, TYPE_REQUEST)!;
        this.requests.push(p);
        const count = this.requests.filter((r) => r.seq === p.seq).length;
        const responses = this.handle(p, count);
        if (responses) {
          queueMicrotask(() => {
            for (const [status, payload] of responses) this.reply(p, status, payload);
          });
        }
      },
    });
    this.client = new LinkClient({ write: async (b) => this.rx.push(b) }, { firstSeq: 100, ...options });
  }

  reply(p: Packet, status: number, payload?: Uint8Array, seq = p.seq, command = p.command) {
    this.client.receive(encodeFrame(buildPacket(TYPE_RESPONSE, command, seq, status, payload)));
  }

  async identify(identity: Record<string, string> = IDENTITY) {
    const previous = this.handle;
    this.handle = (p) => (p.command === Command.IDENTIFY ? [[Status.OK, kv(identity)]] : previous(p, 1));
    await this.client.identify();
    this.handle = previous;
  }
}

beforeEach(() => vi.useFakeTimers());
afterEach(() => vi.useRealTimers());

describe("requests", () => {
  it("repeats a request with the same bytes after a timeout, then gives up", async () => {
    const d = new Device();
    const result = d.client.identify().catch((e: unknown) => e);
    await vi.advanceTimersByTimeAsync(999);
    expect(d.requests.length).toBe(1);
    await vi.advanceTimersByTimeAsync(1);
    expect(d.requests.length).toBe(2);
    expect(d.requests[1]!.seq).toBe(d.requests[0]!.seq);
    await vi.advanceTimersByTimeAsync(3000);
    const error = (await result) as LinkError;
    expect(error).toBeInstanceOf(LinkError);
    expect(error.kind).toBe("timeout");
    expect(d.requests.length).toBe(4); // the first and 3 repeats
  });

  it("answers from a repeat count as the same request", async () => {
    const d = new Device();
    d.handle = (p, count) => (count === 2 ? [[Status.OK, kv(IDENTITY)]] : null);
    const result = d.client.request(Command.IDENTIFY);
    await vi.advanceTimersByTimeAsync(1000);
    expect((await result).attempts).toBe(2);
  });

  it("waits again after each PENDING", async () => {
    const d = new Device();
    await d.identify();
    d.handle = () => [[Status.PENDING]];
    const result = d.client.request(Command.UPDATE_ABORT);
    await vi.advanceTimersByTimeAsync(1400);
    d.reply(d.requests.at(-1)!, Status.PENDING);
    await vi.advanceTimersByTimeAsync(1400);
    d.reply(d.requests.at(-1)!, Status.OK);
    const response = await result;
    expect(response.status).toBe(Status.OK);
    expect(response.attempts).toBe(1);
  });

  it("ignores responses with another seq or command, and passes text on", async () => {
    const text: string[] = [];
    const d = new Device({ onText: (t) => text.push(new TextDecoder().decode(t)) });
    d.handle = () => null;
    const result = d.client.request(Command.IDENTIFY);
    await vi.advanceTimersByTimeAsync(1);
    const req = d.requests[0]!;
    d.client.receive(enc.encode("boot log\n"));
    d.reply(req, Status.OK, kv({ stale: "1" }), (req.seq - 1) & 0xffff);
    d.reply(req, Status.OK, kv({ stale: "1" }), req.seq, Command.RESET);
    d.reply(req, Status.OK, kv({ fresh: "1" }));
    expect((await result).payload).toEqual(kv({ fresh: "1" }));
    expect(text.join("")).toBe("boot log\n");
  });

  it("sends one request at a time", async () => {
    const d = new Device();
    d.handle = () => null;
    const first = d.client.request(Command.IDENTIFY);
    const second = d.client.request(Command.IDENTIFY);
    await vi.advanceTimersByTimeAsync(1);
    expect(d.requests.length).toBe(1);
    d.reply(d.requests[0]!, Status.OK, kv(IDENTITY));
    await first;
    await vi.advanceTimersByTimeAsync(1);
    expect(d.requests.length).toBe(2);
    expect(d.requests[1]!.seq).toBe((d.requests[0]!.seq + 1) & 0xffff);
    d.reply(d.requests[1]!, Status.OK, kv(IDENTITY));
    await second;
  });

  it("wraps seq at 65536", async () => {
    const d = new Device({ firstSeq: 0xffff });
    d.handle = () => [[Status.OK, kv(IDENTITY)]];
    await d.client.request(Command.IDENTIFY);
    await d.client.request(Command.IDENTIFY);
    expect(d.requests.map((r) => r.seq)).toEqual([0xffff, 0]);
  });

  it("fails outstanding and later requests on close", async () => {
    const d = new Device();
    const first = d.client.request(Command.IDENTIFY).catch((e: LinkError) => e.kind);
    await vi.advanceTimersByTimeAsync(1);
    d.client.close();
    expect(await first).toBe("closed");
    expect(await d.client.request(Command.IDENTIFY).catch((e: LinkError) => e.kind)).toBe("closed");
  });

  it("refuses other commands until IDENTIFY has been sent (spec section 6.2)", async () => {
    const d = new Device();
    await expect(d.client.request(Command.UPDATE_STATUS)).rejects.toMatchObject({ kind: "incompatible" });
    expect(d.requests.length).toBe(0);
    d.handle = () => null; // sending it is enough, whatever the answer
    const identify = d.client.request(Command.IDENTIFY).catch(() => undefined);
    d.handle = () => [[Status.OK, new Uint8Array(12)]];
    const status = d.client.request(Command.UPDATE_STATUS);
    await vi.advanceTimersByTimeAsync(4000);
    await identify;
    expect((await status).status).toBe(Status.OK);
    expect(d.requests[0]!.command).toBe(Command.IDENTIFY);
  });

  it("keeps requests within 64 bytes before IDENTIFY, and the device's max_packet after", async () => {
    const d = new Device();
    await expect(d.client.request(Command.IDENTIFY, new Uint8Array(53))).rejects.toThrow(RangeError);
    await d.identify({ ...IDENTITY, max_packet: "128" });
    d.handle = () => [[Status.OK]];
    await expect(d.client.request(0x80, new Uint8Array(116))).resolves.toBeDefined();
    await expect(d.client.request(0x80, new Uint8Array(117))).rejects.toThrow(RangeError);
  });
});

describe("identify", () => {
  it("refuses devices with an incompatible protocol", async () => {
    const d = new Device();
    await expect(d.identify({ ...IDENTITY, protocol: "0.2.0" })).rejects.toMatchObject({
      kind: "incompatible",
    });
    expect(d.client.info).toBeUndefined();
    await expect(d.client.reset()).rejects.toMatchObject({ kind: "incompatible" });
  });

  it("refuses invalid responses", async () => {
    const d = new Device();
    await expect(d.identify({ ...IDENTITY, max_packet: "63" })).rejects.toMatchObject({
      kind: "incompatible",
    });
  });

  it("uses only the commands the device lists", async () => {
    const d = new Device();
    await d.identify();
    await expect(d.client.enterBootloader()).rejects.toMatchObject({ kind: "unsupported" });
    expect(d.requests.length).toBe(1);
  });

  it("reports the device's message as text", async () => {
    const d = new Device();
    await d.identify();
    d.handle = () => [[Status.BUSY, enc.encode("syncing <b>now</b>")]];
    const error = (await d.client.reset().catch((e: unknown) => e)) as LinkError;
    expect(error.status).toBe(Status.BUSY);
    expect(error.deviceMessage).toBe("syncing <b>now</b>");
    expect(error.message).toBe("BUSY: syncing <b>now</b>");
  });
});

describe("update", () => {
  const image = Uint8Array.from({ length: 300 }, (_, i) => (i * 7) & 0xff);

  /** A device that accepts writes in order; `quirk` may change a WRITE's answer */
  function updater(
    d: Device,
    quirk?: (p: Packet, count: number, next: number) => [number, Uint8Array?][] | null,
  ) {
    let next = 0;
    let state = 0;
    const status = () => {
      const out = new Uint8Array(12);
      const v = new DataView(out.buffer);
      out[0] = state;
      v.setUint32(4, state ? image.length : 0, true);
      v.setUint32(8, state ? next : 0, true);
      return out;
    };
    d.handle = (p, count) => {
      if (p.command === Command.UPDATE_BEGIN) {
        state = 1;
        next = 0;
        return [[Status.OK]];
      }
      if (p.command === Command.UPDATE_STATUS) return [[Status.OK, status()]];
      if (p.command === Command.UPDATE_FINISH) return [[Status.OK]];
      if (p.command === Command.UPDATE_ABORT) {
        state = 0;
        return [[Status.OK]];
      }
      if (p.command !== Command.UPDATE_WRITE) return null;
      const special = quirk?.(p, count, next);
      if (special !== undefined && special !== null) return special;
      if (special === null) return null;
      const offset = new DataView(p.payload.buffer, p.payload.byteOffset).getUint32(0, true);
      const end = offset + p.payload.length - 4;
      if (end <= next) return [[Status.OK, u32(next)]];
      if (offset !== next) return [[Status.BAD_OFFSET]];
      next = end;
      return [[Status.OK, u32(next)]];
    };
  }

  function u32(v: number) {
    const out = new Uint8Array(4);
    new DataView(out.buffer).setUint32(0, v, true);
    return out;
  }

  it("sends BEGIN with size, SHA-256 and prefix, then the writes and FINISH", async () => {
    vi.useRealTimers();
    const d = new Device();
    await d.identify();
    updater(d);
    const progress: number[] = [];
    await d.client.update(image, { onProgress: (n) => progress.push(n) });
    const begin = d.requests.find((r) => r.command === Command.UPDATE_BEGIN)!;
    expect(begin.payload.length).toBe(36 + 4);
    const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", image));
    expect(begin.payload.subarray(4, 36)).toEqual(digest);
    expect(begin.payload.subarray(36)).toEqual(image.subarray(0, 4));
    expect(
      d.requests.filter((r) => r.command === Command.UPDATE_WRITE).every((r) => r.payload.length <= 52),
    ).toBe(true);
    expect(progress.at(-1)).toBe(300);
    expect(d.requests.at(-1)!.command).toBe(Command.UPDATE_FINISH);
  });

  it("continues from UPDATE_STATUS after BAD_OFFSET", async () => {
    vi.useRealTimers();
    const d = new Device();
    await d.identify();
    let once = true;
    updater(d, (_p, _c, next) => {
      if (next === 96 && once) {
        once = false;
        return [[Status.BAD_OFFSET]];
      }
      return undefined as never;
    });
    await d.client.update(image);
    expect(d.requests.some((r) => r.command === Command.UPDATE_STATUS)).toBe(true);
    expect(d.requests.at(-1)!.command).toBe(Command.UPDATE_FINISH);
  });

  it("treats BAD_STATE after a repeat as a question for UPDATE_STATUS", async () => {
    vi.useRealTimers(); // the SHA-256 runs off the fake clock; the lost response costs one real timeout (1.5 s)
    const d = new Device();
    await d.identify();
    // The first answer to the write at 48 is lost; the device stored it, then answers the repeat BAD_STATE
    let lost = false;
    updater(d, (p, count, next) => {
      const offset = new DataView(p.payload.buffer, p.payload.byteOffset).getUint32(0, true);
      if (offset === 48 && count === 1 && !lost) {
        lost = true;
        return null;
      }
      if (offset === 48 && count === 2) return [[Status.BAD_STATE]];
      return next === -1 ? null : (undefined as never);
    });
    await d.client.update(image);
    expect(d.requests.some((r) => r.command === Command.UPDATE_STATUS)).toBe(true);
  });

  it("aborts the session when a write fails", async () => {
    vi.useRealTimers();
    const d = new Device();
    await d.identify();
    updater(d, () => [[Status.STORAGE_ERROR, enc.encode("flash")]]);
    await expect(d.client.update(image)).rejects.toMatchObject({ status: Status.STORAGE_ERROR });
    expect(d.requests.at(-1)!.command).toBe(Command.UPDATE_ABORT);
  });

  it("stops on an abort signal", async () => {
    vi.useRealTimers();
    const d = new Device();
    await d.identify();
    const controller = new AbortController();
    updater(d);
    await expect(
      d.client.update(image, { signal: controller.signal, onProgress: (n) => n > 0 && controller.abort() }),
    ).rejects.toMatchObject({ kind: "aborted" });
    expect(d.requests.at(-1)!.command).toBe(Command.UPDATE_ABORT);
  });

  /** A device whose update requests `answer` handles; the client times out after 100 ms. */
  async function fastDevice(answer: (p: Packet, count: number) => [number, Uint8Array?][] | null) {
    const d = new Device({ latencyMs: 0, retries: 3 });
    await d.identify({ ...IDENTITY, timeout_ms: "100" });
    d.handle = (p, count) => (p.command === Command.UPDATE_BEGIN ? [[Status.OK]] : answer(p, count));
    return d;
  }

  function statusPayload(state: number, size: number, next: number) {
    const out = new Uint8Array(12);
    out[0] = state;
    new DataView(out.buffer).setUint32(4, size, true);
    new DataView(out.buffer).setUint32(8, next, true);
    return out;
  }

  it("gives up on a device that keeps sending it back to the same offset", async () => {
    vi.useRealTimers();
    const d = await fastDevice((p) => {
      if (p.command === Command.UPDATE_WRITE) return [[Status.BAD_OFFSET]];
      if (p.command === Command.UPDATE_STATUS) return [[Status.OK, statusPayload(1, 300, 0)]];
      return [[Status.OK]];
    });
    await expect(d.client.update(image)).rejects.toMatchObject({ kind: "protocol" });
    expect(d.requests.filter((r) => r.command === Command.UPDATE_WRITE).length).toBeLessThanOrEqual(4);
    expect(d.requests.at(-1)!.command).toBe(Command.UPDATE_ABORT);
  });

  it("gives up on a device that accepts data, then sends it back to the start", async () => {
    vi.useRealTimers();
    const d = await fastDevice((p) => {
      if (p.command === Command.UPDATE_STATUS) return [[Status.OK, statusPayload(1, 300, 0)]];
      if (p.command !== Command.UPDATE_WRITE) return [[Status.OK]];
      const offset = new DataView(p.payload.buffer, p.payload.byteOffset).getUint32(0, true);
      return offset === 0 ? [[Status.OK, u32(48)]] : [[Status.BAD_OFFSET]];
    });
    await expect(d.client.update(image)).rejects.toMatchObject({ kind: "protocol" });
    expect(d.requests.filter((r) => r.command === Command.UPDATE_WRITE).length).toBeLessThanOrEqual(10);
  });

  it("rejects a next offset from UPDATE_STATUS beyond the image", async () => {
    vi.useRealTimers();
    const d = await fastDevice((p) => {
      if (p.command === Command.UPDATE_WRITE) return [[Status.BAD_OFFSET]];
      if (p.command === Command.UPDATE_STATUS) return [[Status.OK, statusPayload(1, 300, 1000)]];
      return [[Status.OK]];
    });
    await expect(d.client.update(image)).rejects.toMatchObject({ kind: "protocol" });
    expect(d.requests.some((r) => r.command === Command.UPDATE_FINISH)).toBe(false);
  });

  /** Accepts every write; FINISH is answered by `finish`, and UPDATE_STATUS reports `state` once FINISH arrived. */
  function finishing(finish: (count: number) => [number, Uint8Array?][] | null, state: number) {
    let finished = false;
    return (p: Packet, count: number): [number, Uint8Array?][] | null => {
      if (p.command === Command.UPDATE_WRITE) {
        const offset = new DataView(p.payload.buffer, p.payload.byteOffset).getUint32(0, true);
        return [[Status.OK, u32(offset + p.payload.length - 4)]];
      }
      if (p.command === Command.UPDATE_FINISH) {
        finished = true;
        return finish(count);
      }
      if (p.command === Command.UPDATE_STATUS) {
        return [[Status.OK, finished ? statusPayload(state, 300, 300) : statusPayload(1, 300, 0)]];
      }
      return [[Status.OK]];
    };
  }

  it("asks UPDATE_STATUS when every answer to FINISH is lost, and succeeds if the image is installed", async () => {
    vi.useRealTimers();
    const d = await fastDevice(finishing(() => null, 2));
    await d.client.update(image);
    expect(d.requests.at(-1)!.command).toBe(Command.UPDATE_STATUS);
  });

  it("reports the timeout when every answer to FINISH is lost and nothing is installed", async () => {
    vi.useRealTimers();
    const d = await fastDevice(finishing(() => null, 0));
    await expect(d.client.update(image)).rejects.toMatchObject({
      kind: "timeout",
      command: Command.UPDATE_FINISH,
    });
  });

  it("succeeds when a repeated FINISH is answered BAD_STATE but the image is installed", async () => {
    vi.useRealTimers();
    const d = await fastDevice(finishing((count) => (count === 1 ? null : [[Status.BAD_STATE]]), 2));
    await d.client.update(image);
  });

  it("says when a failure answered a repeated FINISH", async () => {
    vi.useRealTimers();
    const d = await fastDevice(finishing((count) => (count === 1 ? null : [[Status.BAD_STATE]]), 0));
    const error = await d.client.update(image).catch((e: unknown) => e);
    expect(error).toMatchObject({ kind: "status", status: Status.BAD_STATE });
    expect((error as Error).message).toMatch(/repeat/);
  });

  it("checks the image's size before sending anything", async () => {
    const d = new Device();
    await d.identify();
    await expect(d.client.update(new Uint8Array(4097))).rejects.toMatchObject({ status: Status.TOO_LARGE });
    await expect(d.client.update(new Uint8Array(0))).rejects.toMatchObject({ status: Status.TOO_LARGE });
    expect(d.requests.length).toBe(1);
  });
});
