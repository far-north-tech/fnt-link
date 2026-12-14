# fnt-link protocol

**Version 0.1.0** (see [`VERSION`](VERSION) and [`CHANGELOG.md`](CHANGELOG.md))

fnt-link lets a host (for example a web page using Web Serial) talk to the firmware running on a microcontroller over a
byte stream that the firmware also uses for its text console, typically USB CDC ACM. It covers four things: identifying
the device and its firmware, resetting it, sending it into its ROM bootloader, and transferring a firmware image to it.

This document is normative unless a section says it is informative. The key words MUST, MUST NOT, REQUIRED, SHALL,
SHALL NOT, SHOULD, SHOULD NOT, RECOMMENDED, MAY and OPTIONAL are to be interpreted as described in
[BCP 14](https://www.rfc-editor.org/info/bcp14) (RFC 2119, RFC 8174) when, and only when, they appear in all capitals.

## Contents

1. [Terms](#1-terms)
2. [Versioning](#2-versioning)
3. [Constants](#3-constants)
4. [Frame layer](#4-frame-layer)
5. [Packet layer](#5-packet-layer)
6. [Exchanges](#6-exchanges)
7. [Status codes](#7-status-codes)
8. [Commands](#8-commands)
9. [Update session](#9-update-session)
10. [Security](#10-security)
11. [Implementation notes (informative)](#11-implementation-notes-informative)
12. [Examples (informative)](#12-examples-informative)

## 1. Terms

- **Host:** the side that sends requests (for example the web flasher).
- **Device:** the firmware that answers them.
- **Link:** the bidirectional byte stream between them. The protocol assumes the link delivers bytes in order but may
  lose or corrupt them.
- **Text:** any bytes on the link that are not part of a frame, such as the device's log output.
- **Frame:** one packet encoded as a single line of text (section 4).
- **Packet:** the binary unit of the protocol: a header, a payload and a CRC (section 5).
- **Image:** the bytes the host transfers in an update session (section 9). The protocol treats them as opaque.
- **Octet** and **byte** both mean 8 bits. Multi-byte integers are unsigned and little-endian unless stated otherwise.
- `u8`, `u16`, `u32`: unsigned integers of 1, 2 and 4 bytes.

## 2. Versioning

### 2.1 Version number

This specification has a version number of the form `MAJOR.MINOR.PATCH` that follows
[Semantic Versioning 2.0.0](https://semver.org/spec/v2.0.0.html). The public API that Semantic Versioning refers to is the
behaviour on the link that this document defines. Library and package versions are separate and are not covered here.

The version is stated at the top of this document and in [`VERSION`](VERSION), which holds the version and a line
feed only. Each version that is released has a section in [`CHANGELOG.md`](CHANGELOG.md). A released version MUST NOT
be changed. Any change, however small, is released as a new version.

### 2.2 What changes which part

From 1.0.0 on:

- **MAJOR** goes up for any change that can stop an implementation of the previous version from working with an
  implementation of the new one. Examples: changing the meaning or layout of an existing field, removing a command,
  status code or identify key, making an optional item required, tightening a range so that values that were valid
  become invalid, or changing a constant.
- **MINOR** goes up for additions that implementations of the previous version can ignore under the rules of this
  document. Examples: a new command, a new status code, a new optional identify key, or a new value in a field whose
  unknown values receivers already ignore.
- **PATCH** goes up for changes to this document that change nothing on the link: clarifications, corrected typos,
  better examples, more informative text. If a clarification changes what a conforming implementation sends or
  accepts, it is a MINOR or MAJOR change, not a PATCH.

While MAJOR is 0 (initial development), anything MAY change in any release, as Semantic Versioning 2.0.0 item 4
allows. A change that would be MAJOR after 1.0.0 increments MINOR instead, and anything else increments PATCH.

### 2.3 Invariants

The following are fixed for every version of this protocol, including every MAJOR version, so that a host can always
learn which version a device implements:

- the frame layer (section 4);
- the packet header layout and the CRC (section 5);
- the `IDENTIFY` command's code, that a device ignores its request payload, its response encoding (section 8.1),
  and the `protocol` key.

### 2.4 Compatibility between host and device

A device reports the version it implements in the `protocol` identify key (section 8.1). A host that implements
version `H` and a device that reports version `D` are compatible when:

- `H` and `D` have the same MAJOR, and MAJOR is at least 1; or
- MAJOR is 0 in both, and `H` and `D` have the same MINOR.

A host MUST NOT send any request other than `IDENTIFY` to a device it is not compatible with, and sends `IDENTIFY`
first in any case (section 6.2). A host MUST decide
which commands to use from the `commands` key, not from the version number.

## 3. Constants

| Name | Value | Meaning |
| :--- | :--- | :--- |
| `MARKER` | `0x02 0x7E` | Two bytes that start a frame (STX, `~`) |
| `HEADER_SIZE` | 8 | Bytes in a packet header |
| `CRC_SIZE` | 4 | Bytes in a packet's CRC |
| `MIN_PACKET` | 12 | Smallest packet: header and CRC with an empty payload |
| `MAX_PACKET` | 1024 | Largest packet any implementation sends or has to accept |
| `MIN_DEVICE_PACKET` | 64 | Smallest `max_packet` a device may report |
| `MAX_FRAME_BODY` | 1368 | Largest base64 body: `4 × ceil(MAX_PACKET / 3)` |
| `IDENTIFY_TIMEOUT_MS` | 500 | Time a device has to answer `IDENTIFY` |
| `ACTION_DELAY_MS` | 1000 | Time within which a device acts on `RESET` or `ENTER_BOOTLOADER` |
| `SESSION_IDLE_MS` | 30000 | Time a receiving update session must survive after the final response to the last update request |

## 4. Frame layer

### 4.1 Frame format

A frame carries one packet. It is the sequence:

```
MARKER  body  [CR]  LF
0x02 0x7E  base64(packet)  [0x0D]  0x0A
```

- `body` is the packet encoded in base64 with the standard alphabet and `=` padding, as defined in
  [RFC 4648 section 4](https://www.rfc-editor.org/rfc/rfc4648#section-4). It has no line breaks or other characters.
- A sender MUST end a frame with LF (`0x0A`). A device MAY send CR LF (`0x0D 0x0A`) instead. A host MUST send LF only.
- A frame MUST NOT be longer than `MARKER`, `MAX_FRAME_BODY` bytes of body, CR and LF.

### 4.2 Sending frames among text

Text and frames share the link in both directions.

- A sender MUST send the bytes of one frame contiguously: no text or other frame may come between `MARKER` and the
  final LF.
- A sender SHOULD start a frame only at the start of a line, that is, at the start of the stream or after an LF it
  sent. Receivers still have to accept a frame that starts in the middle of a line (section 4.3).
- A device MUST send frames whether or not its text output (for example logging) is turned off.
- Text SHOULD NOT contain the byte `0x02`.

### 4.3 Receiving frames

A receiver MUST separate frames from text with the following state machine, or with one that gives the same result
for every input. It starts in state `TEXT`.

| State | Byte | Action | Next state |
| :--- | :--- | :--- | :--- |
| `TEXT` | `0x02` | Hold it | `MARK` |
| `TEXT` | any other | Pass it on as text | `TEXT` |
| `MARK` | `0x7E` | Drop the held `0x02`; start an empty frame body | `BODY` |
| `MARK` | `0x02` | Pass the held `0x02` on as text; hold this one | `MARK` |
| `MARK` | any other | Pass the held `0x02` and this byte on as text | `TEXT` |
| `BODY` | base64 alphabet or `=` | Append to the body; if the body is now longer than the receiver's limit, drop it | `BODY`, or `SKIP` if dropped |
| `BODY` | CR | | `CR` |
| `BODY` | LF | Decode the body (section 4.4) | `TEXT` |
| `BODY` | `0x02` | Drop the body | `MARK` |
| `BODY` | any other | Drop the body | `SKIP` |
| `CR` | LF | Decode the body (section 4.4) | `TEXT` |
| `CR` | `0x02` | Drop the body | `MARK` |
| `CR` | any other | Drop the body | `SKIP` |
| `SKIP` | LF | | `TEXT` |
| `SKIP` | `0x02` | | `MARK` |
| `SKIP` | any other | Drop it | `SKIP` |

- The receiver's body limit is `MAX_FRAME_BODY` for a host. For a device it is `4 × ceil(max_packet / 3)`, where
  `max_packet` is the value the device reports (section 8.1).
- Bytes dropped in `SKIP`, and bodies that were dropped, are neither text nor frames. They are lost.
- What a receiver does with text is up to the implementation. A host typically shows it as console output.

### 4.4 Decoding a body

A receiver MUST drop a body, without sending anything in reply, if:

- its length is not a multiple of 4, or it is empty;
- `=` appears anywhere but in the last one or two positions;
- its padding bits are not zero (the encoding is not canonical); or
- the decoded packet fails any check in section 5.3.

## 5. Packet layer

### 5.1 Packet format

| Offset | Size | Field | Meaning |
| :--- | :--- | :--- | :--- |
| 0 | `u8` | `type` | `0x01` request, `0x02` response. Other values are reserved |
| 1 | `u8` | `command` | Command code (section 8) |
| 2 | `u16` | `seq` | Sequence number (section 6.2) |
| 4 | `u8` | `status` | In a response, the status code (section 7). In a request, senders MUST send `0x00` and devices MUST ignore it |
| 5 | `u8` | `flags` | Reserved. Senders MUST send `0x00`; receivers MUST ignore it |
| 6 | `u16` | `length` | Payload length in bytes |
| 8 | `length` | `payload` | Defined by the command and status |
| 8 + `length` | `u32` | `crc` | CRC of bytes 0 to `7 + length` |

The packet is `HEADER_SIZE + length + CRC_SIZE` bytes long, at least `MIN_PACKET` and at most `MAX_PACKET`.

### 5.2 CRC

`crc` is CRC-32/ISO-HDLC, the CRC of zlib, Ethernet and PNG:

| Parameter | Value |
| :--- | :--- |
| Width | 32 |
| Polynomial | `0x04C11DB7` (`0xEDB88320` reflected) |
| Initial value | `0xFFFFFFFF` |
| Input and output reflected | yes |
| Final XOR | `0xFFFFFFFF` |
| Check value (CRC of ASCII `123456789`) | `0xCBF43926` |

It is stored little-endian. The CRC detects corruption on the link. It is not a security measure (section 10).

### 5.3 Checking a packet

A receiver MUST check a decoded packet of `n` bytes in this order and drop it, without sending anything in reply, at
the first check that fails:

1. `n` is at least `MIN_PACKET` and at most the receiver's limit: `MAX_PACKET` for a host, `max_packet` for a device.
2. `n` equals `HEADER_SIZE + length + CRC_SIZE`, with `length` read from the header.
3. The CRC of bytes 0 to `n − 5` equals the `u32` at offset `n − 4`.
4. `type` is `0x01` if the receiver is a device, or `0x02` if it is a host.

A receiver MUST NOT read the payload or act on any field before checks 1 and 2 pass. Only after all four pass is the
packet accepted.

## 6. Exchanges

### 6.1 Requests and responses

- Only the host sends requests, and only the device sends responses. There are no unsolicited packets.
- The host MUST NOT send a request while an earlier one is outstanding. A request is outstanding until its final
  response arrives or the host gives up on it (section 6.3).
- The device MUST handle requests one at a time, in the order received. For each accepted request it sends zero or
  more responses with status `PENDING`, then exactly one final response with any other status.
- The device MUST NOT send a request's final response, or any `PENDING` response for it, more than once, except when
  the host repeats the request (section 6.3).
- A response packet MAY be longer than the device's `max_packet`, which limits only what the device accepts, but not
  longer than `MAX_PACKET`.

### 6.2 Sequence numbers

- The host gives each new request a `seq` one higher than the previous new request's, modulo 65536. The first `seq`
  after opening the link SHOULD be chosen at random, so that a response left on the link by an earlier host (or by
  the same host before it reopened the link) is unlikely to match.
- After opening the link, a host MUST send `IDENTIFY` as its first request. This makes the device forget the last
  request of any earlier host (section 6.3), so that no request of the new host is taken for a repeat of one of
  them.
- The device copies the request's `seq` into each response to it.
- The host MUST ignore a response whose `seq` or `command` does not match the outstanding request. Such responses
  include stale ones that were buffered on the link before the host opened it.

### 6.3 Timeouts and repeats

- A device MUST send the final response to `IDENTIFY` within `IDENTIFY_TIMEOUT_MS` of receiving it, when no other
  request is being handled.
- For every other command, a device MUST send a response (`PENDING` or final) within `timeout_ms` (section 8.1) of
  receiving the request, and after each `PENDING`, the next response within `timeout_ms` of that `PENDING`.
- A host that has not received a response within the time above, measured from sending the request or from the last
  `PENDING`, MAY repeat the request with the same `seq` and payload, or give up. Hosts SHOULD allow for the link's
  latency and SHOULD repeat at most 3 times.
- A repeat can reach the device after it has finished the first attempt, and even after the host has received that
  attempt's final response and sent its next request. So the device remembers the last request it handled, other
  than `IDENTIFY`: its `command`, `seq` and `crc`, and the final response it sent to it. A request with the same
  `command`, `seq` and `crc` as that one is a repeat: the device MUST NOT handle it again, and MUST send the
  remembered final response again, unchanged. It sends no `PENDING` response for a repeat.
- The device handles every other request as a new one. It MUST handle `IDENTIFY` as a new request every time, and
  forget the last request when it does, so that a host that has just opened the link, which sends `IDENTIFY` first,
  is never answered from memory. The device forgets the last request when it resets.
- A device's memory of the last request is not reliable (it may have reset in between), so every command in this
  version is also defined so that handling a repeat as a new request never changes the device's state in a way the
  first request did not already. The response can then differ from the first response when the first one failed and
  changed the state: for example a repeated `UPDATE_WRITE` is answered `BAD_STATE` when the first was answered
  `STORAGE_ERROR`, which ended the session. A host that receives an error, or no final response, in answer to a
  repeated update command SHOULD send `UPDATE_STATUS` to learn the state, and MUST NOT assume the first attempt
  succeeded or failed.

### 6.4 Checking a request

A device MUST check an accepted request in this order, and answer the first failure:

1. A `command` it does not support: `UNSUPPORTED`. That includes reserved codes, codes defined by a later version,
   and commands the device implements but has turned off.
2. A payload that does not have the form section 8 or 9 gives for the command: `BAD_REQUEST`. A command whose request
   payload is "empty" is answered `BAD_REQUEST` when the payload is not empty, except `IDENTIFY`, whose payload the
   device ignores (section 2.3).
3. The command's own checks, in the order its section gives.

## 7. Status codes

| Code | Name | Meaning |
| :--- | :--- | :--- |
| `0x00` | `OK` | Done |
| `0x01` | `PENDING` | Still working: the final response follows (section 6.3). Not final |
| `0x10` | `UNSUPPORTED` | The device does not support this command, or has turned it off |
| `0x11` | `BAD_REQUEST` | The payload does not follow the command's definition |
| `0x12` | `BAD_STATE` | The command is not valid in the update session's current state |
| `0x13` | `BUSY` | The device is busy with other work. The host MAY try again later |
| `0x20` | `BAD_OFFSET` | An `UPDATE_WRITE` at an offset other than the one expected (section 9.3) |
| `0x21` | `TOO_LARGE` | The image is larger than `update_capacity` |
| `0x22` | `REJECTED` | The device refused the image after checking its first bytes |
| `0x23` | `NOT_NEWER` | The device refused the image because it is not newer than the running firmware |
| `0x24` | `STORAGE_ERROR` | Erasing, writing or reading the image's storage failed |
| `0x25` | `VERIFY_FAILED` | The stored image's SHA-256 does not match the one the host gave |
| `0x7F` | `INTERNAL_ERROR` | Any other failure |

- Codes not listed are reserved.
- A response with a status other than `OK` and `PENDING` is an error response. Its payload is empty or a message for
  people: valid UTF-8 ([RFC 3629](https://www.rfc-editor.org/rfc/rfc3629)) with no C0 control characters and no DEL,
  at most 128 bytes. Hosts MAY show it, as text (section 10), and MUST NOT parse it.
- A `PENDING` response has an empty payload.
- A host MUST treat a final status it does not know as a failure of the request.

## 8. Commands

| Code | Name | Section |
| :--- | :--- | :--- |
| `0x00` | Reserved | |
| `0x01` | `IDENTIFY` | 8.1 |
| `0x02` | `RESET` | 8.2 |
| `0x03` | `ENTER_BOOTLOADER` | 8.3 |
| `0x10` | `UPDATE_BEGIN` | 9.4 |
| `0x11` | `UPDATE_WRITE` | 9.5 |
| `0x12` | `UPDATE_FINISH` | 9.6 |
| `0x13` | `UPDATE_ABORT` | 9.7 |
| `0x14` | `UPDATE_STATUS` | 9.8 |
| `0x80`–`0xFF` | Project-defined | 8.4 |

All other codes are reserved for later versions of this protocol. A device MUST support `IDENTIFY`. All other commands
are OPTIONAL, but a device that supports any update command MUST support all five.

### 8.1 IDENTIFY (`0x01`)

Request payload: empty, and ignored by the device (section 6.4). The device answers `IDENTIFY` in every state,
including during an update session.

Response (`OK`) payload: a list of entries, each:

| Size | Field |
| :--- | :--- |
| `u8` | `key_length`, 1 to 32 |
| `key_length` | `key` |
| `u8` | `value_length`, 0 to 255 |
| `value_length` | `value` |

Entries follow each other until the end of the payload, with nothing between or after them. Rules:

- A key matches `^[a-z][a-z0-9_]{0,31}$`.
- A value is valid UTF-8 (RFC 3629) with no C0 control characters and no DEL.
- A key appears at most once. Entries may be in any order.
- A host MUST ignore keys it does not know.
- A host MUST treat a response that breaks any rule in this section as coming from an incompatible device.

Standard keys. "Decimal" means a value matching `^(0|[1-9][0-9]{0,9})$` that is at most 4294967295.

| Key | Presence | Value |
| :--- | :--- | :--- |
| `protocol` | REQUIRED | The protocol version the device implements: `MAJOR.MINOR.PATCH`, three decimals with no leading zeros, nothing else |
| `project` | REQUIRED | The firmware project's id, matching `^[a-z0-9][a-z0-9-]{0,31}$` |
| `variant` | OPTIONAL | The build variant's id, same pattern as `project` |
| `version` | REQUIRED | The firmware's version, a Semantic Versioning 2.0.0 version string |
| `serial` | OPTIONAL | A string that tells this device apart from others of the same project: 1 to 64 printable ASCII characters (`0x21`–`0x7E`). It SHOULD be present unless the firmware's maker chose to leave it out |
| `max_packet` | REQUIRED | Decimal from `MIN_DEVICE_PACKET` to `MAX_PACKET`: the largest packet the device accepts. It does not limit the device's responses (section 6.1) |
| `timeout_ms` | REQUIRED | Decimal from 100 to 60000: the response time of section 6.3 |
| `commands` | REQUIRED | The command codes the device supports, as two lowercase hex digits each, in ascending order, separated by `,` with no spaces. Always includes `01`. Example: `01,02,10,11,12,13,14` |
| `update_capacity` | With update | Decimal, at least 1: the largest image the device accepts, in bytes |
| `update_header` | With update | Decimal from 0 to `max_packet − 48`: how many bytes of the image `UPDATE_BEGIN` carries (section 9.4) |
| `x_…` | OPTIONAL | Project-defined keys start with `x_`. This protocol never defines a key that starts with `x_` |

"With update" keys are REQUIRED when `commands` lists the update commands, and MUST NOT be present otherwise.

Before it has received an `IDENTIFY` response, a host MUST NOT send a packet longer than `MIN_DEVICE_PACKET`. After,
it MUST NOT send a packet longer than the device's `max_packet`.

### 8.2 RESET (`0x02`)

Request payload: empty. Response (`OK`) payload: empty.

After sending the `OK` response, the device SHOULD wait until the response has left the device (for USB, until
the transfer that carries it has completed), and MUST reset within `ACTION_DELAY_MS` of sending it, whether or not it
has left (a host that stopped reading must not keep the device from acting). The link then drops. Whatever the device starts
next decides what happens to an installed image (section 9.6).

The device MAY answer `BUSY` instead, for example while it writes to storage.

### 8.3 ENTER_BOOTLOADER (`0x03`)

Request payload: empty. Response (`OK`) payload: empty.

After sending the `OK` response, the device MUST start its microcontroller's built-in (ROM) bootloader, with the
same timing as `RESET` (section 8.2). The link then drops, and the bootloader appears in its own
way (for example as a USB DFU device).

A device whose firmware is started by its own bootloader, one that must not be bypassed, MUST NOT list this command
in `commands` and MUST answer it `UNSUPPORTED`. The device MAY answer `BUSY`.

### 8.4 Project-defined commands (`0x80`–`0xFF`)

A firmware project MAY define commands in this range. Their payloads and meaning are outside this specification, but
they MUST follow sections 4 to 7. A project-defined command that a device supports MUST be listed in `commands`.
Hosts MUST NOT send them to a device whose `project` they do not know.

## 9. Update session

An update session transfers an image to the device's storage for it, then marks it to be installed. What "storage"
and "install" mean is up to the firmware. For example, the image may go to a download slot that a bootloader checks
and installs at the next reset.

### 9.1 States

| State | Meaning |
| :--- | :--- |
| `IDLE` (`0x00`) | No session |
| `RECEIVING` (`0x01`) | A session has begun and takes `UPDATE_WRITE` and `UPDATE_FINISH` |
| `INSTALLED` (`0x02`) | The image is stored, verified and marked to be installed. The device installs it when it next resets, by `RESET` or otherwise |

The device starts in `IDLE` at every reset. The session state survives the host closing and reopening the link, but
not a reset of the device.

### 9.2 Transitions

| From | Event | To |
| :--- | :--- | :--- |
| any | `UPDATE_BEGIN` answered `OK` | `RECEIVING` |
| any | `UPDATE_BEGIN` answered `NOT_NEWER`, `REJECTED`, `STORAGE_ERROR` or `INTERNAL_ERROR` | `IDLE` |
| `RECEIVING` | `UPDATE_WRITE` answered `STORAGE_ERROR` | `IDLE` |
| `RECEIVING` | `UPDATE_FINISH` answered `OK` | `INSTALLED` |
| `RECEIVING` | `UPDATE_FINISH` answered `VERIFY_FAILED` or `STORAGE_ERROR` | `IDLE` |
| any | `UPDATE_ABORT` | `IDLE` |
| `RECEIVING` | `SESSION_IDLE_MS` or longer since the final response to the last update request | `IDLE` (the device MAY do this) |

No other request changes the state. In particular, error responses not listed here leave the state as it was.

When a session leaves `RECEIVING` or `INSTALLED` for `IDLE`, the device MUST make sure the image it was receiving is
not installed. It MAY leave the image's bytes in storage. A device MUST NOT leave `RECEIVING` for `IDLE` on its own
sooner than `SESSION_IDLE_MS` after it sent the final response to the last update request (or sent that response
again for a repeat, section 6.3). Time spent handling a request, for example erasing storage, does not count.

### 9.3 Expected offset

In `RECEIVING`, the device keeps `image_size`, from `UPDATE_BEGIN`, and `next_offset`, the number of image bytes it
has accepted. `next_offset` starts at 0, never exceeds `image_size`, and only grows.

### 9.4 UPDATE_BEGIN (`0x10`)

Request payload:

| Offset | Size | Field |
| :--- | :--- | :--- |
| 0 | `u32` | `image_size`: the image's length in bytes, at least 1 |
| 4 | 32 bytes | `sha256`: the image's SHA-256 ([FIPS 180-4](https://csrc.nist.gov/pubs/fips/180-4/upd1/final)) |
| 36 | `prefix_length` | `prefix`: the image's first `prefix_length` bytes |

where `prefix_length` is the smaller of `image_size` and the device's `update_header`.

The device MUST check, in this order, and answer the first failure:

1. The payload is exactly `36 + prefix_length` bytes and `image_size` is at least 1: else `BAD_REQUEST`.
2. `image_size` is at most `update_capacity`: else `TOO_LARGE`.
3. It can start a session now: else `BUSY`.

These three leave the state as it was. Past them, the device ends any session in progress (section 9.2: the earlier
image is not installed), and MAY check `prefix` and
`image_size` against what it accepts, answering `NOT_NEWER` or `REJECTED`. It then prepares its storage, for example
by erasing it, sending `PENDING` responses as section 6.3 requires, and answers `OK` (state `RECEIVING`,
`next_offset` 0) or `STORAGE_ERROR`.

Response (`OK`) payload: empty.

### 9.5 UPDATE_WRITE (`0x11`)

Request payload:

| Offset | Size | Field |
| :--- | :--- | :--- |
| 0 | `u32` | `offset`: the position of `data` in the image |
| 4 | at least 1 byte | `data` |

The device MUST answer the first of these that applies. Sums are computed without overflow, as if the integers had no
size limit.

1. The payload is shorter than 5 bytes: `BAD_REQUEST`.
2. The state is not `RECEIVING`: `BAD_STATE`.
3. `offset + data length` exceeds `image_size`: `BAD_REQUEST`.
4. `offset + data length` is at most `next_offset` (a repeat of data already accepted): `OK`, without storing
   anything.
5. `offset` is not equal to `next_offset`: `BAD_OFFSET`.
6. A byte of `data` at an image offset below `prefix_length` differs from the byte of `prefix` at that offset:
   `REJECTED`. The image the device stores is then always the one whose start it checked in `UPDATE_BEGIN`.
7. Otherwise, the device stores `data` at `offset`, adds its length to `next_offset` and answers `OK`, or answers
   `STORAGE_ERROR`.

Response (`OK`) payload:

| Offset | Size | Field |
| :--- | :--- | :--- |
| 0 | `u32` | `next_offset` after this request |

A device MAY hold accepted bytes in memory before storing them (for example to write whole flash words), as long as
`UPDATE_FINISH` stores them before it verifies the image.

After `BAD_OFFSET`, the host SHOULD send `UPDATE_STATUS` and continue from the `next_offset` it reports.

### 9.6 UPDATE_FINISH (`0x12`)

Request payload: empty.

- In `INSTALLED`: the device answers `OK` (a repeat).
- In `IDLE`, or in `RECEIVING` with `next_offset` less than `image_size`: `BAD_STATE`.
- In `RECEIVING` with `next_offset` equal to `image_size`, the device MUST:
  1. store any bytes it still holds in memory;
  2. compute the SHA-256 of the image as read back from its storage, not as received, and compare it to `sha256` from
     `UPDATE_BEGIN`: if they differ, answer `VERIFY_FAILED`;
  3. mark the image to be installed at the next reset, and answer `OK`.

  Any storage failure in these steps is answered `STORAGE_ERROR`. The device sends `PENDING` responses as section 6.3
  requires.

Response (`OK`) payload: empty.

`UPDATE_FINISH` does not reset the device. The host sends `RESET` to install the image now.

### 9.7 UPDATE_ABORT (`0x13`)

Request payload: empty. Response (`OK`) payload: empty.

The device ends any session, in any state, so that its image is not installed (section 9.2), and answers `OK`. In
`IDLE` it answers `OK` and does nothing.

### 9.8 UPDATE_STATUS (`0x14`)

Request payload: empty.

Response (`OK`) payload:

| Offset | Size | Field |
| :--- | :--- | :--- |
| 0 | `u8` | `state` (section 9.1) |
| 1 | 3 bytes | Reserved: `0x00`. Hosts MUST ignore them |
| 4 | `u32` | `image_size`, or 0 in `IDLE` |
| 8 | `u32` | `next_offset`, or 0 in `IDLE` |

A host MUST treat a `state` it does not know as `IDLE`.

## 10. Security

- **The CRC detects accidental corruption on the link.** Anyone who can write to the link can compute a valid CRC.
- **The image's SHA-256 checks that the stored image is the one the host meant to send**, end to end: it catches
  mistakes in the host, the link and the device's storage path, which a per-frame CRC cannot. Anyone who can write to
  the link can also send a matching SHA-256, so it does not prove where the image came from either.
- **This protocol gives no authenticity and no confidentiality.** Whoever can write to the link (for example anyone
  who can plug a cable into the device, or a compromised host page) can send any image. Firmware that must only run
  images from its maker MUST check that itself, for example with a bootloader that verifies a signature before it
  installs or starts an image. The checks of `UPDATE_BEGIN` (`REJECTED`, `NOT_NEWER`) are for usability, not
  security.
- **`ENTER_BOOTLOADER` gives whoever can write to the link the ROM bootloader's powers**, which usually include
  reading and writing all of the flash. A device whose firmware must not be replaced or read that way MUST NOT
  support it (section 8.3).
- **The device parses bytes from an untrusted source.** A device implementation MUST bound every buffer, MUST check
  every length before using it (section 5.3), and SHOULD NOT allocate memory dynamically while parsing.
- **Identify values are visible to whoever can read the link.** A device MUST NOT put secrets in them. `serial` is
  a stable identifier: any host the user gives access to the port can read it, so it can tell the same device apart
  across sessions. A device's maker should leave it out where that matters (section 8.1).
- **A host cannot trust what a device says.** A device, or something pretending to be one, can claim any `project`,
  `version` or capability. A host MUST NOT base a security decision on them, and MUST treat every string from the
  device (identify values, error messages, text) as untrusted data: shown as text, never interpreted as markup or
  code. A host's parser has the same duties as a device's: bounded buffers and lengths checked before use.
- **Text sent to the device is untrusted too.** If a device acts on host text (section 4.3), for example a command
  shell, that is outside this protocol and needs its own protections.
- **Rollback is the bootloader's job.** `NOT_NEWER` keeps people from installing an older image by mistake. Only the
  bootloader can stop someone with access to the link installing an older, validly signed image that has a known
  flaw, for example with a version counter it keeps itself.
- **Anyone with access to the link can make the device work.** Each `UPDATE_BEGIN` may erase storage, and flash
  wears out after a limited number of erase cycles. Holding a session open, or cancelling an installed image with
  `UPDATE_BEGIN` or `UPDATE_ABORT`, keeps an update from happening. These need the same access as unplugging the
  device, but a device MAY refuse `UPDATE_BEGIN` with `BUSY` when it is sent too often.

## 11. Implementation notes (informative)

- **Sharing the console.** On a device, frames are best sent through the same transmit path as text, holding the
  lock that keeps text lines whole, so a frame never lands in the middle of a line (section 4.2). If the text path
  drops data when its buffer is full, or can be turned off, frames need a path that does neither.
- **Flow control.** A USB CDC device can stop accepting OUT packets until it has room for them. The host's writes then
  wait instead of losing data. Sending one request at a time (section 6.1) keeps the amount in flight small.
- **Long operations.** Erasing flash can take seconds per sector. A device can erase one sector at a time and send a
  `PENDING` response between sectors.
- **Entering the ROM bootloader.** Jumping to the ROM bootloader straight from the running firmware is fragile,
  because peripherals, clocks, caches and interrupts are still set up. A more reliable pattern is to store a flag in
  RAM that survives a reset, reset, and jump to the bootloader early in start-up, before anything is set up. A
  watchdog that cannot be stopped once started will also reset the ROM bootloader, so a device that runs one cannot
  usefully support `ENTER_BOOTLOADER`.
- **Lost frames.** A frame that is cut or corrupted on the way fails its checks and is dropped (sections 4.4, 5.3).
  The host then times out and repeats the request, and the device answers the repeat with the response it already
  sent, or, if it has forgotten the request, every command gives the same result when handled again (section 6.3). So
  lost frames slow an exchange down but never change its result.
- **USB IDs.** Devices that use their chip maker's default USB vendor and product IDs cannot be told apart by those
  IDs, so a host's port filters can match unrelated devices. `IDENTIFY` tells them apart: a host can send it to each
  port that matches and keep the ones that answer with the project it expects. Such devices should also have a USB
  product string that names the product, which browsers show in their port pickers.
- **Opening the link.** Some USB CDC devices send nothing until the host sets DTR. A host should set DTR when it opens
  the link.
- **Resynchronising.** The marker always starts a new frame, whatever state the receiver is in (section 4.3). So
  a host that opens the link while the device holds part of an earlier host's frame needs nothing special: its first
  frame is received whole.
- **Old firmware.** A device whose firmware does not implement this protocol ignores the frames, or shows them as
  text. A host learns this when `IDENTIFY` times out.
- **Throughput.** With one request outstanding at a time, throughput depends on round-trip time and `max_packet`.
  Over USB full speed, a round trip takes at least two 1 ms frames. A device that supports the update commands
  should report a `max_packet` of 512 or more: at 64, an image of 640 KB takes about half a minute.

## 12. Examples (informative)

An `IDENTIFY` request with `seq` 1:

```
packet: 01 01 01 00 00 00 00 00  e6 07 a3 c4
        type=01 command=01 seq=0001 status=00 flags=00 length=0000  crc=c4a307e6
line:   02 7E "AQEBAAAAAADmB6PE" 0A
```

Its response, from a device that reports `protocol=0.1.0`, `project=example`, `version=1.2.0`, `max_packet=256`,
`timeout_ms=1000` and `commands=01,02`:

```
line:   02 7E "AgEBAAAAWwAIcHJvdG9jb2wFMC4xLjAHcHJvamVjdAdleGFtcGxlB3ZlcnNpb24FMS4yLjAKbWF4X3BhY2tldAMyNTYKdGltZW91dF9tcwQxMDAwCGNvbW1hbmRzBTAxLDAyfpa+uw==" 0A
```

Test vectors covering every rule of sections 4 to 9 will be added in `vectors/`, alongside the implementations.
