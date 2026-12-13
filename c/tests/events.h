/* Collects frame-layer events in the vectors' format: 'T' or 'P', u16 little-endian length, bytes; adjacent text
   merged */
#ifndef FNT_LINK_TEST_EVENTS_H
#define FNT_LINK_TEST_EVENTS_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    uint8_t data[16384];
    size_t length;
    size_t last;        /* offset of the last event */
    int has_last;
    int overflow;
} events_t;

static void events_add(events_t *e, char kind, const uint8_t *bytes, size_t n) {
    if (kind == 'T' && e->has_last && e->data[e->last] == 'T') {
        size_t old = (size_t)(e->data[e->last + 1] | e->data[e->last + 2] << 8);
        if (e->length + n > sizeof(e->data) || old + n > 0xFFFF) {
            e->overflow = 1;
            return;
        }
        memcpy(e->data + e->length, bytes, n);
        e->length += n;
        e->data[e->last + 1] = (uint8_t)(old + n);
        e->data[e->last + 2] = (uint8_t)((old + n) >> 8);
        return;
    }
    if (e->length + 3 + n > sizeof(e->data)) {
        e->overflow = 1;
        return;
    }
    e->last = e->length;
    e->has_last = 1;
    e->data[e->length++] = (uint8_t)kind;
    e->data[e->length++] = (uint8_t)n;
    e->data[e->length++] = (uint8_t)(n >> 8);
    memcpy(e->data + e->length, bytes, n);
    e->length += n;
}

static void events_on_text(void *ctx, const uint8_t *text, size_t n) { events_add(ctx, 'T', text, n); }
static void events_on_packet(void *ctx, const uint8_t *packet, size_t n) { events_add(ctx, 'P', packet, n); }

#endif
