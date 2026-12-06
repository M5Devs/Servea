/*
 * Streaming JSON writer shared by Servea toolkit binaries.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "servea_json.h"

#include <stdio.h>
#include <stdint.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

static bool jgrow(sb_json *j, size_t need)
{
    size_t want;
    size_t cap;
    char *buf;

    if (j->failed) {
        return false;
    }
    want = j->len + need + 1;
    if (want <= j->cap) {
        return true;
    }
    cap = j->cap == 0 ? 1024 : j->cap;
    while (cap < want) {
        if (cap > SIZE_MAX / 2) {
            j->failed = true;
            return false;
        }
        cap *= 2;
    }
    buf = realloc(j->buf, cap);
    if (buf == NULL) {
        j->failed = true;
        return false;
    }
    j->buf = buf;
    j->cap = cap;
    return true;
}

static void jraw_n(sb_json *j, const char *text, size_t len)
{
    if (j->failed) {
        return;
    }
    if (!jgrow(j, len)) {
        return;
    }
    memcpy(j->buf + j->len, text, len);
    j->len += len;
    j->buf[j->len] = '\0';
}

static void jraw(sb_json *j, const char *text)
{
    jraw_n(j, text, strlen(text));
}

static void jpre(sb_json *j)
{
    if (j->failed) {
        return;
    }
    if (j->after_key) {
        j->after_key = false;
        return;
    }
    if (j->depth > 0) {
        if (j->need_comma[j->depth]) {
            jraw(j, ",");
        }
        j->need_comma[j->depth] = true;
    }
}

static void jstr_body(sb_json *j, const char *value)
{
    const unsigned char *p;

    jraw(j, "\"");
    for (p = (const unsigned char *)value; *p != '\0'; p++) {
        switch (*p) {
        case '"':
            jraw(j, "\\\"");
            break;
        case '\\':
            jraw(j, "\\\\");
            break;
        case '\b':
            jraw(j, "\\b");
            break;
        case '\f':
            jraw(j, "\\f");
            break;
        case '\n':
            jraw(j, "\\n");
            break;
        case '\r':
            jraw(j, "\\r");
            break;
        case '\t':
            jraw(j, "\\t");
            break;
        default:
            if (*p < 0x20) {
                char esc[7];
                (void)snprintf(esc, sizeof(esc), "\\u%04x", (unsigned int)*p);
                jraw(j, esc);
            } else {
                jraw_n(j, (const char *)p, 1);
            }
            break;
        }
    }
    jraw(j, "\"");
}

void sb_json_init(sb_json *j)
{
    memset(j, 0, sizeof(*j));
    j->depth = 0;
    j->after_key = false;
    j->failed = false;
}

void sb_json_free(sb_json *j)
{
    free(j->buf);
    memset(j, 0, sizeof(*j));
}

bool sb_json_ok(const sb_json *j)
{
    return !j->failed;
}

const char *sb_json_cstr(const sb_json *j)
{
    return j->buf == NULL ? "" : j->buf;
}

void sb_json_obj_open(sb_json *j)
{
    jpre(j);
    if (j->failed) {
        return;
    }
    if (j->depth + 1 >= SB_JSON_MAX_DEPTH) {
        j->failed = true;
        return;
    }
    jraw(j, "{");
    j->depth++;
    j->need_comma[j->depth] = false;
    j->after_key = false;
}

void sb_json_obj_close(sb_json *j)
{
    if (j->failed) {
        return;
    }
    if (j->depth <= 0) {
        j->failed = true;
        return;
    }
    j->depth--;
    jraw(j, "}");
    j->after_key = false;
}

void sb_json_arr_open(sb_json *j)
{
    jpre(j);
    if (j->failed) {
        return;
    }
    if (j->depth + 1 >= SB_JSON_MAX_DEPTH) {
        j->failed = true;
        return;
    }
    jraw(j, "[");
    j->depth++;
    j->need_comma[j->depth] = false;
    j->after_key = false;
}

void sb_json_arr_close(sb_json *j)
{
    if (j->failed) {
        return;
    }
    if (j->depth <= 0) {
        j->failed = true;
        return;
    }
    j->depth--;
    jraw(j, "]");
    j->after_key = false;
}

void sb_json_key(sb_json *j, const char *key)
{
    if (j->failed) {
        return;
    }
    if (j->depth <= 0 || j->after_key) {
        j->failed = true;
        return;
    }
    if (j->need_comma[j->depth]) {
        jraw(j, ",");
    }
    j->need_comma[j->depth] = true;
    jstr_body(j, key == NULL ? "" : key);
    jraw(j, ":");
    j->after_key = true;
}

void sb_json_str(sb_json *j, const char *value)
{
    jpre(j);
    if (j->failed) {
        return;
    }
    if (value == NULL) {
        jraw(j, "null");
        return;
    }
    jstr_body(j, value);
}

void sb_json_int(sb_json *j, long long value)
{
    char tmp[32];

    jpre(j);
    if (j->failed) {
        return;
    }
    (void)snprintf(tmp, sizeof(tmp), "%lld", value);
    jraw(j, tmp);
}

void sb_json_uint(sb_json *j, unsigned long long value)
{
    char tmp[32];

    jpre(j);
    if (j->failed) {
        return;
    }
    (void)snprintf(tmp, sizeof(tmp), "%llu", value);
    jraw(j, tmp);
}

void sb_json_double(sb_json *j, double value)
{
    char tmp[64];

    jpre(j);
    if (j->failed) {
        return;
    }
    if (!isfinite(value)) {
        jraw(j, "null");
        return;
    }
    if (value == 0.0) {
        jraw(j, "0");
        return;
    }
    (void)snprintf(tmp, sizeof(tmp), "%.10g", value);
    jraw(j, tmp);
}

void sb_json_bool(sb_json *j, bool value)
{
    jpre(j);
    if (j->failed) {
        return;
    }
    jraw(j, value ? "true" : "false");
}

void sb_json_null(sb_json *j)
{
    jpre(j);
    if (j->failed) {
        return;
    }
    jraw(j, "null");
}

void sb_json_kv_str(sb_json *j, const char *key, const char *value)
{
    sb_json_key(j, key);
    sb_json_str(j, value);
}

void sb_json_kv_int(sb_json *j, const char *key, long long value)
{
    sb_json_key(j, key);
    sb_json_int(j, value);
}

void sb_json_kv_uint(sb_json *j, const char *key, unsigned long long value)
{
    sb_json_key(j, key);
    sb_json_uint(j, value);
}

void sb_json_kv_double(sb_json *j, const char *key, double value)
{
    sb_json_key(j, key);
    sb_json_double(j, value);
}

void sb_json_kv_bool(sb_json *j, const char *key, bool value)
{
    sb_json_key(j, key);
    sb_json_bool(j, value);
}
