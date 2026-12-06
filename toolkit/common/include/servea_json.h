/*
 * Minimal streaming JSON writer shared by Servea toolkit binaries.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SERVEA_JSON_H
#define SERVEA_JSON_H

#include <stdbool.h>
#include <stddef.h>

#define SB_JSON_MAX_DEPTH 32

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
    int depth;
    bool need_comma[SB_JSON_MAX_DEPTH];
    bool after_key;
    bool failed;
} sb_json;

void sb_json_init(sb_json *j);
void sb_json_free(sb_json *j);
bool sb_json_ok(const sb_json *j);
const char *sb_json_cstr(const sb_json *j);

void sb_json_obj_open(sb_json *j);
void sb_json_obj_close(sb_json *j);
void sb_json_arr_open(sb_json *j);
void sb_json_arr_close(sb_json *j);
void sb_json_key(sb_json *j, const char *key);
void sb_json_str(sb_json *j, const char *value);
void sb_json_int(sb_json *j, long long value);
void sb_json_uint(sb_json *j, unsigned long long value);
void sb_json_double(sb_json *j, double value);
void sb_json_bool(sb_json *j, bool value);
void sb_json_null(sb_json *j);

void sb_json_kv_str(sb_json *j, const char *key, const char *value);
void sb_json_kv_int(sb_json *j, const char *key, long long value);
void sb_json_kv_uint(sb_json *j, const char *key, unsigned long long value);
void sb_json_kv_double(sb_json *j, const char *key, double value);
void sb_json_kv_bool(sb_json *j, const char *key, bool value);

#endif /* SERVEA_JSON_H */
