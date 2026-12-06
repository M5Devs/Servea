/*
 * servea-guard - sandbox supervisor and anti-abuse telemetry daemon.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SERVEA_GUARD_H
#define SERVEA_GUARD_H

#include "servea_json.h"
#include "servea_util.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/types.h>

#define SG_SCHEMA_ID "servea.guard.v1"
#define SG_VERSION "0.1.0"
#define SG_ERR_LEN 256
#define SG_MAX_PIDS 4096
#define SG_MAX_SOCKETS 4096

/* ------------------------------------------------------------------ */
/* Configuration and argument parsing                                 */
/* ------------------------------------------------------------------ */

typedef struct {
    bool json;
    bool dry_run;
    bool block_mining_ports;
    bool group_mode;
    bool group_set;
    int interval_ms;
    double cpu_threshold;
    double sustained_sec;
    int grace_ms;
    pid_t pid;         /* 0 = launch a command instead of attaching */
    int command_index; /* argv index where the command starts, 0 = none */
    long rlimit_as_mb;
    long rlimit_nproc;
    long rlimit_cpu_sec;
} sg_config;

typedef enum {
    SG_ARGS_OK = 0,
    SG_ARGS_HELP,
    SG_ARGS_VERSION,
    SG_ARGS_ERROR
} sg_args_result;

void sg_config_defaults(sg_config *cfg);
sg_args_result sg_parse_args(int argc, char **argv, sg_config *cfg,
                             char *err, size_t err_len);
void sg_print_usage(FILE *out);

/* ------------------------------------------------------------------ */
/* /proc parsing                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    pid_t pid;
    char state;
    pid_t pgrp;
    unsigned long long utime;
    unsigned long long stime;
    long rss_pages;
} sg_proc_stat;

bool sg_parse_stat(const char *buf, sg_proc_stat *out);

typedef struct {
    char local_addr[64];
    unsigned int local_port;
    char remote_addr[64];
    unsigned int remote_port;
    unsigned int state;
    unsigned int uid;
    unsigned long inode;
} sg_net_conn;

bool sg_parse_net_line(const char *line, sg_net_conn *out);
bool sg_is_mining_port(unsigned int port);

/* ------------------------------------------------------------------ */
/* Sampling                                                           */
/* ------------------------------------------------------------------ */

typedef struct {
    double cpu_percent;
    unsigned long long cpu_ticks;
    long rss_kb;
    int processes;
} sg_sample;

typedef struct {
    unsigned int port;
    char remote[80];
} sg_mining_hit;

bool sg_process_exists(pid_t pid);
pid_t sg_read_pgid(pid_t pid);
bool sg_read_stat(pid_t pid, sg_proc_stat *out);
int sg_collect_group_pids(pid_t pgid, pid_t *pids, int max);
bool sg_sample_process(pid_t pid, pid_t pgid, bool group, sg_sample *out);
long sg_clock_ticks(void);
long sg_page_kb(void);
bool sg_detect_mining(pid_t pid, pid_t pgid, bool group, sg_mining_hit *hit);

/* ------------------------------------------------------------------ */
/* Sustained-abuse policy state machine                               */
/* ------------------------------------------------------------------ */

typedef struct {
    double threshold;
    double sustained_sec;
    double above_since; /* negative when usage is below the threshold */
    bool fired;
} sg_policy;

void sg_policy_init(sg_policy *policy, double threshold, double sustained_sec);
void sg_policy_update(sg_policy *policy, double now, double cpu_percent);
bool sg_policy_exceeded(const sg_policy *policy, double now);
double sg_policy_above_sec(const sg_policy *policy, double now);

/* ------------------------------------------------------------------ */
/* cgroup v2 detection                                                */
/* ------------------------------------------------------------------ */

typedef struct {
    long memory_max_mb; /* -1 = unlimited or unknown */
    long cpu_max_quota; /* microseconds, -1 = unlimited or unknown */
    long cpu_max_period;
} sg_cgroup;

void sg_detect_cgroup(pid_t pid, sg_cgroup *out);

typedef struct {
    long as_mb;
    long nproc;
    long cpu_sec;
} sg_limits;

/* ------------------------------------------------------------------ */
/* Event output                                                       */
/* ------------------------------------------------------------------ */

typedef struct {
    bool json;
} sg_output;

void sg_out_start(const sg_output *out, const sg_config *cfg, pid_t pid,
                  pid_t pgid, const char *command, const sg_limits *limits,
                  const sg_cgroup *cgroup);
void sg_out_sample(const sg_output *out, const sg_sample *sample,
                   double above_sec, const sg_config *cfg);
void sg_out_violation(const sg_output *out, const char *reason,
                      double cpu_percent, const sg_config *cfg,
                      const sg_mining_hit *hit);
void sg_out_signal(const sg_output *out, int sig, bool group, pid_t pid,
                   pid_t pgid);
void sg_out_exit(const sg_output *out, const char *status, int code, int sig,
                 bool killed, double elapsed);
void sg_out_error(const sg_output *out, const char *message);

#endif /* SERVEA_GUARD_H */
