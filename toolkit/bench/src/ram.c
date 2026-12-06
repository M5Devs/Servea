/*
 * RAM benchmark: reports total / available memory and probes how much can
 * actually be allocated and touched right now.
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

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define RAM_MAX_PROBE_MB 4096L

typedef struct {
    long total_kb;
    long available_kb;
    long free_kb;
    bool has_total;
    bool has_available;
    bool has_free;
} meminfo;

static void parse_meminfo(meminfo *mi)
{
    FILE *fp;
    char line[256];

    memset(mi, 0, sizeof(*mi));
    fp = fopen("/proc/meminfo", "re");
    if (fp == NULL) {
        return;
    }
    while (fgets(line, sizeof(line), fp) != NULL) {
        char name[64];
        long value;

        if (sscanf(line, "%63[^:]: %ld", name, &value) != 2) {
            continue;
        }
        sb_trim(name);
        if (strcmp(name, "MemTotal") == 0) {
            mi->total_kb = value;
            mi->has_total = true;
        } else if (strcmp(name, "MemAvailable") == 0) {
            mi->available_kb = value;
            mi->has_available = true;
        } else if (strcmp(name, "MemFree") == 0) {
            mi->free_kb = value;
            mi->has_free = true;
        }
    }
    (void)fclose(fp);
}

static long read_cgroup_limit_mb(void)
{
    static const char *const paths[] = {
        "/sys/fs/cgroup/memory.max",
        "/sys/fs/cgroup/memory/memory.limit_in_bytes",
    };
    size_t i;

    for (i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        FILE *fp = fopen(paths[i], "re");
        char line[64];
        char *end = NULL;
        long long bytes;

        if (fp == NULL) {
            continue;
        }
        if (fgets(line, sizeof(line), fp) == NULL) {
            (void)fclose(fp);
            continue;
        }
        (void)fclose(fp);
        sb_trim(line);
        if (strcmp(line, "max") == 0) {
            return -1;
        }
        errno = 0;
        bytes = strtoll(line, &end, 10);
        if (errno != 0 || end == line || bytes <= 0) {
            continue;
        }
        /* cgroup v1 reports a huge sentinel value for "unlimited". */
        if (bytes >= (1LL << 50)) {
            return -1;
        }
        return (long)(bytes / (1024LL * 1024LL));
    }
    return -1;
}

static long probe_allocatable_mb(long cap_mb)
{
    long mb = cap_mb;
    long page = sysconf(_SC_PAGESIZE);

    if (mb <= 0) {
        return -1;
    }
    if (page <= 0) {
        page = 4096;
    }
    while (mb >= 1) {
        size_t bytes = (size_t)mb * 1024u * 1024u;
        void *region = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

        if (region == MAP_FAILED) {
            mb /= 2;
            continue;
        }
        {
            volatile unsigned char *p = (volatile unsigned char *)region;
            size_t offset;

            for (offset = 0; offset < bytes; offset += (size_t)page) {
                p[offset] = (unsigned char)(offset >> 12);
            }
        }
        (void)munmap(region, bytes);
        return mb;
    }
    return 0;
}

int sb_run_ram(const sb_config *cfg, sb_ram_result *out)
{
    meminfo mi;
    long page_kb;
    long effective_available;
    long probe_cap;

    memset(out, 0, sizeof(*out));
    out->status.ok = true;
    out->allocatable_mb = -1;
    out->cgroup_limit_mb = read_cgroup_limit_mb();
    parse_meminfo(&mi);

    page_kb = sysconf(_SC_PAGESIZE) / 1024;
    if (page_kb <= 0) {
        page_kb = 4;
    }

    if (mi.has_total) {
        out->total_mb = mi.total_kb / 1024;
    } else {
        long pages = sysconf(_SC_PHYS_PAGES);

        if (pages > 0) {
            out->total_mb = pages * page_kb / 1024;
        }
    }
    if (mi.has_available) {
        out->available_mb = mi.available_kb / 1024;
    } else if (mi.has_free) {
        out->available_mb = mi.free_kb / 1024;
    } else {
        long pages = sysconf(_SC_AVPHYS_PAGES);

        if (pages > 0) {
            out->available_mb = pages * page_kb / 1024;
        }
    }
    if (mi.has_free) {
        out->free_mb = mi.free_kb / 1024;
    }

    out->ran = true;
    if (out->total_mb <= 0) {
        out->status.ok = false;
        sb_copy_str(out->status.message, sizeof(out->status.message),
                    "could not determine total memory");
        return -1;
    }

    effective_available = out->available_mb;
    if (out->cgroup_limit_mb > 0 && out->cgroup_limit_mb < effective_available) {
        effective_available = out->cgroup_limit_mb;
    }

    probe_cap = cfg->mem_probe_mb;
    if (probe_cap > RAM_MAX_PROBE_MB) {
        probe_cap = RAM_MAX_PROBE_MB;
    }
    if (probe_cap > 0 && effective_available > 0 &&
        probe_cap > effective_available / 2) {
        probe_cap = effective_available / 2;
    }
    out->allocatable_mb = probe_allocatable_mb(probe_cap);
    return 0;
}
