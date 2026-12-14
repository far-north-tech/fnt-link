/* The transmit mixer */
#include <stdlib.h>
#include <string.h>

#include "fnt_link/mux.h"
#include "test.h"

/* A fake output: takes up to `window` bytes per send while not busy; a transcript of everything sent */
typedef struct {
    uint8_t sent[1 << 16];
    size_t length;
    size_t window;
    bool busy;          /* set after each send when one_at_a_time, cleared by the test */
    bool one_at_a_time;
    bool closed;        /* nothing is taken, like a port no terminal has open */
} fake_t;

static size_t fake_send(void *ctx, const uint8_t *data, size_t length) {
    fake_t *f = ctx;
    if (f->closed || f->busy) return 0;
    size_t n = length < f->window ? length : f->window;
    if (f->length + n > sizeof(f->sent)) n = sizeof(f->sent) - f->length;
    memcpy(f->sent + f->length, data, n);
    f->length += n;
    if (f->one_at_a_time) f->busy = true;
    return n;
}

static fake_t fake;
static uint8_t log_buffer[64], frame_buffer[64];
static fnt_link_mux_t mux;

static void setup(size_t window, bool one_at_a_time) {
    memset(&fake, 0, sizeof(fake));
    fake.window = window;
    fake.one_at_a_time = one_at_a_time;
    fnt_link_mux_output_t out = {fake_send, NULL, NULL, &fake};
    fnt_link_mux_init(&mux, log_buffer, sizeof(log_buffer), frame_buffer, sizeof(frame_buffer), &out);
}

/* Completes transfers until nothing is left */
static void drain(void) {
    for (int i = 0; i < 10000; i++) {
        fake.busy = false;
        fnt_link_mux_sent(&mux);
        if (mux.log.count == 0 && mux.frames.count == 0) break;
    }
}

static void log_str(const char *s) { fnt_link_mux_log(&mux, (const uint8_t *)s, strlen(s)); }
static bool frame_str(const char *s) { return fnt_link_mux_frame(&mux, (const uint8_t *)s, strlen(s)); }
static bool sent_is(const char *s) { return fake.length == strlen(s) && memcmp(fake.sent, s, fake.length) == 0; }

static void test_basics(void) {
    test_case = "pass-through";
    setup(1000, false);
    log_str("hello\n");
    CHECK(frame_str("\x02~AAAA\n"));
    log_str("world\n");
    CHECK(sent_is("hello\n\x02~AAAA\nworld\n"));
    CHECK(fnt_link_mux_frames_sent(&mux));

    test_case = "frame-waits-for-log-line";
    setup(4, true);
    log_str("abcdefgh\nij\n");   /* "abcd" in flight */
    CHECK(frame_str("\x02~FF\n"));
    CHECK(!fnt_link_mux_frames_sent(&mux));
    drain();
    CHECK(sent_is("abcdefgh\n\x02~FF\nij\n"));

    test_case = "log-waits-for-frame";
    setup(3, true);
    CHECK(frame_str("\x02~FFFF\n"));   /* 3 bytes in flight */
    log_str("log\n");
    drain();
    CHECK(sent_is("\x02~FFFF\nlog\n"));

    test_case = "unterminated-log-line";
    setup(1000, true);
    log_str("prompt> ");           /* in flight, no line feed */
    CHECK(frame_str("\x02~FF\n"));
    drain();
    CHECK(sent_is("prompt> \x02~FF\n"));   /* the log is empty: the frame goes, mid-line */

    test_case = "unterminated-log-does-not-hold-frames";
    setup(1, true);
    log_str("..");                 /* progress dots, no line feed: one in flight */
    CHECK(frame_str("\x02~FF\n"));
    for (int i = 0; i < 20; i++) {
        log_str(".");              /* more keep coming while the frame waits */
        fake.busy = false;
        fnt_link_mux_sent(&mux);
    }
    /* The dot already queued when the frame arrived goes first, then the frame; the later dots wait */
    CHECK(fake.length >= 7 && memcmp(fake.sent, "..\x02~FF\n", 7) == 0);
    CHECK(fnt_link_mux_frames_sent(&mux));

    test_case = "frames-in-order-before-queued-log";
    setup(1000, true);
    log_str("a\n");                /* in flight */
    log_str("b\n");
    CHECK(frame_str("\x02~1\n"));
    CHECK(frame_str("\x02~2\n"));
    drain();
    CHECK(sent_is("a\n\x02~1\n\x02~2\nb\n"));
}

static void test_limits(void) {
    test_case = "log-drops-oldest";
    setup(1000, false);
    fake.closed = true;
    for (int i = 0; i < 10; i++) log_str("0123456789\n");   /* 110 bytes into 64 */
    CHECK(mux.log.count == 64 && mux.log_dropped == 46);
    CHECK(frame_str("\x02~KEEP\n"));
    fake.closed = false;
    drain();
    /* The frame first (the log has no line in progress), then the newest 64 log bytes */
    CHECK(fake.length == 7 + 64);
    CHECK(memcmp(fake.sent, "\x02~KEEP\n", 7) == 0);
    CHECK(memcmp(fake.sent + 7, "23456789\n", 9) == 0);

    test_case = "log-longer-than-buffer";
    setup(1000, false);
    fake.closed = true;
    char big[200];
    memset(big, 'x', sizeof(big));
    big[199] = '\n';
    fnt_link_mux_log(&mux, (const uint8_t *)big, sizeof(big));
    CHECK(mux.log.count == 64 && mux.log_dropped == 136);

    test_case = "frame-refused-whole";
    setup(1000, false);
    fake.closed = true;
    char frame[40];
    memset(frame, 'A', sizeof(frame));
    frame[0] = 0x02;
    frame[1] = '~';
    frame[39] = '\n';
    CHECK(fnt_link_mux_frame(&mux, (const uint8_t *)frame, 40));
    CHECK(!fnt_link_mux_frame(&mux, (const uint8_t *)frame, 40));   /* 80 > 64 */
    CHECK(mux.frames.count == 40 && mux.frames_refused == 1);
    CHECK(!fnt_link_mux_frame(&mux, (const uint8_t *)frame, 0));

    test_case = "log-off";
    setup(1000, false);
    fnt_link_mux_set_log_enabled(&mux, false);
    log_str("hidden\n");
    CHECK(frame_str("\x02~F\n"));
    CHECK(sent_is("\x02~F\n"));
    fnt_link_mux_set_log_enabled(&mux, true);
    log_str("shown\n");
    CHECK(sent_is("\x02~F\nshown\n"));
}

/* Random operations: every frame arrives whole and in order, and never inside another frame */
static void test_random(void) {
    test_case = "random";
    srand(12345);
    for (int round = 0; round < 200; round++) {
        setup((size_t)(1 + rand() % 9), rand() % 2 == 0);
        unsigned next_frame = 0, frames_queued = 0;
        for (int op = 0; op < 300; op++) {
            int what = rand() % 4;
            if (what == 0) {
                char line[12];
                int n = rand() % 10;
                for (int i = 0; i < n; i++) line[i] = (char)('a' + rand() % 26);
                line[n] = rand() % 3 ? '\n' : 'z';
                fnt_link_mux_log(&mux, (const uint8_t *)line, (size_t)n + 1);
            } else if (what == 1) {
                char frame[8] = {0x02, '~', 'F', (char)('A' + frames_queued % 26), 'x', 'y', 'z', '\n'};
                if (fnt_link_mux_frame(&mux, (const uint8_t *)frame, sizeof(frame))) frames_queued++;
            } else {
                fake.busy = false;
                fnt_link_mux_sent(&mux);
            }
        }
        drain();
        for (size_t i = 0; i < fake.length; i++) {
            if (fake.sent[i] != 0x02) continue;
            CHECK(i + 8 <= fake.length);
            if (i + 8 > fake.length) break;
            char expect[8] = {0x02, '~', 'F', (char)('A' + next_frame % 26), 'x', 'y', 'z', '\n'};
            CHECK(memcmp(fake.sent + i, expect, 8) == 0);
            next_frame++;
            i += 7;
        }
        CHECK(next_frame == frames_queued);
    }
}

int main(void) {
    test_basics();
    test_limits();
    test_random();
    return test_result("test_mux");
}
