# @far-north-tech/fnt-link

The host side of the [fnt-link protocol](https://github.com/far-north-tech/fnt-link/blob/main/spec/protocol.md):
identify a device, reset it, send it into its ROM bootloader, and update its firmware, over the serial link it also
uses as its console. No runtime dependencies; works in browsers (Web Serial) and Node 20+.

## With Web Serial

```ts
import { WebSerialLink, findDevices } from "@far-north-tech/fnt-link/web-serial";

const port = await navigator.serial.requestPort({ filters: [{ usbVendorId: 0x1234 }] });
const link = await WebSerialLink.open(port, { onText: (text) => showConsole(text) });
const info = await link.client.identify(); // { project, variant, version, serial, ... }
await link.client.update(image, { onProgress: (done, total) => setProgress(done / total) });
await link.client.reset(); // installs the image
await link.close();
```

`findDevices(filters, { project })` sends `IDENTIFY` to each port the user has already allowed, and returns those that
answer: this tells devices apart when they share USB IDs with others. `waitForPort(filters, timeoutMs)` resolves when a
matching port comes back, for example after a reset.

## With a port you already read

A serial port can be opened only once. An application that already reads the port, for a console view for example,
creates the client itself, feeds it every received byte, and gets the console text back without the frames:

```ts
import { LinkClient } from "@far-north-tech/fnt-link";

const client = new LinkClient(
  { write: (bytes) => writer.write(bytes) },
  { onText: (text) => console.append(text) },
);
reader.onData = (bytes) => client.receive(bytes);
```

## Errors

Methods throw `LinkError` with a `kind`: `status` (the device answered with an error `status`, and maybe a
`deviceMessage`), `timeout`, `closed`, `incompatible` (protocol version or identify response), `unsupported` (the device
does not list the command), `protocol` or `aborted`.

Everything the device sends is untrusted: identify values, messages and console text. Show them as text, never as HTML.
`identify()` checks the response's form strictly, but a device can still claim any project or version.

## Development

```sh
npm ci
npm test            # Vitest; the interoperability tests run against c/build/sim/fnt_link_sim when it is built
npm run typecheck
npm run format
npm run build       # into dist/
```
