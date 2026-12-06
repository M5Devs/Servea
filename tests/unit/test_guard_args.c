/*
 * Unit tests for servea-guard argument parsing.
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

static sg_args_result parse(int argc, char **argv, sg_config *cfg, char *err,
                            size_t err_len)
{
    sg_config_defaults(cfg);
    return sg_parse_args(argc, argv, cfg, err, err_len);
}

static void test_defaults(void)
{
    sg_config cfg;

    sg_config_defaults(&cfg);
    CHECK(cfg.interval_ms == 1000);
    CHECK(cfg.cpu_threshold == 95.0);
    CHECK(cfg.sustained_sec == 300.0);
    CHECK(cfg.grace_ms == 500);
    CHECK(cfg.group_mode);
    CHECK(!cfg.json);
    CHECK(!cfg.dry_run);
    CHECK(!cfg.block_mining_ports);
    CHECK(cfg.command_index == 0);
    CHECK(cfg.pid == 0);
}

static void test_help_and_version(void)
{
    sg_config cfg;
    char err[SG_ERR_LEN];
    char *help[] = {"servea-guard", "--help"};
    char *version[] = {"servea-guard", "-V"};

    CHECK(parse(2, help, &cfg, err, sizeof(err)) == SG_ARGS_HELP);
    CHECK(parse(2, version, &cfg, err, sizeof(err)) == SG_ARGS_VERSION);
}

static void test_no_target(void)
{
    sg_config cfg;
    char err[SG_ERR_LEN];
    char *argv[] = {"servea-guard"};

    CHECK(parse(1, argv, &cfg, err, sizeof(err)) == SG_ARGS_ERROR);
    CHECK(strlen(err) > 0);
}

static void test_attach_defaults_to_pid_only(void)
{
    sg_config cfg;
    char err[SG_ERR_LEN];
    char *argv[] = {"servea-guard", "--pid", "123"};

    CHECK(parse(3, argv, &cfg, err, sizeof(err)) == SG_ARGS_OK);
    CHECK(cfg.pid == 123);
    CHECK(cfg.command_index == 0);
    CHECK(!cfg.group_mode);
}

static void test_attach_group_override(void)
{
    sg_config cfg;
    char err[SG_ERR_LEN];
    char *argv[] = {"servea-guard", "--pid", "123", "--group"};

    CHECK(parse(4, argv, &cfg, err, sizeof(err)) == SG_ARGS_OK);
    CHECK(cfg.group_mode);
}

static void test_launch_with_options(void)
{
    sg_config cfg;
    char err[SG_ERR_LEN];
    char *argv[] = {"servea-guard", "--json",     "--cpu-threshold", "50",
                    "--sustained-sec", "1",       "--interval-ms",   "200",
                    "--",             "echo",     "hi"};

    CHECK(parse((int)(sizeof(argv) / sizeof(argv[0])), argv, &cfg, err,
                sizeof(err)) == SG_ARGS_OK);
    CHECK(cfg.json);
    CHECK(cfg.cpu_threshold == 50.0);
    CHECK(cfg.sustained_sec == 1.0);
    CHECK(cfg.interval_ms == 200);
    CHECK(cfg.command_index == 9);
    CHECK(cfg.group_mode);
}

static void test_equals_form(void)
{
    sg_config cfg;
    char err[SG_ERR_LEN];
    char *argv[] = {"servea-guard", "--cpu-threshold=42.5",
                    "--sustained-sec=0.5", "--interval-ms=250", "--", "true"};

    CHECK(parse((int)(sizeof(argv) / sizeof(argv[0])), argv, &cfg, err,
                sizeof(err)) == SG_ARGS_OK);
    CHECK(cfg.cpu_threshold == 42.5);
    CHECK(cfg.sustained_sec == 0.5);
    CHECK(cfg.interval_ms == 250);
}

static void test_flags(void)
{
    sg_config cfg;
    char err[SG_ERR_LEN];
    char *argv[] = {"servea-guard", "--dry-run", "--block-mining-ports",
                    "--no-group", "--", "true"};

    CHECK(parse((int)(sizeof(argv) / sizeof(argv[0])), argv, &cfg, err,
                sizeof(err)) == SG_ARGS_OK);
    CHECK(cfg.dry_run);
    CHECK(cfg.block_mining_ports);
    CHECK(!cfg.group_mode);
}

static void test_pid_and_command_conflict(void)
{
    sg_config cfg;
    char err[SG_ERR_LEN];
    char *argv[] = {"servea-guard", "--pid", "5", "--", "true"};

    CHECK(parse((int)(sizeof(argv) / sizeof(argv[0])), argv, &cfg, err,
                sizeof(err)) == SG_ARGS_ERROR);
}

static void test_missing_command_after_separator(void)
{
    sg_config cfg;
    char err[SG_ERR_LEN];
    char *argv[] = {"servea-guard", "--json", "--"};

    CHECK(parse(3, argv, &cfg, err, sizeof(err)) == SG_ARGS_ERROR);
}

static void test_invalid_values(void)
{
    sg_config cfg;
    char err[SG_ERR_LEN];
    char *bad_interval[] = {"servea-guard", "--interval-ms", "1", "--", "true"};
    char *bad_threshold[] = {"servea-guard", "--cpu-threshold", "abc", "--",
                             "true"};
    char *bad_sustained[] = {"servea-guard", "--sustained-sec", "0", "--",
                             "true"};
    char *bad_pid[] = {"servea-guard", "--pid", "0"};
    char *missing[] = {"servea-guard", "--grace-ms"};

    CHECK(parse(5, bad_interval, &cfg, err, sizeof(err)) == SG_ARGS_ERROR);
    CHECK(parse(5, bad_threshold, &cfg, err, sizeof(err)) == SG_ARGS_ERROR);
    CHECK(parse(5, bad_sustained, &cfg, err, sizeof(err)) == SG_ARGS_ERROR);
    CHECK(parse(3, bad_pid, &cfg, err, sizeof(err)) == SG_ARGS_ERROR);
    CHECK(parse(2, missing, &cfg, err, sizeof(err)) == SG_ARGS_ERROR);
}

static void test_unknown_option(void)
{
    sg_config cfg;
    char err[SG_ERR_LEN];
    char *argv[] = {"servea-guard", "--nope", "--", "true"};

    CHECK(parse(4, argv, &cfg, err, sizeof(err)) == SG_ARGS_ERROR);
    CHECK(strstr(err, "--nope") != NULL);
}

static void test_rlimits(void)
{
    sg_config cfg;
    char err[SG_ERR_LEN];
    char *argv[] = {"servea-guard", "--rlimit-as-mb", "512",
                    "--rlimit-nproc", "64", "--rlimit-cpu-sec", "30", "--",
                    "true"};

    CHECK(parse((int)(sizeof(argv) / sizeof(argv[0])), argv, &cfg, err,
                sizeof(err)) == SG_ARGS_OK);
    CHECK(cfg.rlimit_as_mb == 512);
    CHECK(cfg.rlimit_nproc == 64);
    CHECK(cfg.rlimit_cpu_sec == 30);
}

static void test_command_without_separator(void)
{
    sg_config cfg;
    char err[SG_ERR_LEN];
    char *argv[] = {"servea-guard", "--json", "true"};

    CHECK(parse(3, argv, &cfg, err, sizeof(err)) == SG_ARGS_OK);
    CHECK(cfg.json);
    CHECK(cfg.command_index == 2);
}

int main(void)
{
    test_defaults();
    test_help_and_version();
    test_no_target();
    test_attach_defaults_to_pid_only();
    test_attach_group_override();
    test_launch_with_options();
    test_equals_form();
    test_flags();
    test_pid_and_command_conflict();
    test_missing_command_after_separator();
    test_invalid_values();
    test_unknown_option();
    test_rlimits();
    test_command_without_separator();

    if (g_failures != 0) {
        (void)fprintf(stderr, "test_guard_args: %d failure(s)\n", g_failures);
        return 1;
    }
    (void)printf("test_guard_args: all checks passed\n");
    return 0;
}
