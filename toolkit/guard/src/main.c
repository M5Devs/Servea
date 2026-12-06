/*
 * servea-guard supervisor: launch/attach, sample, and enforce.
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

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum {
    SG_CHILD_SETPGID = 1,
    SG_CHILD_RLIMIT = 2,
    SG_CHILD_EXEC = 3
};

typedef struct {
    int stage;
    int error;
} sg_child_error;

static volatile sig_atomic_t g_stop;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void install_signal_handlers(void)
{
    struct sigaction action;

    memset(&action, 0, sizeof(action));
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = 0; /* no SA_RESTART: wake up nanosleep */
    (void)sigaction(SIGINT, &action, NULL);
    (void)sigaction(SIGTERM, &action, NULL);
}

static int sleep_ms_interruptible(int ms)
{
    struct timespec request;

    request.tv_sec = ms / 1000;
    request.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&request, &request) == -1) {
        if (errno != EINTR) {
            return -1;
        }
        if (g_stop) {
            return -1;
        }
    }
    return g_stop ? -1 : 0;
}

static int apply_rlimits(const sg_config *cfg)
{
    struct rlimit limit;

    if (cfg->rlimit_as_mb > 0) {
        limit.rlim_cur = (rlim_t)cfg->rlimit_as_mb * 1024u * 1024u;
        limit.rlim_max = limit.rlim_cur;
        if (setrlimit(RLIMIT_AS, &limit) != 0) {
            return -1;
        }
    }
    if (cfg->rlimit_nproc > 0) {
        limit.rlim_cur = (rlim_t)cfg->rlimit_nproc;
        limit.rlim_max = limit.rlim_cur;
        if (setrlimit(RLIMIT_NPROC, &limit) != 0) {
            return -1;
        }
    }
    if (cfg->rlimit_cpu_sec > 0) {
        limit.rlim_cur = (rlim_t)cfg->rlimit_cpu_sec;
        limit.rlim_max = (rlim_t)cfg->rlimit_cpu_sec + 1;
        if (setrlimit(RLIMIT_CPU, &limit) != 0) {
            return -1;
        }
    }
    return 0;
}

static const char *child_stage_name(int stage)
{
    switch (stage) {
    case SG_CHILD_SETPGID:
        return "setpgid";
    case SG_CHILD_RLIMIT:
        return "setrlimit";
    case SG_CHILD_EXEC:
        return "exec";
    default:
        return "child setup";
    }
}

static int launch_child(const sg_config *cfg, char **command, pid_t *pid_out,
                        char *err, size_t err_len)
{
    int fds[2];
    pid_t pid;

    if (command == NULL || command[0] == NULL) {
        sb_copy_str(err, err_len, "empty command");
        return -1;
    }
    if (pipe(fds) != 0) {
        (void)snprintf(err, err_len, "pipe failed: %s", strerror(errno));
        return -1;
    }
    (void)fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(fds[1], F_SETFD, FD_CLOEXEC);

    pid = fork();
    if (pid < 0) {
        (void)snprintf(err, err_len, "fork failed: %s", strerror(errno));
        (void)close(fds[0]);
        (void)close(fds[1]);
        return -1;
    }
    if (pid == 0) {
        sg_child_error child_error;
        ssize_t ignored;

        child_error.stage = 0;
        child_error.error = 0;
        (void)close(fds[0]);
        if (setpgid(0, 0) != 0) {
            child_error.stage = SG_CHILD_SETPGID;
            child_error.error = errno;
        } else if (apply_rlimits(cfg) != 0) {
            child_error.stage = SG_CHILD_RLIMIT;
            child_error.error = errno;
        }
        if (child_error.stage != 0) {
            ignored = write(fds[1], &child_error, sizeof(child_error));
            (void)ignored;
            _exit(127);
        }
        execvp(command[0], command);
        child_error.stage = SG_CHILD_EXEC;
        child_error.error = errno;
        ignored = write(fds[1], &child_error, sizeof(child_error));
        (void)ignored;
        _exit(127);
    }

    (void)close(fds[1]);
    (void)setpgid(pid, pid);
    {
        sg_child_error child_error;
        ssize_t received;

        do {
            received = read(fds[0], &child_error, sizeof(child_error));
        } while (received < 0 && errno == EINTR);
        (void)close(fds[0]);
        if (received > 0) {
            (void)snprintf(err, err_len, "%s failed: %s",
                           child_stage_name(child_error.stage),
                           strerror(child_error.error));
            (void)waitpid(pid, NULL, 0);
            return -1;
        }
    }
    *pid_out = pid;
    return 0;
}

static int signal_target(bool group, pid_t pid, pid_t pgid, int sig)
{
    if (group && pgid > 1 && pgid != getpgrp()) {
        if (kill(-pgid, sig) == 0) {
            return 0;
        }
    }
    return kill(pid, sig);
}

static bool wait_for_child_exit(pid_t pid, int grace_ms, int *status,
                                bool *reaped)
{
    int waited = 0;

    for (;;) {
        pid_t result = waitpid(pid, status, WNOHANG);

        if (result == pid) {
            *reaped = true;
            return true;
        }
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            *reaped = true;
            return true;
        }
        if (waited >= grace_ms) {
            return false;
        }
        {
            int step = 10;
            struct timespec delay;

            if (grace_ms - waited < step) {
                step = grace_ms - waited;
            }
            delay.tv_sec = 0;
            delay.tv_nsec = (long)step * 1000000L;
            (void)nanosleep(&delay, NULL);
            waited += step;
        }
    }
}

static bool wait_for_pid_exit(pid_t pid, int grace_ms)
{
    int waited = 0;

    while (sg_process_exists(pid)) {
        if (waited >= grace_ms) {
            return false;
        }
        {
            int step = 10;
            struct timespec delay;

            if (grace_ms - waited < step) {
                step = grace_ms - waited;
            }
            delay.tv_sec = 0;
            delay.tv_nsec = (long)step * 1000000L;
            (void)nanosleep(&delay, NULL);
            waited += step;
        }
    }
    return true;
}

static void enforce(const sg_output *out, const sg_config *cfg, pid_t pid,
                    pid_t pgid, const char *reason, double cpu_percent,
                    const sg_mining_hit *hit, int *status, bool *reaped,
                    int *fatal_signal)
{
    bool exited;

    *fatal_signal = 0;
    sg_out_violation(out, reason, cpu_percent, cfg, hit);
    if (cfg->dry_run) {
        return;
    }

    sg_out_signal(out, SIGTERM, cfg->group_mode, pid, pgid);
    (void)signal_target(cfg->group_mode, pid, pgid, SIGTERM);

    if (cfg->pid > 0) {
        exited = wait_for_pid_exit(pid, cfg->grace_ms);
    } else {
        exited = wait_for_child_exit(pid, cfg->grace_ms, status, reaped);
    }
    if (exited) {
        *fatal_signal = SIGTERM;
        return;
    }
    *fatal_signal = SIGKILL;
    sg_out_signal(out, SIGKILL, cfg->group_mode, pid, pgid);
    (void)signal_target(cfg->group_mode, pid, pgid, SIGKILL);
    if (cfg->pid > 0) {
        (void)wait_for_pid_exit(pid, 1000);
    } else if (!*reaped) {
        (void)waitpid(pid, status, 0);
        *reaped = true;
    }
}

static void build_command_line(int argc, char **argv, int start, char *out,
                               size_t out_len)
{
    size_t used = 0;
    int i;

    out[0] = '\0';
    for (i = start; i < argc; i++) {
        int written = snprintf(out + used, out_len - used, "%s%s",
                               i == start ? "" : " ", argv[i]);

        if (written < 0) {
            break;
        }
        if ((size_t)written >= out_len - used) {
            used = out_len - 1;
            break;
        }
        used += (size_t)written;
    }
    out[used] = '\0';
}

int main(int argc, char **argv)
{
    sg_config cfg;
    sg_output out;
    sg_args_result parsed;
    char err[SG_ERR_LEN];
    char command_line[1024];
    sg_limits limits;
    sg_cgroup cgroup;
    sg_policy policy;
    sg_sample previous;
    sg_sample current;
    bool have_previous = false;
    bool launch;
    bool reaped = false;
    bool killed = false;
    bool interrupted = false;
    int killed_signal = 0;
    double previous_time = 0.0;
    double start_time;
    int status = 0;
    int rc = 0;
    pid_t pid = 0;
    pid_t pgid = 0;

    (void)setvbuf(stdout, NULL, _IOLBF, 0);
    sg_config_defaults(&cfg);
    parsed = sg_parse_args(argc, argv, &cfg, err, sizeof(err));
    if (parsed == SG_ARGS_HELP) {
        sg_print_usage(stdout);
        return 0;
    }
    if (parsed == SG_ARGS_VERSION) {
        (void)printf("servea-guard %s\n", SG_VERSION);
        return 0;
    }
    if (parsed == SG_ARGS_ERROR) {
        (void)fprintf(stderr, "servea-guard: %s\n", err);
        sg_print_usage(stderr);
        return 1;
    }

    out.json = cfg.json;
    install_signal_handlers();

    launch = cfg.pid <= 0;
    if (launch) {
        if (launch_child(&cfg, argv + cfg.command_index, &pid, err,
                         sizeof(err)) != 0) {
            sg_out_error(&out, err);
            return 1;
        }
        pgid = pid;
        build_command_line(argc, argv, cfg.command_index, command_line,
                           sizeof(command_line));
    } else {
        pid = cfg.pid;
        if (!sg_process_exists(pid)) {
            (void)snprintf(err, sizeof(err), "pid %ld does not exist",
                           (long)pid);
            sg_out_error(&out, err);
            return 1;
        }
        pgid = sg_read_pgid(pid);
        if (pgid <= 0) {
            pgid = pid;
        }
        (void)snprintf(command_line, sizeof(command_line),
                       "(attached pid %ld)", (long)pid);
    }

    limits.as_mb = cfg.rlimit_as_mb;
    limits.nproc = cfg.rlimit_nproc;
    limits.cpu_sec = cfg.rlimit_cpu_sec;
    sg_detect_cgroup(pid, &cgroup);
    sg_out_start(&out, &cfg, pid, pgid, command_line, &limits, &cgroup);

    sg_policy_init(&policy, cfg.cpu_threshold, cfg.sustained_sec);
    start_time = sb_now_sec();
    if (sg_sample_process(pid, pgid, cfg.group_mode, &previous)) {
        previous_time = sb_now_sec();
        have_previous = true;
    }

    while (!g_stop) {
        double now;

        if (sleep_ms_interruptible(cfg.interval_ms) != 0) {
            interrupted = true;
            break;
        }

        if (launch) {
            pid_t result = waitpid(pid, &status, WNOHANG);

            if (result == pid) {
                reaped = true;
                break;
            }
            if (result < 0 && errno != EINTR) {
                reaped = true;
                break;
            }
        } else if (!sg_process_exists(pid)) {
            break;
        }

        if (!sg_sample_process(pid, pgid, cfg.group_mode, &current)) {
            if (!sg_process_exists(pid)) {
                break;
            }
            continue;
        }
        now = sb_now_sec();
        if (have_previous) {
            unsigned long long delta = 0;
            double window = now - previous_time;

            if (current.cpu_ticks >= previous.cpu_ticks) {
                delta = current.cpu_ticks - previous.cpu_ticks;
            }
            current.cpu_percent =
                sb_safe_div((double)delta,
                            (double)sg_clock_ticks() * window) *
                100.0;
        }
        previous = current;
        previous_time = now;
        have_previous = true;

        sg_policy_update(&policy, now, current.cpu_percent);
        sg_out_sample(&out, &current, sg_policy_above_sec(&policy, now),
                      &cfg);

        if (cfg.block_mining_ports) {
            sg_mining_hit hit;

            if (sg_detect_mining(pid, pgid, cfg.group_mode, &hit)) {
                enforce(&out, &cfg, pid, pgid, "mining_port",
                        current.cpu_percent, &hit, &status, &reaped,
                        &killed_signal);
                if (!cfg.dry_run) {
                    killed = true;
                    rc = 2;
                    break;
                }
                policy.fired = true;
            }
        }

        if (sg_policy_exceeded(&policy, now)) {
            enforce(&out, &cfg, pid, pgid, "sustained_cpu",
                    current.cpu_percent, NULL, &status, &reaped,
                    &killed_signal);
            if (!cfg.dry_run) {
                killed = true;
                rc = 2;
                break;
            }
            policy.fired = true;
        }
    }

    if (interrupted) {
        (void)signal_target(cfg.group_mode, pid, pgid, SIGTERM);
        if (launch && !reaped) {
            if (!wait_for_child_exit(pid, cfg.grace_ms, &status, &reaped)) {
                (void)signal_target(cfg.group_mode, pid, pgid, SIGKILL);
                (void)waitpid(pid, &status, 0);
                reaped = true;
            }
        }
        sg_out_exit(&out, "interrupted", 0, 0, false,
                    sb_now_sec() - start_time);
        return 1;
    }

    if (launch && !reaped) {
        pid_t result;

        do {
            result = waitpid(pid, &status, 0);
        } while (result < 0 && errno == EINTR);
        if (result == pid) {
            reaped = true;
        }
    }

    {
        const char *status_name = "exited";
        int code = 0;
        int sig = 0;

        if (launch && reaped) {
            if (WIFEXITED(status)) {
                code = WEXITSTATUS(status);
            } else if (WIFSIGNALED(status)) {
                sig = WTERMSIG(status);
                code = 128 + sig;
                status_name = "signaled";
            }
        }
        if (killed) {
            status_name = "killed";
            if (!(launch && reaped) && killed_signal > 0) {
                sig = killed_signal;
                code = 128 + sig;
            }
        }
        sg_out_exit(&out, status_name, code, sig, killed,
                    sb_now_sec() - start_time);
    }
    return rc;
}
