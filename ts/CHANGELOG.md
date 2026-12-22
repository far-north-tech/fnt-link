# TypeScript package changelog

Versions of `@far-north-tech/fnt-link` follow [Semantic Versioning 2.0.0](https://semver.org/spec/v2.0.0.html),
applied to its exported interface. Each version states the protocol version it implements. A version is released when
it is merged into `main` and tagged `ts-v<version>`.

## [0.1.1] - 2026-12-22

Implements protocol 0.1.0. No changes to the code.

### Changed

- The license and the package's `author` name Far North Technologies Limited.

## [0.1.0] - 2026-12-13

Implements protocol 0.1.0.

### Added

- `LinkClient`: requests one at a time with a random first sequence number, `IDENTIFY` first, timeouts and repeats,
  `PENDING`; `identify`, `reset`, `enterBootloader`, `updateStatus`, `abortUpdate`, and `update` with progress,
  cancelling, and recovery from lost responses (including a lost answer to `UPDATE_FINISH`, checked with
  `UPDATE_STATUS`). `update` gives up on a device that sends it back without progress, or reports an offset beyond the
  image.
- Frame receiver and encoder, packet checks and builder, CRC-32, identify parser and compatibility check.
- `@far-north-tech/fnt-link/web-serial`: `WebSerialLink`, `findDevices`, `waitForPort`.
