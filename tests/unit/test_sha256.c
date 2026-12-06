/*
 * SHA-256 known-answer tests.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "servea_sha256.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

static void check_hex(const char *label, const void *data, size_t len,
                      const char *expected)
{
    uint8_t digest[SB_SHA256_DIGEST_LEN];
    char hex[SB_SHA256_HEX_LEN];

    sb_sha256(data, len, digest);
    sb_sha256_hex(digest, hex);
    if (strcmp(hex, expected) != 0) {
        fprintf(stderr, "%s: got %s, expected %s\n", label, hex, expected);
        failures++;
    }
}

int main(void)
{
    sb_sha256_ctx ctx;
    uint8_t digest[SB_SHA256_DIGEST_LEN];
    char hex[SB_SHA256_HEX_LEN];
    char block[1000];
    int i;

    check_hex("empty", "", 0,
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    check_hex("abc", "abc", 3,
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    check_hex("two-block",
              "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
              56,
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    check_hex("fox", "The quick brown fox jumps over the lazy dog", 43,
              "d7a8fbb307d7809469ca9abcb0082e4f8d5651e46d3cdb762d02d0bf37c9e592");

    memset(block, 'a', sizeof(block));
    sb_sha256_init(&ctx);
    for (i = 0; i < 1000; i++) {
        sb_sha256_update(&ctx, block, sizeof(block));
    }
    sb_sha256_final(&ctx, digest);
    sb_sha256_hex(digest, hex);
    if (strcmp(hex,
               "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0") != 0) {
        fprintf(stderr, "million-a: got %s\n", hex);
        failures++;
    }

    sb_sha256_init(&ctx);
    sb_sha256_update(&ctx, "The quick ", 10);
    sb_sha256_update(&ctx, "brown fox jumps ", 16);
    sb_sha256_update(&ctx, "over the lazy dog", 17);
    sb_sha256_final(&ctx, digest);
    sb_sha256_hex(digest, hex);
    if (strcmp(hex,
               "d7a8fbb307d7809469ca9abcb0082e4f8d5651e46d3cdb762d02d0bf37c9e592") != 0) {
        fprintf(stderr, "incremental: got %s\n", hex);
        failures++;
    }

    if (failures == 0) {
        printf("test_sha256: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
