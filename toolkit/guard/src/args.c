/*
 * servea-guard command line handling.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "servea_guard.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

void sg_config_defaults(sg_config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->json = false;
    cfg->dry_run = false;
    cfg->block_mining_ports = false;
    cfg->group_mode = true;
    cfg->group_set = false;
    cfg->interval_ms = 1000;
    cfg->cpu_threshold = 95.0;
    cfg->sustained_sec = 300.0;
    cfg->grace_ms = 500;
    cfg->pid = 0;
    cfg->command_index = 0;
    cfg->rlimit_as_mb = 0;
    cfg->rlimit_nproc = 0;
    cfg->rlimit_cpu_sec = 0;
}

void sg_print_usage(FILE *out)
{
    (void)fprintf(
        out,
        "Usage:\n"
        "  servea-guard [options] -- <command> [args...]\n"
        "  servea-guard [options] --pid <pid>\n"
        "\n"
        "Supervises a workload, samples CPU/RSS telemetry, and terminates\n"
        "sustained CPU abuse (for example crypto miners) while allowing short\n"
        "legitimate bursts.\n"
        "\n"
        "Options:\n"
        "  --pid N                Attach to an existing process instead of launching\n"
        "  --interval-ms N        Telemetry sample interval (default 1000)\n"
        "  --cpu-threshold PCT    Sustained CPU threshold percentage (default 95.0)\n"
        "  --sustained-sec SEC    Time above threshold before enforcement (default 300)\n"
        "  --grace-ms N           Wait between SIGTERM and SIGKILL (default 500)\n"
        "  --dry-run              Report violations without sending signals\n"
        "  --block-mining-ports   Kill workloads connected to Stratum mining ports\n"
        "  --group                Monitor/signal the whole process group\n"
        "  --no-group             Monitor/signal only the target process\n"
        "  --rlimit-as-mb N       Apply RLIMIT_AS to the launched command\n"
        "  --rlimit-nproc N       Apply RLIMIT_NPROC to the launched command\n"
        "  --rlimit-cpu-sec N     Apply RLIMIT_CPU to the launched command\n"
        "  --json                 Emit newline-delimited JSON (schema "
        "\"" SG_SCHEMA_ID "\")\n"
        "  --version, -V          Print version and exit\n"
        "  --help, -h             Print this help and exit\n"
        "\n"
        "Exit codes:\n"
        "  0  supervised process exited on its own\n"
        "  1  invalid arguments or setup error\n"
        "  2  terminated by servea-guard for abuse or policy violation\n");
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

static sg_args_result arg_error(char *err, size_t err_len, const char *option)
{
    if (err != NULL && err_len > 0) {
        (void)snprintf(err, err_len, "invalid or missing value for %s", option);
    }
    return SG_ARGS_ERROR;
}

sg_args_result sg_parse_args(int argc, char **argv, sg_config *cfg,
                             char *err, size_t err_len)
{
    int i;

    if (err != NULL && err_len > 0) {
        err[0] = '\0';
    }
    for (i = 1; i < argc; i++) {
        const char *arg = argv[i];
        const char *value = NULL;

        if (strcmp(arg, "--") == 0) {
            if (i + 1 >= argc) {
                if (err != NULL && err_len > 0) {
                    (void)snprintf(err, err_len,
                                   "missing command after --");
                }
                return SG_ARGS_ERROR;
            }
            cfg->command_index = i + 1;
            break;
        }
        if (arg[0] != '-' || arg[1] == '\0') {
            cfg->command_index = i;
            break;
        }
        if (strcmp(arg, "--json") == 0) {
            cfg->json = true;
            continue;
        }
        if (strcmp(arg, "--dry-run") == 0) {
            cfg->dry_run = true;
            continue;
        }
        if (strcmp(arg, "--block-mining-ports") == 0) {
            cfg->block_mining_ports = true;
            continue;
        }
        if (strcmp(arg, "--group") == 0) {
            cfg->group_mode = true;
            cfg->group_set = true;
            continue;
        }
        if (strcmp(arg, "--no-group") == 0) {
            cfg->group_mode = false;
            cfg->group_set = true;
            continue;
        }
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            return SG_ARGS_HELP;
        }
        if (strcmp(arg, "--version") == 0 || strcmp(arg, "-V") == 0) {
            return SG_ARGS_VERSION;
        }

        if (match_value(argc, argv, &i, arg, "--pid", &value)) {
            long parsed;

            if (!sb_parse_long(value, 1, INT_MAX, &parsed)) {
                return arg_error(err, err_len, "--pid");
            }
            cfg->pid = (pid_t)parsed;
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--interval-ms", &value)) {
            long parsed;

            if (!sb_parse_long(value, 10, 3600000, &parsed)) {
                return arg_error(err, err_len, "--interval-ms");
            }
            cfg->interval_ms = (int)parsed;
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--cpu-threshold", &value)) {
            double parsed;

            if (!sb_parse_double(value, 0.0, 10000.0, &parsed)) {
                return arg_error(err, err_len, "--cpu-threshold");
            }
            cfg->cpu_threshold = parsed;
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--sustained-sec", &value)) {
            double parsed;

            if (!sb_parse_double(value, 0.05, 86400.0, &parsed)) {
                return arg_error(err, err_len, "--sustained-sec");
            }
            cfg->sustained_sec = parsed;
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--grace-ms", &value)) {
            long parsed;

            if (!sb_parse_long(value, 0, 600000, &parsed)) {
                return arg_error(err, err_len, "--grace-ms");
            }
            cfg->grace_ms = (int)parsed;
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--rlimit-as-mb", &value)) {
            long parsed;

            if (!sb_parse_long(value, 0, 1048576, &parsed)) {
                return arg_error(err, err_len, "--rlimit-as-mb");
            }
            cfg->rlimit_as_mb = parsed;
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--rlimit-nproc", &value)) {
            long parsed;

            if (!sb_parse_long(value, 0, 1000000, &parsed)) {
                return arg_error(err, err_len, "--rlimit-nproc");
            }
            cfg->rlimit_nproc = parsed;
            continue;
        }
        if (match_value(argc, argv, &i, arg, "--rlimit-cpu-sec", &value)) {
            long parsed;

            if (!sb_parse_long(value, 0, 31536000, &parsed)) {
                return arg_error(err, err_len, "--rlimit-cpu-sec");
            }
            cfg->rlimit_cpu_sec = parsed;
            continue;
        }

        if (err != NULL && err_len > 0) {
            (void)snprintf(err, err_len, "unknown option: %s", arg);
        }
        return SG_ARGS_ERROR;
    }

    if (cfg->command_index > 0 && cfg->pid > 0) {
        if (err != NULL && err_len > 0) {
            (void)snprintf(err, err_len,
                           "choose either --pid or a command, not both");
        }
        return SG_ARGS_ERROR;
    }
    if (cfg->command_index == 0 && cfg->pid <= 0) {
        if (err != NULL && err_len > 0) {
            (void)snprintf(err, err_len, "no command or --pid given");
        }
        return SG_ARGS_ERROR;
    }
    if (cfg->pid > 0 && !cfg->group_set) {
        cfg->group_mode = false;
    }
    return SG_ARGS_OK;
}
