/*
 * servea-claim issue/redeem orchestration.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "servea_claim.h"

#include "servea_json.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define SC_PATH_LEN 4096
#define SC_MAX_TTL_SEC 31536000LL

void sc_result_init(sc_result *res)
{
    res->code = SC_EXIT_OK;
    res->error[0] = '\0';
    res->message[0] = '\0';
}

void sc_result_set(sc_result *res, int code, const char *error,
                   const char *fmt, ...)
{
    va_list args;

    res->code = code;
    (void)snprintf(res->error, sizeof(res->error), "%s",
                   error != NULL ? error : "error");
    va_start(args, fmt);
    (void)vsnprintf(res->message, sizeof(res->message), fmt, args);
    va_end(args);
}

static void sc_emit_issue(const sc_config *cfg, const char *token,
                          const char *hash, const sc_state_record *rec,
                          const char *state_file)
{
    if (cfg->json) {
        sb_json json;

        sb_json_init(&json);
        sb_json_obj_open(&json);
        sb_json_kv_str(&json, "schema", SC_SCHEMA_ID);
        sb_json_kv_str(&json, "command", "issue");
        sb_json_kv_str(&json, "sandbox_id", cfg->sandbox_id);
        sb_json_kv_str(&json, "token", token);
        sb_json_kv_str(&json, "token_sha256", hash);
        sb_json_kv_int(&json, "expires_at", rec->expires_at);
        sb_json_kv_int(&json, "ttl_sec", cfg->ttl_sec);
        sb_json_kv_str(&json, "state_file", state_file);
        sb_json_obj_close(&json);
        printf("%s\n", sb_json_cstr(&json));
        sb_json_free(&json);
        return;
    }
    printf("token: %s\n", token);
    printf("sandbox_id: %s\n", cfg->sandbox_id);
    printf("expires_at: %lld\n", rec->expires_at);
    printf("state_file: %s\n", state_file);
    printf("note: the token is shown once; only its SHA-256 hash is stored\n");
}

static void sc_emit_redeem(const sc_config *cfg, const sc_state_record *rec,
                           const char *hash, int keys_added,
                           long long redeemed_at)
{
    if (cfg->json) {
        sb_json json;

        sb_json_init(&json);
        sb_json_obj_open(&json);
        sb_json_kv_str(&json, "schema", SC_SCHEMA_ID);
        sb_json_kv_str(&json, "command", "redeem");
        sb_json_kv_str(&json, "sandbox_id", rec->sandbox_id);
        sb_json_kv_str(&json, "owner", cfg->owner);
        sb_json_kv_str(&json, "token_sha256", hash);
        sb_json_kv_int(&json, "keys_added", keys_added);
        sb_json_kv_str(&json, "auth_keys", cfg->auth_keys);
        sb_json_kv_int(&json, "redeemed_at", redeemed_at);
        sb_json_obj_close(&json);
        printf("%s\n", sb_json_cstr(&json));
        sb_json_free(&json);
        return;
    }
    printf("redeemed sandbox %s for %s\n", rec->sandbox_id, cfg->owner);
    printf("keys_added: %d\n", keys_added);
    printf("auth_keys: %s\n", cfg->auth_keys);
}

int sc_claim_issue(const sc_config *cfg, sc_result *res)
{
    char token[SC_TOKEN_LEN + 1];
    char hash[SC_HASH_HEX_LEN];
    char path[SC_PATH_LEN];
    char error[SC_ERR_LEN];
    sc_state_record rec;
    long long now;

    if (cfg->sandbox_id == NULL || *cfg->sandbox_id == '\0' ||
        cfg->state_dir == NULL || *cfg->state_dir == '\0') {
        sc_result_set(res, SC_EXIT_SETUP, "missing_argument",
                      "sandbox-id and state-dir are required");
        return SC_EXIT_SETUP;
    }
    if (cfg->ttl_sec < 1 || cfg->ttl_sec > SC_MAX_TTL_SEC) {
        sc_result_set(res, SC_EXIT_SETUP, "invalid_ttl",
                      "ttl-sec must be between 1 and %lld", SC_MAX_TTL_SEC);
        return SC_EXIT_SETUP;
    }
    if (sc_state_dir_prepare(cfg->state_dir, error, sizeof(error)) != 0) {
        sc_result_set(res, SC_EXIT_SETUP, "state_dir_failed", "%s", error);
        return SC_EXIT_SETUP;
    }
    if (!sc_token_generate(token, error, sizeof(error))) {
        sc_result_set(res, SC_EXIT_SETUP, "token_failed", "%s", error);
        return SC_EXIT_SETUP;
    }
    sc_token_hash_hex(token, hash);

    now = (long long)time(NULL);
    {
        size_t id_len = strlen(cfg->sandbox_id);
        if (id_len >= sizeof(rec.sandbox_id)) {
            sc_result_set(res, SC_EXIT_SETUP, "invalid_sandbox_id",
                          "sandbox id is too long");
            return SC_EXIT_SETUP;
        }
        memcpy(rec.sandbox_id, cfg->sandbox_id, id_len + 1);
    }
    rec.expires_at = now + cfg->ttl_sec;
    if (sc_state_write_record(cfg->state_dir, hash, &rec,
                              error, sizeof(error)) != 0) {
        sc_result_set(res, SC_EXIT_SETUP, "state_write_failed",
                      "%s", error);
        return SC_EXIT_SETUP;
    }
    if (snprintf(path, sizeof(path), "%s/%s.json",
                 cfg->state_dir, hash) >= (int)sizeof(path)) {
        sc_result_set(res, SC_EXIT_SETUP, "state_path_failed",
                      "state path is too long");
        return SC_EXIT_SETUP;
    }

    sc_emit_issue(cfg, token, hash, &rec, path);
    return SC_EXIT_OK;
}

int sc_claim_redeem(const sc_config *cfg, sc_result *res)
{
    sc_key_list keys;
    sc_state_record rec;
    sc_redeem_record redeemed;
    char hash[SC_HASH_HEX_LEN];
    char active[SC_PATH_LEN];
    char burned[SC_PATH_LEN];
    char error[SC_ERR_LEN];
    int keys_added = 0;
    long long now;
    int rc;
    int i;

    if (!sc_token_valid(cfg->token)) {
        sc_result_set(res, SC_EXIT_INVALID, "invalid_token",
                      "claim token format is invalid");
        return SC_EXIT_INVALID;
    }
    if (cfg->owner == NULL || *cfg->owner == '\0' ||
        cfg->auth_keys == NULL || *cfg->auth_keys == '\0' ||
        cfg->state_dir == NULL || *cfg->state_dir == '\0') {
        sc_result_set(res, SC_EXIT_SETUP, "missing_argument",
                      "owner, auth-keys, and state-dir are required");
        return SC_EXIT_SETUP;
    }

    sc_key_list_init(&keys);
    for (i = 0; i < cfg->ssh_key_count; i++) {
        if (sc_key_list_add(&keys, cfg->ssh_keys[i],
                            error, sizeof(error)) != 0) {
            sc_result_set(res, SC_EXIT_SETUP, "invalid_ssh_key",
                          "%s", error);
            sc_key_list_free(&keys);
            return SC_EXIT_SETUP;
        }
    }
    if (cfg->github_keys_file != NULL) {
        if (sc_key_list_load_file(&keys, cfg->github_keys_file,
                                  error, sizeof(error)) != 0) {
            sc_result_set(res, SC_EXIT_SETUP, "github_keys_failed",
                          "%s", error);
            sc_key_list_free(&keys);
            return SC_EXIT_SETUP;
        }
    }
    if (cfg->github_keys_url != NULL) {
        if (sc_key_list_load_source(&keys, cfg->github_keys_url,
                                    error, sizeof(error)) != 0) {
            sc_result_set(res, SC_EXIT_SETUP, "github_keys_failed",
                          "%s", error);
            sc_key_list_free(&keys);
            return SC_EXIT_SETUP;
        }
    }
    if (cfg->github_user != NULL && cfg->github_keys_file == NULL &&
        cfg->github_keys_url == NULL) {
        char url[512];
        if (snprintf(url, sizeof(url), "https://github.com/%s.keys",
                     cfg->github_user) >= (int)sizeof(url)) {
            sc_result_set(res, SC_EXIT_SETUP, "github_keys_failed",
                          "GitHub URL is too long");
            sc_key_list_free(&keys);
            return SC_EXIT_SETUP;
        }
        if (sc_key_list_load_source(&keys, url, error, sizeof(error)) != 0) {
            sc_result_set(res, SC_EXIT_SETUP, "github_keys_failed",
                          "%s", error);
            sc_key_list_free(&keys);
            return SC_EXIT_SETUP;
        }
    }
    if (keys.count == 0) {
        sc_result_set(res, SC_EXIT_SETUP, "no_keys",
                      "no valid SSH keys were supplied");
        sc_key_list_free(&keys);
        return SC_EXIT_SETUP;
    }

    if (sc_state_dir_prepare(cfg->state_dir, error, sizeof(error)) != 0) {
        sc_result_set(res, SC_EXIT_SETUP, "state_dir_failed", "%s", error);
        sc_key_list_free(&keys);
        return SC_EXIT_SETUP;
    }
    sc_token_hash_hex(cfg->token, hash);
    sc_state_paths(cfg->state_dir, hash, active, sizeof(active),
                   burned, sizeof(burned));
    if (active[0] == '\0' || burned[0] == '\0') {
        sc_result_set(res, SC_EXIT_SETUP, "state_path_failed",
                      "state path is too long");
        sc_key_list_free(&keys);
        return SC_EXIT_SETUP;
    }

    rc = sc_state_read_record(active, &rec, error, sizeof(error));
    if (rc == 2) {
        if (access(burned, F_OK) == 0) {
            sc_result_set(res, SC_EXIT_INVALID, "token_burned",
                          "claim token has already been redeemed");
        } else {
            sc_result_set(res, SC_EXIT_INVALID, "unknown_token",
                          "claim token is not known");
        }
        sc_key_list_free(&keys);
        return SC_EXIT_INVALID;
    }
    if (rc != 0) {
        sc_result_set(res, SC_EXIT_SETUP, "state_read_failed",
                      "%s", error);
        sc_key_list_free(&keys);
        return SC_EXIT_SETUP;
    }

    now = (long long)time(NULL);
    if (now >= rec.expires_at) {
        sc_result_set(res, SC_EXIT_INVALID, "token_expired",
                      "claim token expired at %lld", rec.expires_at);
        sc_key_list_free(&keys);
        return SC_EXIT_INVALID;
    }

    rc = sc_state_burn(cfg->state_dir, hash, error, sizeof(error));
    if (rc == 2) {
        sc_result_set(res, SC_EXIT_INVALID, "token_burned",
                      "claim token has already been redeemed");
        sc_key_list_free(&keys);
        return SC_EXIT_INVALID;
    }
    if (rc != 0) {
        sc_result_set(res, SC_EXIT_SETUP, "burn_failed", "%s", error);
        sc_key_list_free(&keys);
        return SC_EXIT_SETUP;
    }

    if (sc_auth_keys_append(cfg->auth_keys, &keys, &keys_added,
                            error, sizeof(error)) != 0) {
        sc_result_set(res, SC_EXIT_SETUP, "auth_keys_failed",
                      "%s", error);
        sc_key_list_free(&keys);
        return SC_EXIT_SETUP;
    }

    {
        size_t id_len = strlen(rec.sandbox_id);
        size_t owner_len = strlen(cfg->owner);
        if (id_len >= sizeof(redeemed.sandbox_id) ||
            owner_len >= sizeof(redeemed.owner)) {
            sc_result_set(res, SC_EXIT_SETUP, "invalid_identity",
                          "sandbox id or owner is too long");
            sc_key_list_free(&keys);
            return SC_EXIT_SETUP;
        }
        memcpy(redeemed.sandbox_id, rec.sandbox_id, id_len + 1);
        memcpy(redeemed.owner, cfg->owner, owner_len + 1);
    }
    redeemed.redeemed_at = now;
    redeemed.keys_added = keys_added;
    if (sc_state_write_redeemed(cfg->state_dir, hash, &redeemed,
                                error, sizeof(error)) != 0) {
        sc_result_set(res, SC_EXIT_SETUP, "state_write_failed",
                      "%s", error);
        sc_key_list_free(&keys);
        return SC_EXIT_SETUP;
    }

    sc_emit_redeem(cfg, &rec, hash, keys_added, now);
    sc_key_list_free(&keys);
    return SC_EXIT_OK;
}
