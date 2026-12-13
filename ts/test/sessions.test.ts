// The session vectors from the host's side: for each request the client sends, the bytes must be exactly the
// vector's, and the responses must give the vector's final status and payload.
import { describe, expect, it } from "vitest";
import { LinkClient, Status, TYPE_REQUEST, TYPE_RESPONSE, checkPacket, encodeFrame } from "../src/index.js";
import { bytes, hex, vectors } from "./vectors.js";

type Step = { request?: string; responses?: string[]; set?: object; advance_ms?: number };

describe("session vectors", () => {
  for (const script of vectors<{ id: string; steps: Step[] }[]>("sessions")) {
    it(script.id, async () => {
      for (const step of script.steps) {
        if (step.request === undefined) continue; // device-side conditions
        const request = checkPacket(bytes(step.request), 1024, TYPE_REQUEST);
        // Requests a client never sends (bad CRC, flags set) and steps without responses test the device only
        if (!request || request.flags !== 0 || step.responses!.length === 0) continue;
        const written: Uint8Array[] = [];
        const client = new LinkClient(
          { write: async (b) => void written.push(b) },
          { firstSeq: request.seq },
        );
        const pending = client.request(request.command, request.payload);
        await Promise.resolve();
        await Promise.resolve();
        expect(hex(written[0]!)).toBe(hex(encodeFrame(bytes(step.request))));
        for (const r of step.responses!) client.receive(encodeFrame(bytes(r)));
        const response = await pending;
        const last = checkPacket(bytes(step.responses!.at(-1)!), 1024, TYPE_RESPONSE)!;
        expect(response.status).toBe(last.status);
        expect(hex(response.payload)).toBe(hex(last.payload));
        expect(response.status).not.toBe(Status.PENDING);
        client.close();
      }
    });
  }
});
