/*
 * Unit tests for shared helpers.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "servea_bench.h"

#include <stdio.h>
#include <string.h>

static int g_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            (void)fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__,     \
                          __LINE__, #cond);                                  \
            g_failures++;                                                    \
        }                                                                    \
    } while (0)

#define CHECK_STR(actual, expected)                                          \
    do {                                                                     \
        const char *a_ = (actual);                                           \
        const char *e_ = (expected);                                         \
        if (strcmp(a_, e_) != 0) {                                           \
            (void)fprintf(stderr,                                            \
                          "%s:%d: expected \"%s\" but got \"%s\"\n",         \
                          __FILE__, __LINE__, e_, a_);                       \
            g_failures++;                                                    \
        }                                                                    \
    } while (0)

static void test_parse_long(void)
{
    long value = 0;

    CHECK(sb_parse_long("42", 0, 100, &value));
    CHECK(value == 42);
    CHECK(sb_parse_long("  7 ", 0, 100, &value));
    CHECK(value == 7);
    CHECK(!sb_parse_long("", 0, 100, &value));
    CHECK(!sb_parse_long("abc", 0, 100, &value));
    CHECK(!sb_parse_long("12x", 0, 100, &value));
    CHECK(!sb_parse_long("101", 0, 100, &value));
    CHECK(!sb_parse_long("-1", 0, 100, &value));
}

static void test_parse_endpoint(void)
{
    char host[256];
    char port[16];

    CHECK(sb_parse_endpoint("example.com", host, sizeof(host), port,
                            sizeof(port)));
    CHECK_STR(host, "example.com");
    CHECK_STR(port, "80");

    CHECK(sb_parse_endpoint("example.com:8080", host, sizeof(host), port,
                            sizeof(port)));
    CHECK_STR(host, "example.com");
    CHECK_STR(port, "8080");

    CHECK(sb_parse_endpoint("[::1]:443", host, sizeof(host), port,
                            sizeof(port)));
    CHECK_STR(host, "::1");
    CHECK_STR(port, "443");

    CHECK(sb_parse_endpoint("[2001:db8::1]", host, sizeof(host), port,
                            sizeof(port)));
    CHECK_STR(host, "2001:db8::1");
    CHECK_STR(port, "80");

    CHECK(sb_parse_endpoint("2001:db8::1", host, sizeof(host), port,
                            sizeof(port)));
    CHECK_STR(host, "2001:db8::1");
    CHECK_STR(port, "80");

    CHECK(!sb_parse_endpoint("", host, sizeof(host), port, sizeof(port)));
    CHECK(!sb_parse_endpoint("host:0", host, sizeof(host), port, sizeof(port)));
    CHECK(!sb_parse_endpoint("host:70000", host, sizeof(host), port,
                             sizeof(port)));
    CHECK(!sb_parse_endpoint("host:abc", host, sizeof(host), port,
                             sizeof(port)));
    CHECK(!sb_parse_endpoint("[::1", host, sizeof(host), port, sizeof(port)));
}

static void test_safe_div(void)
{
    CHECK(sb_safe_div(10.0, 2.0) == 5.0);
    CHECK(sb_safe_div(10.0, 0.0) == 0.0);
    CHECK(sb_safe_div(10.0, -1.0) == 0.0);
}

static void test_trim(void)
{
    char text[32];

    sb_copy_str(text, sizeof(text), "  hello  ");
    sb_trim(text);
    CHECK_STR(text, "hello");

    sb_copy_str(text, sizeof(text), "   ");
    sb_trim(text);
    CHECK_STR(text, "");

    sb_copy_str(text, sizeof(text), "no-trim");
    sb_trim(text);
    CHECK_STR(text, "no-trim");
}

static void test_copy_str(void)
{
    char small[4];

    sb_copy_str(small, sizeof(small), "abcdef");
    CHECK_STR(small, "abc");
    sb_copy_str(small, sizeof(small), NULL);
    CHECK_STR(small, "");
}

static void test_iso8601(void)
{
    char stamp[32];
    size_t len;

    sb_iso8601_now(stamp, sizeof(stamp));
    len = strlen(stamp);
    CHECK(len == 20);
    CHECK(stamp[4] == '-');
    CHECK(stamp[10] == 'T');
    CHECK(stamp[19] == 'Z');
}

int main(void)
{
    test_parse_long();
    test_parse_endpoint();
    test_safe_div();
    test_trim();
    test_copy_str();
    test_iso8601();

    if (g_failures != 0) {
        (void)fprintf(stderr, "test_util: %d failure(s)\n", g_failures);
        return 1;
    }
    (void)printf("test_util: all checks passed\n");
    return 0;
}
