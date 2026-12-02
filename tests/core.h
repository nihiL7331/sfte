/*
    Basic test utilities based off of nihiL7331/bonsai-c.

    Covers deferred assertion, colored output, general unit test structure helpers.
*/

#pragma once

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#define ISATTY_STDOUT() _isatty(_fileno(stdout))
#else /* !defined(_WIN32) */
#include <unistd.h>
#define ISATTY_STDOUT() isatty(STDOUT_FILENO)
#endif /* !defined(_WIN32) */

static uint32_t s_tests_run = 0;
static uint32_t s_tests_failed = 0;

#define TEST_CASE_SCOPE_LEN 20
#define TEST_CASE_DESC_LEN 50

static inline int _use_color(void) {
    static int cached = -1;
    if (cached < 0) {
        const char *no_color = getenv("NO_COLOR");
        cached = ISATTY_STDOUT() && !(no_color && *no_color);
    }
    return cached;
}

#define TC(code) (_use_color() ? (code) : "")
#define LOG_CLR_RST "\033[0m"
#define LOG_CLR_RED "\033[1;31m"
#define LOG_CLR_GRN "\033[1;32m"
#define LOG_CLR_YLW "\033[1;33m"

#define TEST_END()                                                                                 \
    do {                                                                                           \
        printf("%" PRIu32 " tests, %" PRIu32 " failed\n", s_tests_run, s_tests_failed);            \
        if (s_tests_failed)                                                                        \
            printf("%sfail%s\n\n", TC(LOG_CLR_RED), TC(LOG_CLR_RST));                              \
        else                                                                                       \
            printf("%spass%s\n\n", TC(LOG_CLR_GRN), TC(LOG_CLR_RST));                              \
        return s_tests_failed ? 1 : 0;                                                             \
    } while (0)

#define TEST_CASE(scope, desc)                                                                     \
    do {                                                                                           \
        printf("\t%s:%*s %-*s... ", (scope), TEST_CASE_SCOPE_LEN - (int)strlen(scope), "",         \
               TEST_CASE_DESC_LEN, (desc));                                                        \
        fflush(stdout);                                                                            \
        s_tests_run++;                                                                             \
        bool _ok = true;

#define TEST_ASSERT(cond, ...)                                                                     \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            if (_ok) {                                                                             \
                printf("%sfail%s\n", TC(LOG_CLR_RED), TC(LOG_CLR_RST));                            \
                _ok = false;                                                                       \
                s_tests_failed++;                                                                  \
            }                                                                                      \
            printf("\t%s-> %s:%d: (%s)%s ", TC(LOG_CLR_RED), __FILE__, __LINE__, #cond,            \
                   TC(LOG_CLR_RST));                                                               \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
    } while (0)

#define TEST_CASE_END()                                                                            \
    if (_ok) printf("%sok%s\n", TC(LOG_CLR_GRN), TC(LOG_CLR_RST));                                 \
    }                                                                                              \
    while (0)
