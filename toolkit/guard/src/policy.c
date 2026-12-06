/*
 * Sustained-abuse state machine for servea-guard.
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

void sg_policy_init(sg_policy *policy, double threshold, double sustained_sec)
{
    policy->threshold = threshold;
    policy->sustained_sec = sustained_sec;
    policy->above_since = -1.0;
    policy->fired = false;
}

void sg_policy_update(sg_policy *policy, double now, double cpu_percent)
{
    if (policy->fired) {
        return;
    }
    if (cpu_percent >= policy->threshold) {
        if (policy->above_since < 0.0) {
            policy->above_since = now;
        }
    } else {
        policy->above_since = -1.0;
    }
}

bool sg_policy_exceeded(const sg_policy *policy, double now)
{
    if (policy->fired || policy->above_since < 0.0) {
        return false;
    }
    return (now - policy->above_since) >= policy->sustained_sec;
}

double sg_policy_above_sec(const sg_policy *policy, double now)
{
    double elapsed;

    if (policy->above_since < 0.0) {
        return 0.0;
    }
    elapsed = now - policy->above_since;
    return elapsed > 0.0 ? elapsed : 0.0;
}
