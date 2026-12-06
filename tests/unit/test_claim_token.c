/*
 * Claim token generation, validation, and hashing tests.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "servea_claim.h"

#include <stdio.h>
#include <string.h>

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
    char token[SC_TOKEN_LEN + 1];
    char token2[SC_TOKEN_LEN + 1];
    char error[SC_ERR_LEN];
    char hash_a[SC_HASH_HEX_LEN];
    char hash_b[SC_HASH_HEX_LEN];
    char bad[SC_TOKEN_LEN + 1];
    uint8_t raw[32];
    uint8_t data[5] = { 0, 1, 2, 3, 4 };
    uint8_t round_trip[5];
    char encoded[16];
    size_t encoded_len;
    int decoded;

    CHECK(sc_token_generate(token, error, sizeof(error)), error);
    CHECK(strlen(token) == SC_TOKEN_LEN, "token has the expected length");
    CHECK(sc_token_valid(token), "generated token validates");
    decoded = sc_b64url_decode(token, raw, sizeof(raw));
    CHECK(decoded == 32, "token decodes to 32 random bytes");

    sc_token_hash_hex(token, hash_a);
    sc_token_hash_hex(token, hash_b);
    CHECK(strcmp(hash_a, hash_b) == 0, "token hash is deterministic");
    CHECK(strlen(hash_a) == 64, "token hash is 64 hex characters");

    CHECK(sc_token_generate(token2, error, sizeof(error)), error);
    CHECK(strcmp(token, token2) != 0, "tokens are unique");

    CHECK(!sc_token_valid(NULL), "NULL token is invalid");
    CHECK(!sc_token_valid("short"), "short token is invalid");
    memset(bad, '!', SC_TOKEN_LEN);
    bad[SC_TOKEN_LEN] = '\0';
    CHECK(!sc_token_valid(bad), "non-URL-safe token is invalid");

    encoded_len = sc_b64url_encode(data, sizeof(data), encoded, sizeof(encoded));
    CHECK(encoded_len > 0, "base64url encoding succeeds");
    CHECK(encoded_len < sizeof(encoded), "encoded output is terminated");
    CHECK(sc_b64url_decode(encoded, round_trip, sizeof(round_trip)) == 5,
          "base64url decode length");
    CHECK(memcmp(data, round_trip, sizeof(data)) == 0,
          "base64url round trip");

    if (failures == 0) {
        printf("test_claim_token: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
