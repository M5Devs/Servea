/*
 * Human and JSON rendering for servea-bench.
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

#include <stdarg.h>
#include <string.h>

static void add_status(sb_json *json, const sb_status *status)
{
    sb_json_kv_bool(json, "ok", status->ok);
    sb_json_key(json, "error");
    if (status->ok || status->message[0] == '\0') {
        sb_json_null(json);
    } else {
        sb_json_str(json, status->message);
    }
}

void sb_results_add_error(sb_results *results, const char *fmt, ...)
{
    va_list args;

    if (results->error_count >= SB_MAX_ERRORS) {
        return;
    }
    va_start(args, fmt);
    (void)vsnprintf(results->errors[results->error_count], SB_ERR_LEN, fmt,
                    args);
    va_end(args);
    results->error_count++;
}

void sb_render_json(const sb_results *results, sb_json *json)
{
    int i;

    sb_json_obj_open(json);
    sb_json_kv_str(json, "schema", SB_SCHEMA_ID);
    sb_json_kv_str(json, "version", SB_VERSION);
    sb_json_kv_str(json, "timestamp", results->timestamp);
    sb_json_kv_str(json, "hostname", results->hostname);
    sb_json_kv_str(json, "kernel", results->kernel);
    sb_json_kv_str(json, "arch", results->arch);
    sb_json_kv_bool(json, "ok", results->ok);

    sb_json_key(json, "cpu");
    sb_json_obj_open(json);
    sb_json_kv_bool(json, "ran", results->cpu.ran);
    add_status(json, &results->cpu.status);
    sb_json_kv_int(json, "logical_cores", results->cpu.logical_cores);
    sb_json_key(json, "physical_cores");
    if (results->cpu.physical_cores > 0) {
        sb_json_int(json, results->cpu.physical_cores);
    } else {
        sb_json_null(json);
    }
    sb_json_kv_int(json, "threads", results->cpu.threads);
    sb_json_kv_str(json, "model", results->cpu.model);
    sb_json_kv_double(json, "duration_s", results->cpu.duration_s);
    sb_json_kv_uint(json, "iterations", results->cpu.iterations);
    sb_json_kv_double(json, "ops_per_sec", results->cpu.ops_per_sec);
    sb_json_kv_double(json, "score_mops", results->cpu.score_mops);
    sb_json_kv_uint(json, "checksum", results->cpu.checksum);
    sb_json_obj_close(json);

    sb_json_key(json, "ram");
    sb_json_obj_open(json);
    sb_json_kv_bool(json, "ran", results->ram.ran);
    add_status(json, &results->ram.status);
    sb_json_kv_int(json, "total_mb", results->ram.total_mb);
    sb_json_kv_int(json, "available_mb", results->ram.available_mb);
    sb_json_kv_int(json, "free_mb", results->ram.free_mb);
    sb_json_key(json, "allocatable_mb");
    if (results->ram.allocatable_mb >= 0) {
        sb_json_int(json, results->ram.allocatable_mb);
    } else {
        sb_json_null(json);
    }
    sb_json_key(json, "cgroup_limit_mb");
    if (results->ram.cgroup_limit_mb >= 0) {
        sb_json_int(json, results->ram.cgroup_limit_mb);
    } else {
        sb_json_null(json);
    }
    sb_json_obj_close(json);

    sb_json_key(json, "disk");
    sb_json_obj_open(json);
    sb_json_kv_bool(json, "ran", results->disk.ran);
    sb_json_kv_bool(json, "skipped", results->disk.skipped);
    add_status(json, &results->disk.status);
    sb_json_kv_str(json, "dir", results->disk.dir);
    sb_json_kv_int(json, "size_mb", results->disk.size_mb);
    sb_json_kv_bool(json, "fsync", results->disk.fsync_used);
    sb_json_kv_bool(json, "verified", results->disk.verified);
    sb_json_kv_double(json, "write_mb_s", results->disk.write_mb_s);
    sb_json_kv_double(json, "read_mb_s", results->disk.read_mb_s);
    sb_json_kv_uint(json, "bytes", results->disk.bytes);
    sb_json_kv_uint(json, "checksum", results->disk.checksum);
    sb_json_obj_close(json);

    sb_json_key(json, "network");
    sb_json_obj_open(json);
    sb_json_kv_bool(json, "ran", results->net.ran);
    sb_json_kv_bool(json, "skipped", results->net.skipped);
    add_status(json, &results->net.status);
    sb_json_kv_str(json, "host", results->net.host);
    sb_json_kv_str(json, "port", results->net.port);
    sb_json_kv_str(json, "path", results->net.path);
    sb_json_kv_double(json, "latency_ms", results->net.latency_ms);
    sb_json_kv_double(json, "download_mbps", results->net.download_mbps);
    sb_json_kv_uint(json, "bytes", results->net.bytes);
    sb_json_kv_int(json, "http_status", results->net.http_status);
    sb_json_obj_close(json);

    sb_json_key(json, "errors");
    sb_json_arr_open(json);
    for (i = 0; i < results->error_count; i++) {
        sb_json_str(json, results->errors[i]);
    }
    sb_json_arr_close(json);

    sb_json_obj_close(json);
}

static void print_section_error(const sb_status *status)
{
    if (!status->ok && status->message[0] != '\0') {
        (void)printf("  error: %s\n", status->message);
    }
}

void sb_render_human(const sb_results *results, FILE *out)
{
    const sb_cpu_result *cpu = &results->cpu;
    const sb_ram_result *ram = &results->ram;
    const sb_disk_result *disk = &results->disk;
    const sb_net_result *net = &results->net;
    int i;

    (void)fprintf(out, "Servea Bench v%s\n", SB_VERSION);
    (void)fprintf(out, "host: %s  kernel: %s  arch: %s\n", results->hostname,
                  results->kernel, results->arch);
    (void)fprintf(out, "time: %s\n\n", results->timestamp);

    (void)fprintf(out, "CPU\n");
    if (!cpu->ran) {
        (void)fprintf(out, "  skipped\n");
    } else {
        if (cpu->physical_cores > 0) {
            (void)fprintf(out, "  cores: %ld logical / %ld physical\n",
                          cpu->logical_cores, cpu->physical_cores);
        } else {
            (void)fprintf(out, "  cores: %ld logical\n", cpu->logical_cores);
        }
        if (cpu->model[0] != '\0') {
            (void)fprintf(out, "  model: %s\n", cpu->model);
        }
        (void)fprintf(out,
                      "  score: %.1f Mops/s  threads: %d  duration: %.2f s\n",
                      cpu->score_mops, cpu->threads, cpu->duration_s);
    }
    print_section_error(&cpu->status);

    (void)fprintf(out, "RAM\n");
    (void)fprintf(out,
                  "  total: %ld MB  available: %ld MB  free: %ld MB\n",
                  ram->total_mb, ram->available_mb, ram->free_mb);
    if (ram->allocatable_mb >= 0) {
        (void)fprintf(out, "  allocatable: %ld MB\n", ram->allocatable_mb);
    }
    if (ram->cgroup_limit_mb >= 0) {
        (void)fprintf(out, "  cgroup limit: %ld MB\n", ram->cgroup_limit_mb);
    }
    print_section_error(&ram->status);

    (void)fprintf(out, "Disk\n");
    if (disk->skipped) {
        (void)fprintf(out, "  skipped\n");
    } else if (!disk->ran) {
        (void)fprintf(out, "  not run\n");
    } else {
        (void)fprintf(out,
                      "  dir: %s  size: %ld MB  fsync: %s  verified: %s\n",
                      disk->dir, disk->size_mb,
                      disk->fsync_used ? "yes" : "no",
                      disk->verified ? "yes" : "no");
        (void)fprintf(out, "  write: %.1f MB/s  read: %.1f MB/s\n",
                      disk->write_mb_s, disk->read_mb_s);
    }
    print_section_error(&disk->status);

    (void)fprintf(out, "Network\n");
    if (net->skipped) {
        (void)fprintf(out, "  skipped\n");
    } else if (!net->ran) {
        (void)fprintf(out, "  not run\n");
    } else {
        (void)fprintf(out, "  endpoint: %s:%s%s\n", net->host, net->port,
                      net->path);
        (void)fprintf(out, "  latency: %.2f ms  download: %.2f Mbps\n",
                      net->latency_ms, net->download_mbps);
        if (net->http_status > 0) {
            (void)fprintf(out, "  http: %d  bytes: %llu\n", net->http_status,
                          net->bytes);
        }
    }
    print_section_error(&net->status);

    if (results->error_count > 0) {
        (void)fprintf(out, "\nErrors\n");
        for (i = 0; i < results->error_count; i++) {
            (void)fprintf(out, "  - %s\n", results->errors[i]);
        }
    }
    (void)fprintf(out, "\nresult: %s\n", results->ok ? "OK" : "INCOMPLETE");
}
