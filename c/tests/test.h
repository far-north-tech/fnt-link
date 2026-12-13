/* A minimal test harness: CHECK records a failure and carries on; main returns test_result(). */
#ifndef FNT_LINK_TEST_H
#define FNT_LINK_TEST_H

#include <stdio.h>

static int test_failures = 0;
static const char *test_case = "";

#define CHECK(cond)                                                                                    \
    do {                                                                                               \
        if (!(cond)) {                                                                                 \
            test_failures++;                                                                           \
            fprintf(stderr, "%s:%d: [%s] check failed: %s\n", __FILE__, __LINE__, test_case, #cond); \
        }                                                                                              \
    } while (0)

static inline int test_result(const char *name) {
    if (test_failures) {
        fprintf(stderr, "%s: %d failure(s)\n", name, test_failures);
        return 1;
    }
    printf("%s: ok\n", name);
    return 0;
}

#endif
