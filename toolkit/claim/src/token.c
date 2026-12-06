/*
 * Claim tokens: /dev/urandom bytes, URL-safe base64, SHA-256 hashes.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "servea_claim.h"

#include "servea_sha256.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char sc_b64url_alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static int sc_b64url_value(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    if (c == '-') {
        return 62;
    }
    if (c == '_') {
        return 63;
    }
    return -1;
}

size_t sc_b64url_encode(const uint8_t *data, size_t len, char *out,
                        size_t out_len)
{
    size_t i = 0;
    size_t o = 0;

    if (out == NULL || out_len == 0) {
        return 0;
    }
    while (i + 3 <= len) {
        uint32_t value;
        if (o + 5 > out_len) {
            return 0;
        }
        value = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1] << 8) |
                (uint32_t)data[i + 2];
        out[o++] = sc_b64url_alphabet[(value >> 18) & 63u];
        out[o++] = sc_b64url_alphabet[(value >> 12) & 63u];
        out[o++] = sc_b64url_alphabet[(value >> 6) & 63u];
        out[o++] = sc_b64url_alphabet[value & 63u];
        i += 3;
    }
    if (i < len) {
        uint32_t value = (uint32_t)data[i] << 16;
        size_t remaining = len - i;
        if (remaining == 2) {
            value |= (uint32_t)data[i + 1] << 8;
        }
        if (o + remaining + 2 > out_len) {
            return 0;
        }
        out[o++] = sc_b64url_alphabet[(value >> 18) & 63u];
        out[o++] = sc_b64url_alphabet[(value >> 12) & 63u];
        if (remaining == 2) {
            out[o++] = sc_b64url_alphabet[(value >> 6) & 63u];
        }
    }
    out[o] = '\0';
    return o;
}

int sc_b64url_decode(const char *text, uint8_t *out, size_t out_len)
{
    size_t len;
    size_t i;
    size_t o = 0;

    if (text == NULL || out == NULL) {
        return -1;
    }
    len = strlen(text);
    if (len % 4 == 1) {
        return -1;
    }
    for (i = 0; i < len; i += 4) {
        int v0 = sc_b64url_value(text[i]);
        int v1 = (i + 1 < len) ? sc_b64url_value(text[i + 1]) : -1;
        int v2 = (i + 2 < len) ? sc_b64url_value(text[i + 2]) : -1;
        int v3 = (i + 3 < len) ? sc_b64url_value(text[i + 3]) : -1;

        if (v0 < 0 || v1 < 0) {
            return -1;
        }
        if (o >= out_len) {
            return -1;
        }
        out[o++] = (uint8_t)((v0 << 2) | (v1 >> 4));
        if (i + 2 < len) {
            if (v2 < 0 || o >= out_len) {
                return -1;
            }
            out[o++] = (uint8_t)(((v1 & 0x0f) << 4) | (v2 >> 2));
        }
        if (i + 3 < len) {
            if (v3 < 0 || o >= out_len) {
                return -1;
            }
            out[o++] = (uint8_t)(((v2 & 0x03) << 6) | v3);
        }
    }
    return (int)o;
}

bool sc_token_generate(char token[SC_TOKEN_LEN + 1], char *err, size_t err_len)
{
    uint8_t raw[32];
    size_t got = 0;
    int fd;

    fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        (void)snprintf(err, err_len, "cannot open /dev/urandom: %s",
                       strerror(errno));
        return false;
    }
    while (got < sizeof(raw)) {
        ssize_t n = read(fd, raw + got, sizeof(raw) - got);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            (void)snprintf(err, err_len, "cannot read /dev/urandom: %s",
                           strerror(errno));
            (void)close(fd);
            return false;
        }
        if (n == 0) {
            (void)snprintf(err, err_len, "/dev/urandom returned no data");
            (void)close(fd);
            return false;
        }
        got += (size_t)n;
    }
    (void)close(fd);

    if (sc_b64url_encode(raw, sizeof(raw), token, SC_TOKEN_LEN + 1) !=
        SC_TOKEN_LEN) {
        (void)snprintf(err, err_len, "cannot encode the claim token");
        return false;
    }
    return true;
}

bool sc_token_valid(const char *token)
{
    size_t i;
    size_t len;

    if (token == NULL) {
        return false;
    }
    len = strlen(token);
    if (len != SC_TOKEN_LEN) {
        return false;
    }
    for (i = 0; i < len; i++) {
        if (sc_b64url_value(token[i]) < 0) {
            return false;
        }
    }
    return true;
}

void sc_token_hash_hex(const char *token, char hex[SC_HASH_HEX_LEN])
{
    uint8_t digest[SB_SHA256_DIGEST_LEN];

    sb_sha256(token, strlen(token), digest);
    sb_sha256_hex(digest, hex);
}
