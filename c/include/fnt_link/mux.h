#ifndef FNT_LINK_MUX_H
#define FNT_LINK_MUX_H

/* Transmit mixer: shares one output (for example a USB CDC IN endpoint) between log text and fnt-link frames.

   - Frames are queued whole and never dropped while there is room for them; a frame that does not fit is refused
     whole (fnt_link_mux_frame returns false). Two frames of the device's largest size are enough for any conforming
     exchange (spec section 6.1).
   - Log text drops its oldest bytes when its buffer is full, and can be turned off; frames are unaffected.
   - Frames go first at line boundaries, and log text never splits a frame (spec section 4.2). When a log line is half
     sent, a frame waits for the rest of the line, but only for the log bytes that were already queued when it
     arrived: if they hold no line feed, the frame goes after them, in the middle of the line. Text that keeps coming
     without a line feed therefore never holds frames back.

   The functions may be called from tasks and interrupts if the project gives lock and unlock (for example, turning
   interrupts off and back on). send is called with the lock held and must not call the mixer. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* Starts sending up to length bytes from data, copying them. Returns how many it took: 0 while the output is busy
       or not ready (for example, no terminal has the port open). */
    size_t (*send)(void *ctx, const uint8_t *data, size_t length);
    void (*lock)(void *ctx);     /* optional */
    void (*unlock)(void *ctx);   /* optional */
    void *ctx;
} fnt_link_mux_output_t;

typedef struct {
    uint8_t *buffer;
    size_t size;
    size_t start;     /* index of the oldest byte */
    size_t count;
} fnt_link_mux_ring_t;

/* The fields are private */
typedef struct {
    fnt_link_mux_ring_t log;
    fnt_link_mux_ring_t frames;
    fnt_link_mux_output_t output;
    bool log_enabled;
    bool log_mid_line;     /* the last log byte sent was not a line feed */
    bool frame_mid;        /* a frame has been partly sent */
    size_t log_allowance;  /* while frames wait: log bytes that may still go first to finish a half-sent line */
    uint32_t log_dropped;
    uint32_t frames_refused;
} fnt_link_mux_t;

void fnt_link_mux_init(fnt_link_mux_t *mux, uint8_t *log_buffer, size_t log_size, uint8_t *frame_buffer,
                       size_t frame_size, const fnt_link_mux_output_t *output);

/* Queues log text. When the buffer is full the oldest log bytes are dropped. Does nothing while logging is off. */
void fnt_link_mux_log(fnt_link_mux_t *mux, const uint8_t *text, size_t length);

/* Queues one whole frame. Returns false, queuing nothing, if it does not fit. */
bool fnt_link_mux_frame(fnt_link_mux_t *mux, const uint8_t *frame, size_t length);

/* Call when the output can take more (for example, when a USB transfer completes, or a terminal opens the port). */
void fnt_link_mux_sent(fnt_link_mux_t *mux);

void fnt_link_mux_set_log_enabled(fnt_link_mux_t *mux, bool enabled);

/* True when no frame bytes are waiting: for RESET and ENTER_BOOTLOADER to wait on (spec section 8.2). */
bool fnt_link_mux_frames_sent(fnt_link_mux_t *mux);

#ifdef __cplusplus
}
#endif

#endif /* FNT_LINK_MUX_H */
