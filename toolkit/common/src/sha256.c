/*
 * Self-contained SHA-256 (FIPS 180-4) for the Servea toolkit.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "servea_sha256.h"

#include <stdio.h>
#include <string.h>

static const uint32_t sb_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static uint32_t sb_rotr(uint32_t value, unsigned int bits)
{
    return (value >> bits) | (value << (32u - bits));
}

static uint32_t sb_be32(const uint8_t *data)
{
    return ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
           ((uint32_t)data[2] << 8) | (uint32_t)data[3];
}

static void sb_transform(sb_sha256_ctx *ctx, const uint8_t block[64])
{
    uint32_t w[64];
    uint32_t a;
    uint32_t b;
    uint32_t c;
    uint32_t d;
    uint32_t e;
    uint32_t f;
    uint32_t g;
    uint32_t h;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = sb_be32(block + (size_t)i * 4);
    }
    for (i = 16; i < 64; i++) {
        uint32_t s0 = sb_rotr(w[i - 15], 7) ^ sb_rotr(w[i - 15], 18) ^
                      (w[i - 15] >> 3);
        uint32_t s1 = sb_rotr(w[i - 2], 17) ^ sb_rotr(w[i - 2], 19) ^
                      (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    a = ctx->state[0];
    b = ctx->state[1];
    c = ctx->state[2];
    d = ctx->state[3];
    e = ctx->state[4];
    f = ctx->state[5];
    g = ctx->state[6];
    h = ctx->state[7];

    for (i = 0; i < 64; i++) {
        uint32_t s1 = sb_rotr(e, 6) ^ sb_rotr(e, 11) ^ sb_rotr(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + s1 + ch + sb_k[i] + w[i];
        uint32_t s0 = sb_rotr(a, 2) ^ sb_rotr(a, 13) ^ sb_rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

void sb_sha256_init(sb_sha256_ctx *ctx)
{
    ctx->state[0] = 0x6a09e667u;
    ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u;
    ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu;
    ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu;
    ctx->state[7] = 0x5be0cd19u;
    ctx->bitlen = 0;
    ctx->buffer_len = 0;
}

void sb_sha256_update(sb_sha256_ctx *ctx, const void *data, size_t len)
{
    const uint8_t *bytes = (const uint8_t *)data;

    ctx->bitlen += (uint64_t)len * 8u;
    while (len > 0) {
        size_t space = sizeof(ctx->buffer) - ctx->buffer_len;
        size_t take = len < space ? len : space;

        memcpy(ctx->buffer + ctx->buffer_len, bytes, take);
        ctx->buffer_len += take;
        bytes += take;
        len -= take;
        if (ctx->buffer_len == sizeof(ctx->buffer)) {
            sb_transform(ctx, ctx->buffer);
            ctx->buffer_len = 0;
        }
    }
}

void sb_sha256_final(sb_sha256_ctx *ctx, uint8_t out[SB_SHA256_DIGEST_LEN])
{
    uint64_t bits = ctx->bitlen;
    size_t i = ctx->buffer_len;

    ctx->buffer[i++] = 0x80u;
    if (i > 56) {
        while (i < sizeof(ctx->buffer)) {
            ctx->buffer[i++] = 0;
        }
        sb_transform(ctx, ctx->buffer);
        i = 0;
    }
    while (i < 56) {
        ctx->buffer[i++] = 0;
    }
    for (i = 0; i < 8; i++) {
        ctx->buffer[56 + i] = (uint8_t)(bits >> (56u - 8u * i));
    }
    sb_transform(ctx, ctx->buffer);

    for (i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(ctx->state[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(ctx->state[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(ctx->state[i] >> 8);
        out[i * 4 + 3] = (uint8_t)ctx->state[i];
    }
    memset(ctx, 0, sizeof(*ctx));
}

void sb_sha256(const void *data, size_t len,
               uint8_t out[SB_SHA256_DIGEST_LEN])
{
    sb_sha256_ctx ctx;

    sb_sha256_init(&ctx);
    sb_sha256_update(&ctx, data, len);
    sb_sha256_final(&ctx, out);
}

void sb_sha256_hex(const uint8_t digest[SB_SHA256_DIGEST_LEN],
                   char out[SB_SHA256_HEX_LEN])
{
    size_t i;

    for (i = 0; i < SB_SHA256_DIGEST_LEN; i++) {
        (void)snprintf(out + i * 2, 3, "%02x", digest[i]);
    }
    out[SB_SHA256_HEX_LEN - 1] = '\0';
}
