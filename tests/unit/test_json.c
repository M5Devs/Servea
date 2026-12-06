/*
 * Unit tests for the JSON writer.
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

#include <math.h>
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

static void test_empty_object(void)
{
    sb_json json;

    sb_json_init(&json);
    sb_json_obj_open(&json);
    sb_json_obj_close(&json);
    CHECK(sb_json_ok(&json));
    CHECK_STR(sb_json_cstr(&json), "{}");
    sb_json_free(&json);
}

static void test_scalars(void)
{
    sb_json json;

    sb_json_init(&json);
    sb_json_obj_open(&json);
    sb_json_kv_int(&json, "a", 42);
    sb_json_kv_str(&json, "b", "hi");
    sb_json_kv_bool(&json, "c", true);
    sb_json_kv_bool(&json, "d", false);
    sb_json_key(&json, "e");
    sb_json_null(&json);
    sb_json_obj_close(&json);
    CHECK(sb_json_ok(&json));
    CHECK_STR(sb_json_cstr(&json),
              "{\"a\":42,\"b\":\"hi\",\"c\":true,\"d\":false,\"e\":null}");
    sb_json_free(&json);
}

static void test_escaping(void)
{
    sb_json json;

    sb_json_init(&json);
    sb_json_str(&json, "a\"b\\c\n\t\001");
    CHECK(sb_json_ok(&json));
    CHECK_STR(sb_json_cstr(&json), "\"a\\\"b\\\\c\\n\\t\\u0001\"");
    sb_json_free(&json);

    sb_json_init(&json);
    sb_json_str(&json, NULL);
    CHECK_STR(sb_json_cstr(&json), "null");
    sb_json_free(&json);
}

static void test_arrays_and_nesting(void)
{
    sb_json json;

    sb_json_init(&json);
    sb_json_obj_open(&json);
    sb_json_key(&json, "x");
    sb_json_arr_open(&json);
    sb_json_int(&json, 1);
    sb_json_obj_open(&json);
    sb_json_kv_str(&json, "y", "z");
    sb_json_obj_close(&json);
    sb_json_arr_close(&json);
    sb_json_obj_close(&json);
    CHECK(sb_json_ok(&json));
    CHECK_STR(sb_json_cstr(&json), "{\"x\":[1,{\"y\":\"z\"}]}");
    sb_json_free(&json);
}

static void test_numbers(void)
{
    sb_json json;

    sb_json_init(&json);
    sb_json_arr_open(&json);
    sb_json_double(&json, 1.5);
    sb_json_double(&json, 0.0);
    sb_json_double(&json, -0.0);
    sb_json_double(&json, 1000000000.0);
    sb_json_double(&json, NAN);
    sb_json_double(&json, INFINITY);
    sb_json_arr_close(&json);
    CHECK(sb_json_ok(&json));
    CHECK_STR(sb_json_cstr(&json), "[1.5,0,0,1000000000,null,null]");
    sb_json_free(&json);
}

static void test_growth(void)
{
    sb_json json;
    int i;
    size_t len;

    sb_json_init(&json);
    sb_json_arr_open(&json);
    for (i = 0; i < 2000; i++) {
        sb_json_int(&json, i);
    }
    sb_json_arr_close(&json);
    CHECK(sb_json_ok(&json));
    len = strlen(sb_json_cstr(&json));
    CHECK(len > 4000);
    CHECK(sb_json_cstr(&json)[0] == '[');
    CHECK(sb_json_cstr(&json)[len - 1] == ']');
    sb_json_free(&json);
}

static void test_depth_limit(void)
{
    sb_json json;
    int i;

    sb_json_init(&json);
    for (i = 0; i < SB_JSON_MAX_DEPTH + 4; i++) {
        sb_json_arr_open(&json);
    }
    CHECK(!sb_json_ok(&json));
    sb_json_free(&json);
}

int main(void)
{
    test_empty_object();
    test_scalars();
    test_escaping();
    test_arrays_and_nesting();
    test_numbers();
    test_growth();
    test_depth_limit();

    if (g_failures != 0) {
        (void)fprintf(stderr, "test_json: %d failure(s)\n", g_failures);
        return 1;
    }
    (void)printf("test_json: all checks passed\n");
    return 0;
}
