# C library changelog

Versions of the device library follow [Semantic Versioning 2.0.0](https://semver.org/spec/v2.0.0.html), applied to its
C interface (`include/fnt_link/`). Each version states the protocol version it implements. A version is released when
it is merged into `main` and tagged `c-v<version>`.

## [0.1.0] - 2026-12-13

Implements protocol 0.1.0.

### Added

- Frame receiver and encoder, packet checks and builder, CRC-32 and SHA-256.
- Device: request checks, `IDENTIFY` with project keys, `RESET`, `ENTER_BOOTLOADER`, project-defined commands, and the
  update session with block buffering, the SHA-256 check from storage and the idle timeout. `PENDING` responses from
  long callbacks.
- Transmit mixer that shares one output between log text and frames.
- Host tests under AddressSanitizer and UndefinedBehaviorSanitizer, a device simulator, and libFuzzer targets.
