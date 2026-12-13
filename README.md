# fnt-link

A small protocol for a host, such as a web page using Web Serial, to talk to the firmware running on a
microcontroller over the same serial link as its console (typically USB CDC ACM): identify the device and its
firmware, reset it, send it into its ROM bootloader, and transfer a firmware image to it.

| Path | What | State |
| :--- | :--- | :--- |
| [`spec/protocol.md`](spec/protocol.md) | The protocol specification (version in [`spec/VERSION`](spec/VERSION)) | 0.1.0 (initial development) |
| [`spec/CHANGELOG.md`](spec/CHANGELOG.md) | Changes to the protocol, by version | |
| [`docs/implementation_plan.md`](docs/implementation_plan.md) | Plan for the C and TypeScript implementations | |
| [`c/`](c) | Portable C device library: no OS, HAL or dynamic memory; transmit mixer, simulator, fuzz targets | 0.1.0 |
| [`ts/`](ts) | TypeScript host library, with Web Serial helpers (`@far-north-tech/fnt-link`) | 0.1.0 |
| [`vectors/`](vectors) | Byte-level test vectors shared by both implementations, and their generator | |

## License

[MIT](LICENSE)
