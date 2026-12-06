/*
 * servea-claim: one-time sandbox handover tokens.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SERVEA_CLAIM_H
#define SERVEA_CLAIM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define SC_SCHEMA_ID "servea.claim.v1"
#define SC_VERSION "0.1.0"

#define SC_TOKEN_LEN 43
#define SC_HASH_HEX_LEN 65
#define SC_ID_LEN 128
#define SC_KEY_LEN 4096
#define SC_MAX_KEYS 16
#define SC_MAX_KEYS_BYTES (256 * 1024)
#define SC_ERR_LEN 256

#define SC_EXIT_OK 0
#define SC_EXIT_SETUP 1
#define SC_EXIT_INVALID 2

typedef enum {
    SC_CMD_NONE = 0,
    SC_CMD_ISSUE,
    SC_CMD_REDEEM
} sc_command;

typedef struct {
    bool json;
    bool help;
    bool version;
    sc_command command;
    const char *sandbox_id;
    long long ttl_sec;
    const char *state_dir;
    const char *token;
    const char *owner;
    const char *auth_keys;
    const char *ssh_keys[SC_MAX_KEYS];
    int ssh_key_count;
    const char *github_user;
    const char *github_keys_file;
    const char *github_keys_url;
} sc_config;

typedef struct {
    char type[64];
    char blob[SC_KEY_LEN];
    char comment[256];
    char normalized[SC_KEY_LEN + 128];
    char full[SC_KEY_LEN + 384];
} sc_ssh_key;

typedef struct {
    char sandbox_id[SC_ID_LEN];
    long long expires_at;
} sc_state_record;

typedef struct {
    char sandbox_id[SC_ID_LEN];
    char owner[SC_ID_LEN];
    long long redeemed_at;
    int keys_added;
} sc_redeem_record;

typedef struct {
    char *full;
    char *normalized;
} sc_key_entry;

typedef struct {
    sc_key_entry *items;
    int count;
    int capacity;
} sc_key_list;

typedef struct {
    int code;
    char error[64];
    char message[SC_ERR_LEN];
} sc_result;

/* token.c */
bool sc_token_generate(char token[SC_TOKEN_LEN + 1], char *err, size_t err_len);
bool sc_token_valid(const char *token);
void sc_token_hash_hex(const char *token, char hex[SC_HASH_HEX_LEN]);
size_t sc_b64url_encode(const uint8_t *data, size_t len, char *out,
                        size_t out_len);
int sc_b64url_decode(const char *text, uint8_t *out, size_t out_len);

/* sshkey.c */
bool sc_ssh_key_validate(const char *line, sc_ssh_key *out,
                         char *err, size_t err_len);
int sc_b64_decode(const char *text, size_t text_len, uint8_t *out,
                  size_t out_len);

/* github.c */
void sc_key_list_init(sc_key_list *list);
void sc_key_list_free(sc_key_list *list);
int sc_key_list_add(sc_key_list *list, const char *line,
                    char *err, size_t err_len);
int sc_key_list_load_file(sc_key_list *list, const char *path,
                          char *err, size_t err_len);
int sc_key_list_load_source(sc_key_list *list, const char *source,
                            char *err, size_t err_len);

/* state.c */
int sc_state_dir_prepare(const char *dir, char *err, size_t err_len);
void sc_state_paths(const char *dir, const char *hash_hex, char *active,
                    size_t active_len, char *burned, size_t burned_len);
int sc_state_write_record(const char *dir, const char *hash_hex,
                          const sc_state_record *rec,
                          char *err, size_t err_len);
int sc_state_read_record(const char *path, sc_state_record *rec,
                         char *err, size_t err_len);
int sc_state_burn(const char *dir, const char *hash_hex,
                  char *err, size_t err_len);
int sc_state_write_redeemed(const char *dir, const char *hash_hex,
                            const sc_redeem_record *rec,
                            char *err, size_t err_len);
int sc_auth_keys_append(const char *auth_keys, const sc_key_list *keys,
                        int *added, char *err, size_t err_len);

/* claim.c */
void sc_result_init(sc_result *res);
void sc_result_set(sc_result *res, int code, const char *error,
                   const char *fmt, ...);
int sc_claim_issue(const sc_config *cfg, sc_result *res);
int sc_claim_redeem(const sc_config *cfg, sc_result *res);

/* main.c */
void sc_print_error(bool json, const char *code, const char *message);

#endif /* SERVEA_CLAIM_H */
