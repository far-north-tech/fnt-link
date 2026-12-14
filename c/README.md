# fnt-link device library (C)

The device side of the [fnt-link protocol](../spec/protocol.md), in portable C11: no OS, HAL or dynamic memory. A
firmware gives it the bytes it receives and a few callbacks; the library answers requests and runs the update session.

## Adding it to a firmware

```cmake
add_subdirectory(path/to/fnt-link/c fnt_link)
set(FNT_LINK_MAX_PACKET 512 CACHE STRING "" FORCE)   # optional, before add_subdirectory
target_link_libraries(firmware PRIVATE fnt_link)
```

| CMake variable | Default | Meaning |
| :--- | :--- | :--- |
| `FNT_LINK_MAX_PACKET` | 512 | Largest packet received, 64 to 1024. Sets most of the RAM used |
| `FNT_LINK_MAX_RESPONSE` | `FNT_LINK_MAX_PACKET`, at least 256 | Largest response sent, 140 to 1024. Responses are not limited by `max_packet`, and the standard identify keys and error messages need more than 64 bytes. `fnt_link_init` fails if the standard identify keys don't fit |
| `FNT_LINK_MAX_WRITE_SIZE` | 256 | Largest storage write block |
| `FNT_LINK_MAX_UPDATE_HEADER` | 64 | Largest `update_header` |
| `FNT_LINK_SHA256_EXTERNAL` | `OFF` | Supply `fnt_link_sha256_*` yourself, for example with a hardware accelerator |

Size with the defaults, `arm-none-eabi-gcc -Os`: about 6.1 KB of code on Cortex-M7 and 6.6 KB on Cortex-M0+, the
transmit mixer included (about 0.7 KB of that); 2.3 KB of RAM in `fnt_link_device_t`, plus the mixer's buffers if used.

## Using it

```c
static fnt_link_device_t link;

static const fnt_link_config_t config = {
    .project = "my-board", .version = "1.4.0", .serial = serial_string,
    .max_packet = 512, .timeout_ms = 1000,
    .update_capacity = 512 * 1024, .update_header = 64, .write_size = 32, .erased_value = 0xFF,
};
static const fnt_link_update_ops_t update = {storage_begin, storage_write, storage_read, storage_install,
                                             storage_cancel};
static const fnt_link_callbacks_t callbacks = {
    .transmit = send_frame, .now_ms = milliseconds, .busy = is_busy, .reset = do_reset, .update = &update,
};

fnt_link_init(&link, &config, &callbacks, NULL);
/* In one task: */
fnt_link_receive(&link, bytes, count);   /* bytes from the serial link */
fnt_link_poll(&link);                    /* at least once a second */
```

- Call `fnt_link_receive`, `fnt_link_poll` and `fnt_link_pending` from one task. Bytes that arrive in an interrupt
  (for example a USB CDC OUT callback) go into a queue that the task empties. With USB, stop accepting OUT packets while
  the queue is full rather than dropping bytes: the host then waits.
- Leave a callback `NULL` to leave its command out; `IDENTIFY` then does not list it. Leave out `enter_bootloader` on a
  device whose own bootloader must not be bypassed (spec section 8.3), and `serial` if the device should not be told
  apart from others (spec section 10).
- Long callbacks, such as erasing in `begin`, call `fnt_link_pending` at least every `timeout_ms / 2`, for example
  between sectors.
- `reset` and `enter_bootloader` are called after the `OK` response has been handed to `transmit`. Wait until it has
  been sent, for at most `FNT_LINK_ACTION_DELAY_MS`, then act. Entering a ROM bootloader is most reliable by setting a
  flag in RAM that survives a reset, resetting, and jumping early in start-up (spec section 11).

### Sharing the console: the transmit mixer

When the link is also the firmware's log console, send both through `fnt_link_mux_t` (`fnt_link/mux.h`): log lines
then never split a frame, a frame waits for the end of a log line that has started (but not for text that keeps
coming without a line feed), frames are never dropped, and turning logging off does not turn frames off.

```c
static uint8_t log_buffer[4096], frame_buffer[2 * FNT_LINK_FRAME_SIZE(FNT_LINK_MAX_RESPONSE)];
static fnt_link_mux_t mux;

static void send_frame(void *ctx, const uint8_t *frame, size_t length) { fnt_link_mux_frame(&mux, frame, length); }

fnt_link_mux_init(&mux, log_buffer, sizeof log_buffer, frame_buffer, sizeof frame_buffer, &output);
/* The log's write function calls fnt_link_mux_log; the driver's transmit-complete calls fnt_link_mux_sent */
```

`output.send` starts a transfer of up to the given bytes (copying them) and returns how many it took, or 0 while busy.
Give `output.lock` and `output.unlock` (for example, interrupts off and on) when the mixer is used from interrupts.

## Development

```sh
cmake -S c -B c/build -G Ninja && cmake --build c/build && ctest --test-dir c/build --output-on-failure
```

Host builds use AddressSanitizer and UndefinedBehaviorSanitizer and treat warnings as errors (options
`FNT_LINK_SANITIZE`, `FNT_LINK_WERROR`; `FNT_LINK_COVERAGE` adds coverage). Tests run the shared
[vectors](../vectors) against the library and a reference device, `tests/reference.c`.

**Simulator.** `fnt_link_sim` is a device on stdin and stdout, with log output and optional faults (`--help` in the
source's header comment): `fnt_link_sim --log-ms 100 --erase-ms 1500`.

**Fuzzing** (Clang):

```sh
cmake -S c -B c/build-fuzz -G Ninja -DCMAKE_C_COMPILER=clang -DFNT_LINK_FUZZ=ON -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build c/build-fuzz
python3 c/fuzz/seeds.py c/build-fuzz/seeds          # starting inputs from the shared vectors
mkdir -p c/build-fuzz/corpus
c/build-fuzz/fuzz/fuzz_device -max_total_time=60 c/build-fuzz/corpus c/build-fuzz/seeds/fuzz_device   # also fuzz_frame
```
