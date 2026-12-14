/* Configuration checks, identify keys, messages and version numbers */
#include <stdlib.h>
#include <string.h>

#include "fnt_link/fnt_link.h"
#include "reference.h"
#include "test.h"

static uint8_t storage[4096];
static reference_t ref;

static bool init_with(void (*change)(fnt_link_config_t *)) {
    fnt_link_config_t c;
    reference_default_config(&c);
    change(&c);
    return reference_init(&ref, &c, storage, NULL, NULL);
}

#define CONFIG_CASE(name, body) static void name(fnt_link_config_t *c) { body; }
CONFIG_CASE(nothing, (void)c)
CONFIG_CASE(project_upper, c->project = "Example")
CONFIG_CASE(project_empty, c->project = "")
CONFIG_CASE(project_long, c->project = "abcdefghijabcdefghijabcdefghijabc")
CONFIG_CASE(project_max, c->project = "abcdefghijabcdefghijabcdefghijab")
CONFIG_CASE(project_null, c->project = NULL)
CONFIG_CASE(variant_space, c->variant = "a b")
CONFIG_CASE(variant_null, c->variant = NULL)
CONFIG_CASE(version_bad, c->version = "1.2")
CONFIG_CASE(version_zero, c->version = "01.2.3")
CONFIG_CASE(version_pre, c->version = "1.2.3-rc.1+build.7")
CONFIG_CASE(version_pre_zero, c->version = "1.2.3-rc.01")
CONFIG_CASE(version_pre_empty, c->version = "1.2.3-")
CONFIG_CASE(version_build_zero, c->version = "1.2.3+001")
CONFIG_CASE(serial_null, c->serial = NULL)
CONFIG_CASE(serial_space, c->serial = "a b")
CONFIG_CASE(serial_empty, c->serial = "")
CONFIG_CASE(max_packet_low, c->max_packet = 63)
CONFIG_CASE(max_packet_high, c->max_packet = FNT_LINK_MAX_PACKET + 1)
CONFIG_CASE(timeout_low, c->timeout_ms = 99)
CONFIG_CASE(timeout_high, c->timeout_ms = 60001)
CONFIG_CASE(header_high, c->update_header = 17)
CONFIG_CASE(header_max, c->update_header = 16)
CONFIG_CASE(write_size_zero, c->write_size = 0)
CONFIG_CASE(capacity_not_multiple, c->update_capacity = 60)
CONFIG_CASE(capacity_zero, c->update_capacity = 0)
static const uint8_t low_command[] = {0x7F};
static const uint8_t unsorted_commands[] = {0x81, 0x80};
CONFIG_CASE(command_low, c->project_commands = low_command)
CONFIG_CASE(commands_unsorted, (c->project_commands = unsorted_commands, c->project_command_count = 2))

static void test_config(void) {
    struct {
        const char *name;
        void (*change)(fnt_link_config_t *);
        bool ok;
    } cases[] = {
        {"default", nothing, true}, {"project-upper", project_upper, false}, {"project-empty", project_empty, false},
        {"project-long", project_long, false}, {"project-max", project_max, true},
        {"project-null", project_null, false}, {"variant-space", variant_space, false},
        {"variant-null", variant_null, true}, {"version-bad", version_bad, false},
        {"version-zero", version_zero, false}, {"version-pre", version_pre, true},
        {"version-pre-zero", version_pre_zero, false}, {"version-pre-empty", version_pre_empty, false},
        {"version-build-zero", version_build_zero, true}, {"serial-null", serial_null, true},
        {"serial-space", serial_space, false}, {"serial-empty", serial_empty, false},
        {"max-packet-low", max_packet_low, false}, {"max-packet-high", max_packet_high, false},
        {"timeout-low", timeout_low, false}, {"timeout-high", timeout_high, false},
        {"header-high", header_high, false}, {"header-max", header_max, true},
        {"write-size-zero", write_size_zero, false}, {"capacity-not-multiple", capacity_not_multiple, false},
        {"capacity-zero", capacity_zero, false}, {"command-low", command_low, false},
        {"commands-unsorted", commands_unsorted, false},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        test_case = cases[i].name;
        CHECK(init_with(cases[i].change) == cases[i].ok);
    }

    test_case = "missing-callbacks";
    fnt_link_device_t d;
    fnt_link_config_t c;
    reference_default_config(&c);
    fnt_link_callbacks_t cb = {0};
    CHECK(!fnt_link_init(&d, &c, &cb, NULL));
    CHECK(!fnt_link_init(&d, NULL, &cb, NULL));
    /* An unusable device ignores input */
    fnt_link_receive(&d, (const uint8_t *)"\x02~AQEBAAAAAADmB6PE\n", 19);
    fnt_link_poll(&d);
}

static void test_identify_add(void) {
    uint8_t buf[64];
    fnt_link_identify_writer_t w = {buf, sizeof(buf), 0};
    test_case = "identify-add";
    CHECK(fnt_link_identify_add(&w, "x_a", "1"));
    CHECK(w.length == 1 + 3 + 1 + 1);
    CHECK(!fnt_link_identify_add(&w, "a", "1"));             /* not x_ */
    CHECK(!fnt_link_identify_add(&w, "x_A", "1"));
    CHECK(!fnt_link_identify_add(&w, "x_a", "tab\there"));
    CHECK(!fnt_link_identify_add(&w, "x_a", "\xc3\x28"));    /* bad UTF-8 */
    CHECK(!fnt_link_identify_add(&w, "x_a", "\xed\xa0\x80"));  /* surrogate */
    CHECK(!fnt_link_identify_add(&w, "x_a", "\xc0\xaf"));    /* overlong */
    CHECK(fnt_link_identify_add(&w, "x_b", "\xc3\xa9\xe2\x9c\x93"));
    CHECK(!fnt_link_identify_add(&w, "x_long", "0123456789012345678901234567890123456789012345678"));
    size_t before = w.length;
    CHECK(!fnt_link_identify_add(&w, "x_fill", "01234567890123456789012345678901234567890"));   /* 49 bytes into 48 */
    CHECK(w.length == before);                               /* nothing written when it doesn't fit */
    CHECK(!fnt_link_identify_add(&w, "x_a", "2"));            /* a key appears at most once (section 8.1) */
    CHECK(!fnt_link_identify_add(&w, "x_b", ""));
    CHECK(w.length == before);
    CHECK(fnt_link_identify_add(&w, "x_ab", ""));             /* starts like x_a, but is another key */
}

static char *read_file(const char *path) {
    static char buf[64];
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    char *nl = strchr(buf, '\n');
    if (nl) *nl = '\0';
    return buf;
}

static void test_versions(void) {
    test_case = "versions";
    char *v = read_file(SPEC_VERSION_FILE);
    CHECK(v != NULL && strcmp(v, FNT_LINK_PROTOCOL_VERSION) == 0);
    v = read_file(LIBRARY_VERSION_FILE);
    CHECK(v != NULL && strcmp(v, FNT_LINK_LIBRARY_VERSION) == 0);
}

int main(void) {
    test_config();
    test_identify_add();
    test_versions();
    return test_result("test_api");
}
