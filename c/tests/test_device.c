/* The device against the update session vectors (vectors/sessions.json) and the reference device */
#include <string.h>

#include "events.h"
#include "fnt_link/fnt_link.h"
#include "reference.h"
#include "test.h"
#include "vectors.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static uint8_t output[65536];
static size_t output_length;

static void capture(reference_t *r, const uint8_t *frame, size_t length) {
    (void)r;
    if (output_length + length <= sizeof(output)) {
        memcpy(output + output_length, frame, length);
        output_length += length;
    } else {
        CHECK(!"output overflow");
    }
}

/* The packets the device sent, checked as a host would, in the vectors' 'P' format */
static void responses(events_t *packets) {
    static uint8_t buffer[FNT_LINK_DECODE_SIZE(1024)];
    events_t raw;
    fnt_link_frame_rx_t rx;
    memset(&raw, 0, sizeof(raw));
    memset(packets, 0, sizeof(*packets));
    fnt_link_frame_rx_init(&rx, buffer, sizeof(buffer), 1024, events_on_text, events_on_packet, &raw);
    fnt_link_frame_rx_push(&rx, output, output_length);
    for (size_t i = 0; i < raw.length;) {
        size_t n = (size_t)(raw.data[i + 1] | raw.data[i + 2] << 8);
        CHECK(raw.data[i] == 'P');   /* the device sends no text */
        fnt_link_packet_t p;
        CHECK(fnt_link_packet_check(raw.data + i + 3, n, 1024, FNT_LINK_TYPE_RESPONSE, &p));
        events_add(packets, 'P', raw.data + i + 3, n);
        packets->has_last = 0;   /* packets are never merged */
        i += 3 + n;
    }
}

static void send_request(reference_t *r, const uint8_t *packet, size_t length) {
    uint8_t frame[FNT_LINK_FRAME_SIZE(1024)];
    size_t f = fnt_link_frame_encode(packet, length, frame, sizeof(frame));
    fnt_link_receive(&r->device, frame, f);
}

static void run_session(const session_vector_t *v) {
    static uint8_t storage[REFERENCE_UPDATE_CAPACITY];
    reference_t r;
    fnt_link_config_t config;
    reference_default_config(&config);
    CHECK(reference_init(&r, &config, storage, capture, NULL));
    for (size_t i = 0; i < v->count; i++) {
        const session_step_t *s = &v->steps[i];
        switch (s->kind) {
        case 'R': {
            unsigned resets = r.resets, bootloaders = r.bootloaders;
            output_length = 0;
            send_request(&r, (const uint8_t *)s->bytes, s->length);
            events_t got;
            responses(&got);
            if (got.length != s->responses_length || memcmp(got.data, s->responses, got.length) != 0) {
                fprintf(stderr, "[%s] step %zu: responses differ\n", v->id, i);
                CHECK(!"responses match");
            }
            CHECK(r.resets - resets == (strchr(s->events, 'r') ? 1u : 0u));
            CHECK(r.bootloaders - bootloaders == (strchr(s->events, 'b') ? 1u : 0u));
            break;
        }
        case 'S':
            if (strcmp(s->name, "busy") == 0) r.busy = s->value != 0;
            else if (strcmp(s->name, "erase_ms") == 0) r.erase_ms = s->value;
            else if (strcmp(s->name, "fail_write") == 0) r.fail_write = s->value != 0;
            else if (strcmp(s->name, "fail_erase") == 0) r.fail_erase = s->value != 0;
            else CHECK(!"unknown setting");
            break;
        case 'A': r.now += s->value; break;
        case 'L': fnt_link_poll(&r.device); break;
        case 'C':
            CHECK(r.installed == (s->value != 0));
            if (s->bytes != NULL) CHECK(memcmp(storage, s->bytes, s->length) == 0);
            break;
        default: CHECK(!"unknown step");
        }
    }
}

/* A read failure while verifying, and the clock wrapping during a session */
static void test_extra(void) {
    static uint8_t storage[REFERENCE_UPDATE_CAPACITY];
    reference_t r;
    fnt_link_config_t config;
    reference_default_config(&config);

    test_case = "clock-wrap";
    CHECK(reference_init(&r, &config, storage, capture, NULL));
    r.now = 0xFFFFFFFFu - 1000u;
    /* UPDATE_BEGIN for a 1-byte image 0x5A: its prefix is that byte */
    uint8_t payload[37] = {1, 0, 0, 0};
    fnt_link_sha256_t sha;
    fnt_link_sha256_init(&sha);
    fnt_link_sha256_update(&sha, (const uint8_t *)"\x5a", 1);
    fnt_link_sha256_final(&sha, payload + 4);
    payload[36] = 0x5A;
    uint8_t packet[64];
    size_t n = fnt_link_packet_build(packet, sizeof(packet), 1, FNT_LINK_CMD_UPDATE_BEGIN, 9, 0, payload, 37);
    send_request(&r, packet, n);
    CHECK(fnt_link_update_state(&r.device) == FNT_LINK_RECEIVING);
    r.now += 29999u;   /* wraps */
    fnt_link_poll(&r.device);
    CHECK(fnt_link_update_state(&r.device) == FNT_LINK_RECEIVING);
    r.now += 1u;
    fnt_link_poll(&r.device);
    CHECK(fnt_link_update_state(&r.device) == FNT_LINK_IDLE);

    test_case = "read-failure";
    /* A new seq: the same packet again would be a repeat, answered from memory (section 6.3) */
    n = fnt_link_packet_build(packet, sizeof(packet), 1, FNT_LINK_CMD_UPDATE_BEGIN, 12, 0, payload, 37);
    send_request(&r, packet, n);
    uint8_t write[5] = {0, 0, 0, 0, 0x5A};
    n = fnt_link_packet_build(packet, sizeof(packet), 1, FNT_LINK_CMD_UPDATE_WRITE, 10, 0, write, 5);
    send_request(&r, packet, n);
    r.fail_read = true;
    output_length = 0;
    n = fnt_link_packet_build(packet, sizeof(packet), 1, FNT_LINK_CMD_UPDATE_FINISH, 11, 0, NULL, 0);
    send_request(&r, packet, n);
    events_t got;
    responses(&got);
    CHECK(got.length == 3 + 12 && got.data[3 + 4] == FNT_LINK_STORAGE_ERROR);
    CHECK(fnt_link_update_state(&r.device) == FNT_LINK_IDLE && !r.installed);
}

int main(void) {
    for (size_t i = 0; i < COUNT(session_vectors); i++) {
        test_case = session_vectors[i].id;
        run_session(&session_vectors[i]);
    }
    test_extra();
    return test_result("test_device");
}
