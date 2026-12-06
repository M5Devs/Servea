/*
 * Claim state file, atomic burn, and authorized_keys tests.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "servea_claim.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures = 0;

#define CHECK(condition, message) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "FAIL: %s\n", message); \
            failures++; \
        } \
    } while (0)

int main(void)
{
    char dir[] = "/tmp/servea-claim-test-XXXXXX";
    char hash[SC_HASH_HEX_LEN];
    char active[512];
    char burned[512];
    char redeemed_path[512];
    char auth[256];
    char parent[128];
    char home[64];
    char error[SC_ERR_LEN];
    sc_state_record record;
    sc_state_record readback;
    sc_redeem_record redeemed;
    sc_key_list keys;
    sc_key_entry entry;
    struct stat st;
    FILE *handle;
    char content[512];
    size_t content_len;
    int added = 0;

    if (mkdtemp(dir) == NULL) {
        perror("mkdtemp");
        return 1;
    }
    CHECK(sc_state_dir_prepare(dir, error, sizeof(error)) == 0, error);
    CHECK(stat(dir, &st) == 0 && (st.st_mode & 0777) == 0700,
          "state directory is 0700");

    memset(hash, 'a', 64);
    hash[64] = '\0';
    memset(&record, 0, sizeof(record));
    (void)snprintf(record.sandbox_id, sizeof(record.sandbox_id), "sb-1");
    record.expires_at = 1234567890;

    CHECK(sc_state_write_record(dir, hash, &record, error, sizeof(error)) == 0,
          error);
    sc_state_paths(dir, hash, active, sizeof(active), burned, sizeof(burned));
    CHECK(stat(active, &st) == 0 && (st.st_mode & 0777) == 0600,
          "state file is 0600");
    CHECK(sc_state_read_record(active, &readback, error, sizeof(error)) == 0,
          error);
    CHECK(strcmp(readback.sandbox_id, "sb-1") == 0, "sandbox id round trip");
    CHECK(readback.expires_at == 1234567890, "expiry round trip");
    CHECK(sc_state_write_record(dir, hash, &record, error, sizeof(error)) != 0,
          "state file is not overwritten");

    CHECK(sc_state_burn(dir, hash, error, sizeof(error)) == 0, error);
    CHECK(access(active, F_OK) != 0, "active state file is gone");
    CHECK(access(burned, F_OK) == 0, "burned state file exists");
    CHECK(sc_state_burn(dir, hash, error, sizeof(error)) == 2,
          "second burn is invalid");

    memset(&redeemed, 0, sizeof(redeemed));
    (void)snprintf(redeemed.sandbox_id, sizeof(redeemed.sandbox_id), "sb-1");
    (void)snprintf(redeemed.owner, sizeof(redeemed.owner), "alice");
    redeemed.redeemed_at = 1234567891;
    redeemed.keys_added = 1;
    CHECK(sc_state_write_redeemed(dir, hash, &redeemed,
                                  error, sizeof(error)) == 0, error);
    (void)snprintf(redeemed_path, sizeof(redeemed_path),
                   "%s/%s.redeemed", dir, hash);
    CHECK(access(redeemed_path, F_OK) == 0, "redeemed record exists");

    (void)snprintf(home, sizeof(home), "%s/home", dir);
    (void)snprintf(parent, sizeof(parent), "%s/.ssh", home);
    (void)snprintf(auth, sizeof(auth), "%s/authorized_keys", parent);

    memset(&keys, 0, sizeof(keys));
    memset(&entry, 0, sizeof(entry));
    entry.full = strdup("ssh-ed25519 AAAA test");
    entry.normalized = strdup("ssh-ed25519 AAAA");
    if (entry.full == NULL || entry.normalized == NULL) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }
    keys.items = &entry;
    keys.count = 1;
    keys.capacity = 1;

    CHECK(sc_auth_keys_append(auth, &keys, &added, error, sizeof(error)) == 0,
          error);
    CHECK(added == 1, "one key appended");
    added = 0;
    CHECK(sc_auth_keys_append(auth, &keys, &added, error, sizeof(error)) == 0,
          error);
    CHECK(added == 0, "duplicate key is skipped");
    CHECK(stat(auth, &st) == 0 && (st.st_mode & 0777) == 0600,
          "authorized_keys is 0600");
    CHECK(stat(parent, &st) == 0 && (st.st_mode & 0777) == 0700,
          "auth directory is 0700");

    handle = fopen(auth, "re");
    CHECK(handle != NULL, "authorized_keys readable");
    if (handle != NULL) {
        content_len = fread(content, 1, sizeof(content) - 1, handle);
        content[content_len] = '\0';
        (void)fclose(handle);
        CHECK(strstr(content, "ssh-ed25519 AAAA test\n") != NULL,
              "key is written with a trailing newline");
        CHECK(strstr(content, "ssh-ed25519 AAAA test\nssh-ed25519") == NULL,
              "key is not duplicated");
    }

    free(entry.full);
    free(entry.normalized);
    (void)unlink(auth);
    (void)rmdir(parent);
    (void)rmdir(home);
    (void)unlink(burned);
    (void)unlink(redeemed_path);
    (void)rmdir(dir);

    if (failures == 0) {
        printf("test_claim_state: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
