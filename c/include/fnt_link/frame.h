#ifndef FNT_LINK_FRAME_H
#define FNT_LINK_FRAME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The frame layer (spec section 4): packets as base64 lines among text */

#define FNT_LINK_MARKER_0 0x02u
#define FNT_LINK_MARKER_1 0x7Eu

/* Bytes of the base64 body of a packet of n bytes, and of the frame that carries it (marker, body, LF) */
#define FNT_LINK_BODY_SIZE(n)  (4u * (((n) + 2u) / 3u))
#define FNT_LINK_FRAME_SIZE(n) (2u + FNT_LINK_BODY_SIZE(n) + 1u)
/* Bytes a receiver needs to hold a decoded body when its limit is n bytes: a body of FNT_LINK_BODY_SIZE(n) characters
   decodes to up to two bytes more than n, which the packet checks then refuse */
#define FNT_LINK_DECODE_SIZE(n) (3u * (((n) + 2u) / 3u))

/* Bytes of text held before they are passed on; text is also passed on at the end of each push */
#ifndef FNT_LINK_TEXT_CHUNK
#define FNT_LINK_TEXT_CHUNK 32u
#endif

typedef void (*fnt_link_text_fn)(void *ctx, const uint8_t *text, size_t length);
typedef void (*fnt_link_packet_fn)(void *ctx, const uint8_t *packet, size_t length);

/* The receive state machine of section 4.3, decoding base64 as it goes (section 4.4). The fields are private. */
typedef struct {
    uint8_t state;
    uint8_t quad_count;     /* characters of the current group of four */
    uint8_t pad;            /* '=' seen in the current group */
    bool ended;             /* a padded group has ended the body */
    bool bad;               /* the body can no longer decode */
    uint32_t bits;          /* the current group's bits */
    size_t body_length;     /* characters of the body */
    size_t body_limit;
    uint8_t *buffer;
    size_t capacity;
    size_t length;          /* decoded bytes */
    uint8_t text[FNT_LINK_TEXT_CHUNK];
    size_t text_length;
    fnt_link_text_fn on_text;
    fnt_link_packet_fn on_packet;
    void *ctx;
} fnt_link_frame_rx_t;

/* limit: the largest packet the receiver accepts (section 4.3). buffer: at least FNT_LINK_DECODE_SIZE(limit) bytes.
   on_text may be NULL. Returns false if the buffer is too small. */
bool fnt_link_frame_rx_init(fnt_link_frame_rx_t *rx, uint8_t *buffer, size_t capacity, size_t limit,
                            fnt_link_text_fn on_text, fnt_link_packet_fn on_packet, void *ctx);

/* Feeds received bytes. Calls on_packet for each body that decodes (the packet checks of section 5.3 are not made
   here), and on_text with the text, in order. The packet passed to on_packet is valid until on_packet returns; it must
   not call fnt_link_frame_rx_push on the same receiver. */
void fnt_link_frame_rx_push(fnt_link_frame_rx_t *rx, const uint8_t *data, size_t length);

/* Encodes a packet as a frame ending in LF. Returns the frame's length, or 0 if out is smaller than
   FNT_LINK_FRAME_SIZE(length). */
size_t fnt_link_frame_encode(const uint8_t *packet, size_t length, uint8_t *out, size_t capacity);

#ifdef __cplusplus
}
#endif

#endif /* FNT_LINK_FRAME_H */
