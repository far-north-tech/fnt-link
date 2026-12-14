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
- Answers a repeat of the last request from memory (protocol section 6.3); the session idle time counts from the
  final response.
- Responses sized by `FNT_LINK_MAX_RESPONSE`, at least 256 bytes, so that identify and error messages fit when
  `FNT_LINK_MAX_PACKET` is small. `fnt_link_identify_add` refuses a key that is already in the response.
- Transmit mixer that shares one output between log text and frames. Text without a line feed does not hold frames
  back.
- Host tests under AddressSanitizer and UndefinedBehaviorSanitizer, a device simulator, and libFuzzer targets.
