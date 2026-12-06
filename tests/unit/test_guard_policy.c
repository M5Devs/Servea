/*
 * Unit tests for the servea-guard sustained-abuse policy.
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

static int g_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            (void)fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__,     \
                          __LINE__, #cond);                                  \
            g_failures++;                                                    \
        }                                                                    \
    } while (0)

static void test_short_burst_never_fires(void)
{
    sg_policy policy;

    sg_policy_init(&policy, 50.0, 1.0);
    sg_policy_update(&policy, 0.0, 100.0);
    sg_policy_update(&policy, 0.2, 100.0);
    sg_policy_update(&policy, 0.4, 100.0);
    sg_policy_update(&policy, 0.6, 100.0);
    CHECK(!sg_policy_exceeded(&policy, 0.6));
    CHECK(!sg_policy_exceeded(&policy, 0.99));
}

static void test_sustained_window_fires(void)
{
    sg_policy policy;

    sg_policy_init(&policy, 50.0, 1.0);
    sg_policy_update(&policy, 0.0, 99.0);
    CHECK(!sg_policy_exceeded(&policy, 0.5));
    CHECK(!sg_policy_exceeded(&policy, 0.999));
    CHECK(sg_policy_exceeded(&policy, 1.0));
    CHECK(sg_policy_exceeded(&policy, 1.5));
}

static void test_drop_below_threshold_resets(void)
{
    sg_policy policy;

    sg_policy_init(&policy, 50.0, 1.0);
    sg_policy_update(&policy, 0.0, 99.0);
    sg_policy_update(&policy, 0.8, 99.0);
    CHECK(!sg_policy_exceeded(&policy, 0.9));
    sg_policy_update(&policy, 0.9, 10.0);
    CHECK(!sg_policy_exceeded(&policy, 1.0));
    CHECK(policy.above_since < 0.0);

    /* A new burst must serve the full window again. */
    sg_policy_update(&policy, 1.0, 99.0);
    CHECK(!sg_policy_exceeded(&policy, 1.9));
    CHECK(sg_policy_exceeded(&policy, 2.0));
}

static void test_threshold_equality_counts(void)
{
    sg_policy policy;

    sg_policy_init(&policy, 75.0, 0.5);
    sg_policy_update(&policy, 2.0, 75.0);
    CHECK(sg_policy_exceeded(&policy, 2.5));
}

static void test_fired_blocks_further_updates(void)
{
    sg_policy policy;

    sg_policy_init(&policy, 50.0, 1.0);
    sg_policy_update(&policy, 0.0, 99.0);
    CHECK(sg_policy_exceeded(&policy, 1.0));
    policy.fired = true;
    sg_policy_update(&policy, 1.1, 100.0);
    CHECK(!sg_policy_exceeded(&policy, 5.0));
}

static void test_above_seconds(void)
{
    sg_policy policy;

    sg_policy_init(&policy, 50.0, 1.0);
    CHECK(sg_policy_above_sec(&policy, 0.0) == 0.0);
    sg_policy_update(&policy, 1.0, 80.0);
    CHECK(sg_policy_above_sec(&policy, 1.5) > 0.49);
    CHECK(sg_policy_above_sec(&policy, 1.5) < 0.51);
    sg_policy_update(&policy, 2.0, 10.0);
    CHECK(sg_policy_above_sec(&policy, 2.5) == 0.0);
}

int main(void)
{
    test_short_burst_never_fires();
    test_sustained_window_fires();
    test_drop_below_threshold_resets();
    test_threshold_equality_counts();
    test_fired_blocks_further_updates();
    test_above_seconds();

    if (g_failures != 0) {
        (void)fprintf(stderr, "test_guard_policy: %d failure(s)\n", g_failures);
        return 1;
    }
    (void)printf("test_guard_policy: all checks passed\n");
    return 0;
}
