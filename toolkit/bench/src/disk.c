/*
 * Disk benchmark: writes and reads a temporary file with fsync so the
 * measured throughput reflects real storage instead of page cache.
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
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define DISK_BLOCK (1024u * 1024u)
#define DISK_PATH_MAX 640
#define DISK_MAX_MB (1024L * 1024L)

#define FNV_OFFSET 0xcbf29ce484222325ULL
#define FNV_PRIME 0x100000001b3ULL

static unsigned long long fnv1a(const unsigned char *buf, size_t len)
{
    unsigned long long hash = FNV_OFFSET;
    size_t i;

    for (i = 0; i < len; i++) {
        hash ^= buf[i];
        hash *= FNV_PRIME;
    }
    return hash;
}

static void fill_pattern(unsigned char *buf, size_t len,
                         unsigned long long seed)
{
    unsigned long long x = seed;
    size_t i;

    for (i = 0; i < len; i++) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        buf[i] = (unsigned char)(x & 0xffu);
    }
}

static int write_all(int fd, const unsigned char *buf, size_t len)
{
    size_t done = 0;

    while (done < len) {
        ssize_t n = write(fd, buf + done, len - done);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        done += (size_t)n;
    }
    return 0;
}

static int read_all(int fd, unsigned char *buf, size_t len)
{
    size_t done = 0;

    while (done < len) {
        ssize_t n = read(fd, buf + done, len - done);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        done += (size_t)n;
    }
    return 0;
}

int sb_run_disk(const sb_config *cfg, sb_disk_result *out)
{
    unsigned char *buf = NULL;
    char path[DISK_PATH_MAX];
    struct stat st;
    int fd = -1;
    bool created = false;
    bool verified = true;
    unsigned long long total;
    unsigned long long full_blocks;
    size_t remainder;
    unsigned long long block_hash;
    unsigned long long remainder_hash = 0;
    unsigned long long seed;
    unsigned long long block;
    double t0;
    double t1;
    double t2;
    double t3;

    memset(out, 0, sizeof(*out));
    out->status.ok = true;
    sb_copy_str(out->dir, sizeof(out->dir), cfg->disk_dir);
    out->size_mb = cfg->disk_mb;

    if (cfg->disk_mb <= 0) {
        out->ran = false;
        out->skipped = true;
        return 0;
    }
    if (cfg->disk_mb > DISK_MAX_MB) {
        out->ran = false;
        out->status.ok = false;
        sb_copy_str(out->status.message, sizeof(out->status.message),
                    "disk size too large");
        return -1;
    }
    out->ran = true;

    if (stat(cfg->disk_dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
        out->status.ok = false;
        (void)snprintf(out->status.message, sizeof(out->status.message),
                       "disk dir unavailable: %s", strerror(errno));
        return -1;
    }

    buf = malloc(DISK_BLOCK);
    if (buf == NULL) {
        out->status.ok = false;
        sb_copy_str(out->status.message, sizeof(out->status.message),
                    "out of memory");
        return -1;
    }
    seed = ((unsigned long long)getpid() * 0x9E3779B97F4A7C15ULL) ^
           (unsigned long long)time(NULL);
    fill_pattern(buf, DISK_BLOCK, seed);
    block_hash = fnv1a(buf, DISK_BLOCK);

    (void)snprintf(path, sizeof(path), "%s/servea-bench-XXXXXX", cfg->disk_dir);
    fd = mkstemp(path);
    if (fd < 0) {
        out->status.ok = false;
        (void)snprintf(out->status.message, sizeof(out->status.message),
                       "mkstemp failed: %s", strerror(errno));
        free(buf);
        return -1;
    }
    created = true;

    total = (unsigned long long)cfg->disk_mb * 1024ULL * 1024ULL;
    full_blocks = total / DISK_BLOCK;
    remainder = (size_t)(total % DISK_BLOCK);
    if (remainder > 0) {
        remainder_hash = fnv1a(buf, remainder);
    }

    t0 = sb_now_sec();
    for (block = 0; block < full_blocks; block++) {
        if (write_all(fd, buf, DISK_BLOCK) != 0) {
            out->status.ok = false;
            (void)snprintf(out->status.message, sizeof(out->status.message),
                           "write failed: %s", strerror(errno));
            goto cleanup;
        }
    }
    if (remainder > 0 && write_all(fd, buf, remainder) != 0) {
        out->status.ok = false;
        (void)snprintf(out->status.message, sizeof(out->status.message),
                       "write failed: %s", strerror(errno));
        goto cleanup;
    }
    if (fsync(fd) != 0) {
        out->status.ok = false;
        (void)snprintf(out->status.message, sizeof(out->status.message),
                       "fsync failed: %s", strerror(errno));
        goto cleanup;
    }
    t1 = sb_now_sec();
    out->fsync_used = true;
    out->bytes = total;
    out->write_mb_s =
        sb_safe_div((double)total / (1024.0 * 1024.0), t1 - t0);

    (void)posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
    if (lseek(fd, 0, SEEK_SET) < 0) {
        out->status.ok = false;
        (void)snprintf(out->status.message, sizeof(out->status.message),
                       "seek failed: %s", strerror(errno));
        goto cleanup;
    }

    t2 = sb_now_sec();
    for (block = 0; block < full_blocks; block++) {
        if (read_all(fd, buf, DISK_BLOCK) != 0) {
            out->status.ok = false;
            (void)snprintf(out->status.message, sizeof(out->status.message),
                           "read failed: %s", strerror(errno));
            goto cleanup;
        }
        if (fnv1a(buf, DISK_BLOCK) != block_hash) {
            verified = false;
        }
    }
    if (remainder > 0) {
        if (read_all(fd, buf, remainder) != 0) {
            out->status.ok = false;
            (void)snprintf(out->status.message, sizeof(out->status.message),
                           "read failed: %s", strerror(errno));
            goto cleanup;
        }
        if (fnv1a(buf, remainder) != remainder_hash) {
            verified = false;
        }
    }
    t3 = sb_now_sec();
    out->read_mb_s =
        sb_safe_div((double)total / (1024.0 * 1024.0), t3 - t2);
    out->checksum = block_hash;
    out->verified = verified;
    if (!verified) {
        out->status.ok = false;
        sb_copy_str(out->status.message, sizeof(out->status.message),
                    "data verification failed");
    }

cleanup:
    if (fd >= 0) {
        (void)close(fd);
    }
    if (created) {
        (void)unlink(path);
    }
    free(buf);
    return out->status.ok ? 0 : -1;
}
