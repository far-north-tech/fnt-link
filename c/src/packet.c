#include "fnt_link/packet.h"

#include <string.h>

#include "fnt_link/crc32.h"

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | (uint16_t)p[1] << 8); }

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

bool fnt_link_packet_check(const uint8_t *data, size_t length, size_t limit, uint8_t expected_type,
                           fnt_link_packet_t *out) {
    /* 1. Size, then 2. the length field, before anything else is read */
    if (length < FNT_LINK_MIN_PACKET || length > limit || length > FNT_LINK_MAX_PACKET_LIMIT) return false;
    uint16_t payload_length = get16(data + 6);
    if (length != FNT_LINK_HEADER_SIZE + (size_t)payload_length + FNT_LINK_CRC_SIZE) return false;
    /* 3. CRC */
    if (fnt_link_crc32(0, data, length - FNT_LINK_CRC_SIZE) != get32(data + length - FNT_LINK_CRC_SIZE)) return false;
    /* 4. Type */
    if (data[0] != expected_type) return false;
    out->type = data[0];
    out->command = data[1];
    out->seq = get16(data + 2);
    out->status = data[4];
    out->flags = data[5];
    out->length = payload_length;
    out->payload = data + FNT_LINK_HEADER_SIZE;
    return true;
}

size_t fnt_link_packet_build(uint8_t *out, size_t capacity, uint8_t type, uint8_t command, uint16_t seq,
                             uint8_t status, const uint8_t *payload, size_t length) {
    size_t total = FNT_LINK_HEADER_SIZE + length + FNT_LINK_CRC_SIZE;
    if (length > FNT_LINK_MAX_PACKET_LIMIT - FNT_LINK_MIN_PACKET || total > capacity) return 0;
    if (length > 0 && payload != out + FNT_LINK_HEADER_SIZE) memmove(out + FNT_LINK_HEADER_SIZE, payload, length);
    out[0] = type;
    out[1] = command;
    out[2] = (uint8_t)seq;
    out[3] = (uint8_t)(seq >> 8);
    out[4] = status;
    out[5] = 0;
    out[6] = (uint8_t)length;
    out[7] = (uint8_t)(length >> 8);
    uint32_t crc = fnt_link_crc32(0, out, FNT_LINK_HEADER_SIZE + length);
    uint8_t *c = out + FNT_LINK_HEADER_SIZE + length;
    c[0] = (uint8_t)crc;
    c[1] = (uint8_t)(crc >> 8);
    c[2] = (uint8_t)(crc >> 16);
    c[3] = (uint8_t)(crc >> 24);
    return total;
}
