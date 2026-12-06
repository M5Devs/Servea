/*
 * /proc readers and process-group sampling for servea-guard.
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

#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

bool sg_parse_stat(const char *buf, sg_proc_stat *out)
{
    const char *open;
    const char *close;
    char *end = NULL;
    char rest[1024];
    char *tokens[32];
    char *save = NULL;
    char *token;
    int count = 0;
    long pid;

    if (buf == NULL || out == NULL) {
        return false;
    }
    open = strchr(buf, '(');
    close = strrchr(buf, ')');
    if (open == NULL || close == NULL || close < open) {
        return false;
    }
    pid = strtol(buf, &end, 10);
    if (end == buf) {
        return false;
    }
    while (*end == ' ' || *end == '\t') {
        end++;
    }
    if (end != open) {
        return false;
    }
    sb_copy_str(rest, sizeof(rest), close + 1);
    for (token = strtok_r(rest, " \t\r\n", &save);
         token != NULL && count < (int)(sizeof(tokens) / sizeof(tokens[0]));
         token = strtok_r(NULL, " \t\r\n", &save)) {
        tokens[count++] = token;
    }
    if (count < 22) {
        return false;
    }
    out->pid = (pid_t)pid;
    out->state = tokens[0][0];
    out->pgrp = (pid_t)strtol(tokens[2], NULL, 10);
    out->utime = strtoull(tokens[11], NULL, 10);
    out->stime = strtoull(tokens[12], NULL, 10);
    out->rss_pages = strtol(tokens[21], NULL, 10);
    return true;
}

bool sg_parse_net_line(const char *line, sg_net_conn *out)
{
    char local[64];
    char remote[64];
    unsigned int local_port;
    unsigned int remote_port;
    unsigned int state;
    unsigned int uid;
    unsigned long inode;
    int matched;

    if (line == NULL || out == NULL) {
        return false;
    }
    matched = sscanf(line,
                     " %*d: %63[0-9A-Fa-f]:%x %63[0-9A-Fa-f]:%x %x"
                     " %*s %*s %*s %u %*s %lu",
                     local, &local_port, remote, &remote_port, &state, &uid,
                     &inode);
    if (matched != 7) {
        return false;
    }
    sb_copy_str(out->local_addr, sizeof(out->local_addr), local);
    sb_copy_str(out->remote_addr, sizeof(out->remote_addr), remote);
    out->local_port = local_port;
    out->remote_port = remote_port;
    out->state = state;
    out->uid = uid;
    out->inode = inode;
    return true;
}

bool sg_is_mining_port(unsigned int port)
{
    switch (port) {
    case 3333:
    case 4444:
    case 5555:
    case 7777:
    case 14444:
        return true;
    default:
        return false;
    }
}

bool sg_read_stat(pid_t pid, sg_proc_stat *out)
{
    char path[64];
    char buf[1024];
    FILE *fp;
    size_t read_len;

    if (pid <= 0) {
        return false;
    }
    (void)snprintf(path, sizeof(path), "/proc/%ld/stat", (long)pid);
    fp = fopen(path, "re");
    if (fp == NULL) {
        return false;
    }
    read_len = fread(buf, 1, sizeof(buf) - 1, fp);
    (void)fclose(fp);
    buf[read_len] = '\0';
    if (read_len == 0) {
        return false;
    }
    return sg_parse_stat(buf, out);
}

bool sg_process_exists(pid_t pid)
{
    sg_proc_stat stat;

    if (pid <= 0) {
        return false;
    }
    if (sg_read_stat(pid, &stat)) {
        return stat.state != 'Z';
    }
    if (kill(pid, 0) == 0) {
        return true;
    }
    return errno == EPERM;
}

pid_t sg_read_pgid(pid_t pid)
{
    sg_proc_stat stat;

    if (!sg_read_stat(pid, &stat)) {
        return -1;
    }
    return stat.pgrp;
}

int sg_collect_group_pids(pid_t pgid, pid_t *pids, int max)
{
    DIR *dir;
    struct dirent *entry;
    int count = 0;
    pid_t self = getpid();

    if (pgid <= 1 || pids == NULL || max <= 0) {
        return 0;
    }
    dir = opendir("/proc");
    if (dir == NULL) {
        return 0;
    }
    while ((entry = readdir(dir)) != NULL && count < max) {
        char *end = NULL;
        long value = strtol(entry->d_name, &end, 10);
        sg_proc_stat stat;

        if (end == entry->d_name || *end != '\0' || value <= 0) {
            continue;
        }
        if ((pid_t)value == self) {
            continue;
        }
        if (!sg_read_stat((pid_t)value, &stat)) {
            continue;
        }
        if (stat.pgrp == pgid) {
            pids[count++] = (pid_t)value;
        }
    }
    (void)closedir(dir);
    return count;
}

long sg_clock_ticks(void)
{
    long ticks = sysconf(_SC_CLK_TCK);

    return ticks > 0 ? ticks : 100;
}

long sg_page_kb(void)
{
    long size = sysconf(_SC_PAGESIZE) / 1024;

    return size > 0 ? size : 4;
}

bool sg_sample_process(pid_t pid, pid_t pgid, bool group, sg_sample *out)
{
    long page_kb = sg_page_kb();

    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    if (group && pgid > 1) {
        pid_t pids[SG_MAX_PIDS];
        int count = sg_collect_group_pids(pgid, pids, SG_MAX_PIDS);
        int i;

        for (i = 0; i < count; i++) {
            sg_proc_stat stat;

            if (!sg_read_stat(pids[i], &stat)) {
                continue;
            }
            out->cpu_ticks += stat.utime + stat.stime;
            if (stat.rss_pages > 0) {
                out->rss_kb += stat.rss_pages * page_kb;
            }
            out->processes++;
        }
    } else {
        sg_proc_stat stat;

        if (!sg_read_stat(pid, &stat)) {
            return false;
        }
        out->cpu_ticks = stat.utime + stat.stime;
        if (stat.rss_pages > 0) {
            out->rss_kb = stat.rss_pages * page_kb;
        }
        out->processes = 1;
    }
    return out->processes > 0;
}

/* ------------------------------------------------------------------ */
/* Mining-port detection                                              */
/* ------------------------------------------------------------------ */

typedef struct {
    unsigned long inodes[SG_MAX_SOCKETS];
    int count;
} sg_inode_set;

static void inode_add(sg_inode_set *set, unsigned long inode)
{
    int i;

    for (i = 0; i < set->count; i++) {
        if (set->inodes[i] == inode) {
            return;
        }
    }
    if (set->count < SG_MAX_SOCKETS) {
        set->inodes[set->count++] = inode;
    }
}

static bool inode_contains(const sg_inode_set *set, unsigned long inode)
{
    int i;

    for (i = 0; i < set->count; i++) {
        if (set->inodes[i] == inode) {
            return true;
        }
    }
    return false;
}

static void collect_pid_sockets(pid_t pid, sg_inode_set *set)
{
    char dir_path[64];
    char link[128];
    char path[512];
    DIR *dir;
    struct dirent *entry;

    (void)snprintf(dir_path, sizeof(dir_path), "/proc/%ld/fd", (long)pid);
    dir = opendir(dir_path);
    if (dir == NULL) {
        return;
    }
    while ((entry = readdir(dir)) != NULL) {
        unsigned long inode;
        ssize_t link_len;

        if (entry->d_name[0] == '.') {
            continue;
        }
        (void)snprintf(path, sizeof(path), "%s/%s", dir_path, entry->d_name);
        link_len = readlink(path, link, sizeof(link) - 1);
        if (link_len <= 0) {
            continue;
        }
        link[link_len] = '\0';
        if (sscanf(link, "socket:[%lu]", &inode) == 1) {
            inode_add(set, inode);
        }
    }
    (void)closedir(dir);
}

static bool scan_net_file(const char *path, const sg_inode_set *set,
                          sg_mining_hit *hit)
{
    FILE *fp;
    char line[1024];

    fp = fopen(path, "re");
    if (fp == NULL) {
        return false;
    }
    while (fgets(line, sizeof(line), fp) != NULL) {
        sg_net_conn conn;

        if (!sg_parse_net_line(line, &conn)) {
            continue;
        }
        /* 01 = ESTABLISHED, 02 = SYN_SENT. */
        if (conn.state != 1 && conn.state != 2) {
            continue;
        }
        if (!sg_is_mining_port(conn.remote_port)) {
            continue;
        }
        if (!inode_contains(set, conn.inode)) {
            continue;
        }
        hit->port = conn.remote_port;
        (void)snprintf(hit->remote, sizeof(hit->remote), "%s:%u",
                       conn.remote_addr, conn.remote_port);
        (void)fclose(fp);
        return true;
    }
    (void)fclose(fp);
    return false;
}

bool sg_detect_mining(pid_t pid, pid_t pgid, bool group, sg_mining_hit *hit)
{
    sg_inode_set set;

    if (hit == NULL) {
        return false;
    }
    memset(&set, 0, sizeof(set));
    memset(hit, 0, sizeof(*hit));

    if (group && pgid > 1) {
        pid_t pids[SG_MAX_PIDS];
        int count = sg_collect_group_pids(pgid, pids, SG_MAX_PIDS);
        int i;

        for (i = 0; i < count; i++) {
            collect_pid_sockets(pids[i], &set);
        }
    } else {
        collect_pid_sockets(pid, &set);
    }
    if (set.count == 0) {
        return false;
    }
    if (scan_net_file("/proc/net/tcp", &set, hit)) {
        return true;
    }
    return scan_net_file("/proc/net/tcp6", &set, hit);
}
