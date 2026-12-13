import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { waitForPort } from "../src/web-serial.js";

/** A port with USB IDs, as Web Serial gives it */
function port(usbVendorId: number, usbProductId?: number): SerialPort {
  return { getInfo: () => ({ usbVendorId, usbProductId }) } as unknown as SerialPort;
}

/** navigator.serial: permitted ports, and "connect" events whose target is the port, as the browser sends them */
class FakeSerial extends EventTarget {
  constructor(public ports: SerialPort[] = []) {
    super();
  }

  async getPorts(): Promise<SerialPort[]> {
    return this.ports;
  }

  plugIn(p: SerialPort): void {
    const event = new Event("connect");
    Object.defineProperty(event, "target", { value: p });
    this.dispatchEvent(event);
  }

  listeners = 0;
  override addEventListener(...args: Parameters<EventTarget["addEventListener"]>): void {
    this.listeners++;
    super.addEventListener(...args);
  }
  override removeEventListener(...args: Parameters<EventTarget["removeEventListener"]>): void {
    this.listeners--;
    super.removeEventListener(...args);
  }
}

const asSerial = (s: FakeSerial) => s as unknown as Serial;

beforeEach(() => vi.useFakeTimers());
afterEach(() => vi.useRealTimers());

describe("waitForPort", () => {
  it("resolves with the first matching port that is plugged in", async () => {
    const serial = new FakeSerial();
    const wanted = port(0x1234, 1);
    const waiting = waitForPort([{ usbVendorId: 0x1234, usbProductId: 1 }], 5000, {
      serial: asSerial(serial),
    });
    serial.plugIn(port(0x1234, 2)); // same vendor, other product
    serial.plugIn(port(0x9999, 1)); // other vendor
    serial.plugIn(wanted);
    await expect(waiting).resolves.toBe(wanted);
    expect(serial.listeners).toBe(0);
  });

  it("matches any product of a vendor when the filter leaves the product out", async () => {
    const serial = new FakeSerial();
    const any = port(0x1234, 7);
    const waiting = waitForPort([{ usbVendorId: 0x1234 }], 5000, { serial: asSerial(serial) });
    serial.plugIn(any);
    await expect(waiting).resolves.toBe(any);
  });

  it("ignores ports already plugged in unless asked", async () => {
    const present = port(0x1234);
    const serial = new FakeSerial([present]);
    const waiting = waitForPort([{ usbVendorId: 0x1234 }], 1000, { serial: asSerial(serial) });
    const outcome = waiting.then(
      () => "resolved",
      () => "rejected",
    );
    await vi.advanceTimersByTimeAsync(1000);
    expect(await outcome).toBe("rejected");

    const existing = waitForPort([{ usbVendorId: 0x1234 }], 1000, {
      serial: asSerial(serial),
      existing: true,
    });
    await expect(existing).resolves.toBe(present);
    expect(serial.listeners).toBe(0);
  });

  it("rejects after the timeout and stops listening", async () => {
    const serial = new FakeSerial();
    const waiting = waitForPort([{ usbVendorId: 0x1234 }], 2000, { serial: asSerial(serial) });
    const outcome = waiting.catch((e: Error) => e.message);
    await vi.advanceTimersByTimeAsync(1999);
    serial.plugIn(port(0x9999));
    await vi.advanceTimersByTimeAsync(1);
    expect(await outcome).toBe("no matching port appeared");
    expect(serial.listeners).toBe(0);
    serial.plugIn(port(0x1234)); // too late: nothing happens
  });
});
