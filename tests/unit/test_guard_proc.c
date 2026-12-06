/*
 * Unit tests for servea-guard /proc parsers and mining-port matching.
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

static void test_parse_stat_basic(void)
{
    const char *line =
        "1234 (python3 worker) S 1 1234 1234 0 -1 4194560 100 0 0 0 55 66 "
        "0 0 20 0 1 0 999 123456 789 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0";
    sg_proc_stat stat;

    CHECK(sg_parse_stat(line, &stat));
    CHECK(stat.pid == 1234);
    CHECK(stat.state == 'S');
    CHECK(stat.pgrp == 1234);
    CHECK(stat.utime == 55);
    CHECK(stat.stime == 66);
    CHECK(stat.rss_pages == 789);
}

static void test_parse_stat_comm_with_parens(void)
{
    const char *line =
        "99 (weird)name) R 7 99 99 0 -1 0 1 2 3 4 10 20 0 0 20 0 2 0 5 1000 "
        "321 0 0";
    sg_proc_stat stat;

    CHECK(sg_parse_stat(line, &stat));
    CHECK(stat.pid == 99);
    CHECK(stat.state == 'R');
    CHECK(stat.pgrp == 99);
    CHECK(stat.utime == 10);
    CHECK(stat.stime == 20);
    CHECK(stat.rss_pages == 321);
}

static void test_parse_stat_invalid(void)
{
    sg_proc_stat stat;

    CHECK(!sg_parse_stat("", &stat));
    CHECK(!sg_parse_stat("garbage", &stat));
    CHECK(!sg_parse_stat("1234 (short) S 1 1234", &stat));
    CHECK(!sg_parse_stat(NULL, &stat));
}

static void test_parse_net_line_ipv4(void)
{
    const char *line =
        "   1: 0100007F:9C40 0100007F:0D05 01 00000000:00000000 "
        "00:00000000 00000000  1000        0 123456 1 "
        "0000000000000000 100 0 0 10 0";
    sg_net_conn conn;

    CHECK(sg_parse_net_line(line, &conn));
    CHECK_STR(conn.local_addr, "0100007F");
    CHECK(conn.local_port == 40000);
    CHECK_STR(conn.remote_addr, "0100007F");
    CHECK(conn.remote_port == 3333);
    CHECK(conn.state == 1);
    CHECK(conn.uid == 1000);
    CHECK(conn.inode == 123456);
}

static void test_parse_net_line_listen(void)
{
    const char *line =
        "   0: 0100007F:0D05 00000000:0000 0A 00000000:00000000 "
        "00:00000000 00000000     0        0 98765 1 "
        "0000000000000000 100 0 0 10 0";
    sg_net_conn conn;

    CHECK(sg_parse_net_line(line, &conn));
    CHECK(conn.state == 10);
    CHECK(conn.remote_port == 0);
    CHECK(conn.inode == 98765);
}

static void test_parse_net_line_ipv6(void)
{
    const char *line =
        "  12: 00000000000000000000000001000000:1F90 "
        "00000000000000000000000001000000:0D05 01 "
        "00000000:00000000 00:00000000 00000000  1000 0 555 1 "
        "0000000000000000 100 0 0 10 0";
    sg_net_conn conn;

    CHECK(sg_parse_net_line(line, &conn));
    CHECK(conn.remote_port == 3333);
    CHECK(conn.inode == 555);
}

static void test_parse_net_line_header(void)
{
    sg_net_conn conn;

    CHECK(!sg_parse_net_line(
        "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when "
        "retrnsmt   uid  timeout inode",
        &conn));
    CHECK(!sg_parse_net_line("", &conn));
}

static void test_mining_ports(void)
{
    CHECK(sg_is_mining_port(3333));
    CHECK(sg_is_mining_port(4444));
    CHECK(sg_is_mining_port(5555));
    CHECK(sg_is_mining_port(7777));
    CHECK(sg_is_mining_port(14444));
    CHECK(!sg_is_mining_port(80));
    CHECK(!sg_is_mining_port(443));
    CHECK(!sg_is_mining_port(8080));
    CHECK(!sg_is_mining_port(3334));
}

int main(void)
{
    test_parse_stat_basic();
    test_parse_stat_comm_with_parens();
    test_parse_stat_invalid();
    test_parse_net_line_ipv4();
    test_parse_net_line_listen();
    test_parse_net_line_ipv6();
    test_parse_net_line_header();
    test_mining_ports();

    if (g_failures != 0) {
        (void)fprintf(stderr, "test_guard_proc: %d failure(s)\n", g_failures);
        return 1;
    }
    (void)printf("test_guard_proc: all checks passed\n");
    return 0;
}
