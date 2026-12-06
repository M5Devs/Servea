/*
 * SSH public-key validation tests.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "servea_claim.h"

#include <stdio.h>
#include <string.h>

#define ED25519_KEY \
    "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIAABAgMEBQYHCAkKCwwNDg8QERITFBUWFxgZGhscHR4f test@servea"
#define ED25519_BLOB \
    "AAAAC3NzaC1lZDI1NTE5AAAAIAABAgMEBQYHCAkKCwwNDg8QERITFBUWFxgZGhscHR4f"
#define ED25519_NO_COMMENT "ssh-ed25519 " ED25519_BLOB
#define RSA_KEY \
    "ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAAAgH9/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/f39/ rsa@servea"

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
    sc_ssh_key key;
    char error[SC_ERR_LEN];
    uint8_t decoded[64];
    int n;

    CHECK(sc_ssh_key_validate(ED25519_KEY, &key, error, sizeof(error)),
          error);
    CHECK(strcmp(key.type, "ssh-ed25519") == 0, "ed25519 type");
    CHECK(strcmp(key.comment, "test@servea") == 0, "ed25519 comment");
    CHECK(strncmp(key.normalized, "ssh-ed25519 ", 12) == 0,
          "normalized key excludes the comment");
    CHECK(strstr(key.full, "test@servea") != NULL, "full key keeps comment");

    CHECK(sc_ssh_key_validate(ED25519_NO_COMMENT, &key, error, sizeof(error)),
          error);
    CHECK(strcmp(key.comment, "") == 0, "missing comment is accepted");
    CHECK(strcmp(key.full, ED25519_NO_COMMENT) == 0,
          "key without comment round-trips");

    CHECK(sc_ssh_key_validate(RSA_KEY, &key, error, sizeof(error)), error);
    CHECK(strcmp(key.type, "ssh-rsa") == 0, "rsa type");

    CHECK(!sc_ssh_key_validate("", &key, error, sizeof(error)),
          "empty key rejected");
    CHECK(!sc_ssh_key_validate("not-a-key", &key, error, sizeof(error)),
          "garbage rejected");
    CHECK(!sc_ssh_key_validate("ssh-ed25519 !!!!", &key, error, sizeof(error)),
          "invalid base64 rejected");
    CHECK(!sc_ssh_key_validate("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5", &key,
                               error, sizeof(error)),
          "truncated blob rejected");
    CHECK(!sc_ssh_key_validate("ssh-rsa " ED25519_BLOB, &key,
                               error, sizeof(error)),
          "blob/type mismatch rejected");
    CHECK(!sc_ssh_key_validate("ssh-dss AAAAB3NzaC1kc3M=", &key,
                               error, sizeof(error)),
          "unsupported key type rejected");
    CHECK(!sc_ssh_key_validate(ED25519_KEY "\n" ED25519_KEY, &key,
                               error, sizeof(error)),
          "multiline key rejected");

    n = sc_b64_decode("aGVsbG8=", 8, decoded, sizeof(decoded));
    CHECK(n == 5, "base64 decode length");
    CHECK(memcmp(decoded, "hello", 5) == 0, "base64 decode content");
    CHECK(sc_b64_decode("aGVsbG8", 7, decoded, sizeof(decoded)) == -1,
          "unpadded base64 rejected");
    CHECK(sc_b64_decode("aGVsbG8=AAAA", 12, decoded, sizeof(decoded)) == -1,
          "misplaced padding rejected");
    CHECK(sc_b64_decode("====", 4, decoded, sizeof(decoded)) == -1,
          "invalid base64 rejected");

    if (failures == 0) {
        printf("test_claim_sshkey: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
