/*
 * Event rendering for servea-guard (JSON lines and human text).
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

#include <signal.h>
#include <string.h>

static void json_begin(sb_json *json)
{
    char stamp[32];

    sb_json_init(json);
    sb_json_obj_open(json);
    sb_json_kv_str(json, "schema", SG_SCHEMA_ID);
    sb_iso8601_now(stamp, sizeof(stamp));
    sb_json_kv_str(json, "ts", stamp);
}

static void json_end(sb_json *json, bool as_json)
{
    sb_json_obj_close(json);
    if (!sb_json_ok(json)) {
        (void)fprintf(stderr, "servea-guard: failed to build JSON event\n");
    } else if (as_json) {
        (void)printf("%s\n", sb_json_cstr(json));
        (void)fflush(stdout);
    }
    sb_json_free(json);
}

static void kv_opt_long(sb_json *json, const char *key, long value)
{
    sb_json_key(json, key);
    if (value >= 0) {
        sb_json_int(json, value);
    } else {
        sb_json_null(json);
    }
}

void sg_out_start(const sg_output *out, const sg_config *cfg, pid_t pid,
                  pid_t pgid, const char *command, const sg_limits *limits,
                  const sg_cgroup *cgroup)
{
    if (out->json) {
        sb_json json;

        json_begin(&json);
        sb_json_kv_str(&json, "event", "start");
        sb_json_kv_str(&json, "mode", cfg->pid > 0 ? "attach" : "launch");
        sb_json_kv_int(&json, "pid", (long long)pid);
        sb_json_kv_int(&json, "pgid", (long long)pgid);
        sb_json_kv_str(&json, "command", command);

        sb_json_key(&json, "limits");
        sb_json_obj_open(&json);
        kv_opt_long(&json, "as_mb", limits->as_mb);
        kv_opt_long(&json, "nproc", limits->nproc);
        kv_opt_long(&json, "cpu_sec", limits->cpu_sec);
        sb_json_obj_close(&json);

        sb_json_key(&json, "cgroup");
        sb_json_obj_open(&json);
        kv_opt_long(&json, "memory_max_mb", cgroup->memory_max_mb);
        kv_opt_long(&json, "cpu_max_quota", cgroup->cpu_max_quota);
        kv_opt_long(&json, "cpu_max_period", cgroup->cpu_max_period);
        sb_json_obj_close(&json);

        sb_json_key(&json, "policy");
        sb_json_obj_open(&json);
        sb_json_kv_double(&json, "cpu_threshold", cfg->cpu_threshold);
        sb_json_kv_double(&json, "sustained_sec", cfg->sustained_sec);
        sb_json_kv_int(&json, "interval_ms", cfg->interval_ms);
        sb_json_kv_int(&json, "grace_ms", cfg->grace_ms);
        sb_json_kv_bool(&json, "dry_run", cfg->dry_run);
        sb_json_kv_bool(&json, "block_mining_ports",
                        cfg->block_mining_ports);
        sb_json_kv_bool(&json, "group_mode", cfg->group_mode);
        sb_json_obj_close(&json);

        json_end(&json, true);
        return;
    }

    (void)printf("[guard] start mode=%s pid=%ld pgid=%ld\n",
                 cfg->pid > 0 ? "attach" : "launch", (long)pid, (long)pgid);
    if (command != NULL && command[0] != '\0') {
        (void)printf("[guard] command: %s\n", command);
    }
    if (limits->as_mb > 0 || limits->nproc > 0 || limits->cpu_sec > 0) {
        (void)printf("[guard] limits: as=%ldMB nproc=%ld cpu=%lds\n",
                     limits->as_mb, limits->nproc, limits->cpu_sec);
    }
    if (cgroup->memory_max_mb >= 0 || cgroup->cpu_max_quota >= 0) {
        (void)printf("[guard] cgroup: memory_max=%ldMB cpu_max=%ld/%ld\n",
                     cgroup->memory_max_mb, cgroup->cpu_max_quota,
                     cgroup->cpu_max_period);
    }
    (void)printf(
        "[guard] policy: cpu>=%.1f%% for %.2fs, interval=%dms, grace=%dms, "
        "dry_run=%s, mining_ports=%s, group=%s\n",
        cfg->cpu_threshold, cfg->sustained_sec, cfg->interval_ms,
        cfg->grace_ms, cfg->dry_run ? "yes" : "no",
        cfg->block_mining_ports ? "yes" : "no",
        cfg->group_mode ? "yes" : "no");
}

void sg_out_sample(const sg_output *out, const sg_sample *sample,
                   double above_sec, const sg_config *cfg)
{
    if (out->json) {
        sb_json json;

        json_begin(&json);
        sb_json_kv_str(&json, "event", "sample");
        sb_json_kv_double(&json, "cpu_percent", sample->cpu_percent);
        sb_json_kv_int(&json, "rss_kb", sample->rss_kb);
        sb_json_kv_int(&json, "processes", sample->processes);
        sb_json_kv_uint(&json, "cpu_ticks", sample->cpu_ticks);
        sb_json_kv_double(&json, "above_sec", above_sec);
        sb_json_kv_double(&json, "threshold", cfg->cpu_threshold);
        sb_json_kv_double(&json, "sustained_sec", cfg->sustained_sec);
        json_end(&json, true);
        return;
    }
    (void)printf("[guard] sample cpu=%.1f%% rss=%ldkB procs=%d above=%.1fs/%.1fs\n",
                 sample->cpu_percent, sample->rss_kb, sample->processes,
                 above_sec, cfg->sustained_sec);
}

void sg_out_violation(const sg_output *out, const char *reason,
                      double cpu_percent, const sg_config *cfg,
                      const sg_mining_hit *hit)
{
    if (out->json) {
        sb_json json;

        json_begin(&json);
        sb_json_kv_str(&json, "event", "violation");
        sb_json_kv_str(&json, "reason", reason);
        sb_json_kv_double(&json, "cpu_percent", cpu_percent);
        sb_json_kv_double(&json, "threshold", cfg->cpu_threshold);
        sb_json_kv_double(&json, "sustained_sec", cfg->sustained_sec);
        sb_json_kv_bool(&json, "dry_run", cfg->dry_run);
        sb_json_kv_str(&json, "action",
                       cfg->dry_run ? "would_terminate" : "terminate");
        if (hit != NULL && hit->port != 0) {
            sb_json_kv_int(&json, "port", hit->port);
            sb_json_kv_str(&json, "remote", hit->remote);
        }
        json_end(&json, true);
        return;
    }
    if (hit != NULL && hit->port != 0) {
        (void)printf("[guard] VIOLATION reason=%s remote=%s port=%u%s\n",
                     reason, hit->remote, hit->port,
                     cfg->dry_run ? " (dry-run)" : "");
    } else {
        (void)printf(
            "[guard] VIOLATION reason=%s cpu=%.1f%% threshold=%.1f%% "
            "sustained=%.2fs%s\n",
            reason, cpu_percent, cfg->cpu_threshold, cfg->sustained_sec,
            cfg->dry_run ? " (dry-run)" : "");
    }
}

void sg_out_signal(const sg_output *out, int sig, bool group, pid_t pid,
                   pid_t pgid)
{
    const char *name = "SIGUNKNOWN";

    if (sig == SIGTERM) {
        name = "SIGTERM";
    } else if (sig == SIGKILL) {
        name = "SIGKILL";
    }
    if (out->json) {
        sb_json json;

        json_begin(&json);
        sb_json_kv_str(&json, "event", "signal");
        sb_json_kv_str(&json, "signal", name);
        sb_json_kv_str(&json, "target", group ? "group" : "pid");
        sb_json_kv_int(&json, "pid", (long long)pid);
        sb_json_kv_int(&json, "pgid", (long long)pgid);
        json_end(&json, true);
        return;
    }
    (void)printf("[guard] signal %s -> %s %ld\n", name,
                 group ? "group" : "pid", (long)(group ? pgid : pid));
}

void sg_out_exit(const sg_output *out, const char *status, int code, int sig,
                 bool killed, double elapsed)
{
    if (out->json) {
        sb_json json;

        json_begin(&json);
        sb_json_kv_str(&json, "event", "exit");
        sb_json_kv_str(&json, "status", status);
        sb_json_kv_int(&json, "code", code);
        sb_json_kv_int(&json, "signal", sig);
        sb_json_kv_bool(&json, "killed_by_guard", killed);
        sb_json_kv_double(&json, "elapsed_s", elapsed);
        json_end(&json, true);
        return;
    }
    (void)printf("[guard] exit status=%s code=%d signal=%d killed=%s "
                 "elapsed=%.2fs\n",
                 status, code, sig, killed ? "yes" : "no", elapsed);
}

void sg_out_error(const sg_output *out, const char *message)
{
    if (out->json) {
        sb_json json;

        json_begin(&json);
        sb_json_kv_str(&json, "event", "error");
        sb_json_kv_str(&json, "message", message);
        json_end(&json, true);
        return;
    }
    (void)fprintf(stderr, "[guard] error: %s\n", message);
}
