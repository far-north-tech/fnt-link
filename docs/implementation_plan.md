# Implementation plan

Scope: this repository only. It holds the protocol specification ([`spec/protocol.md`](../spec/protocol.md)), a portable C
library for devices, a TypeScript library for hosts, and the test vectors both use. Adopting it in firmware projects
and in a host application is separate work, done in those repositories once a release exists here.

## 1. Deliverables

| Path | What | Versioned as |
| :--- | :--- | :--- |
| `spec/` | `protocol.md`, `VERSION`, `CHANGELOG.md` | Protocol version, tag `protocol-v<x.y.z>` |
| `vectors/` | Byte-level test vectors (JSON) generated from a reference script and checked in | With the protocol |
| `c/` | Device library, its host tests, fuzz targets, and a device simulator | `c/VERSION`, `c/CHANGELOG.md`, tag `c-v<x.y.z>` |
| `ts/` | Host library, published to npm as `@far-north-tech/fnt-link` | `ts/package.json`, `ts/CHANGELOG.md`, tag `ts-v<x.y.z>` |
| `.github/workflows/` | CI for all of the above | |

Three version numbers, each following Semantic Versioning 2.0.0:

- **Protocol:** behaviour on the link, as section 2 of the specification defines.
- **C library and TS package:** their programming interfaces. Each states which protocol version it implements
  (`FNT_LINK_PROTOCOL_VERSION` in C, `PROTOCOL_VERSION` in TS). A new protocol MINOR version needs at least a library
  MINOR version, and a new protocol MAJOR version needs a library MAJOR version.

The protocol stays at 0.x until it has been used end to end by at least one firmware project and one host
application. 1.0.0 is then released without changes on the link, unless that use found problems.

## 2. How the review's gaps are covered

| Gap | Where it is solved |
| :--- | :--- |
| CRC32 or CRC-16 | Spec §5.2: CRC-32/ISO-HDLC per packet |
| No check of the whole image | Spec §9.4, §9.6: SHA-256 in `UPDATE_BEGIN`, checked against the image read back from storage at `UPDATE_FINISH` |
| Long operations (erase) | Spec §6.3: `PENDING` responses and a `timeout_ms` the device declares; C: `fnt_link_pending()` |
| Reply before reset | Spec §8.2, §8.3: respond, then act within `ACTION_DELAY_MS`; `UPDATE_FINISH` does not reset |
| Matching responses to requests | Spec §6.2: `seq` and `command` echoed; stale responses ignored |
| Lost acks and repeats | Spec §6.3, §9.5: all commands safe to repeat; writes are sequential, repeated data is acknowledged |
| Frame sizes vs flash write sizes | C: the library buffers to the project's write size and pads the last block (§4.2 below) |
| Frames inside log lines | Spec §4.2, §4.3: senders keep frames whole and start them on a line; receivers find the marker anywhere |
| Log buffer drops or log turned off | Spec §4.2: frames are sent even with text output off. C: a transmit mixer (§4.2 below) gives frames their own queue, which never drops data and goes ahead of log output at line boundaries. Each firmware routes its log output and frames through it. Lost frames still only cost a repeat (spec §11) |
| One owner of the port on the host | TS: the client is fed bytes and given a write function; it never opens the port itself (§5.2 below) |
| Entering the ROM bootloader | Spec §8.3, §10, §11: refused by firmware that has its own bootloader; reset-then-jump pattern recommended |
| Capabilities | Spec §8.1: `commands` key; hosts decide from it, not from the version |
| Shared USB IDs | Assumed for now. Spec §11: `IDENTIFY` tells devices apart, and a distinctive USB product string shows in the port picker. TS: `findDevices()` (§5.2 below). A product ID per project is looked into in [#2](https://github.com/far-north-tech/fnt-link/issues/2) |
| Parser on untrusted bytes | Spec §5.3, §10; C: fixed buffers, no allocation, sanitizers and fuzzing (§4.5 below) |
| Serial number | Spec §8.1: optional `serial` key; C: shared unless the project turns it off (§4.3 below) |

## 3. Reference vectors (`vectors/`)

A small Python script, `vectors/generate.py` (standard library only), is the reference encoder. It writes JSON files
that are checked in. CI regenerates them and fails if they differ.

| File | Contents |
| :--- | :--- |
| `crc32.json` | Inputs and CRCs, including the check value |
| `base64.json` | Valid and non-canonical bodies (§4.4) |
| `frames.json` | Byte streams with the frames and text a receiver must produce: frames among text, CR LF, a marker in mid-line, `0x02` in text, a truncated frame followed by a new one, oversize bodies, invalid characters |
| `packets.json` | Packets with the result of each check in §5.3: too short, length mismatch, bad CRC, wrong type, maximum size |
| `identify.json` | Identify payloads, valid and invalid (key pattern, duplicates, truncated entries, version strings, `commands` format) |
| `sessions.json` | Request and response sequences for a reference device (fixed capacity, header size, write size, storage in RAM): a full update, a repeated write, a wrong offset, a prefix mismatch, an SHA-256 mismatch, abort, finish repeated, begin over a running session, idle timeout |

Each case has an id and the section of the specification it tests. Both libraries' test suites run every case.

## 4. C library (`c/`)

### 4.1 Constraints

- C11, compiles cleanly with `-Wall -Wextra -Werror -pedantic` on GCC and Clang, and with `arm-none-eabi-gcc` for
  Cortex-M0+ and Cortex-M7.
- No OS, HAL, `malloc` or standard I/O. Only `<stdint.h>`, `<stddef.h>`, `<stdbool.h>`, `<string.h>`.
- All state lives in one struct the project allocates. Buffer sizes are compile-time options.
- Not reentrant: the project calls it from one task. Bytes received in an interrupt are queued by the project.
- Target size: under 6 KB of code (SHA-256 included). Measured at 0.1.0 with `-Os`: 6.1 KB on Cortex-M7 and 6.6 KB
  on Cortex-M0+, the optional transmit mixer's 0.7 KB included, and 2.3 KB of RAM at `FNT_LINK_MAX_PACKET` 512.
  CI reports both on every build.

### 4.2 Modules

| File | Contents |
| :--- | :--- |
| `crc32.c` | CRC-32/ISO-HDLC with a 16-entry table (64 bytes), fast enough for packets of at most 1 KB |
| `base64.c` | Strict encoder and decoder (§4.4), one pass, no padding tricks |
| `sha256.c` | FIPS 180-4 SHA-256, incremental. A project MAY replace it with a hardware accelerator through `FNT_LINK_SHA256_EXTERNAL` |
| `frame.c` | The receive state machine of §4.3, byte by byte, and the frame encoder |
| `packet.c` | Packet checks of §5.3, header encode and decode |
| `identify.c` | Builds the identify payload: standard keys from the configuration, project keys through a writer that checks the key pattern, value rules and remaining space |
| `mux.c` | Transmit mixer: a frame queue that never drops data and a log queue that drops its oldest bytes when full and can be turned off. Frames go first, but only when the log queue is empty or has just sent a line feed, so they never split a log line. The project gives it one `send(bytes)` hook for its driver and calls `fnt_link_mux_sent()` when a transfer completes; safe to call from an interrupt with the project's lock |
| `device.c` | Dispatch, the `PENDING` mechanism, `RESET` and `ENTER_BOOTLOADER` after the response, the update session state machine of §9, the write-size buffer, the idle timeout |

### 4.3 Interface (sketch)

```c
#define FNT_LINK_PROTOCOL_VERSION "0.1.0"

typedef struct {
    /* Required */
    void (*transmit)(void *ctx, const uint8_t *frame, size_t length);   /* one whole frame, sent contiguously */
    uint32_t (*now_ms)(void *ctx);
    /* Optional: NULL turns the feature off and removes the command from `commands` */
    void (*text)(void *ctx, const uint8_t *text, size_t length);       /* host text that is not a frame */
    int (*identify)(void *ctx, fnt_link_identify_writer_t *writer);     /* adds project keys (x_...) */
    fnt_link_status_t (*busy)(void *ctx, uint8_t command);               /* BUSY or OK */
    void (*reset)(void *ctx);              /* called once the response has been handed to transmit */
    void (*enter_bootloader)(void *ctx);   /* same */
    const fnt_link_update_ops_t *update;   /* begin, write, read, install, cancel */
} fnt_link_callbacks_t;

typedef struct {
    const char *project, *variant, *version, *serial;   /* serial: NULL leaves it out */
    uint32_t timeout_ms;
    uint32_t update_capacity, update_header, write_size;
    uint8_t erased_value;                                /* padding of the last block, 0xFF on most flash */
} fnt_link_config_t;

void fnt_link_init(fnt_link_device_t *device, const fnt_link_config_t *config,
                   const fnt_link_callbacks_t *callbacks, void *ctx);
void fnt_link_receive(fnt_link_device_t *device, const uint8_t *data, size_t length);
void fnt_link_poll(fnt_link_device_t *device);      /* idle timeout; call at least once a second */
void fnt_link_pending(fnt_link_device_t *device);   /* from inside a long callback: sends PENDING when due */

/* Optional transmit mixer: the device's transmit callback can be fnt_link_mux_frame */
void fnt_link_mux_init(fnt_link_mux_t *mux, uint8_t *log_buffer, size_t log_size,
                       size_t (*send)(void *ctx, const uint8_t *data, size_t length), void *ctx);
void fnt_link_mux_log(fnt_link_mux_t *mux, const uint8_t *text, size_t length);   /* drops oldest when full */
void fnt_link_mux_frame(void *mux, const uint8_t *frame, size_t length);           /* never drops */
void fnt_link_mux_sent(fnt_link_mux_t *mux);       /* the driver finished the last transfer */
void fnt_link_mux_set_log_enabled(fnt_link_mux_t *mux, bool enabled);
```

The update callbacks map onto the session: `begin(size, prefix)` checks the image's start and prepares storage
(returning `OK`, `REJECTED`, `NOT_NEWER` or `STORAGE_ERROR`), `write(offset, block)` always gets whole blocks of
`write_size` at aligned offsets, `read` is used for the SHA-256 at finish, `install` marks the image to be installed,
and `cancel` ensures it is not.

`serial` follows the decision to share it by default: the configuration names it, and a project leaves it out by
passing `NULL`. The C library cannot read the chip's unique ID by itself, so "default" means the integration
template fills it in.

### 4.4 Device simulator (`c/sim/`)

`fnt_link_sim` is a host program built on the library. It speaks the protocol over stdin and stdout and stores
images in memory. Command-line options set the configuration and inject faults: log text between frames, a frame
split by text, flipped bits, dropped responses, slow erases (to exercise `PENDING`), and storage or verify failures.
It is the device for the interoperability tests (§6) and a way to try a host without hardware. Its output goes through the mixer with a constant stream of log lines, so the mixer is exercised end to end.

### 4.5 Tests

- Mixer tests: frames are never dropped or split, log lines are never split by a frame, the log drops its oldest bytes when full, and frames still go out with logging off.
- Unit tests per module and the shared vectors, run with CTest under AddressSanitizer and UndefinedBehaviorSanitizer.
- Branch coverage of `frame.c`, `packet.c` and `device.c` reported in CI, with a target of 100 % of branches in the
  parsing code.
- libFuzzer targets: the frame receiver, and the whole device fed random bytes with a RAM storage backend. They check
  that nothing crashes or reads out of bounds, and that a stored image never differs from what `UPDATE_FINISH`
  verified. A short run (60 s per target) in CI, and a seed corpus from the vectors.

## 5. TypeScript library (`ts/`)

### 5.1 Constraints

- ESM, strict TypeScript, no runtime dependencies. SHA-256 comes from Web Crypto (`crypto.subtle.digest`), which
  browsers offer on HTTPS and `localhost`, and Node from version 20.
- Runs in browsers and in Node (Node for tests and command-line tools).

### 5.2 Interface (sketch)

```ts
export const PROTOCOL_VERSION = "0.1.0";

export interface Transport {
  write(bytes: Uint8Array): Promise<void>;
}

export class LinkClient {
  constructor(transport: Transport, options?: { onText?: (text: Uint8Array) => void });
  receive(bytes: Uint8Array): void;   // the owner of the port feeds every received byte here
  identify(): Promise<DeviceInfo>;    // checks §8.1 and compatibility (§2.4)
  reset(): Promise<void>;
  enterBootloader(): Promise<void>;
  update(image: Uint8Array, options?: { onProgress?: (sent: number, total: number) => void;
                                        signal?: AbortSignal }): Promise<void>;
}

export class WebSerialLink { /* opens a SerialPort, sets DTR, reads into a LinkClient, passes text on */ }
export function waitForPort(filters: SerialPortFilter[], timeoutMs: number): Promise<SerialPort>;
/** Sends IDENTIFY to each permitted port that matches the filters; returns those that answer, with their info. */
export function findDevices(filters: SerialPortFilter[], options?: { project?: string }): Promise<FoundDevice[]>;
```

- `LinkClient` never opens a port. An application that already has a console connection feeds it the received bytes
  and receives the text back through `onText`, so the console and the protocol share one connection.
- `update()` sends `UPDATE_BEGIN`, writes in chunks sized from `max_packet`, follows `next_offset` after
  `BAD_OFFSET`, resumes from `UPDATE_STATUS` after a repeat fails, and ends with `UPDATE_FINISH`. It leaves `RESET`
  to the caller, which decides when to install.
- Errors are a typed `LinkError` with the status code, the device's message and the command.
- `WebSerialLink` and `waitForPort` are separate entry points (`@far-north-tech/fnt-link/web-serial`), so the core
  works without Web Serial types.

### 5.3 Tests

- Vitest: the shared vectors, request timing with fake timers (timeouts, `PENDING`, repeats, stale responses), and
  `update()` against a scripted device.
- Type check and Prettier in CI.

## 6. Interoperability tests

A Vitest suite in `ts/` starts `fnt_link_sim` as a child process and runs the TypeScript client against the C
device over its stdin and stdout, with each kind of fault the simulator can inject. A passing run shows that the two
implementations agree beyond what the vectors cover. CI builds the simulator first.

## 7. Continuous integration

| Job | Steps |
| :--- | :--- |
| `spec` | Markdown link check; `spec/VERSION` matches `protocol.md` and has a `CHANGELOG.md` section |
| `vectors` | Regenerate and compare |
| `c` | GCC and Clang builds with `-Werror`, CTest with sanitizers, coverage report |
| `c-size` | `arm-none-eabi-gcc -Os` for Cortex-M0+ and M7; report code and RAM size |
| `fuzz` | Clang libFuzzer, 60 s per target |
| `ts` | `npm ci`, type check, Prettier, Vitest |
| `interop` | Build `fnt_link_sim`, run the interoperability suite |
| `version` | A pull request that changes `spec/protocol.md`, the C library's interface or sources, or the TS package's sources bumps that part's version and adds its changelog section. A version that has not been released (no tag) may still be amended (`.github/scripts/versions.sh`) |

On merge to `main`, a workflow tags each part whose version changed: `protocol-v…`, `c-v…`, `ts-v…`. Publishing the TS
package to npm waits on [#1](https://github.com/far-north-tech/fnt-link/issues/1) (npm account). Until then
consumers can use the packed tarball attached to the release.

## 8. Order of work

| Step | Work | Days |
| :--- | :--- | :--- |
| 1 | Review the specification 0.1.0 and settle any changes | 0.5 |
| 2 | Repository scaffolding, CI skeleton, version checks | 0.5 |
| 3 | Reference vectors and `generate.py` | 1 |
| 4 | C library and transmit mixer, unit tests, sanitizers | 2.5 |
| 5 | Device simulator and fuzzing | 1 |
| 6 | TypeScript library and tests | 1.5 |
| 7 | Interoperability suite, size report, first tags | 0.5 |
| | **Total** | **7.5** |

The first version was built on one branch, one commit per step. Later changes are one pull request each. The
specification may change while implementations find problems: each change is a new 0.x version with its changelog
section, made in the same pull request as the code that needs it.
