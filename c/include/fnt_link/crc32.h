#ifndef FNT_LINK_CRC32_H
#define FNT_LINK_CRC32_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* CRC-32/ISO-HDLC (spec section 5.2). Start with crc = 0 and feed the result back in to continue over more data. */
uint32_t fnt_link_crc32(uint32_t crc, const uint8_t *data, size_t length);

#ifdef __cplusplus
}
#endif

#endif /* FNT_LINK_CRC32_H */
