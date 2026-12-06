/*
 * Network benchmark: TCP handshake latency plus a small HTTP download to
 * estimate throughput against a configurable endpoint.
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
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define NET_MAX_DOWNLOAD (32ULL * 1024ULL * 1024ULL)
#define NET_RECV_BUF 65536u
#define NET_LATENCY_SAMPLES 3

#ifdef MSG_NOSIGNAL
#define SB_SEND_FLAGS MSG_NOSIGNAL
#else
#define SB_SEND_FLAGS 0
#endif

static void set_io_timeout(int fd, int timeout_ms)
{
    struct timeval tv;

    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

static int connect_timeout(const struct addrinfo *ai, int timeout_ms,
                           double *rtt_ms)
{
    struct pollfd pfd;
    double started;
    int flags;
    int fd;
    int rc;

    fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (fd < 0) {
        return -1;
    }
    flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        (void)close(fd);
        return -1;
    }

    started = sb_now_sec();
    rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
    if (rc != 0) {
        int so_error = 0;
        socklen_t so_len = sizeof(so_error);

        if (errno != EINPROGRESS) {
            (void)close(fd);
            return -1;
        }
        pfd.fd = fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        do {
            rc = poll(&pfd, 1, timeout_ms);
        } while (rc < 0 && errno == EINTR);
        if (rc <= 0) {
            (void)close(fd);
            return -1;
        }
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &so_len) != 0 ||
            so_error != 0) {
            (void)close(fd);
            return -1;
        }
    }
    if (rtt_ms != NULL) {
        *rtt_ms = (sb_now_sec() - started) * 1000.0;
    }
    (void)fcntl(fd, F_SETFL, flags);
    return fd;
}

static int open_connection(const struct addrinfo *res, int timeout_ms,
                           double *rtt_ms)
{
    const struct addrinfo *ai;

    for (ai = res; ai != NULL; ai = ai->ai_next) {
        int fd = connect_timeout(ai, timeout_ms, rtt_ms);

        if (fd >= 0) {
            return fd;
        }
    }
    return -1;
}

static int send_all(int fd, const char *data, size_t len)
{
    size_t sent = 0;

    while (sent < len) {
        ssize_t n = send(fd, data + sent, len - sent, SB_SEND_FLAGS);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        sent += (size_t)n;
    }
    return 0;
}

static void parse_http_status(const unsigned char *buf, ssize_t len, int *status)
{
    char line[16];
    int code = 0;

    if (len < 12 || memcmp(buf, "HTTP/", 5) != 0) {
        return;
    }
    memcpy(line, buf, 12);
    line[12] = '\0';
    if (sscanf(line, "HTTP/%*d.%*d %d", &code) == 1) {
        *status = code;
    }
}

int sb_run_net(const sb_config *cfg, sb_net_result *out)
{
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    char request[2048];
    double latency_sum = 0.0;
    int latency_samples = 0;
    unsigned long long bytes = 0;
    int fd = -1;
    int rc;
    int i;
    double started;
    double elapsed;

    memset(out, 0, sizeof(*out));
    out->status.ok = true;
    sb_copy_str(out->host, sizeof(out->host), cfg->net_host);
    sb_copy_str(out->port, sizeof(out->port), cfg->net_port);
    sb_copy_str(out->path, sizeof(out->path), cfg->net_path);

    if (cfg->skip_net) {
        out->ran = false;
        out->skipped = true;
        return 0;
    }
    out->ran = true;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    rc = getaddrinfo(cfg->net_host, cfg->net_port, &hints, &res);
    if (rc != 0) {
        out->status.ok = false;
        (void)snprintf(out->status.message, sizeof(out->status.message),
                       "resolve failed: %s", gai_strerror(rc));
        return -1;
    }

    for (i = 0; i < NET_LATENCY_SAMPLES; i++) {
        double rtt = 0.0;
        int probe = open_connection(res, cfg->net_timeout_ms, &rtt);

        if (probe < 0) {
            break;
        }
        (void)close(probe);
        latency_sum += rtt;
        latency_samples++;
    }
    if (latency_samples > 0) {
        out->latency_ms = latency_sum / (double)latency_samples;
    }

    fd = open_connection(res, cfg->net_timeout_ms, NULL);
    if (fd < 0) {
        freeaddrinfo(res);
        out->status.ok = false;
        sb_copy_str(out->status.message, sizeof(out->status.message),
                    "connection failed");
        return -1;
    }
    set_io_timeout(fd, cfg->net_timeout_ms);

    if (strcmp(cfg->net_port, "80") == 0) {
        (void)snprintf(request, sizeof(request),
                       "GET %s HTTP/1.1\r\n"
                       "Host: %s\r\n"
                       "User-Agent: servea-bench/%s\r\n"
                       "Accept: */*\r\n"
                       "Connection: close\r\n\r\n",
                       cfg->net_path, cfg->net_host, SB_VERSION);
    } else {
        (void)snprintf(request, sizeof(request),
                       "GET %s HTTP/1.1\r\n"
                       "Host: %s:%s\r\n"
                       "User-Agent: servea-bench/%s\r\n"
                       "Accept: */*\r\n"
                       "Connection: close\r\n\r\n",
                       cfg->net_path, cfg->net_host, cfg->net_port,
                       SB_VERSION);
    }

    if (send_all(fd, request, strlen(request)) != 0) {
        (void)close(fd);
        freeaddrinfo(res);
        out->status.ok = false;
        sb_copy_str(out->status.message, sizeof(out->status.message),
                    "request send failed");
        return -1;
    }

    started = sb_now_sec();
    for (;;) {
        unsigned char buf[NET_RECV_BUF];
        ssize_t n = recv(fd, buf, sizeof(buf), 0);

        if (n > 0) {
            if (bytes == 0) {
                parse_http_status(buf, n, &out->http_status);
            }
            bytes += (unsigned long long)n;
            if (bytes >= NET_MAX_DOWNLOAD) {
                break;
            }
            continue;
        }
        if (n == 0) {
            break;
        }
        if (errno == EINTR) {
            continue;
        }
        break;
    }
    elapsed = sb_now_sec() - started;
    (void)close(fd);
    freeaddrinfo(res);

    out->bytes = bytes;
    if (bytes == 0) {
        out->status.ok = false;
        sb_copy_str(out->status.message, sizeof(out->status.message),
                    "no data received");
        return -1;
    }
    out->download_mbps =
        sb_safe_div((double)bytes * 8.0, elapsed) / 1e6;
    return 0;
}
