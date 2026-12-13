/* The frame receiver on arbitrary bytes: the first byte picks the limit, the second the read size. Checks that every
   packet it passes on fits its limit's decode size, and that splitting the input differently changes nothing. */
#include <stdlib.h>
#include <string.h>

#include "fnt_link/frame.h"
#include "fnt_link/packet.h"

typedef struct {
    uint8_t log[1 << 16];
    size_t length;
    size_t limit;
} sink_t;

static void add(sink_t *s, uint8_t kind, const uint8_t *data, size_t n) {
    if (s->length + n + 1 > sizeof(s->log)) return;
    s->log[s->length++] = kind;
    memcpy(s->log + s->length, data, n);
    s->length += n;
}

static void on_text(void *ctx, const uint8_t *t, size_t n) {
    sink_t *s = ctx;
    for (size_t i = 0; i < n; i++) add(s, 'T', t + i, 1);   /* text per byte: independent of how it was flushed */
}

static void on_packet(void *ctx, const uint8_t *p, size_t n) {
    sink_t *s = ctx;
    if (n > FNT_LINK_DECODE_SIZE(s->limit)) abort();
    add(s, 'P', p, n);
    fnt_link_packet_t pk;
    (void)fnt_link_packet_check(p, n, s->limit, FNT_LINK_TYPE_REQUEST, &pk);
}

static sink_t a, b;
static uint8_t buf_a[FNT_LINK_DECODE_SIZE(1024)], buf_b[FNT_LINK_DECODE_SIZE(1024)];

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 2) return 0;
    size_t limit = 12u + (size_t)data[0] * 4u;   /* 12 to 1032 */
    if (limit > 1024) limit = 1024;
    size_t step = 1u + data[1] % 17u;
    data += 2;
    size -= 2;
    fnt_link_frame_rx_t rx_a, rx_b;
    a.length = b.length = 0;
    a.limit = b.limit = limit;
    fnt_link_frame_rx_init(&rx_a, buf_a, FNT_LINK_DECODE_SIZE(limit), limit, on_text, on_packet, &a);
    fnt_link_frame_rx_init(&rx_b, buf_b, FNT_LINK_DECODE_SIZE(limit), limit, on_text, on_packet, &b);
    fnt_link_frame_rx_push(&rx_a, data, size);
    for (size_t i = 0; i < size; i += step) fnt_link_frame_rx_push(&rx_b, data + i, size - i < step ? size - i : step);
    if (a.length != b.length || memcmp(a.log, b.log, a.length) != 0) abort();
    return 0;
}
