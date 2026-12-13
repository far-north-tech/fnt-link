#ifndef FNT_LINK_PACKET_H
#define FNT_LINK_PACKET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The packet layer (spec section 5) */

#define FNT_LINK_HEADER_SIZE 8u
#define FNT_LINK_CRC_SIZE    4u
#define FNT_LINK_MIN_PACKET  12u
#define FNT_LINK_MAX_PACKET_LIMIT 1024u   /* MAX_PACKET in the specification */

#define FNT_LINK_TYPE_REQUEST  0x01u
#define FNT_LINK_TYPE_RESPONSE 0x02u

typedef struct {
    uint8_t type;
    uint8_t command;
    uint16_t seq;
    uint8_t status;
    uint8_t flags;
    uint16_t length;
    const uint8_t *payload;   /* points into the checked packet */
} fnt_link_packet_t;

/* The checks of section 5.3, in order. limit: the receiver's largest packet. Fills *out and returns true when the
   packet is accepted. */
bool fnt_link_packet_check(const uint8_t *data, size_t length, size_t limit, uint8_t expected_type,
                           fnt_link_packet_t *out);

/* Writes a packet into out: header, payload, CRC. payload may already be at out + FNT_LINK_HEADER_SIZE. Returns the
   packet's length, or 0 if it does not fit in capacity or is longer than the protocol allows. */
size_t fnt_link_packet_build(uint8_t *out, size_t capacity, uint8_t type, uint8_t command, uint16_t seq,
                             uint8_t status, const uint8_t *payload, size_t length);

#ifdef __cplusplus
}
#endif

#endif /* FNT_LINK_PACKET_H */
