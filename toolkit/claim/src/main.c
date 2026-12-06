/*
 * servea-claim command-line entry point.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "servea_claim.h"

#include "servea_json.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void sc_usage(FILE *out)
{
    fprintf(out,
            "Usage:\n"
            "  servea-claim issue --sandbox-id ID --ttl-sec SEC "
            "--state-dir DIR [--json]\n"
            "  servea-claim redeem --token TOKEN --owner ID --auth-keys PATH\n"
            "                      --state-dir DIR "
            "(--ssh-key KEY | --github-user USER) [--ssh-key KEY ...]\n"
            "                      [--github-keys-file PATH | "
            "--github-keys-url URL] [--json]\n"
            "\n"
            "Options:\n"
            "  --json                 emit one servea.claim.v1 JSON object\n"
            "  --help, -h             show this help\n"
            "  --version              show the version\n"
            "\n"
            "Exit codes:\n"
            "  0  success\n"
            "  1  bad arguments or setup failure\n"
            "  2  invalid, expired, or already-burned token\n");
}

static bool sc_valid_id(const char *value)
{
    size_t len;
    size_t i;

    if (value == NULL) {
        return false;
    }
    len = strlen(value);
    if (len == 0 || len >= SC_ID_LEN) {
        return false;
    }
    for (i = 0; i < len; i++) {
        char c = value[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' ||
              c == ':' || c == '@' || c == '-')) {
            return false;
        }
    }
    return true;
}

static bool sc_valid_github_user(const char *value)
{
    size_t len;
    size_t i;

    if (value == NULL) {
        return false;
    }
    len = strlen(value);
    if (len == 0 || len > 39) {
        return false;
    }
    for (i = 0; i < len; i++) {
        char c = value[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '-')) {
            return false;
        }
    }
    return true;
}

static bool sc_match_option(int argc, char **argv, int *index,
                            const char *name, const char **value, bool *ok)
{
    const char *arg = argv[*index];
    size_t len = strlen(name);

    if (strcmp(arg, name) == 0) {
        if (*index + 1 >= argc) {
            *ok = false;
            return true;
        }
        (*index)++;
        *value = argv[*index];
        return true;
    }
    if (strncmp(arg, name, len) == 0 && arg[len] == '=') {
        *value = arg + len + 1;
        return true;
    }
    return false;
}

static int sc_arg_error(bool json, const char *message)
{
    sc_print_error(json, "invalid_arguments", message);
    return SC_EXIT_SETUP;
}

void sc_print_error(bool json, const char *code, const char *message)
{
    if (json) {
        sb_json output;

        sb_json_init(&output);
        sb_json_obj_open(&output);
        sb_json_kv_str(&output, "schema", SC_SCHEMA_ID);
        sb_json_kv_bool(&output, "ok", false);
        sb_json_kv_str(&output, "error", code);
        sb_json_kv_str(&output, "message", message);
        sb_json_obj_close(&output);
        printf("%s\n", sb_json_cstr(&output));
        sb_json_free(&output);
        return;
    }
    fprintf(stderr, "servea-claim: %s: %s\n", code, message);
}

int main(int argc, char **argv)
{
    sc_config cfg;
    sc_result result;
    bool json_requested = false;
    bool ok;
    const char *value;
    int i;
    int rc;

    memset(&cfg, 0, sizeof(cfg));
    cfg.command = SC_CMD_NONE;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) {
            json_requested = true;
        }
    }

    if (argc < 2) {
        sc_usage(stderr);
        return SC_EXIT_SETUP;
    }
    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
        sc_usage(stdout);
        return SC_EXIT_OK;
    }
    if (strcmp(argv[1], "--version") == 0) {
        printf("servea-claim %s\n", SC_VERSION);
        return SC_EXIT_OK;
    }
    if (strcmp(argv[1], "issue") == 0) {
        cfg.command = SC_CMD_ISSUE;
    } else if (strcmp(argv[1], "redeem") == 0) {
        cfg.command = SC_CMD_REDEEM;
    } else {
        sc_print_error(json_requested, "invalid_command",
                       "expected 'issue' or 'redeem'");
        sc_usage(stderr);
        return SC_EXIT_SETUP;
    }

    for (i = 2; i < argc; i++) {
        const char *arg = argv[i];

        if (strcmp(arg, "--json") == 0) {
            cfg.json = true;
            continue;
        }
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            sc_usage(stdout);
            return SC_EXIT_OK;
        }
        if (strcmp(arg, "--version") == 0) {
            printf("servea-claim %s\n", SC_VERSION);
            return SC_EXIT_OK;
        }

        value = NULL;
        ok = true;
        if (sc_match_option(argc, argv, &i, "--sandbox-id", &value, &ok)) {
            if (!ok) {
                return sc_arg_error(json_requested,
                                    "--sandbox-id needs a value");
            }
            cfg.sandbox_id = value;
            continue;
        }
        if (sc_match_option(argc, argv, &i, "--ttl-sec", &value, &ok)) {
            char *end = NULL;
            long long ttl;
            if (!ok) {
                return sc_arg_error(json_requested,
                                    "--ttl-sec needs a value");
            }
            errno = 0;
            ttl = strtoll(value, &end, 10);
            if (errno != 0 || end == value || *end != '\0' ||
                ttl < 1 || ttl > 31536000LL) {
                return sc_arg_error(json_requested,
                                    "--ttl-sec must be between 1 and 31536000");
            }
            cfg.ttl_sec = ttl;
            continue;
        }
        if (sc_match_option(argc, argv, &i, "--state-dir", &value, &ok)) {
            if (!ok) {
                return sc_arg_error(json_requested,
                                    "--state-dir needs a value");
            }
            cfg.state_dir = value;
            continue;
        }
        if (sc_match_option(argc, argv, &i, "--token", &value, &ok)) {
            if (!ok) {
                return sc_arg_error(json_requested, "--token needs a value");
            }
            cfg.token = value;
            continue;
        }
        if (sc_match_option(argc, argv, &i, "--owner", &value, &ok)) {
            if (!ok) {
                return sc_arg_error(json_requested, "--owner needs a value");
            }
            cfg.owner = value;
            continue;
        }
        if (sc_match_option(argc, argv, &i, "--auth-keys", &value, &ok)) {
            if (!ok) {
                return sc_arg_error(json_requested,
                                    "--auth-keys needs a value");
            }
            cfg.auth_keys = value;
            continue;
        }
        if (sc_match_option(argc, argv, &i, "--ssh-key", &value, &ok)) {
            if (!ok) {
                return sc_arg_error(json_requested,
                                    "--ssh-key needs a value");
            }
            if (cfg.ssh_key_count >= SC_MAX_KEYS) {
                return sc_arg_error(json_requested,
                                    "too many --ssh-key values");
            }
            cfg.ssh_keys[cfg.ssh_key_count++] = value;
            continue;
        }
        if (sc_match_option(argc, argv, &i, "--github-user", &value, &ok)) {
            if (!ok) {
                return sc_arg_error(json_requested,
                                    "--github-user needs a value");
            }
            cfg.github_user = value;
            continue;
        }
        if (sc_match_option(argc, argv, &i, "--github-keys-file",
                            &value, &ok)) {
            if (!ok) {
                return sc_arg_error(json_requested,
                                    "--github-keys-file needs a value");
            }
            cfg.github_keys_file = value;
            continue;
        }
        if (sc_match_option(argc, argv, &i, "--github-keys-url",
                            &value, &ok)) {
            if (!ok) {
                return sc_arg_error(json_requested,
                                    "--github-keys-url needs a value");
            }
            cfg.github_keys_url = value;
            continue;
        }
        if (arg[0] == '-') {
            return sc_arg_error(json_requested, "unknown option");
        }
        return sc_arg_error(json_requested, "unexpected argument");
    }

    if (cfg.command == SC_CMD_ISSUE) {
        if (cfg.sandbox_id == NULL) {
            return sc_arg_error(cfg.json, "issue requires --sandbox-id");
        }
        if (!sc_valid_id(cfg.sandbox_id)) {
            return sc_arg_error(cfg.json, "invalid --sandbox-id");
        }
        if (cfg.ttl_sec < 1) {
            return sc_arg_error(cfg.json, "issue requires --ttl-sec");
        }
        if (cfg.state_dir == NULL || *cfg.state_dir == '\0') {
            return sc_arg_error(cfg.json, "issue requires --state-dir");
        }
    } else {
        if (cfg.token == NULL || *cfg.token == '\0') {
            return sc_arg_error(cfg.json, "redeem requires --token");
        }
        if (cfg.owner == NULL) {
            return sc_arg_error(cfg.json, "redeem requires --owner");
        }
        if (!sc_valid_id(cfg.owner)) {
            return sc_arg_error(cfg.json, "invalid --owner");
        }
        if (cfg.auth_keys == NULL || *cfg.auth_keys == '\0') {
            return sc_arg_error(cfg.json, "redeem requires --auth-keys");
        }
        if (cfg.state_dir == NULL || *cfg.state_dir == '\0') {
            return sc_arg_error(cfg.json, "redeem requires --state-dir");
        }
        if (cfg.ssh_key_count == 0 && cfg.github_user == NULL &&
            cfg.github_keys_file == NULL && cfg.github_keys_url == NULL) {
            return sc_arg_error(cfg.json,
                                "redeem requires --ssh-key or --github-user");
        }
        if (cfg.github_user != NULL && !sc_valid_github_user(cfg.github_user)) {
            return sc_arg_error(cfg.json, "invalid --github-user");
        }
    }

    sc_result_init(&result);
    if (cfg.command == SC_CMD_ISSUE) {
        rc = sc_claim_issue(&cfg, &result);
    } else {
        rc = sc_claim_redeem(&cfg, &result);
    }
    if (rc != SC_EXIT_OK) {
        sc_print_error(cfg.json, result.error, result.message);
    }
    return rc;
}
