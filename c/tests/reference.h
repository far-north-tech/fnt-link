/* The reference device of vectors/README.md: the library with storage in RAM and a fixed image check. Used by the host
   tests, the simulator and the fuzz targets. */
#ifndef FNT_LINK_REFERENCE_H
#define FNT_LINK_REFERENCE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fnt_link/fnt_link.h"

#define REFERENCE_MAGIC 0x5Au            /* prefix[0] */
#define REFERENCE_RUNNING_VERSION 1u     /* prefix[1] must be above it */
#define REFERENCE_CAPACITY_FUZZ 512u     /* the fuzz target's storage */

typedef struct reference reference_t;
typedef void (*reference_output_fn)(reference_t *r, const uint8_t *frame, size_t length);

struct reference {
    fnt_link_device_t device;
    fnt_link_config_t config;
    fnt_link_callbacks_t callbacks;
    fnt_link_update_ops_t ops;
    uint32_t now;
    /* Faults and conditions the tests set */
    bool busy;
    bool fail_write;
    bool fail_erase;
    bool fail_read;
    uint32_t erase_ms;           /* the erase takes this long, in steps of up to 500 ms, calling fnt_link_pending */
    /* Storage */
    uint8_t *storage;
    size_t storage_size;
    bool installed;
    /* What happened */
    unsigned resets;
    unsigned bootloaders;
    reference_output_fn output;  /* each transmitted frame */
    void *user;
    /* Optional real time (the simulator): a clock, and a sleep for the slow erase. Without them, `now` is the clock
       and the erase advances it. */
    uint32_t (*clock)(reference_t *r);
    void (*sleep)(reference_t *r, uint32_t ms);
    /* Optional: called for RESET and ENTER_BOOTLOADER after the counters change */
    void (*on_action)(reference_t *r, char action);
};

/* The configuration of vectors/reference.json */
void reference_default_config(fnt_link_config_t *config);

/* Starts the reference device with config (copied). storage: config.update_capacity bytes. */
bool reference_init(reference_t *r, const fnt_link_config_t *config, uint8_t *storage, reference_output_fn output,
                    void *user);

#endif
