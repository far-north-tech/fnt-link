// The TypeScript client against the C library, through the simulator (c/sim) on pipes wrapped as a SerialPort.
// Build it first: cmake -S c -B c/build && cmake --build c/build. FNT_LINK_SIM overrides its path.
import { spawn, type ChildProcess } from "node:child_process";
import { existsSync } from "node:fs";
import { Readable, Writable } from "node:stream";
import { fileURLToPath } from "node:url";
import { afterEach, describe, expect, it } from "vitest";
import { LinkError, Status } from "../src/index.js";
import { WebSerialLink, findDevices } from "../src/web-serial.js";

const SIM =
  process.env.FNT_LINK_SIM ?? fileURLToPath(new URL("../../c/build/sim/fnt_link_sim", import.meta.url));

// CI's interoperability job sets FNT_LINK_REQUIRE_SIM, so a missing simulator fails instead of skipping the tests
if (process.env.FNT_LINK_REQUIRE_SIM === "1" && !existsSync(SIM)) {
  throw new Error(`the simulator is not built: ${SIM}`);
}

const children: ChildProcess[] = [];
afterEach(() => {
  for (const c of children.splice(0)) c.kill();
});

/** A SerialPort whose other end is a child process's stdin and stdout */
class ProcessPort extends EventTarget {
  readable: ReadableStream<Uint8Array> | null = null;
  writable: WritableStream<Uint8Array> | null = null;
  child: ChildProcess | undefined;
  stderr = "";
  exited: Promise<number | null> | undefined;

  constructor(
    private readonly command: string[],
    private readonly info: SerialPortInfo = { usbVendorId: 0x1234, usbProductId: 0x0001 },
  ) {
    super();
  }

  getInfo(): SerialPortInfo {
    return this.info;
  }

  async open(): Promise<void> {
    if (this.child) throw new DOMException("The port is already open.", "InvalidStateError");
    const child = spawn(this.command[0]!, this.command.slice(1), { stdio: ["pipe", "pipe", "pipe"] });
    children.push(child);
    this.child = child;
    child.stderr!.on("data", (d: Buffer) => (this.stderr += d.toString()));
    this.exited = new Promise((resolve) => child.on("exit", (code) => resolve(code)));
    this.readable = Readable.toWeb(child.stdout!) as unknown as ReadableStream<Uint8Array>;
    this.writable = Writable.toWeb(child.stdin!) as unknown as WritableStream<Uint8Array>;
  }

  async setSignals(): Promise<void> {}

  async close(): Promise<void> {
    this.child?.kill();
    this.child = undefined;
  }
}

function sim(...args: string[]): ProcessPort {
  return new ProcessPort([SIM, ...args]);
}

function asPort(p: ProcessPort): SerialPort {
  return p as unknown as SerialPort;
}

const image = (n: number) =>
  Uint8Array.from({ length: n }, (_, i) => (i === 0 ? 0x5a : i === 1 ? 2 : (i * 13) & 0xff));

describe.skipIf(!existsSync(SIM))("interoperability with the C library", () => {
  it("identifies the device among its log output", async () => {
    const port = sim("--log-ms", "2", "--window", "64");
    const text: string[] = [];
    const link = await WebSerialLink.open(asPort(port), {
      latencyMs: 200,
      onText: (t) => text.push(new TextDecoder().decode(t)),
    });
    const info = await link.client.identify();
    expect(info).toMatchObject({ project: "example", variant: "dev", version: "1.0.0", serial: "0042-ABCD" });
    expect(info.maxPacket).toBe(512);
    expect(info.update).toEqual({ capacity: 1048576, header: 64 });
    expect(info.entries.x_example).toBe("1");
    await new Promise((r) => setTimeout(r, 50));
    expect(text.join("")).toContain("log line");
    await link.close();
  });

  it("updates, then resets to install", async () => {
    const port = sim("--log-ms", "3", "--window", "256");
    const link = await WebSerialLink.open(asPort(port), { latencyMs: 300 });
    await link.client.identify();
    const progress: number[] = [];
    await link.client.update(image(64 * 1024), { onProgress: (n) => progress.push(n) });
    expect(progress.at(-1)).toBe(64 * 1024);
    expect((await link.client.updateStatus()).state).toBe(2);
    await link.client.reset();
    await expect.poll(() => port.stderr).toContain("sim: reset");
    // The simulated device restarted on the same link: a new session
    expect((await link.client.updateStatus()).state).toBe(0);
    await link.close();
  });

  it("recovers from dropped and corrupted frames", async () => {
    const port = sim(
      "--timeout-ms",
      "100",
      "--drop-every",
      "5",
      "--corrupt-every",
      "7",
      "--max-packet",
      "128",
    );
    const link = await WebSerialLink.open(asPort(port), { latencyMs: 100, retries: 5 });
    await link.client.identify();
    await link.client.update(image(6000));
    expect(port.stderr).toMatch(/dropped frame/);
    expect(port.stderr).toMatch(/corrupted frame/);
    await link.close();
  }, 30000);

  it("waits through PENDING during a slow erase", async () => {
    const port = sim("--timeout-ms", "300", "--erase-ms", "1600");
    const link = await WebSerialLink.open(asPort(port), { latencyMs: 100, retries: 0 });
    await link.client.identify();
    const started = Date.now();
    await link.client.update(image(1000));
    expect(Date.now() - started).toBeGreaterThanOrEqual(1500);
    await link.close();
  });

  it("refuses an image the device rejects, with its message", async () => {
    const port = sim();
    const link = await WebSerialLink.open(asPort(port), { latencyMs: 200 });
    await link.client.identify();
    const bad = image(100);
    bad[1] = 1;
    const error = (await link.client.update(bad).catch((e: unknown) => e)) as LinkError;
    expect(error.status).toBe(Status.NOT_NEWER);
    expect(error.deviceMessage).toBe("not newer");
    await link.close();
  });

  it("enters the bootloader", async () => {
    const port = sim();
    const link = await WebSerialLink.open(asPort(port), { latencyMs: 200 });
    await link.client.identify();
    await link.client.enterBootloader();
    expect(await port.exited).toBe(0);
    await link.close();
  });

  it("finds devices among permitted ports", async () => {
    const ports = [
      sim(),
      new ProcessPort(["sh", "-c", "cat > /dev/null"]), // a silent device on the same USB IDs
      new ProcessPort([SIM], { usbVendorId: 0x9999 }), // another vendor
    ];
    const serial = { getPorts: async () => ports.map(asPort) } as unknown as Serial;
    const found = await findDevices([{ usbVendorId: 0x1234 }], { serial, latencyMs: 100 });
    expect(found.length).toBe(1);
    expect(found[0]!.port).toBe(ports[0]);
    expect(found[0]!.info.project).toBe("example");
    expect(
      await findDevices([{ usbVendorId: 0x1234 }], { serial, latencyMs: 100, project: "other" }),
    ).toEqual([]);
  }, 20000);
});
