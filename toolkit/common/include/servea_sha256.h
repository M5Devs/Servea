/*
 * Self-contained SHA-256 (FIPS 180-4) for the Servea toolkit.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SERVEA_SHA256_H
#define SERVEA_SHA256_H

#include <stddef.h>
#include <stdint.h>

#define SB_SHA256_DIGEST_LEN 32
#define SB_SHA256_HEX_LEN 65

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t buffer[64];
    size_t buffer_len;
} sb_sha256_ctx;

void sb_sha256_init(sb_sha256_ctx *ctx);
void sb_sha256_update(sb_sha256_ctx *ctx, const void *data, size_t len);
void sb_sha256_final(sb_sha256_ctx *ctx, uint8_t out[SB_SHA256_DIGEST_LEN]);
void sb_sha256(const void *data, size_t len, uint8_t out[SB_SHA256_DIGEST_LEN]);
void sb_sha256_hex(const uint8_t digest[SB_SHA256_DIGEST_LEN],
                   char out[SB_SHA256_HEX_LEN]);

#endif /* SERVEA_SHA256_H */
