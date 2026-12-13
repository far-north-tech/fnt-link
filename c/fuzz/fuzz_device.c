/* The device on a sequence of operations. Each operation is a byte, then its arguments:
     0: raw bytes (length byte, bytes)          1: a well-formed request frame (command byte, length byte, payload)
     2: advance the clock (u16 ms)              3: poll
     4: toggle faults (byte: bit 0 busy, 1 fail_write, 2 fail_erase, 3 fail_read)
     5: an UPDATE_BEGIN with a correct prefix for an image made from the following bytes (length byte, bytes), then
        writes of it in chunks (chunk byte) and a FINISH: reaches the deep states without the fuzzer finding SHA-256s
   After every operation it checks the session invariants: next_offset <= image_size <= capacity, and an image marked
   installed matches the SHA-256 given in UPDATE_BEGIN. */
#include <stdlib.h>
#include <string.h>

#include "reference.h"

static uint8_t storage[REFERENCE_CAPACITY_FUZZ];
static reference_t ref;
static uint16_t seq;

static void sink(reference_t *r, const uint8_t *frame, size_t length) {
    (void)r;
    (void)frame;
    (void)length;
}

static void request(uint8_t command, const uint8_t *payload, size_t length) {
    uint8_t packet[1024], frame[FNT_LINK_FRAME_SIZE(1024)];
    size_t n = fnt_link_packet_build(packet, sizeof(packet), FNT_LINK_TYPE_REQUEST, command, seq++, 0, payload, length);
    if (n == 0) return;
    size_t f = fnt_link_frame_encode(packet, n, frame, sizeof(frame));
    fnt_link_receive(&ref.device, frame, f);
}

static void check(void) {
    const fnt_link_device_t *d = &ref.device;
    if (d->state != FNT_LINK_IDLE) {
        if (d->next_offset > d->image_size || d->image_size > ref.config.update_capacity) abort();
    }
    if (ref.installed) {
        if (d->state != FNT_LINK_INSTALLED) abort();
        uint8_t digest[32];
        fnt_link_sha256_t sha;
        fnt_link_sha256_init(&sha);
        fnt_link_sha256_update(&sha, storage, d->image_size);
        fnt_link_sha256_final(&sha, digest);
        if (memcmp(digest, d->sha256, 32) != 0) abort();
    }
}

static void full_update(const uint8_t *image, size_t size, size_t chunk) {
    uint8_t begin[36 + 64];
    size_t prefix = size < ref.config.update_header ? size : ref.config.update_header;
    begin[0] = (uint8_t)size;
    begin[1] = (uint8_t)(size >> 8);
    begin[2] = begin[3] = 0;
    fnt_link_sha256_t sha;
    fnt_link_sha256_init(&sha);
    fnt_link_sha256_update(&sha, image, size);
    fnt_link_sha256_final(&sha, begin + 4);
    memcpy(begin + 36, image, prefix);
    request(FNT_LINK_CMD_UPDATE_BEGIN, begin, 36 + prefix);
    check();
    for (size_t off = 0; off < size; off += chunk) {
        uint8_t w[4 + 255];
        size_t n = size - off < chunk ? size - off : chunk;
        w[0] = (uint8_t)off;
        w[1] = (uint8_t)(off >> 8);
        w[2] = w[3] = 0;
        memcpy(w + 4, image + off, n);
        request(FNT_LINK_CMD_UPDATE_WRITE, w, 4 + n);
        check();
    }
    request(FNT_LINK_CMD_UPDATE_FINISH, NULL, 0);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    fnt_link_config_t config;
    reference_default_config(&config);
    config.update_capacity = sizeof(storage);
    config.update_header = 16;
    if (!reference_init(&ref, &config, storage, sink, NULL)) abort();
    seq = 1;
    size_t i = 0;
    while (i < size) {
        uint8_t op = data[i++] % 6;
        if (op == 0 && i < size) {
            size_t n = data[i++];
            if (n > size - i) n = size - i;
            fnt_link_receive(&ref.device, data + i, n);
            i += n;
        } else if (op == 1 && i + 1 < size) {
            uint8_t command = data[i++];
            size_t n = data[i++];
            if (n > size - i) n = size - i;
            request(command, data + i, n);
            i += n;
        } else if (op == 2 && i + 1 < size) {
            ref.now += (uint32_t)(data[i] | data[i + 1] << 8);
            i += 2;
        } else if (op == 3) {
            fnt_link_poll(&ref.device);
        } else if (op == 4 && i < size) {
            uint8_t f = data[i++];
            ref.busy = f & 1;
            ref.fail_write = f & 2;
            ref.fail_erase = f & 4;
            ref.fail_read = f & 8;
        } else if (op == 5 && i + 1 < size) {
            size_t n = data[i++];
            size_t chunk = 1u + data[i++] % 48u;
            if (n > size - i) n = size - i;
            if (n >= 2) {
                uint8_t image[255];
                memcpy(image, data + i, n);
                image[0] = REFERENCE_MAGIC;
                image[1] = (uint8_t)(REFERENCE_RUNNING_VERSION + 1u);
                full_update(image, n, chunk);
            }
            i += n;
        }
        check();
    }
    return 0;
}
