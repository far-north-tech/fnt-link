#ifndef FNT_LINK_H
#define FNT_LINK_H

/* fnt-link device library: the device side of the fnt-link protocol (spec/protocol.md).

   Portable C11 with no OS, HAL or dynamic memory. All state is in one fnt_link_device_t that the project allocates.
   The library is not reentrant: call fnt_link_receive, fnt_link_poll and fnt_link_pending from one task (bytes that
   arrive in an interrupt are queued by the project and handed over from that task). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fnt_link/frame.h"
#include "fnt_link/packet.h"
#include "fnt_link/sha256.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FNT_LINK_PROTOCOL_VERSION "0.1.0"
#define FNT_LINK_LIBRARY_VERSION  "0.1.0"

/* Compile-time sizes. Override with -D (the CMake options of the same names set them). */
#ifndef FNT_LINK_MAX_PACKET
#define FNT_LINK_MAX_PACKET 512u          /* largest packet received, 64 to 1024 */
#endif
#ifndef FNT_LINK_MAX_RESPONSE
/* Largest response packet sent, 140 to 1024. Responses are not limited by max_packet (hosts accept up to 1024 bytes),
   and IDENTIFY's standard keys and an error message with its header need more than the smallest max_packet. */
#if FNT_LINK_MAX_PACKET > 256u
#define FNT_LINK_MAX_RESPONSE FNT_LINK_MAX_PACKET
#else
#define FNT_LINK_MAX_RESPONSE 256u
#endif
#endif
#ifndef FNT_LINK_MAX_WRITE_SIZE
#define FNT_LINK_MAX_WRITE_SIZE 256u      /* largest storage write block (config.write_size) */
#endif
#ifndef FNT_LINK_MAX_UPDATE_HEADER
#define FNT_LINK_MAX_UPDATE_HEADER 64u    /* largest config.update_header */
#endif

#if FNT_LINK_MAX_PACKET < 64u || FNT_LINK_MAX_PACKET > 1024u
#error "FNT_LINK_MAX_PACKET must be 64 to 1024"
#endif
#if FNT_LINK_MAX_RESPONSE < 140u || FNT_LINK_MAX_RESPONSE > 1024u
#error "FNT_LINK_MAX_RESPONSE must be 140 to 1024 (an error message of FNT_LINK_MAX_MESSAGE bytes must fit)"
#endif

/* Constants of the specification (section 3) */
#define FNT_LINK_MIN_DEVICE_PACKET  64u
#define FNT_LINK_IDENTIFY_TIMEOUT_MS 500u
#define FNT_LINK_ACTION_DELAY_MS    1000u
#define FNT_LINK_SESSION_IDLE_MS    30000u
#define FNT_LINK_MAX_MESSAGE        128u

typedef enum {
    FNT_LINK_CMD_IDENTIFY = 0x01,
    FNT_LINK_CMD_RESET = 0x02,
    FNT_LINK_CMD_ENTER_BOOTLOADER = 0x03,
    FNT_LINK_CMD_UPDATE_BEGIN = 0x10,
    FNT_LINK_CMD_UPDATE_WRITE = 0x11,
    FNT_LINK_CMD_UPDATE_FINISH = 0x12,
    FNT_LINK_CMD_UPDATE_ABORT = 0x13,
    FNT_LINK_CMD_UPDATE_STATUS = 0x14,
} fnt_link_command_t;

typedef enum {
    FNT_LINK_OK = 0x00,
    FNT_LINK_PENDING = 0x01,
    FNT_LINK_UNSUPPORTED = 0x10,
    FNT_LINK_BAD_REQUEST = 0x11,
    FNT_LINK_BAD_STATE = 0x12,
    FNT_LINK_BUSY = 0x13,
    FNT_LINK_BAD_OFFSET = 0x20,
    FNT_LINK_TOO_LARGE = 0x21,
    FNT_LINK_REJECTED = 0x22,
    FNT_LINK_NOT_NEWER = 0x23,
    FNT_LINK_STORAGE_ERROR = 0x24,
    FNT_LINK_VERIFY_FAILED = 0x25,
    FNT_LINK_INTERNAL_ERROR = 0x7F,
} fnt_link_status_t;

typedef enum {
    FNT_LINK_IDLE = 0x00,
    FNT_LINK_RECEIVING = 0x01,
    FNT_LINK_INSTALLED = 0x02,
} fnt_link_update_state_t;

/* Adds project keys to the IDENTIFY response */
typedef struct {
    uint8_t *buffer;
    size_t capacity;
    size_t length;
} fnt_link_identify_writer_t;

/* Adds one key. The key must start with "x_" and match the key rules of section 8.1, and the value follow the value
   rules. Returns false, adding nothing, if they don't, the key is already in the response, or the response has no
   room left. */
bool fnt_link_identify_add(fnt_link_identify_writer_t *writer, const char *key, const char *value);

/* Storage for the update session (section 9). All five are required when update is given. */
typedef struct {
    /* Checks the image's size and first bytes, and prepares storage for it (for example erases it). Returns FNT_LINK_OK,
       FNT_LINK_REJECTED, FNT_LINK_NOT_NEWER or FNT_LINK_STORAGE_ERROR (anything else is answered INTERNAL_ERROR). May
       take long: call fnt_link_pending at least every timeout_ms / 2. May set a message with fnt_link_set_message. */
    fnt_link_status_t (*begin)(void *ctx, uint32_t image_size, const uint8_t *prefix, size_t prefix_length);
    /* Stores one block of config.write_size bytes at offset, a multiple of write_size. The last block of an image is
       padded with config.erased_value. Returns FNT_LINK_OK or FNT_LINK_STORAGE_ERROR. */
    fnt_link_status_t (*write)(void *ctx, uint32_t offset, const uint8_t *data, size_t length);
    /* Reads stored image bytes back, for the SHA-256 check. Returns FNT_LINK_OK or FNT_LINK_STORAGE_ERROR. */
    fnt_link_status_t (*read)(void *ctx, uint32_t offset, uint8_t *data, size_t length);
    /* Marks the stored, verified image to be installed at the next reset. Returns FNT_LINK_OK or
       FNT_LINK_STORAGE_ERROR. */
    fnt_link_status_t (*install)(void *ctx);
    /* Ends the session: the image must not be installed (undo install if it was called). May be called when nothing
       needs undoing, and more than once. */
    void (*cancel)(void *ctx);
} fnt_link_update_ops_t;

typedef struct {
    /* Required. Sends one whole frame. It must be sent contiguously (section 4.2); the frame buffer is reused after
       this returns, so copy it if it is sent later (fnt_link_mux_frame does). */
    void (*transmit)(void *ctx, const uint8_t *frame, size_t length);
    /* Required. A millisecond clock; it may wrap. */
    uint32_t (*now_ms)(void *ctx);
    /* Optional. Host text that is not part of a frame (untrusted: see spec section 10). */
    void (*text)(void *ctx, const uint8_t *text, size_t length);
    /* Optional. Adds project keys (x_...) to the IDENTIFY response. */
    void (*identify)(void *ctx, fnt_link_identify_writer_t *writer);
    /* Optional. Returns true while the device can't reset, enter its bootloader or start an update (BUSY). */
    bool (*busy)(void *ctx, uint8_t command);
    /* Optional: NULL leaves the command out. Called after the OK response has been given to transmit. Should wait
       until the response has left the device, but at most ACTION_DELAY_MS, then act (section 8.2). */
    void (*reset)(void *ctx);
    void (*enter_bootloader)(void *ctx);
    /* Optional. Project-defined commands (0x80-0xFF) listed in config.project_commands. Writes up to
       *response_length bytes to response and sets *response_length to the number written. */
    fnt_link_status_t (*command)(void *ctx, uint8_t command, const uint8_t *payload, size_t length, uint8_t *response,
                                 size_t *response_length);
    /* Optional: NULL leaves the update commands out. */
    const fnt_link_update_ops_t *update;
} fnt_link_callbacks_t;

typedef struct {
    const char *project;              /* required, ^[a-z0-9][a-z0-9-]{0,31}$ */
    const char *variant;              /* optional (NULL), same pattern */
    const char *version;              /* required, a Semantic Versioning 2.0.0 version */
    const char *serial;               /* shared by default; NULL leaves it out. 1 to 64 printable ASCII characters */
    uint16_t max_packet;              /* 64 to FNT_LINK_MAX_PACKET */
    uint32_t timeout_ms;              /* 100 to 60000 */
    /* With update */
    uint32_t update_capacity;         /* at least 1, a multiple of write_size */
    uint16_t update_header;           /* 0 to max_packet - 48, at most FNT_LINK_MAX_UPDATE_HEADER */
    uint16_t write_size;              /* 1 to FNT_LINK_MAX_WRITE_SIZE */
    uint8_t erased_value;             /* padding of the last block, 0xFF on most flash */
    /* Project-defined commands, 0x80 to 0xFF, in ascending order */
    const uint8_t *project_commands;
    size_t project_command_count;
} fnt_link_config_t;

/* The device. Allocate it (statically, typically) and initialise it with fnt_link_init. The fields are private. */
typedef struct fnt_link_device {
    const fnt_link_config_t *config;
    const fnt_link_callbacks_t *callbacks;
    void *ctx;
    fnt_link_frame_rx_t rx;
    uint8_t rx_buffer[FNT_LINK_DECODE_SIZE(FNT_LINK_MAX_PACKET)];
    uint8_t tx_packet[FNT_LINK_MAX_RESPONSE];
    uint8_t tx_frame[FNT_LINK_FRAME_SIZE(FNT_LINK_MAX_RESPONSE)];
    /* The request being handled */
    bool in_request;
    uint8_t request_command;
    uint16_t request_seq;
    /* The last request handled, to recognise a repeat (section 6.3), and the length of its final frame in tx_frame */
    bool have_last;
    uint8_t last_command;
    uint16_t last_seq;
    uint32_t last_crc;
    size_t last_frame_length;
    uint32_t last_sent_ms;
    const char *message;
    /* The update session */
    uint8_t state;
    uint32_t image_size;
    uint32_t next_offset;
    uint32_t last_update_ms;
    uint8_t sha256[FNT_LINK_SHA256_SIZE];
    uint8_t prefix[FNT_LINK_MAX_UPDATE_HEADER];
    uint16_t prefix_length;
    uint8_t block[FNT_LINK_MAX_WRITE_SIZE];
    uint16_t block_fill;
    fnt_link_sha256_t sha;
} fnt_link_device_t;

/* Checks the configuration and starts the device in IDLE. config and callbacks must stay valid. Returns false, and
   leaves the device unusable, if the configuration breaks a rule above. */
bool fnt_link_init(fnt_link_device_t *device, const fnt_link_config_t *config, const fnt_link_callbacks_t *callbacks,
                   void *ctx);

/* Hands received bytes to the device. Requests are handled, and their responses transmitted, before this returns. */
void fnt_link_receive(fnt_link_device_t *device, const uint8_t *data, size_t length);

/* Ends a receiving update session SESSION_IDLE_MS after the final response to the last update request. Call at least
   once a second. */
void fnt_link_poll(fnt_link_device_t *device);

/* From inside a long callback: sends a PENDING response if timeout_ms / 2 has passed since the last response. */
void fnt_link_pending(fnt_link_device_t *device);

/* From inside a callback: a message for people sent with the error response to the current request (section 7). The
   string must stay valid until the response is sent; it is cut to FNT_LINK_MAX_MESSAGE bytes. */
void fnt_link_set_message(fnt_link_device_t *device, const char *message);

/* The update session's state */
fnt_link_update_state_t fnt_link_update_state(const fnt_link_device_t *device);

#ifdef __cplusplus
}
#endif

#endif /* FNT_LINK_H */
