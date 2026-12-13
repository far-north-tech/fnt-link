#include "reference.h"

#include <string.h>

#include "vectors.h"

static const uint8_t project_commands[] = {0x80};

void reference_default_config(fnt_link_config_t *c) {
    memset(c, 0, sizeof(*c));
    c->project = REFERENCE_PROJECT;
    c->variant = REFERENCE_VARIANT;
    c->version = REFERENCE_VERSION;
    c->serial = REFERENCE_SERIAL;
    c->max_packet = (uint16_t)REFERENCE_MAX_PACKET;
    c->timeout_ms = REFERENCE_TIMEOUT_MS;
    c->update_capacity = REFERENCE_UPDATE_CAPACITY;
    c->update_header = (uint16_t)REFERENCE_UPDATE_HEADER;
    c->write_size = (uint16_t)REFERENCE_WRITE_SIZE;
    c->erased_value = (uint8_t)REFERENCE_ERASED_VALUE;
    c->project_commands = project_commands;
    c->project_command_count = sizeof(project_commands);
}

static void transmit(void *ctx, const uint8_t *frame, size_t length) {
    reference_t *r = ctx;
    if (r->output != NULL) r->output(r, frame, length);
}

static uint32_t now_ms(void *ctx) {
    reference_t *r = ctx;
    return r->clock != NULL ? r->clock(r) : r->now;
}

static void identify(void *ctx, fnt_link_identify_writer_t *writer) {
    (void)ctx;
    fnt_link_identify_add(writer, "x_example", "1");
}

static bool busy(void *ctx, uint8_t command) {
    (void)command;
    return ((reference_t *)ctx)->busy;
}

static void reset(void *ctx) {
    reference_t *r = ctx;
    r->resets++;
    if (r->on_action != NULL) r->on_action(r, 'r');
}

static void enter_bootloader(void *ctx) {
    reference_t *r = ctx;
    r->bootloaders++;
    if (r->on_action != NULL) r->on_action(r, 'b');
}

/* 0x80: echo */
static fnt_link_status_t command(void *ctx, uint8_t cmd, const uint8_t *payload, size_t length, uint8_t *response,
                                 size_t *response_length) {
    (void)ctx;
    (void)cmd;
    if (length > *response_length) return FNT_LINK_BAD_REQUEST;
    memcpy(response, payload, length);
    *response_length = length;
    return FNT_LINK_OK;
}

static fnt_link_status_t begin(void *ctx, uint32_t size, const uint8_t *prefix, size_t prefix_length) {
    reference_t *r = ctx;
    (void)size;
    if (prefix_length >= 1 && prefix[0] != REFERENCE_MAGIC) {
        fnt_link_set_message(&r->device, "bad magic");
        return FNT_LINK_REJECTED;
    }
    if (prefix_length >= 2 && prefix[1] <= REFERENCE_RUNNING_VERSION) {
        fnt_link_set_message(&r->device, "not newer");
        return FNT_LINK_NOT_NEWER;
    }
    if (r->fail_erase) return FNT_LINK_STORAGE_ERROR;
    /* In steps of timeout_ms / 2, so that each fnt_link_pending call sends a PENDING */
    const uint32_t half = r->config.timeout_ms / 2u;
    for (uint32_t left = r->erase_ms; left > 0;) {
        uint32_t step = left < half ? left : half;
        if (r->sleep != NULL) {
            r->sleep(r, step);
        } else {
            r->now += step;
        }
        left -= step;
        fnt_link_pending(&r->device);
    }
    memset(r->storage, r->config.erased_value, r->storage_size);
    r->installed = false;
    return FNT_LINK_OK;
}

static fnt_link_status_t write_block(void *ctx, uint32_t offset, const uint8_t *data, size_t length) {
    reference_t *r = ctx;
    if (r->fail_write || offset > r->storage_size || length > r->storage_size - offset) return FNT_LINK_STORAGE_ERROR;
    memcpy(r->storage + offset, data, length);
    return FNT_LINK_OK;
}

static fnt_link_status_t read_back(void *ctx, uint32_t offset, uint8_t *data, size_t length) {
    reference_t *r = ctx;
    if (r->fail_read || offset > r->storage_size || length > r->storage_size - offset) return FNT_LINK_STORAGE_ERROR;
    memcpy(data, r->storage + offset, length);
    return FNT_LINK_OK;
}

static fnt_link_status_t install(void *ctx) {
    ((reference_t *)ctx)->installed = true;
    return FNT_LINK_OK;
}

static void cancel(void *ctx) { ((reference_t *)ctx)->installed = false; }

bool reference_init(reference_t *r, const fnt_link_config_t *config, uint8_t *storage, reference_output_fn output,
                    void *user) {
    memset(r, 0, sizeof(*r));
    r->config = *config;
    r->storage = storage;
    r->storage_size = config->update_capacity;
    r->output = output;
    r->user = user;
    r->ops = (fnt_link_update_ops_t){begin, write_block, read_back, install, cancel};
    r->callbacks = (fnt_link_callbacks_t){
        .transmit = transmit,
        .now_ms = now_ms,
        .identify = identify,
        .busy = busy,
        .reset = reset,
        .enter_bootloader = enter_bootloader,
        .command = command,
        .update = &r->ops,
    };
    memset(storage, config->erased_value, config->update_capacity);
    return fnt_link_init(&r->device, &r->config, &r->callbacks, r);
}
