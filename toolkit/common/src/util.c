/*
 * Small shared helpers for Servea toolkit binaries.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "servea_util.h"

#include <stdio.h>

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

double sb_now_sec(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0.0;
    }
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

double sb_safe_div(double numerator, double denominator)
{
    if (denominator <= 0.0) {
        return 0.0;
    }
    return numerator / denominator;
}

bool sb_parse_long(const char *text, long min_value, long max_value, long *out)
{
    char *end = NULL;
    long value;

    if (text == NULL || *text == '\0') {
        return false;
    }
    errno = 0;
    value = strtol(text, &end, 10);
    if (errno != 0 || end == text) {
        return false;
    }
    while (*end != '\0' && isspace((unsigned char)*end)) {
        end++;
    }
    if (*end != '\0') {
        return false;
    }
    if (value < min_value || value > max_value) {
        return false;
    }
    *out = value;
    return true;
}

bool sb_parse_double(const char *text, double min_value, double max_value,
                     double *out)
{
    char *end = NULL;
    double value;

    if (text == NULL || *text == '\0') {
        return false;
    }
    errno = 0;
    value = strtod(text, &end);
    if (errno != 0 || end == text) {
        return false;
    }
    while (*end != '\0' && isspace((unsigned char)*end)) {
        end++;
    }
    if (*end != '\0') {
        return false;
    }
    if (value < min_value || value > max_value) {
        return false;
    }
    *out = value;
    return true;
}

void sb_trim(char *text)
{
    size_t len;
    char *start;

    if (text == NULL) {
        return;
    }
    start = text;
    while (*start != '\0' && isspace((unsigned char)*start)) {
        start++;
    }
    if (start != text) {
        memmove(text, start, strlen(start) + 1);
    }
    len = strlen(text);
    while (len > 0 && isspace((unsigned char)text[len - 1])) {
        text[--len] = '\0';
    }
}

bool sb_parse_endpoint(const char *spec, char *host, size_t host_len,
                       char *port, size_t port_len)
{
    const char *colon;
    char work[512];
    char host_part[512];
    const char *port_part = "80";

    if (spec == NULL || host == NULL || port == NULL || host_len == 0 ||
        port_len == 0) {
        return false;
    }
    sb_copy_str(work, sizeof(work), spec);
    sb_trim(work);
    if (work[0] == '\0') {
        return false;
    }

    if (work[0] == '[') {
        char *close = strchr(work, ']');
        size_t inner;

        if (close == NULL) {
            return false;
        }
        inner = (size_t)(close - work - 1);
        if (inner == 0 || inner >= sizeof(host_part)) {
            return false;
        }
        memcpy(host_part, work + 1, inner);
        host_part[inner] = '\0';
        if (close[1] == ':') {
            port_part = close + 2;
        } else if (close[1] != '\0') {
            return false;
        }
    } else {
        colon = strchr(work, ':');
        if (colon != NULL && strchr(colon + 1, ':') == NULL) {
            size_t host_chars = (size_t)(colon - work);
            if (host_chars == 0 || host_chars >= sizeof(host_part)) {
                return false;
            }
            memcpy(host_part, work, host_chars);
            host_part[host_chars] = '\0';
            port_part = colon + 1;
        } else {
            sb_copy_str(host_part, sizeof(host_part), work);
        }
    }

    if (host_part[0] == '\0' || port_part[0] == '\0') {
        return false;
    }
    {
        char *end = NULL;
        long value;

        errno = 0;
        value = strtol(port_part, &end, 10);
        if (errno != 0 || end == port_part || *end != '\0' || value < 1 ||
            value > 65535) {
            return false;
        }
    }
    sb_copy_str(host, host_len, host_part);
    sb_copy_str(port, port_len, port_part);
    return true;
}

void sb_iso8601_now(char *out, size_t out_len)
{
    time_t now;
    struct tm tm_utc;

    if (out == NULL || out_len == 0) {
        return;
    }
    now = time(NULL);
    if (gmtime_r(&now, &tm_utc) == NULL ||
        strftime(out, out_len, "%Y-%m-%dT%H:%M:%SZ", &tm_utc) == 0) {
        out[0] = '\0';
    }
}

void sb_copy_str(char *dst, size_t dst_len, const char *src)
{
    if (dst == NULL || dst_len == 0) {
        return;
    }
    if (src == NULL) {
        src = "";
    }
    (void)snprintf(dst, dst_len, "%s", src);
}
