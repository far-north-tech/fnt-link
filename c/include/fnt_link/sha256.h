#ifndef FNT_LINK_SHA256_H
#define FNT_LINK_SHA256_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FNT_LINK_SHA256_SIZE 32u

/* SHA-256 (FIPS 180-4), incremental. Define FNT_LINK_SHA256_EXTERNAL to supply these three functions yourself, for
   example with a hardware accelerator; the context then only needs to hold what your implementation keeps. */
typedef struct {
    uint32_t state[8];
    uint64_t length;      /* bytes hashed so far */
    uint8_t block[64];
    size_t fill;          /* bytes waiting in block */
} fnt_link_sha256_t;

void fnt_link_sha256_init(fnt_link_sha256_t *sha);
void fnt_link_sha256_update(fnt_link_sha256_t *sha, const uint8_t *data, size_t length);
void fnt_link_sha256_final(fnt_link_sha256_t *sha, uint8_t digest[FNT_LINK_SHA256_SIZE]);

#ifdef __cplusplus
}
#endif

#endif /* FNT_LINK_SHA256_H */
