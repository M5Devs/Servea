/*
 * Small shared helpers for Servea toolkit binaries.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SERVEA_UTIL_H
#define SERVEA_UTIL_H

#include <stdbool.h>
#include <stddef.h>

double sb_now_sec(void);
double sb_safe_div(double numerator, double denominator);
bool sb_parse_long(const char *text, long min_value, long max_value, long *out);
bool sb_parse_double(const char *text, double min_value, double max_value,
                     double *out);
bool sb_parse_endpoint(const char *spec, char *host, size_t host_len,
                       char *port, size_t port_len);
void sb_trim(char *text);
void sb_iso8601_now(char *out, size_t out_len);
void sb_copy_str(char *dst, size_t dst_len, const char *src);

#endif /* SERVEA_UTIL_H */
