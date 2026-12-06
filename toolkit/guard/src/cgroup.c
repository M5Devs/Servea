/*
 * cgroup v2 limit detection for servea-guard.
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool read_trimmed_line(const char *path, char *buf, size_t buf_len)
{
    FILE *fp = fopen(path, "re");

    if (fp == NULL) {
        return false;
    }
    if (fgets(buf, (int)buf_len, fp) == NULL) {
        (void)fclose(fp);
        return false;
    }
    (void)fclose(fp);
    sb_trim(buf);
    return true;
}

static void read_memory_max(const char *base, sg_cgroup *out)
{
    char path[1200];
    char line[64];
    char *end = NULL;
    long long bytes;

    (void)snprintf(path, sizeof(path), "%s/memory.max", base);
    if (!read_trimmed_line(path, line, sizeof(line))) {
        return;
    }
    if (strcmp(line, "max") == 0) {
        return;
    }
    errno = 0;
    bytes = strtoll(line, &end, 10);
    if (errno != 0 || end == line || bytes < 0) {
        return;
    }
    out->memory_max_mb = (long)(bytes / (1024LL * 1024LL));
}

static void read_cpu_max(const char *base, sg_cgroup *out)
{
    char path[1200];
    char line[64];
    char quota[32];
    char period[32];
    char *end = NULL;
    long value;

    (void)snprintf(path, sizeof(path), "%s/cpu.max", base);
    if (!read_trimmed_line(path, line, sizeof(line))) {
        return;
    }
    quota[0] = '\0';
    period[0] = '\0';
    if (sscanf(line, "%31s %31s", quota, period) != 2) {
        return;
    }
    if (strcmp(quota, "max") != 0) {
        errno = 0;
        value = strtol(quota, &end, 10);
        if (errno == 0 && end != quota && value >= 0) {
            out->cpu_max_quota = value;
        }
    }
    errno = 0;
    value = strtol(period, &end, 10);
    if (errno == 0 && end != period && value > 0) {
        out->cpu_max_period = value;
    }
}

void sg_detect_cgroup(pid_t pid, sg_cgroup *out)
{
    char path[64];
    char line[1024];
    char group_path[512];
    char base[1024];
    FILE *fp;

    if (out == NULL) {
        return;
    }
    out->memory_max_mb = -1;
    out->cpu_max_quota = -1;
    out->cpu_max_period = -1;

    (void)snprintf(path, sizeof(path), "/proc/%ld/cgroup", (long)pid);
    fp = fopen(path, "re");
    if (fp == NULL) {
        return;
    }
    group_path[0] = '\0';
    while (fgets(line, sizeof(line), fp) != NULL) {
        if (strncmp(line, "0::", 3) == 0) {
            sb_copy_str(group_path, sizeof(group_path), line + 3);
            sb_trim(group_path);
            break;
        }
    }
    (void)fclose(fp);

    if (group_path[0] == '\0') {
        return;
    }
    (void)snprintf(base, sizeof(base), "/sys/fs/cgroup%s", group_path);
    read_memory_max(base, out);
    read_cpu_max(base, out);
}
