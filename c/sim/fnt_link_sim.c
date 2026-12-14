/* fnt_link_sim: a simulated fnt-link device on stdin (host to device) and stdout (device to host).

   It is the reference device (vectors/README.md) with larger default sizes, a real clock, and its output going through
   the transmit mixer with a stream of log lines, so a host sees what it would see from a real device's console. Faults
   can be injected to exercise a host's error handling. RESET restarts the device (the session is lost, the link stays);
   ENTER_BOOTLOADER ends the program. Diagnostics go to stderr.

   Usage: fnt_link_sim [options]
     --max-packet N       max_packet (default 512)
     --capacity N         update_capacity in bytes (default 1048576)
     --update-header N    update_header (default 64)
     --write-size N       storage write block (default 32)
     --timeout-ms N       timeout_ms (default 1000)
     --erase-ms N         UPDATE_BEGIN's erase takes this long (default 0)
     --log-ms N           a log line every N ms (default 0: none)
     --window N           output at most N bytes per millisecond (default 0: no limit)
     --drop-every N       drop every Nth frame the device sends
     --corrupt-every N    corrupt one character of every Nth frame the device sends
     --no-serial          leave serial out of IDENTIFY */

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <getopt.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "fnt_link/mux.h"
#include "reference.h"

typedef struct {
    reference_t ref;
    fnt_link_config_t config;
    uint8_t *storage;
    fnt_link_mux_t mux;
    uint8_t log_buffer[4096];
    uint8_t frame_buffer[2 * FNT_LINK_FRAME_SIZE(FNT_LINK_MAX_RESPONSE)];
    unsigned long window;
    unsigned long window_left;
    unsigned long drop_every, corrupt_every, frames;
    int pending_action;
} sim_t;

static sim_t sim;

static uint32_t clock_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

static uint32_t sim_clock(reference_t *r) {
    (void)r;
    return clock_ms();
}

static void sim_sleep(reference_t *r, uint32_t ms) {
    (void)r;
    struct timespec ts = {(time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

static size_t out_send(void *ctx, const uint8_t *data, size_t length) {
    sim_t *s = ctx;
    if (s->window > 0) {
        if (s->window_left == 0) return 0;
        if (length > s->window_left) length = s->window_left;
        s->window_left -= length;
    }
    size_t done = 0;
    while (done < length) {
        ssize_t n = write(STDOUT_FILENO, data + done, length - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) exit(0);   /* the host has gone */
        done += (size_t)n;
    }
    return length;
}

static void log_text(const char *text) { fnt_link_mux_log(&sim.mux, (const uint8_t *)text, strlen(text)); }

static void output(reference_t *r, const uint8_t *frame, size_t length) {
    (void)r;
    sim.frames++;
    if (sim.drop_every > 0 && sim.frames % sim.drop_every == 0) {
        fprintf(stderr, "sim: dropped frame %lu\n", sim.frames);
        return;
    }
    uint8_t copy[FNT_LINK_FRAME_SIZE(FNT_LINK_MAX_RESPONSE)];
    memcpy(copy, frame, length);
    if (sim.corrupt_every > 0 && sim.frames % sim.corrupt_every == 0 && length > 4) {
        size_t i = 2 + (sim.frames % (length - 3));
        copy[i] = copy[i] == 'A' ? 'B' : 'A';
        fprintf(stderr, "sim: corrupted frame %lu\n", sim.frames);
    }
    if (!fnt_link_mux_frame(&sim.mux, copy, length)) fprintf(stderr, "sim: frame refused by the mixer\n");
}

static void on_action(reference_t *r, char action) {
    (void)r;
    sim.pending_action = action;
}

static void start(void) {
    bool installed = sim.ref.installed;
    if (!reference_init(&sim.ref, &sim.config, sim.storage, output, &sim)) {
        fprintf(stderr, "sim: invalid configuration\n");
        exit(2);
    }
    /* A real device would install the image at this reset; the simulator only reports it, and starts with empty
       storage (reference_init erases it) */
    sim.ref.clock = sim_clock;
    sim.ref.sleep = sim_sleep;
    sim.ref.on_action = on_action;
    char line[128];
    snprintf(line, sizeof(line), "sim: started%s, protocol %s\n", installed ? " with the new image" : "",
             FNT_LINK_PROTOCOL_VERSION);
    log_text(line);
}

static unsigned long number(const char *s) {
    char *end;
    errno = 0;
    unsigned long v = strtoul(s, &end, 10);
    if (errno || *end || end == s) {
        fprintf(stderr, "sim: not a number: %s\n", s);
        exit(2);
    }
    return v;
}

int main(int argc, char **argv) {
    static const struct option options[] = {
        {"max-packet", required_argument, NULL, 'p'}, {"capacity", required_argument, NULL, 'c'},
        {"update-header", required_argument, NULL, 'h'}, {"write-size", required_argument, NULL, 'w'},
        {"timeout-ms", required_argument, NULL, 't'}, {"erase-ms", required_argument, NULL, 'e'},
        {"log-ms", required_argument, NULL, 'l'}, {"window", required_argument, NULL, 'W'},
        {"drop-every", required_argument, NULL, 'd'}, {"corrupt-every", required_argument, NULL, 'x'},
        {"no-serial", no_argument, NULL, 'n'}, {NULL, 0, NULL, 0},
    };
    unsigned long log_ms = 0, erase_ms = 0;
    reference_default_config(&sim.config);
    sim.config.max_packet = 512;
    sim.config.update_capacity = 1048576;
    sim.config.update_header = 64;
    sim.config.write_size = 32;
    int opt;
    while ((opt = getopt_long(argc, argv, "", options, NULL)) != -1) {
        switch (opt) {
        case 'p': sim.config.max_packet = (uint16_t)number(optarg); break;
        case 'c': sim.config.update_capacity = (uint32_t)number(optarg); break;
        case 'h': sim.config.update_header = (uint16_t)number(optarg); break;
        case 'w': sim.config.write_size = (uint16_t)number(optarg); break;
        case 't': sim.config.timeout_ms = (uint32_t)number(optarg); break;
        case 'e': erase_ms = number(optarg); break;
        case 'l': log_ms = number(optarg); break;
        case 'W': sim.window = number(optarg); break;
        case 'd': sim.drop_every = number(optarg); break;
        case 'x': sim.corrupt_every = number(optarg); break;
        case 'n': sim.config.serial = NULL; break;
        default: return 2;
        }
    }
    sim.storage = malloc(sim.config.update_capacity ? sim.config.update_capacity : 1);
    if (sim.storage == NULL) return 2;
    fnt_link_mux_output_t out = {out_send, NULL, NULL, &sim};
    fnt_link_mux_init(&sim.mux, sim.log_buffer, sizeof(sim.log_buffer), sim.frame_buffer, sizeof(sim.frame_buffer),
                      &out);
    start();
    sim.ref.erase_ms = (uint32_t)erase_ms;

    uint32_t last_log = clock_ms(), last_tick = clock_ms();
    unsigned long log_count = 0;
    for (;;) {
        struct pollfd fd = {STDIN_FILENO, POLLIN, 0};
        int ready = poll(&fd, 1, 1);
        if (ready > 0) {
            uint8_t buf[4096];
            ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
            if (n == 0) break;   /* the host closed the link */
            if (n < 0 && errno != EINTR) break;
            if (n > 0) fnt_link_receive(&sim.ref.device, buf, (size_t)n);
        }
        uint32_t now = clock_ms();
        if (now != last_tick) {
            last_tick = now;
            sim.window_left = sim.window;
            fnt_link_mux_sent(&sim.mux);
        }
        if (log_ms > 0 && now - last_log >= log_ms) {
            last_log = now;
            char line[64];
            snprintf(line, sizeof(line), "log line %lu: all is well\n", ++log_count);
            log_text(line);
        }
        fnt_link_poll(&sim.ref.device);

        if (sim.pending_action) {
            /* Let the response leave, at most ACTION_DELAY_MS (spec section 8.2) */
            uint32_t since = clock_ms();
            while (!fnt_link_mux_frames_sent(&sim.mux) && clock_ms() - since < FNT_LINK_ACTION_DELAY_MS) {
                sim_sleep(NULL, 1);
                sim.window_left = sim.window;
                fnt_link_mux_sent(&sim.mux);
            }
            if (sim.pending_action == 'b') {
                fprintf(stderr, "sim: entering the bootloader\n");
                return 0;
            }
            uint32_t erase = sim.ref.erase_ms;
            sim.pending_action = 0;
            fprintf(stderr, "sim: reset\n");
            start();
            sim.ref.erase_ms = erase;
        }
    }
    return 0;
}
