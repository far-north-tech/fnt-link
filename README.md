# fnt-link

A small protocol for a host, such as a web page using Web Serial, to talk to the firmware running on a
microcontroller over the same serial link as its console (typically USB CDC ACM): identify the device and its
firmware, reset it, send it into its ROM bootloader, and transfer a firmware image to it.

| Path | What | State |
| :--- | :--- | :--- |
| [`spec/protocol.md`](spec/protocol.md) | The protocol specification (version in [`spec/VERSION`](spec/VERSION)) | Draft 0.1.0 |
| [`spec/CHANGELOG.md`](spec/CHANGELOG.md) | Changes to the protocol, by version | |
| [`docs/implementation_plan.md`](docs/implementation_plan.md) | Plan for the C and TypeScript implementations | |
| `c/` | Portable C device library: no OS, HAL or dynamic memory | Planned |
| `ts/` | TypeScript host library, with a Web Serial transport | Planned |
| `vectors/` | Byte-level test vectors shared by both implementations | Planned |

## License

[MIT](LICENSE)
