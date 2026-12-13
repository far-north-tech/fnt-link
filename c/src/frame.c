#include "fnt_link/frame.h"

/* Spec section 4.3. The body is decoded as it arrives, so no body buffer is needed; section 4.4's checks are made on
   the way: a group of four with '=' must be the last, '=' only in its last one or two places, and padding bits zero. */

enum { STATE_TEXT, STATE_MARK, STATE_BODY, STATE_CR, STATE_SKIP };

static const char ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* The value of a base64 character, 64 for '=', or -1 */
static int b64_value(uint8_t c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    if (c == '=') return 64;
    return -1;
}

static void flush_text(fnt_link_frame_rx_t *rx) {
    if (rx->text_length > 0 && rx->on_text != NULL) rx->on_text(rx->ctx, rx->text, rx->text_length);
    rx->text_length = 0;
}

static void text_byte(fnt_link_frame_rx_t *rx, uint8_t c) {
    if (rx->text_length == sizeof(rx->text)) flush_text(rx);
    rx->text[rx->text_length++] = c;
}

static void start_body(fnt_link_frame_rx_t *rx) {
    rx->state = STATE_BODY;
    rx->quad_count = 0;
    rx->pad = 0;
    rx->ended = false;
    rx->bad = false;
    rx->bits = 0;
    rx->body_length = 0;
    rx->length = 0;
}

static void output(fnt_link_frame_rx_t *rx, uint8_t byte) {
    if (rx->length < rx->capacity) {
        rx->buffer[rx->length++] = byte;
    } else {
        rx->bad = true;   /* cannot happen with a buffer of FNT_LINK_DECODE_SIZE(limit) */
    }
}

/* One body character, already known to be in the alphabet or '=' */
static void body_char(fnt_link_frame_rx_t *rx, int value) {
    if (rx->bad) return;
    if (rx->ended) {           /* anything after a padded group */
        rx->bad = true;
        return;
    }
    if (value == 64) {
        if (rx->quad_count < 2) {   /* '=' in the first two places of a group */
            rx->bad = true;
            return;
        }
        rx->pad++;
        value = 0;
    } else if (rx->pad > 0) {       /* a character after '=' in the same group */
        rx->bad = true;
        return;
    }
    rx->bits = rx->bits << 6 | (uint32_t)value;
    if (++rx->quad_count < 4) return;

    if (rx->pad == 0) {
        output(rx, (uint8_t)(rx->bits >> 16));
        output(rx, (uint8_t)(rx->bits >> 8));
        output(rx, (uint8_t)rx->bits);
    } else if (rx->pad == 1) {      /* xxx= : two bytes, the last 2 bits of the third character zero */
        if ((rx->bits & 0xFFu) != 0) rx->bad = true;
        output(rx, (uint8_t)(rx->bits >> 16));
        output(rx, (uint8_t)(rx->bits >> 8));
        rx->ended = true;
    } else {                        /* xx== : one byte, the last 4 bits of the second character zero */
        if ((rx->bits & 0xFFFFu) != 0) rx->bad = true;
        output(rx, (uint8_t)(rx->bits >> 16));
        rx->ended = true;
    }
    rx->quad_count = 0;
    rx->pad = 0;
    rx->bits = 0;
}

static void end_body(fnt_link_frame_rx_t *rx) {
    rx->state = STATE_TEXT;
    if (rx->bad || rx->body_length == 0 || rx->quad_count != 0) return;
    flush_text(rx);
    rx->on_packet(rx->ctx, rx->buffer, rx->length);
}

bool fnt_link_frame_rx_init(fnt_link_frame_rx_t *rx, uint8_t *buffer, size_t capacity, size_t limit,
                            fnt_link_text_fn on_text, fnt_link_packet_fn on_packet, void *ctx) {
    if (limit == 0 || capacity < FNT_LINK_DECODE_SIZE(limit) || on_packet == NULL) return false;
    rx->state = STATE_TEXT;
    rx->buffer = buffer;
    rx->capacity = capacity;
    rx->body_limit = FNT_LINK_BODY_SIZE(limit);
    rx->text_length = 0;
    rx->on_text = on_text;
    rx->on_packet = on_packet;
    rx->ctx = ctx;
    return true;
}

void fnt_link_frame_rx_push(fnt_link_frame_rx_t *rx, const uint8_t *data, size_t length) {
    for (size_t i = 0; i < length; i++) {
        uint8_t c = data[i];
        switch (rx->state) {
        case STATE_TEXT:
            if (c == FNT_LINK_MARKER_0) {
                rx->state = STATE_MARK;
            } else {
                text_byte(rx, c);
            }
            break;
        case STATE_MARK:
            if (c == FNT_LINK_MARKER_1) {
                start_body(rx);
            } else if (c == FNT_LINK_MARKER_0) {
                text_byte(rx, FNT_LINK_MARKER_0);
            } else {
                text_byte(rx, FNT_LINK_MARKER_0);
                text_byte(rx, c);
                rx->state = STATE_TEXT;
            }
            break;
        case STATE_BODY: {
            int value = b64_value(c);
            if (value >= 0) {
                if (++rx->body_length > rx->body_limit) {
                    rx->state = STATE_SKIP;
                } else {
                    body_char(rx, value);
                }
            } else if (c == '\r') {
                rx->state = STATE_CR;
            } else if (c == '\n') {
                end_body(rx);
            } else if (c == FNT_LINK_MARKER_0) {
                rx->state = STATE_MARK;
            } else {
                rx->state = STATE_SKIP;
            }
            break;
        }
        case STATE_CR:
            if (c == '\n') {
                end_body(rx);
            } else if (c == FNT_LINK_MARKER_0) {
                rx->state = STATE_MARK;
            } else {
                rx->state = STATE_SKIP;
            }
            break;
        default: /* STATE_SKIP */
            if (c == '\n') {
                rx->state = STATE_TEXT;
            } else if (c == FNT_LINK_MARKER_0) {
                rx->state = STATE_MARK;
            }
            break;
        }
    }
    flush_text(rx);
}

size_t fnt_link_frame_encode(const uint8_t *packet, size_t length, uint8_t *out, size_t capacity) {
    size_t total = FNT_LINK_FRAME_SIZE(length);
    if (capacity < total) return 0;
    size_t o = 0;
    out[o++] = FNT_LINK_MARKER_0;
    out[o++] = FNT_LINK_MARKER_1;
    size_t i = 0;
    for (; i + 3 <= length; i += 3) {
        uint32_t v = (uint32_t)packet[i] << 16 | (uint32_t)packet[i + 1] << 8 | packet[i + 2];
        out[o++] = (uint8_t)ALPHABET[v >> 18];
        out[o++] = (uint8_t)ALPHABET[(v >> 12) & 63u];
        out[o++] = (uint8_t)ALPHABET[(v >> 6) & 63u];
        out[o++] = (uint8_t)ALPHABET[v & 63u];
    }
    if (length - i == 1) {
        uint32_t v = (uint32_t)packet[i] << 16;
        out[o++] = (uint8_t)ALPHABET[v >> 18];
        out[o++] = (uint8_t)ALPHABET[(v >> 12) & 63u];
        out[o++] = '=';
        out[o++] = '=';
    } else if (length - i == 2) {
        uint32_t v = (uint32_t)packet[i] << 16 | (uint32_t)packet[i + 1] << 8;
        out[o++] = (uint8_t)ALPHABET[v >> 18];
        out[o++] = (uint8_t)ALPHABET[(v >> 12) & 63u];
        out[o++] = (uint8_t)ALPHABET[(v >> 6) & 63u];
        out[o++] = '=';
    }
    out[o++] = '\n';
    return o;
}
