#include "fnt_link/mux.h"

#include <string.h>

static void lock(fnt_link_mux_t *m) {
    if (m->output.lock != NULL) m->output.lock(m->output.ctx);
}

static void unlock(fnt_link_mux_t *m) {
    if (m->output.unlock != NULL) m->output.unlock(m->output.ctx);
}

static void ring_init(fnt_link_mux_ring_t *r, uint8_t *buffer, size_t size) {
    r->buffer = buffer;
    r->size = buffer != NULL ? size : 0;
    r->start = 0;
    r->count = 0;
}

static void ring_put(fnt_link_mux_ring_t *r, const uint8_t *data, size_t length) {
    size_t end = (r->start + r->count) % r->size;
    for (size_t i = 0; i < length; i++) {
        r->buffer[end] = data[i];
        end = end + 1 == r->size ? 0 : end + 1;
    }
    r->count += length;
}

static void ring_drop(fnt_link_mux_ring_t *r, size_t length) {
    r->start = (r->start + length) % r->size;
    r->count -= length;
}

/* The contiguous bytes at the start of the ring */
static size_t ring_contiguous(const fnt_link_mux_ring_t *r) {
    size_t to_end = r->size - r->start;
    return r->count < to_end ? r->count : to_end;
}

/* Sends what it can, frames first at line boundaries. The lock is held. */
static void kick(fnt_link_mux_t *m) {
    for (;;) {
        fnt_link_mux_ring_t *r;
        size_t length;
        bool from_log;
        if (m->frame_mid && m->frames.count > 0) {
            r = &m->frames;   /* finish a frame that has started */
            from_log = false;
        } else if (m->log_mid_line && m->log.count > 0) {
            r = &m->log;      /* finish a log line that has started */
            from_log = true;
        } else if (m->frames.count > 0) {
            r = &m->frames;
            from_log = false;
        } else if (m->log.count > 0) {
            r = &m->log;
            from_log = true;
        } else {
            return;
        }
        length = ring_contiguous(r);
        if (from_log && m->frames.count > 0) {
            /* Frames are waiting: send the log only up to the end of its current line */
            const uint8_t *lf = memchr(r->buffer + r->start, '\n', length);
            if (lf != NULL) length = (size_t)(lf - (r->buffer + r->start)) + 1;
        }
        size_t taken = m->output.send(m->output.ctx, r->buffer + r->start, length);
        if (taken == 0) return;
        if (taken > length) taken = length;
        bool ends_line = r->buffer[(r->start + taken - 1) % r->size] == '\n';
        ring_drop(r, taken);
        if (from_log) {
            m->log_mid_line = !ends_line;
        } else {
            m->frame_mid = !ends_line;
        }
    }
}

void fnt_link_mux_init(fnt_link_mux_t *mux, uint8_t *log_buffer, size_t log_size, uint8_t *frame_buffer,
                       size_t frame_size, const fnt_link_mux_output_t *output) {
    memset(mux, 0, sizeof(*mux));
    ring_init(&mux->log, log_buffer, log_size);
    ring_init(&mux->frames, frame_buffer, frame_size);
    mux->output = *output;
    mux->log_enabled = true;
}

void fnt_link_mux_log(fnt_link_mux_t *mux, const uint8_t *text, size_t length) {
    lock(mux);
    if (mux->log_enabled && mux->log.size > 0 && length > 0) {
        /* Only the newest log.size bytes can be kept */
        if (length > mux->log.size) {
            mux->log_dropped += (uint32_t)(length - mux->log.size);
            text += length - mux->log.size;
            length = mux->log.size;
        }
        size_t free_space = mux->log.size - mux->log.count;
        if (length > free_space) {
            mux->log_dropped += (uint32_t)(length - free_space);
            ring_drop(&mux->log, length - free_space);
            /* The oldest unsent bytes are gone: the next byte sent may be mid-line, which is allowed (section 4.3) */
        }
        ring_put(&mux->log, text, length);
        kick(mux);
    }
    unlock(mux);
}

bool fnt_link_mux_frame(fnt_link_mux_t *mux, const uint8_t *frame, size_t length) {
    bool ok;
    lock(mux);
    ok = length > 0 && length <= mux->frames.size - mux->frames.count;
    if (ok) {
        ring_put(&mux->frames, frame, length);
        kick(mux);
    } else {
        mux->frames_refused++;
    }
    unlock(mux);
    return ok;
}

void fnt_link_mux_sent(fnt_link_mux_t *mux) {
    lock(mux);
    kick(mux);
    unlock(mux);
}

void fnt_link_mux_set_log_enabled(fnt_link_mux_t *mux, bool enabled) {
    lock(mux);
    mux->log_enabled = enabled;
    unlock(mux);
}

bool fnt_link_mux_frames_sent(fnt_link_mux_t *mux) {
    lock(mux);
    bool sent = mux->frames.count == 0;
    unlock(mux);
    return sent;
}
