/*
 * CPU benchmark: a short multi-threaded integer + float workload.
 *
 * The result is derived from measured throughput, never from CPU model
 * strings, so a spoofed virtual machine cannot inflate its score.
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
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CPU_BATCH 4096
#define CPU_MAX_THREADS 256
#define CPU_MAX_CORES 4096

typedef struct {
    atomic_bool *start;
    atomic_bool *running;
    unsigned int seed;
    unsigned long long iterations;
    unsigned long long checksum;
} cpu_worker;

/* Volatile sink keeps the optimiser from deleting the measured work. */
static volatile unsigned long long g_cpu_sink;

static void *cpu_worker_main(void *arg)
{
    cpu_worker *worker = (cpu_worker *)arg;
    unsigned long long x = 0x9E3779B97F4A7C15ULL ^
                           ((unsigned long long)worker->seed *
                            0x2545F4914F6CDD1DULL);
    double f = 1.0 + (double)(worker->seed % 97) * 0.01;
    unsigned long long iterations = 0;

    while (!atomic_load_explicit(worker->start, memory_order_acquire)) {
        sched_yield();
    }
    while (atomic_load_explicit(worker->running, memory_order_relaxed)) {
        int i;

        for (i = 0; i < CPU_BATCH; i++) {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            x += 0x2545F4914F6CDD1DULL;
            f = f * 1.0000001 + 0.0001;
            if (f > 1.0e9) {
                f = 1.0;
            }
            x ^= (unsigned long long)f;
        }
        iterations += CPU_BATCH;
    }
    worker->iterations = iterations;
    worker->checksum = x;
    g_cpu_sink ^= x ^ (unsigned long long)f;
    return NULL;
}

static long detect_logical_cores(void)
{
    long n = sysconf(_SC_NPROCESSORS_ONLN);

    return n > 0 ? n : 1;
}

static void add_core_key(unsigned long long *keys, size_t *count, long physical,
                         long core)
{
    unsigned long long key;
    size_t i;

    key = ((unsigned long long)(unsigned int)physical << 32) |
          (unsigned int)core;
    for (i = 0; i < *count; i++) {
        if (keys[i] == key) {
            return;
        }
    }
    if (*count < CPU_MAX_CORES) {
        keys[(*count)++] = key;
    }
}

static long detect_physical_cores(void)
{
    FILE *fp;
    char *line = NULL;
    size_t cap = 0;
    ssize_t nread;
    long physical = -1;
    long core = -1;
    bool saw_physical = false;
    bool saw_core = false;
    unsigned long long keys[CPU_MAX_CORES];
    size_t count = 0;

    fp = fopen("/proc/cpuinfo", "re");
    if (fp == NULL) {
        return -1;
    }
    while ((nread = getline(&line, &cap, fp)) != -1) {
        char *colon;

        (void)nread;
        sb_trim(line);
        if (line[0] == '\0') {
            if (saw_physical && saw_core) {
                add_core_key(keys, &count, physical, core);
            }
            physical = -1;
            core = -1;
            saw_physical = false;
            saw_core = false;
            continue;
        }
        colon = strchr(line, ':');
        if (colon == NULL) {
            continue;
        }
        *colon = '\0';
        sb_trim(line);
        if (strcmp(line, "physical id") == 0) {
            physical = strtol(colon + 1, NULL, 10);
            saw_physical = true;
        } else if (strcmp(line, "core id") == 0) {
            core = strtol(colon + 1, NULL, 10);
            saw_core = true;
        }
    }
    if (saw_physical && saw_core) {
        add_core_key(keys, &count, physical, core);
    }
    free(line);
    (void)fclose(fp);
    return count > 0 ? (long)count : -1;
}

static void detect_model(char *out, size_t out_len)
{
    FILE *fp;
    char *line = NULL;
    size_t cap = 0;
    ssize_t nread;

    if (out_len == 0) {
        return;
    }
    out[0] = '\0';
    fp = fopen("/proc/cpuinfo", "re");
    if (fp == NULL) {
        return;
    }
    while ((nread = getline(&line, &cap, fp)) != -1) {
        char *colon;

        (void)nread;
        colon = strchr(line, ':');
        if (colon == NULL) {
            continue;
        }
        *colon = '\0';
        sb_trim(line);
        if (strcmp(line, "model name") == 0 || strcmp(line, "Model") == 0) {
            char *value = colon + 1;
            sb_trim(value);
            sb_copy_str(out, out_len, value);
            break;
        }
    }
    free(line);
    (void)fclose(fp);
}

static void sleep_seconds(double seconds)
{
    struct timespec req;

    if (seconds <= 0.0) {
        return;
    }
    req.tv_sec = (time_t)seconds;
    req.tv_nsec = (long)((seconds - (double)req.tv_sec) * 1e9);
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {
    }
}

int sb_run_cpu(const sb_config *cfg, sb_cpu_result *out)
{
    pthread_t *threads = NULL;
    cpu_worker *workers = NULL;
    atomic_bool start;
    atomic_bool running;
    int requested;
    int created = 0;
    int i;
    double started_at;
    double elapsed;
    unsigned long long total_iterations = 0;
    unsigned long long checksum = 0;

    memset(out, 0, sizeof(*out));
    out->status.ok = true;
    out->physical_cores = detect_physical_cores();
    out->logical_cores = detect_logical_cores();
    detect_model(out->model, sizeof(out->model));

    if (cfg->cpu_seconds <= 0) {
        out->ran = false;
        return 0;
    }

    requested = cfg->threads > 0 ? cfg->threads : (int)out->logical_cores;
    if (requested < 1) {
        requested = 1;
    }
    if (requested > CPU_MAX_THREADS) {
        requested = CPU_MAX_THREADS;
    }

    threads = calloc((size_t)requested, sizeof(*threads));
    workers = calloc((size_t)requested, sizeof(*workers));
    if (threads == NULL || workers == NULL) {
        free(threads);
        free(workers);
        out->status.ok = false;
        sb_copy_str(out->status.message, sizeof(out->status.message),
                    "out of memory");
        return -1;
    }

    atomic_init(&start, false);
    atomic_init(&running, true);
    for (i = 0; i < requested; i++) {
        int rc;

        workers[i].start = &start;
        workers[i].running = &running;
        workers[i].seed = (unsigned int)(i + 1);
        rc = pthread_create(&threads[i], NULL, cpu_worker_main, &workers[i]);
        if (rc != 0) {
            out->status.ok = false;
            (void)snprintf(out->status.message, sizeof(out->status.message),
                           "pthread_create failed: %s", strerror(rc));
            break;
        }
        created++;
    }

    if (created == 0) {
        free(threads);
        free(workers);
        return -1;
    }

    started_at = sb_now_sec();
    atomic_store_explicit(&start, true, memory_order_release);
    sleep_seconds((double)cfg->cpu_seconds);
    atomic_store_explicit(&running, false, memory_order_relaxed);

    for (i = 0; i < created; i++) {
        (void)pthread_join(threads[i], NULL);
        total_iterations += workers[i].iterations;
        checksum ^= workers[i].checksum;
    }
    elapsed = sb_now_sec() - started_at;

    out->ran = true;
    out->threads = created;
    out->duration_s = elapsed;
    out->iterations = total_iterations;
    out->checksum = checksum;
    out->ops_per_sec = sb_safe_div((double)total_iterations, elapsed);
    out->score_mops = out->ops_per_sec / 1e6;
    if (elapsed <= 0.0) {
        out->status.ok = false;
        sb_copy_str(out->status.message, sizeof(out->status.message),
                    "invalid elapsed time");
    }
    g_cpu_sink ^= checksum;

    free(threads);
    free(workers);
    return out->status.ok ? 0 : -1;
}
