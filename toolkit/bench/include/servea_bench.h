/*
 * servea-bench - hardware verification benchmark for Servea hosts.
 *
 * All values are measured at runtime; nothing is read from static
 * identification strings that a spoofed VM could forge.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SERVEA_BENCH_H
#define SERVEA_BENCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define SB_SCHEMA_ID "servea.bench.v1"
#define SB_VERSION "0.1.0"

#define SB_MAX_ERRORS 8
#define SB_ERR_LEN 256

/* ------------------------------------------------------------------ */
/* Minimal streaming JSON writer (no external dependencies).          */
/* ------------------------------------------------------------------ */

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

/* ------------------------------------------------------------------ */
/* Utilities                                                          */
/* ------------------------------------------------------------------ */

double sb_now_sec(void);
double sb_safe_div(double numerator, double denominator);
bool sb_parse_long(const char *text, long min_value, long max_value, long *out);
bool sb_parse_endpoint(const char *spec, char *host, size_t host_len,
                       char *port, size_t port_len);
void sb_trim(char *text);
void sb_iso8601_now(char *out, size_t out_len);
void sb_copy_str(char *dst, size_t dst_len, const char *src);

/* ------------------------------------------------------------------ */
/* Results                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    bool ok;
    char message[SB_ERR_LEN];
} sb_status;

typedef struct {
    bool ran;
    long logical_cores;
    long physical_cores;
    int threads;
    char model[128];
    double duration_s;
    double score_mops;
    double ops_per_sec;
    unsigned long long iterations;
    unsigned long long checksum;
    sb_status status;
} sb_cpu_result;

typedef struct {
    bool ran;
    long total_mb;
    long available_mb;
    long free_mb;
    long allocatable_mb; /* -1 when the allocation probe is disabled */
    long cgroup_limit_mb; /* -1 when no cgroup limit is visible */
    sb_status status;
} sb_ram_result;

typedef struct {
    bool ran;
    bool skipped;
    char dir[512];
    long size_mb;
    bool fsync_used;
    bool verified;
    double write_mb_s;
    double read_mb_s;
    unsigned long long bytes;
    unsigned long long checksum;
    sb_status status;
} sb_disk_result;

typedef struct {
    bool ran;
    bool skipped;
    char host[256];
    char port[16];
    char path[512];
    double latency_ms;
    double download_mbps;
    unsigned long long bytes;
    int http_status;
    sb_status status;
} sb_net_result;

typedef struct {
    char hostname[256];
    char kernel[64];
    char arch[64];
    char timestamp[32];
    sb_cpu_result cpu;
    sb_ram_result ram;
    sb_disk_result disk;
    sb_net_result net;
    char errors[SB_MAX_ERRORS][SB_ERR_LEN];
    int error_count;
    bool ok;
} sb_results;

/* ------------------------------------------------------------------ */
/* Configuration                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    bool json;
    bool skip_net;
    int cpu_seconds;
    int threads; /* 0 = auto */
    long disk_mb;
    char disk_dir[512];
    long mem_probe_mb;
    char net_host[256];
    char net_port[16];
    char net_path[512];
    int net_timeout_ms;
} sb_config;

void sb_config_defaults(sb_config *cfg);

/* ------------------------------------------------------------------ */
/* Benchmarks                                                         */
/* ------------------------------------------------------------------ */

int sb_run_cpu(const sb_config *cfg, sb_cpu_result *out);
int sb_run_ram(const sb_config *cfg, sb_ram_result *out);
int sb_run_disk(const sb_config *cfg, sb_disk_result *out);
int sb_run_net(const sb_config *cfg, sb_net_result *out);

/* ------------------------------------------------------------------ */
/* Reporting                                                          */
/* ------------------------------------------------------------------ */

void sb_results_add_error(sb_results *results, const char *fmt, ...);
void sb_render_json(const sb_results *results, sb_json *json);
void sb_render_human(const sb_results *results, FILE *out);

#endif /* SERVEA_BENCH_H */
