// Web Serial helpers: a LinkClient on a SerialPort, finding devices among permitted ports, and waiting for a port to
// come back after a reset. Chromium-based browsers only; the page must be served over HTTPS or from localhost.

import { LinkClient, LinkError, type ClientOptions } from "./client.js";
import type { DeviceInfo } from "./identify.js";

export interface WebSerialLinkOptions extends ClientOptions {
  /** Ignored by USB CDC devices; needed for a UART behind a USB adapter. Default 115200. */
  baudRate?: number;
}

/**
 * Opens a port and runs a LinkClient on it. For an application that already reads the port (a console view, for
 * example), create a LinkClient on its own and feed it the bytes instead: a port can only be opened once.
 */
export class WebSerialLink {
  private reader: ReadableStreamDefaultReader<Uint8Array> | undefined;
  private closing = false;
  private readonly done: Promise<void>;

  private constructor(
    readonly port: SerialPort,
    readonly client: LinkClient,
    private readonly writer: WritableStreamDefaultWriter<Uint8Array>,
  ) {
    this.done = this.read();
  }

  static async open(port: SerialPort, options: WebSerialLinkOptions = {}): Promise<WebSerialLink> {
    await port.open({ baudRate: options.baudRate ?? 115200 });
    // Some CDC devices send nothing until DTR is set (spec section 11)
    await port.setSignals({ dataTerminalReady: true }).catch(() => undefined);
    if (!port.writable) throw new Error("the port is not writable");
    const writer = port.writable.getWriter();
    const client = new LinkClient({ write: (bytes) => writer.write(bytes) }, options);
    return new WebSerialLink(port, client, writer);
  }

  private async read(): Promise<void> {
    let ended = false;
    while (this.port.readable && !this.closing && !ended) {
      const reader = this.port.readable.getReader();
      this.reader = reader;
      try {
        for (;;) {
          const { value, done } = await reader.read();
          if (done) {
            ended = true; // the stream is finished: cancelled, or the device has gone
            break;
          }
          if (value) this.client.receive(value);
        }
      } catch {
        // A recoverable error (framing, buffer overrun) leaves a new readable stream; a lost device leaves none
      } finally {
        reader.releaseLock();
        this.reader = undefined;
      }
    }
    this.client.close();
  }

  /** Closes the client and the port. */
  async close(): Promise<void> {
    this.closing = true;
    this.client.close();
    await this.reader?.cancel().catch(() => undefined);
    await this.done;
    this.writer.releaseLock();
    await this.port.close().catch(() => undefined);
  }
}

export interface FoundDevice {
  port: SerialPort;
  info: DeviceInfo;
}

function matches(port: SerialPort, filters: SerialPortFilter[]): boolean {
  if (filters.length === 0) return true;
  const { usbVendorId, usbProductId } = port.getInfo();
  return filters.some(
    (f) =>
      (f.usbVendorId === undefined || f.usbVendorId === usbVendorId) &&
      (f.usbProductId === undefined || f.usbProductId === usbProductId),
  );
}

/**
 * Sends IDENTIFY to each permitted port that matches the filters and returns those that answer, optionally only
 * those of one project. Ports that are already open elsewhere, time out, or answer with an incompatible protocol are
 * skipped. Devices that share USB IDs with unrelated ones are told apart this way (spec section 11).
 */
export async function findDevices(
  filters: SerialPortFilter[],
  options: { project?: string; serial?: Serial } & WebSerialLinkOptions = {},
): Promise<FoundDevice[]> {
  const serial = options.serial ?? navigator.serial;
  const found: FoundDevice[] = [];
  for (const port of await serial.getPorts()) {
    if (!matches(port, filters)) continue;
    let link: WebSerialLink | undefined;
    try {
      link = await WebSerialLink.open(port, { ...options, retries: options.retries ?? 1 });
      const info = await link.client.identify();
      if (options.project === undefined || info.project === options.project) found.push({ port, info });
    } catch (error) {
      if (!(error instanceof LinkError) && link === undefined) continue; // could not open: in use, or gone
    } finally {
      await link?.close();
    }
  }
  return found;
}

/**
 * Resolves with a permitted port matching the filters as soon as one is plugged in (or already is, and `existing`
 * is true), for example after RESET or an update. Rejects after timeoutMs.
 */
export function waitForPort(
  filters: SerialPortFilter[],
  timeoutMs: number,
  options: { serial?: Serial; existing?: boolean } = {},
): Promise<SerialPort> {
  const serial = options.serial ?? navigator.serial;
  return new Promise((resolve, reject) => {
    const done = (port?: SerialPort) => {
      clearTimeout(timer);
      serial.removeEventListener("connect", onConnect);
      if (port) resolve(port);
      else reject(new Error("no matching port appeared"));
    };
    const onConnect = (event: Event) => {
      const port = event.target as SerialPort;
      if (matches(port, filters)) done(port);
    };
    const timer = setTimeout(() => done(), timeoutMs);
    serial.addEventListener("connect", onConnect);
    if (options.existing) {
      void serial.getPorts().then((ports) => {
        const port = ports.find((p) => matches(p, filters));
        if (port) done(port);
      });
    }
  });
}
