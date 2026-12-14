# Protocol changelog

Every version of the fnt-link protocol ([`protocol.md`](protocol.md)) has a section here. Versions follow
[Semantic Versioning 2.0.0](https://semver.org/spec/v2.0.0.html), applied to the protocol as section 2 of the
specification defines. A version is released when it is merged into `main` and tagged `protocol-v<version>`; after
that its text and this section do not change. Sections use the headings of
[Keep a Changelog 1.1.0](https://keepachangelog.com/en/1.1.0/): Added, Changed, Deprecated, Removed, Fixed, Security.

## [0.1.0] - 2026-12-13

Initial development version (MAJOR 0: any later release may change anything).

### Added

- Frame layer: packets as base64 lines starting with the marker `0x02 0x7E`, sharing the link with text.
- Packet layer: 8-byte header (type, command, sequence number, status, flags, length), payload, CRC-32/ISO-HDLC.
  Lengths are checked before the CRC.
- Exchanges: one request outstanding at a time, `PENDING` responses for long operations, timeouts and repeats of the
  same request. A device answers a repeat of its last request (other than `IDENTIFY`) with the final response it
  already sent, without handling it again. A host sends `IDENTIFY` first after opening the link, which makes the
  device forget the last request. Responses may be longer than the device's `max_packet`.
- Update session idle timeout, counted from the final response to the last update request.
- Status codes `OK`, `PENDING`, `UNSUPPORTED`, `BAD_REQUEST`, `BAD_STATE`, `BUSY`, `BAD_OFFSET`, `TOO_LARGE`,
  `REJECTED`, `NOT_NEWER`, `STORAGE_ERROR`, `VERIFY_FAILED`, `INTERNAL_ERROR`.
- Commands `IDENTIFY`, `RESET`, `ENTER_BOOTLOADER`, and the update session: `UPDATE_BEGIN`, `UPDATE_WRITE`,
  `UPDATE_FINISH`, `UPDATE_ABORT`, `UPDATE_STATUS`, with the image's SHA-256 verified from storage.
- Project-defined command codes `0x80`–`0xFF` and identify keys starting with `x_`.
- Order of a device's checks on a request (`UNSUPPORTED`, then `BAD_REQUEST`, then the command's own).
- Security considerations for devices and hosts: what the CRC and SHA-256 do and don't protect, untrusted strings on
  both sides, rollback, and work a host with access to the link can cause.

[0.1.0]: https://github.com/far-north-tech/fnt-link/tree/protocol-v0.1.0/spec
