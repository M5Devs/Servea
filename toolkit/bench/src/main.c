/*
 * servea-bench entry point: argument parsing and benchmark orchestration.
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

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>
#include <unistd.h>

static void print_usage(FILE *out)
{
    (void)fprintf(out,
                  "Usage: servea-bench [options]\n"
                  "\n"
                  "Measures real CPU, RAM, disk and network performance for a\n"
                  "Servea host. Values are benchmarked at runtime; no hardware\n"
                  "identification strings are trusted.\n"
                  "\n"
                  "Options:\n"
                  "  --json                Emit machine-readable JSON\n"
                  "  --skip-net            Skip the network benchmark (offline)\n"
                  "  --cpu-seconds N       CPU benchmark duration (default 2)\n"
                  "  --threads N           CPU threads (default: logical cores)\n"
                  "  --disk-mb N           Disk test size in MB, 0 disables (default 64)\n"
                  "  --disk-dir DIR        Directory for the temp file (default $TMPDIR or /tmp)\n"
                  "  --mem-probe-mb N      RAM allocation probe cap, 0 disables (default 256)\n"
                  "  --net-endpoint H[:P]  Network endpoint (default example.com:80)\n"
                  "  --net-host HOST       Network host (default example.com)\n"
                  "  --net-port PORT       Network port (default 80)\n"
                  "  --net-path PATH       HTTP path to download (default /)\n"
                  "  --net-timeout MS      Connect/read timeout in ms (default 5000)\n"
                  "  --version, -V         Print version and exit\n"
                  "  --help, -h            Print this help and exit\n");
}

void sb_config_defaults(sb_config *cfg)
{
    const char *tmp;

    memset(cfg, 0, sizeof(*cfg));
    cfg->json = false;
    cfg->skip_net = false;
    cfg->cpu_seconds = 2;
    cfg->threads = 0;
    cfg->disk_mb = 64;
    tmp = getenv("TMPDIR");
    sb_copy_str(cfg->disk_dir, sizeof(cfg->disk_dir),
                tmp != NULL && tmp[0] != '\0' ? tmp : "/tmp");
    cfg->mem_probe_mb = 256;
    sb_copy_str(cfg->net_host, sizeof(cfg->net_host), "example.com");
    sb_copy_str(cfg->net_port, sizeof(cfg->net_port), "80");
    sb_copy_str(cfg->net_path, sizeof(cfg->net_path), "/");
    cfg->net_timeout_ms = 5000;
}

static bool match_value(int argc, char **argv, int *index, const char *arg,
                        const char *name, const char **value_out)
{
    size_t name_len = strlen(name);

    if (strncmp(arg, name, name_len) != 0) {
        return false;
    }
    if (arg[name_len] == '=') {
        *value_out = arg + name_len + 1;
        return true;
    }
    if (arg[name_len] != '\0') {
        return false;
    }
    if (*index + 1 >= argc) {
        *value_out = NULL;
        return true;
    }
    *index += 1;
    *value_out = argv[*index];
    return true;
}

static int parse_args(int argc, char **argv, sb_config *cfg, bool *show_help,
                      bool *show_version)
{
    int i;

    for (i = 1; i < argc; i++) {
        const char *arg = argv[i];
        const char *value = NULL;

        if (strcmp(arg, "--json") == 0) {
            cfg->json = true;
            continue;
        }
        if (strcmp(arg, "--skip-net") == 0) {
            cfg->skip_net = true;
            continue;
        }
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            *show_help = true;
            return 0;
        }
        if (strcmp(arg, "--version") == 0 || strcmp(arg, "-V") == 0) {
            *show_version = true;
            return 0;
        }

        if (match_value(argc, argv, &i, arg, "--cpu-seconds", &value)) {
            long parsed;

            if (!sb_parse_long(value, 0, 3600, &parsed)) {
                (void)fprintf(stderr, "invalid --cpu-seconds\n");
                return 1;
            }
            cfg->cpu_seconds = (int)parsed;
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--threads", &value)) {
            long parsed;

            if (!sb_parse_long(value, 1, 256, &parsed)) {
                (void)fprintf(stderr, "invalid --threads\n");
                return 1;
            }
            cfg->threads = (int)parsed;
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--disk-mb", &value)) {
            long parsed;

            if (!sb_parse_long(value, 0, 1048576, &parsed)) {
                (void)fprintf(stderr, "invalid --disk-mb\n");
                return 1;
            }
            cfg->disk_mb = parsed;
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--disk-dir", &value)) {
            if (value == NULL || value[0] == '\0') {
                (void)fprintf(stderr, "invalid --disk-dir\n");
                return 1;
            }
            sb_copy_str(cfg->disk_dir, sizeof(cfg->disk_dir), value);
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--mem-probe-mb", &value)) {
            long parsed;

            if (!sb_parse_long(value, 0, 4096, &parsed)) {
                (void)fprintf(stderr, "invalid --mem-probe-mb\n");
                return 1;
            }
            cfg->mem_probe_mb = parsed;
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--net-endpoint", &value)) {
            if (value == NULL ||
                !sb_parse_endpoint(value, cfg->net_host,
                                   sizeof(cfg->net_host), cfg->net_port,
                                   sizeof(cfg->net_port))) {
                (void)fprintf(stderr, "invalid --net-endpoint\n");
                return 1;
            }
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--net-host", &value)) {
            if (value == NULL || value[0] == '\0') {
                (void)fprintf(stderr, "invalid --net-host\n");
                return 1;
            }
            sb_copy_str(cfg->net_host, sizeof(cfg->net_host), value);
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--net-port", &value)) {
            long parsed;

            if (!sb_parse_long(value, 1, 65535, &parsed)) {
                (void)fprintf(stderr, "invalid --net-port\n");
                return 1;
            }
            (void)snprintf(cfg->net_port, sizeof(cfg->net_port), "%ld", parsed);
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--net-path", &value)) {
            if (value == NULL || value[0] != '/') {
                (void)fprintf(stderr, "invalid --net-path\n");
                return 1;
            }
            sb_copy_str(cfg->net_path, sizeof(cfg->net_path), value);
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--net-timeout", &value)) {
            long parsed;

            if (!sb_parse_long(value, 100, 600000, &parsed)) {
                (void)fprintf(stderr, "invalid --net-timeout\n");
                return 1;
            }
            cfg->net_timeout_ms = (int)parsed;
            continue;
        }

        (void)fprintf(stderr, "unknown option: %s\n", arg);
        return 1;
    }
    return 0;
}

static void collect_identity(sb_results *results)
{
    struct utsname info;

    if (gethostname(results->hostname, sizeof(results->hostname)) != 0) {
        sb_copy_str(results->hostname, sizeof(results->hostname), "unknown");
    }
    results->hostname[sizeof(results->hostname) - 1] = '\0';
    if (uname(&info) == 0) {
        sb_copy_str(results->kernel, sizeof(results->kernel), info.release);
        sb_copy_str(results->arch, sizeof(results->arch), info.machine);
    } else {
        sb_copy_str(results->kernel, sizeof(results->kernel), "unknown");
        sb_copy_str(results->arch, sizeof(results->arch), "unknown");
    }
    sb_iso8601_now(results->timestamp, sizeof(results->timestamp));
}

int main(int argc, char **argv)
{
    sb_config cfg;
    sb_results results;
    bool show_help = false;
    bool show_version = false;

    (void)signal(SIGPIPE, SIG_IGN);
    sb_config_defaults(&cfg);
    if (parse_args(argc, argv, &cfg, &show_help, &show_version) != 0) {
        print_usage(stderr);
        return 1;
    }
    if (show_help) {
        print_usage(stdout);
        return 0;
    }
    if (show_version) {
        (void)printf("servea-bench %s\n", SB_VERSION);
        return 0;
    }

    memset(&results, 0, sizeof(results));
    collect_identity(&results);

    if (sb_run_ram(&cfg, &results.ram) != 0) {
        sb_results_add_error(&results, "ram: %s", results.ram.status.message);
    }
    if (sb_run_cpu(&cfg, &results.cpu) != 0) {
        sb_results_add_error(&results, "cpu: %s", results.cpu.status.message);
    }
    if (sb_run_disk(&cfg, &results.disk) != 0) {
        sb_results_add_error(&results, "disk: %s",
                             results.disk.status.message);
    }
    if (sb_run_net(&cfg, &results.net) != 0) {
        sb_results_add_error(&results, "network: %s",
                             results.net.status.message);
    }

    results.ok = results.ram.status.ok && results.cpu.status.ok &&
                 results.disk.status.ok && results.net.status.ok;

    if (cfg.json) {
        sb_json json;

        sb_json_init(&json);
        sb_render_json(&results, &json);
        if (!sb_json_ok(&json)) {
            (void)fprintf(stderr, "failed to build JSON output\n");
            sb_json_free(&json);
            return 1;
        }
        (void)printf("%s\n", sb_json_cstr(&json));
        sb_json_free(&json);
    } else {
        sb_render_human(&results, stdout);
    }

    return results.ok ? 0 : 2;
}
