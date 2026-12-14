#include "fnt_link/fnt_link.h"

#include <string.h>

/* Section numbers refer to spec/protocol.md */

#define BEGIN_FIXED 36u                 /* image_size and sha256 */
#define WRITE_FIXED 4u                  /* offset */
#define RESPONSE_CAPACITY (FNT_LINK_MAX_RESPONSE - FNT_LINK_MIN_PACKET)

/* ------------------------------------------------------------------------------------------------------------------
   Little-endian helpers */

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* ------------------------------------------------------------------------------------------------------------------
   String rules of section 8.1 */

static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_lower_alnum(char c) { return (c >= 'a' && c <= 'z') || is_digit(c); }

/* ^[a-z0-9][a-z0-9-]{0,31}$ */
static bool valid_id(const char *s) {
    size_t n = strlen(s);
    if (n == 0 || n > 32 || !is_lower_alnum(s[0])) return false;
    for (size_t i = 1; i < n; i++) {
        if (!is_lower_alnum(s[i]) && s[i] != '-') return false;
    }
    return true;
}

/* ^[a-z][a-z0-9_]{0,31}$ */
static bool valid_key(const char *s, size_t n) {
    if (n == 0 || n > 32 || !(s[0] >= 'a' && s[0] <= 'z')) return false;
    for (size_t i = 1; i < n; i++) {
        if (!is_lower_alnum(s[i]) && s[i] != '_') return false;
    }
    return true;
}

/* Valid UTF-8 (RFC 3629: no overlong forms, no surrogates, at most U+10FFFF) without C0 controls or DEL */
static bool valid_text(const uint8_t *s, size_t n) {
    size_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        if (c < 0x20u || c == 0x7Fu) return false;
        if (c < 0x80u) {
            i++;
            continue;
        }
        size_t extra;
        uint32_t min, cp;
        if ((c & 0xE0u) == 0xC0u) {
            extra = 1;
            min = 0x80u;
            cp = c & 0x1Fu;
        } else if ((c & 0xF0u) == 0xE0u) {
            extra = 2;
            min = 0x800u;
            cp = c & 0x0Fu;
        } else if ((c & 0xF8u) == 0xF0u) {
            extra = 3;
            min = 0x10000u;
            cp = c & 0x07u;
        } else {
            return false;
        }
        if (n - i <= extra) return false;
        for (size_t k = 1; k <= extra; k++) {
            if ((s[i + k] & 0xC0u) != 0x80u) return false;
            cp = cp << 6 | (s[i + k] & 0x3Fu);
        }
        if (cp < min || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return false;
        i += extra + 1;
    }
    return true;
}

/* A numeric identifier: 0 or digits without a leading zero. Advances *p past it. */
static bool numeric(const char **p) {
    const char *s = *p;
    if (!is_digit(*s)) return false;
    if (*s == '0' && is_digit(s[1])) return false;
    while (is_digit(*s)) s++;
    *p = s;
    return true;
}

/* Dot-separated identifiers of [0-9A-Za-z-]; prerelease ones must not be numeric with a leading zero */
static bool identifiers(const char **p, bool prerelease) {
    const char *s = *p;
    for (;;) {
        const char *start = s;
        bool all_digits = true;
        while ((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || *s == '-') {
            if (!is_digit(*s)) all_digits = false;
            s++;
        }
        if (s == start) return false;
        if (prerelease && all_digits && *start == '0' && s - start > 1) return false;
        if (*s != '.') break;
        s++;
    }
    *p = s;
    return true;
}

/* Semantic Versioning 2.0.0 */
static bool valid_semver(const char *s) {
    if (strlen(s) > 255) return false;
    if (!numeric(&s) || *s++ != '.' || !numeric(&s) || *s++ != '.' || !numeric(&s)) return false;
    if (*s == '-') {
        s++;
        if (!identifiers(&s, true)) return false;
    }
    if (*s == '+') {
        s++;
        if (!identifiers(&s, false)) return false;
    }
    return *s == '\0';
}

static bool valid_serial(const char *s) {
    size_t n = strlen(s);
    if (n == 0 || n > 64) return false;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < 0x21 || s[i] > 0x7E) return false;
    }
    return true;
}

/* ------------------------------------------------------------------------------------------------------------------
   Identify (section 8.1) */

static bool add_entry(fnt_link_identify_writer_t *w, const char *key, const char *value) {
    size_t kn = strlen(key), vn = strlen(value);
    if (kn > 32 || vn > 255 || w->capacity - w->length < 2 + kn + vn) return false;
    w->buffer[w->length++] = (uint8_t)kn;
    memcpy(w->buffer + w->length, key, kn);
    w->length += kn;
    w->buffer[w->length++] = (uint8_t)vn;
    memcpy(w->buffer + w->length, value, vn);
    w->length += vn;
    return true;
}

/* Whether the entries written so far include key (section 8.1: a key appears at most once) */
static bool has_key(const fnt_link_identify_writer_t *w, const char *key, size_t kn) {
    for (size_t at = 0; at + 1u < w->length;) {
        size_t n = w->buffer[at];
        if (n == kn && at + 1u + n <= w->length && memcmp(w->buffer + at + 1, key, kn) == 0) return true;
        at += 1u + n;
        if (at >= w->length) break;
        at += 1u + w->buffer[at];
    }
    return false;
}

bool fnt_link_identify_add(fnt_link_identify_writer_t *writer, const char *key, const char *value) {
    size_t kn = strlen(key), vn = strlen(value);
    if (kn < 2 || key[0] != 'x' || key[1] != '_' || !valid_key(key, kn)) return false;
    if (vn > 255 || !valid_text((const uint8_t *)value, vn)) return false;
    if (has_key(writer, key, kn)) return false;
    return add_entry(writer, key, value);
}

static void decimal(char out[11], uint32_t v) {
    char tmp[10];
    size_t n = 0;
    do {
        tmp[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v > 0);
    for (size_t i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = '\0';
}

static bool supports(const fnt_link_device_t *d, uint8_t command) {
    const fnt_link_callbacks_t *cb = d->callbacks;
    switch (command) {
    case FNT_LINK_CMD_IDENTIFY: return true;
    case FNT_LINK_CMD_RESET: return cb->reset != NULL;
    case FNT_LINK_CMD_ENTER_BOOTLOADER: return cb->enter_bootloader != NULL;
    case FNT_LINK_CMD_UPDATE_BEGIN:
    case FNT_LINK_CMD_UPDATE_WRITE:
    case FNT_LINK_CMD_UPDATE_FINISH:
    case FNT_LINK_CMD_UPDATE_ABORT:
    case FNT_LINK_CMD_UPDATE_STATUS: return cb->update != NULL;
    default: break;
    }
    if (command < 0x80u || cb->command == NULL) return false;
    for (size_t i = 0; i < d->config->project_command_count; i++) {
        if (d->config->project_commands[i] == command) return true;
    }
    return false;
}

/* The "commands" entry, written straight into the response: "01,02,...", at most 255 characters */
static bool add_commands(const fnt_link_device_t *d, fnt_link_identify_writer_t *w) {
    static const char key[] = "commands";
    const size_t kn = sizeof(key) - 1;
    if (w->capacity - w->length < 2 + kn) return false;
    uint8_t *entry = w->buffer + w->length;
    entry[0] = (uint8_t)kn;
    memcpy(entry + 1, key, kn);
    size_t at = w->length + 2 + kn, n = 0;
    for (unsigned code = 1; code <= 0xFFu; code++) {
        if (!supports(d, (uint8_t)code)) continue;
        size_t add = n > 0 ? 3u : 2u;
        if (n + add > 255 || w->capacity - at < n + add) return false;
        if (n > 0) w->buffer[at + n++] = ',';
        w->buffer[at + n++] = (uint8_t)"0123456789abcdef"[code >> 4];
        w->buffer[at + n++] = (uint8_t)"0123456789abcdef"[code & 15u];
    }
    entry[1 + kn] = (uint8_t)n;
    w->length = at + n;
    return true;
}

/* The standard keys. Returns false if they don't fit. */
static bool identify_standard(const fnt_link_device_t *d, fnt_link_identify_writer_t *w) {
    const fnt_link_config_t *c = d->config;
    char number[11];

    if (!add_entry(w, "protocol", FNT_LINK_PROTOCOL_VERSION) || !add_entry(w, "project", c->project)) return false;
    if (c->variant != NULL && !add_entry(w, "variant", c->variant)) return false;
    if (!add_entry(w, "version", c->version)) return false;
    if (c->serial != NULL && !add_entry(w, "serial", c->serial)) return false;
    decimal(number, c->max_packet);
    if (!add_entry(w, "max_packet", number)) return false;
    decimal(number, c->timeout_ms);
    if (!add_entry(w, "timeout_ms", number)) return false;
    if (!add_commands(d, w)) return false;
    if (d->callbacks->update != NULL) {
        decimal(number, c->update_capacity);
        if (!add_entry(w, "update_capacity", number)) return false;
        decimal(number, c->update_header);
        if (!add_entry(w, "update_header", number)) return false;
    }
    return true;
}

/* ------------------------------------------------------------------------------------------------------------------
   Sending */

static void send(fnt_link_device_t *d, uint8_t status, size_t payload_length) {
    size_t n = fnt_link_packet_build(d->tx_packet, sizeof(d->tx_packet), FNT_LINK_TYPE_RESPONSE, d->request_command,
                                     d->request_seq, status, d->tx_packet + FNT_LINK_HEADER_SIZE, payload_length);
    size_t f = n ? fnt_link_frame_encode(d->tx_packet, n, d->tx_frame, sizeof(d->tx_frame)) : 0;
    if (f > 0) d->callbacks->transmit(d->ctx, d->tx_frame, f);
    d->last_sent_ms = d->callbacks->now_ms(d->ctx);
    d->last_frame_length = f;
}

/* Built in its own buffer: a callback may already have written part of the final response into tx_packet */
void fnt_link_pending(fnt_link_device_t *device) {
    if (!device->in_request) return;
    uint32_t now = device->callbacks->now_ms(device->ctx);
    if (now - device->last_sent_ms < device->config->timeout_ms / 2u) return;
    uint8_t packet[FNT_LINK_MIN_PACKET];
    size_t n = fnt_link_packet_build(packet, sizeof(packet), FNT_LINK_TYPE_RESPONSE, device->request_command,
                                     device->request_seq, FNT_LINK_PENDING, NULL, 0);
    size_t f = fnt_link_frame_encode(packet, n, device->tx_frame, sizeof(device->tx_frame));
    device->callbacks->transmit(device->ctx, device->tx_frame, f);
    device->last_sent_ms = now;
}

void fnt_link_set_message(fnt_link_device_t *device, const char *message) {
    if (device->in_request) device->message = message;
}

fnt_link_update_state_t fnt_link_update_state(const fnt_link_device_t *device) {
    return (fnt_link_update_state_t)device->state;
}

/* ------------------------------------------------------------------------------------------------------------------
   Update session (section 9) */

static void end_session(fnt_link_device_t *d) {
    if (d->state != FNT_LINK_IDLE) {
        d->state = FNT_LINK_IDLE;
        d->callbacks->update->cancel(d->ctx);
    }
    d->image_size = 0;
    d->next_offset = 0;
    d->block_fill = 0;
}

static fnt_link_status_t storage_status(fnt_link_status_t s) {
    return s == FNT_LINK_OK ? FNT_LINK_OK : FNT_LINK_STORAGE_ERROR;
}

static fnt_link_status_t update_begin(fnt_link_device_t *d, const uint8_t *p, size_t n) {
    const fnt_link_config_t *c = d->config;
    if (n < BEGIN_FIXED) return FNT_LINK_BAD_REQUEST;
    uint32_t size = get32(p);
    size_t prefix_length = size < c->update_header ? size : c->update_header;
    if (size == 0 || n != BEGIN_FIXED + prefix_length) return FNT_LINK_BAD_REQUEST;
    if (size > c->update_capacity) return FNT_LINK_TOO_LARGE;
    if (d->callbacks->busy != NULL && d->callbacks->busy(d->ctx, FNT_LINK_CMD_UPDATE_BEGIN)) return FNT_LINK_BUSY;

    end_session(d);
    fnt_link_status_t s = d->callbacks->update->begin(d->ctx, size, p + BEGIN_FIXED, prefix_length);
    if (s != FNT_LINK_OK) {
        d->callbacks->update->cancel(d->ctx);   /* undo whatever begin prepared */
        return s == FNT_LINK_REJECTED || s == FNT_LINK_NOT_NEWER || s == FNT_LINK_STORAGE_ERROR ? s
                                                                                                : FNT_LINK_INTERNAL_ERROR;
    }
    d->state = FNT_LINK_RECEIVING;
    d->image_size = size;
    d->next_offset = 0;
    d->block_fill = 0;
    memcpy(d->sha256, p + 4, FNT_LINK_SHA256_SIZE);
    memcpy(d->prefix, p + BEGIN_FIXED, prefix_length);
    d->prefix_length = (uint16_t)prefix_length;
    return FNT_LINK_OK;
}

static fnt_link_status_t update_write(fnt_link_device_t *d, const uint8_t *p, size_t n, size_t *response) {
    if (n < WRITE_FIXED + 1u) return FNT_LINK_BAD_REQUEST;
    if (d->state != FNT_LINK_RECEIVING) return FNT_LINK_BAD_STATE;
    uint64_t offset = get32(p);
    const uint8_t *data = p + WRITE_FIXED;
    size_t length = n - WRITE_FIXED;
    uint64_t end = offset + length;
    if (end > d->image_size) return FNT_LINK_BAD_REQUEST;
    if (end <= d->next_offset) {   /* a repeat of data already accepted */
        put32(d->tx_packet + FNT_LINK_HEADER_SIZE, d->next_offset);
        *response = 4;
        return FNT_LINK_OK;
    }
    if (offset != d->next_offset) return FNT_LINK_BAD_OFFSET;
    for (uint64_t i = offset; i < end && i < d->prefix_length; i++) {
        if (data[i - offset] != d->prefix[i]) return FNT_LINK_REJECTED;
    }

    const uint16_t ws = d->config->write_size;
    for (size_t i = 0; i < length;) {
        size_t take = (size_t)(ws - d->block_fill);
        if (take > length - i) take = length - i;
        memcpy(d->block + d->block_fill, data + i, take);
        d->block_fill = (uint16_t)(d->block_fill + take);
        i += take;
        if (d->block_fill == ws) {
            uint32_t block_offset = (uint32_t)(offset + i - ws);
            if (d->callbacks->update->write(d->ctx, block_offset, d->block, ws) != FNT_LINK_OK) {
                end_session(d);
                return FNT_LINK_STORAGE_ERROR;
            }
            d->block_fill = 0;
            fnt_link_pending(d);
        }
    }
    d->next_offset = (uint32_t)end;
    put32(d->tx_packet + FNT_LINK_HEADER_SIZE, d->next_offset);
    *response = 4;
    return FNT_LINK_OK;
}

static fnt_link_status_t update_finish(fnt_link_device_t *d) {
    const fnt_link_update_ops_t *ops = d->callbacks->update;
    if (d->state == FNT_LINK_INSTALLED) return FNT_LINK_OK;
    if (d->state != FNT_LINK_RECEIVING || d->next_offset != d->image_size) return FNT_LINK_BAD_STATE;

    if (d->block_fill > 0) {   /* the last block, padded */
        const uint16_t ws = d->config->write_size;
        memset(d->block + d->block_fill, d->config->erased_value, (size_t)(ws - d->block_fill));
        if (ops->write(d->ctx, d->image_size - d->block_fill, d->block, ws) != FNT_LINK_OK) {
            end_session(d);
            return FNT_LINK_STORAGE_ERROR;
        }
        d->block_fill = 0;
    }

    /* The SHA-256 of the image as stored. The request's packet in rx_buffer is no longer needed. */
    uint8_t digest[FNT_LINK_SHA256_SIZE];
    fnt_link_sha256_init(&d->sha);
    for (uint32_t offset = 0; offset < d->image_size;) {
        uint32_t chunk = d->image_size - offset;
        if (chunk > sizeof(d->rx_buffer)) chunk = (uint32_t)sizeof(d->rx_buffer);
        if (ops->read(d->ctx, offset, d->rx_buffer, chunk) != FNT_LINK_OK) {
            end_session(d);
            return FNT_LINK_STORAGE_ERROR;
        }
        fnt_link_sha256_update(&d->sha, d->rx_buffer, chunk);
        offset += chunk;
        fnt_link_pending(d);
    }
    fnt_link_sha256_final(&d->sha, digest);
    if (memcmp(digest, d->sha256, sizeof(digest)) != 0) {
        end_session(d);
        return FNT_LINK_VERIFY_FAILED;
    }
    if (storage_status(ops->install(d->ctx)) != FNT_LINK_OK) {
        end_session(d);
        return FNT_LINK_STORAGE_ERROR;
    }
    d->state = FNT_LINK_INSTALLED;
    return FNT_LINK_OK;
}

static size_t update_status(fnt_link_device_t *d) {
    uint8_t *p = d->tx_packet + FNT_LINK_HEADER_SIZE;
    p[0] = d->state;
    p[1] = p[2] = p[3] = 0;
    put32(p + 4, d->state == FNT_LINK_IDLE ? 0 : d->image_size);
    put32(p + 8, d->state == FNT_LINK_IDLE ? 0 : d->next_offset);
    return 12;
}

/* ------------------------------------------------------------------------------------------------------------------
   Requests (sections 6 and 8) */

enum { ACTION_NONE, ACTION_RESET, ACTION_BOOTLOADER };

static fnt_link_status_t handle(fnt_link_device_t *d, const fnt_link_packet_t *req, size_t *response, int *action) {
    const uint8_t cmd = req->command;
    const uint8_t *p = req->payload;
    const size_t n = req->length;
    *response = 0;
    *action = ACTION_NONE;

    /* Section 6.4: supported, then the payload's form, then the command's own checks */
    if (!supports(d, cmd)) return FNT_LINK_UNSUPPORTED;
    bool empty_payload = cmd == FNT_LINK_CMD_RESET || cmd == FNT_LINK_CMD_ENTER_BOOTLOADER ||
                         cmd == FNT_LINK_CMD_UPDATE_FINISH || cmd == FNT_LINK_CMD_UPDATE_ABORT ||
                         cmd == FNT_LINK_CMD_UPDATE_STATUS;
    if (empty_payload && n != 0) return FNT_LINK_BAD_REQUEST;

    switch (cmd) {
    case FNT_LINK_CMD_IDENTIFY: {
        fnt_link_identify_writer_t w = {d->tx_packet + FNT_LINK_HEADER_SIZE, RESPONSE_CAPACITY, 0};
        if (!identify_standard(d, &w)) return FNT_LINK_INTERNAL_ERROR;
        if (d->callbacks->identify != NULL) d->callbacks->identify(d->ctx, &w);
        *response = w.length;
        return FNT_LINK_OK;
    }
    case FNT_LINK_CMD_RESET:
    case FNT_LINK_CMD_ENTER_BOOTLOADER:
        if (d->callbacks->busy != NULL && d->callbacks->busy(d->ctx, cmd)) return FNT_LINK_BUSY;
        *action = cmd == FNT_LINK_CMD_RESET ? ACTION_RESET : ACTION_BOOTLOADER;
        return FNT_LINK_OK;
    case FNT_LINK_CMD_UPDATE_BEGIN: return update_begin(d, p, n);
    case FNT_LINK_CMD_UPDATE_WRITE: return update_write(d, p, n, response);
    case FNT_LINK_CMD_UPDATE_FINISH: return update_finish(d);
    case FNT_LINK_CMD_UPDATE_ABORT:
        end_session(d);
        return FNT_LINK_OK;
    case FNT_LINK_CMD_UPDATE_STATUS:
        *response = update_status(d);
        return FNT_LINK_OK;
    default: {   /* project-defined */
        size_t capacity = RESPONSE_CAPACITY;
        fnt_link_status_t s =
            d->callbacks->command(d->ctx, cmd, p, n, d->tx_packet + FNT_LINK_HEADER_SIZE, &capacity);
        if (s == FNT_LINK_PENDING) s = FNT_LINK_INTERNAL_ERROR;
        *response = s == FNT_LINK_OK && capacity <= RESPONSE_CAPACITY ? capacity : 0;
        return s;
    }
    }
}

static void on_packet(void *ctx, const uint8_t *data, size_t length) {
    fnt_link_device_t *d = (fnt_link_device_t *)ctx;
    fnt_link_packet_t req;
    if (!fnt_link_packet_check(data, length, d->config->max_packet, FNT_LINK_TYPE_REQUEST, &req)) return;

    /* Section 6.3: a repeat of the last request is answered with its final response again, without handling it a
       second time. The CRC covers the command, seq and payload. IDENTIFY, which a new host sends first, is always
       handled, and forgets the last request, so that a new host's request never matches an earlier host's. */
    uint32_t crc = (uint32_t)data[length - 4] | (uint32_t)data[length - 3] << 8 | (uint32_t)data[length - 2] << 16 |
                   (uint32_t)data[length - 1] << 24;
    if (req.command == FNT_LINK_CMD_IDENTIFY) {
        d->have_last = false;
    } else if (d->have_last && req.command == d->last_command && req.seq == d->last_seq && crc == d->last_crc) {
        if (d->last_frame_length > 0) d->callbacks->transmit(d->ctx, d->tx_frame, d->last_frame_length);
        if (req.command >= FNT_LINK_CMD_UPDATE_BEGIN && req.command <= FNT_LINK_CMD_UPDATE_STATUS) {
            d->last_update_ms = d->callbacks->now_ms(d->ctx);
        }
        return;
    }

    d->in_request = true;
    d->request_command = req.command;
    d->request_seq = req.seq;
    d->last_sent_ms = d->callbacks->now_ms(d->ctx);
    d->message = NULL;

    size_t response;
    int action;
    fnt_link_status_t status = handle(d, &req, &response, &action);
    if (status != FNT_LINK_OK) {
        response = 0;
        if (d->message != NULL) {   /* section 7: a message for people, checked like an identify value */
            size_t m = strlen(d->message);
            if (m > FNT_LINK_MAX_MESSAGE) m = FNT_LINK_MAX_MESSAGE;
            if (m > RESPONSE_CAPACITY) m = RESPONSE_CAPACITY;
            while (m > 0 && !valid_text((const uint8_t *)d->message, m)) m--;   /* don't cut a character in two */
            memcpy(d->tx_packet + FNT_LINK_HEADER_SIZE, d->message, m);
            response = m;
        }
    }
    send(d, (uint8_t)status, response);
    d->in_request = false;
    d->have_last = req.command != FNT_LINK_CMD_IDENTIFY;
    d->last_command = req.command;
    d->last_seq = req.seq;
    d->last_crc = crc;
    /* Section 9.2: the idle time counts from the final response, so a long erase or check does not use it up */
    if (req.command >= FNT_LINK_CMD_UPDATE_BEGIN && req.command <= FNT_LINK_CMD_UPDATE_STATUS) {
        d->last_update_ms = d->last_sent_ms;
    }

    if (action == ACTION_RESET) d->callbacks->reset(d->ctx);
    if (action == ACTION_BOOTLOADER) d->callbacks->enter_bootloader(d->ctx);
}

static void on_text(void *ctx, const uint8_t *text, size_t length) {
    fnt_link_device_t *d = (fnt_link_device_t *)ctx;
    if (d->callbacks->text != NULL) d->callbacks->text(d->ctx, text, length);
}

/* ------------------------------------------------------------------------------------------------------------------
   Set-up and polling */

static bool valid_config(const fnt_link_config_t *c, const fnt_link_callbacks_t *cb) {
    if (cb->transmit == NULL || cb->now_ms == NULL) return false;
    if (c->project == NULL || !valid_id(c->project)) return false;
    if (c->variant != NULL && !valid_id(c->variant)) return false;
    if (c->version == NULL || !valid_semver(c->version)) return false;
    if (c->serial != NULL && !valid_serial(c->serial)) return false;
    if (c->max_packet < FNT_LINK_MIN_DEVICE_PACKET || c->max_packet > FNT_LINK_MAX_PACKET) return false;
    if (c->timeout_ms < 100u || c->timeout_ms > 60000u) return false;
    if (cb->update != NULL) {
        const fnt_link_update_ops_t *u = cb->update;
        if (!u->begin || !u->write || !u->read || !u->install || !u->cancel) return false;
        if (c->write_size == 0 || c->write_size > FNT_LINK_MAX_WRITE_SIZE) return false;
        if (c->update_capacity == 0 || c->update_capacity % c->write_size != 0) return false;
        if (c->update_header > c->max_packet - 48u || c->update_header > FNT_LINK_MAX_UPDATE_HEADER) return false;
    }
    if (c->project_command_count > 0) {
        if (cb->command == NULL || c->project_commands == NULL || c->project_command_count > 128) return false;
        for (size_t i = 0; i < c->project_command_count; i++) {
            if (c->project_commands[i] < 0x80u) return false;
            if (i > 0 && c->project_commands[i] <= c->project_commands[i - 1]) return false;
        }
    }
    return true;
}

bool fnt_link_init(fnt_link_device_t *device, const fnt_link_config_t *config, const fnt_link_callbacks_t *callbacks,
                   void *ctx) {
    memset(device, 0, sizeof(*device));
    if (config == NULL || callbacks == NULL || !valid_config(config, callbacks)) return false;
    device->config = config;
    device->callbacks = callbacks;
    device->ctx = ctx;
    device->state = FNT_LINK_IDLE;
    /* The standard identify keys must fit in a response */
    fnt_link_identify_writer_t w = {device->tx_packet + FNT_LINK_HEADER_SIZE, RESPONSE_CAPACITY, 0};
    if (!identify_standard(device, &w)) {
        device->config = NULL;
        return false;
    }
    return fnt_link_frame_rx_init(&device->rx, device->rx_buffer, sizeof(device->rx_buffer), config->max_packet,
                                  on_text, on_packet, device);
}

void fnt_link_receive(fnt_link_device_t *device, const uint8_t *data, size_t length) {
    if (device->config == NULL) return;
    fnt_link_frame_rx_push(&device->rx, data, length);
}

void fnt_link_poll(fnt_link_device_t *device) {
    if (device->config == NULL || device->state != FNT_LINK_RECEIVING) return;
    uint32_t now = device->callbacks->now_ms(device->ctx);
    if (now - device->last_update_ms >= FNT_LINK_SESSION_IDLE_MS) end_session(device);
}
