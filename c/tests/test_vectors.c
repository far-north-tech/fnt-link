/* The shared vectors in vectors/ (through vectors.h): CRC, SHA-256, base64, frames and packets */
#include <stdlib.h>
#include <string.h>

#include "events.h"
#include "fnt_link/crc32.h"
#include "fnt_link/frame.h"
#include "fnt_link/packet.h"
#include "fnt_link/sha256.h"
#include "test.h"
#include "vectors.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define BYTES(s) ((const uint8_t *)(s))

static void test_crc32(void) {
    for (size_t i = 0; i < COUNT(crc32_vectors); i++) {
        const crc32_vector_t *v = &crc32_vectors[i];
        test_case = v->id;
        CHECK(fnt_link_crc32(0, BYTES(v->bytes), v->length) == v->crc);
        /* In two parts */
        size_t half = v->length / 2;
        CHECK(fnt_link_crc32(fnt_link_crc32(0, BYTES(v->bytes), half), BYTES(v->bytes) + half, v->length - half) ==
              v->crc);
    }
}

static void hex(const uint8_t *d, size_t n, char *out) {
    for (size_t i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", d[i]);
}

static void test_sha256(void) {
    for (size_t i = 0; i < COUNT(sha256_vectors); i++) {
        const sha256_vector_t *v = &sha256_vectors[i];
        test_case = v->id;
        fnt_link_sha256_t sha;
        uint8_t digest[32];
        char text[65];
        fnt_link_sha256_init(&sha);
        for (uint32_t r = 0; r < v->repeat; r++) fnt_link_sha256_update(&sha, BYTES(v->bytes), v->length);
        fnt_link_sha256_final(&sha, digest);
        hex(digest, 32, text);
        CHECK(strcmp(text, v->sha256) == 0);
        /* Byte by byte */
        if (v->repeat == 1) {
            fnt_link_sha256_init(&sha);
            for (size_t k = 0; k < v->length; k++) fnt_link_sha256_update(&sha, BYTES(v->bytes) + k, 1);
            fnt_link_sha256_final(&sha, digest);
            hex(digest, 32, text);
            CHECK(strcmp(text, v->sha256) == 0);
        }
    }
}

static uint8_t buffer[FNT_LINK_DECODE_SIZE(1024)];

/* Feeds input in chunks of chunk bytes (0: all at once) and returns the events */
static void run_frames(const uint8_t *input, size_t length, size_t limit, size_t chunk, events_t *events) {
    fnt_link_frame_rx_t rx;
    memset(events, 0, sizeof(*events));
    CHECK(fnt_link_frame_rx_init(&rx, buffer, FNT_LINK_DECODE_SIZE(limit), limit, events_on_text, events_on_packet,
                                 events));
    if (chunk == 0) chunk = length ? length : 1;
    for (size_t i = 0; i < length; i += chunk) {
        fnt_link_frame_rx_push(&rx, input + i, length - i < chunk ? length - i : chunk);
    }
}

static void test_base64(void) {
    static uint8_t line[2048];
    for (size_t i = 0; i < COUNT(base64_vectors); i++) {
        const base64_vector_t *v = &base64_vectors[i];
        test_case = v->id;
        size_t n = strlen(v->body);
        line[0] = 0x02;
        line[1] = 0x7E;
        memcpy(line + 2, v->body, n);
        line[2 + n] = '\n';
        events_t ev;
        run_frames(line, n + 3, 1024, 0, &ev);
        if (v->valid) {
            CHECK(ev.length == 3 + v->decoded_length && ev.data[0] == 'P' &&
                  memcmp(ev.data + 3, v->decoded, v->decoded_length) == 0);
        } else {
            CHECK(ev.length == 0);
        }
    }
}

static void test_frames(void) {
    static const size_t chunks[] = {0, 1, 2, 3, 7, 64};
    for (size_t i = 0; i < COUNT(frame_vectors); i++) {
        const frame_vector_t *v = &frame_vectors[i];
        test_case = v->id;
        for (size_t c = 0; c < COUNT(chunks); c++) {
            events_t ev;
            run_frames(BYTES(v->input), v->input_length, v->limit, chunks[c], &ev);
            CHECK(!ev.overflow);
            CHECK(ev.length == v->events_length && memcmp(ev.data, v->events, ev.length) == 0);
        }
    }
}

static void test_encode_round_trip(void) {
    test_case = "encode-round-trip";
    static uint8_t packet_buf[1024], frame_buf[FNT_LINK_FRAME_SIZE(1024)];
    for (size_t n = 0; n <= 1024; n += (n < 40 ? 1 : 97)) {
        for (size_t k = 0; k < n; k++) packet_buf[k] = (uint8_t)(k * 31u + n);
        size_t f = fnt_link_frame_encode(packet_buf, n, frame_buf, sizeof(frame_buf));
        CHECK(f == FNT_LINK_FRAME_SIZE(n));
        CHECK(fnt_link_frame_encode(packet_buf, n, frame_buf, f - 1) == 0);
        events_t ev;
        run_frames(frame_buf, f, 1024, 0, &ev);
        if (n == 0) {
            CHECK(ev.length == 0);   /* an empty body is not a frame */
        } else {
            CHECK(ev.length == 3 + n && ev.data[0] == 'P' && memcmp(ev.data + 3, packet_buf, n) == 0);
        }
    }
}

static void test_packets(void) {
    for (size_t i = 0; i < COUNT(packet_vectors); i++) {
        const packet_vector_t *v = &packet_vectors[i];
        test_case = v->id;
        fnt_link_packet_t p;
        uint8_t type = v->device ? FNT_LINK_TYPE_REQUEST : FNT_LINK_TYPE_RESPONSE;
        bool ok = fnt_link_packet_check(BYTES(v->bytes), v->length, v->limit, type, &p);
        CHECK(ok == (bool)v->valid);
        if (ok) {
            /* Rebuilding it gives the same bytes, except flags, which senders always send as 0 */
            static uint8_t out[1024];
            size_t n = fnt_link_packet_build(out, sizeof(out), p.type, p.command, p.seq, p.status, p.payload, p.length);
            CHECK(n == v->length);
            if (p.flags == 0) CHECK(memcmp(out, v->bytes, n) == 0);
        }
    }
    test_case = "build-limits";
    static uint8_t out[1100], payload[1100];
    CHECK(fnt_link_packet_build(out, sizeof(out), 1, 1, 1, 0, payload, 1012) == 1024);
    CHECK(fnt_link_packet_build(out, sizeof(out), 1, 1, 1, 0, payload, 1013) == 0);
    CHECK(fnt_link_packet_build(out, 20, 1, 1, 1, 0, payload, 9) == 0);
    /* Over MAX_PACKET even when the receiver's limit is larger */
    fnt_link_packet_t p;
    size_t n = fnt_link_packet_build(out, sizeof(out), 1, 1, 1, 0, payload, 1012);
    CHECK(fnt_link_packet_check(out, n, 2000, 1, &p));
    out[6] = (uint8_t)(1013 & 0xFF);
    out[7] = (uint8_t)(1013 >> 8);
    CHECK(!fnt_link_packet_check(out, 1025, 2000, 1, &p));
}

static void ignore_packet(void *ctx, const uint8_t *p, size_t n) {
    (void)p;
    (void)n;
    ++*(int *)ctx;
}

static void test_frame_init(void) {
    test_case = "frame-init";
    fnt_link_frame_rx_t rx;
    int packets = 0;
    CHECK(!fnt_link_frame_rx_init(&rx, buffer, sizeof(buffer), 0, NULL, ignore_packet, &packets));
    CHECK(!fnt_link_frame_rx_init(&rx, buffer, FNT_LINK_DECODE_SIZE(64) - 1, 64, NULL, ignore_packet, &packets));
    CHECK(!fnt_link_frame_rx_init(&rx, buffer, sizeof(buffer), 64, NULL, NULL, &packets));
    /* Without a text callback, text is dropped and frames still arrive */
    CHECK(fnt_link_frame_rx_init(&rx, buffer, sizeof(buffer), 64, NULL, ignore_packet, &packets));
    fnt_link_frame_rx_push(&rx, (const uint8_t *)"text\n\x02~AQEBAAAAAADmB6PE\n", 24);
    CHECK(packets == 1);
}

int main(void) {
    test_crc32();
    test_sha256();
    test_base64();
    test_frames();
    test_encode_round_trip();
    test_packets();
    test_frame_init();
    return test_result("test_vectors");
}
