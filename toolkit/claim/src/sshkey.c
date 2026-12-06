/*
 * SSH public-key validation for servea-claim.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "servea_claim.h"

#include <stdio.h>
#include <string.h>

static const char *const sc_allowed_types[] = {
    "ssh-ed25519",
    "ssh-rsa",
    "ecdsa-sha2-nistp256",
    "ecdsa-sha2-nistp384",
    "ecdsa-sha2-nistp521",
    "sk-ssh-ed25519@openssh.com",
    "sk-ecdsa-sha2-nistp256@openssh.com",
    "ssh-ed25519-cert-v01@openssh.com",
    "ssh-rsa-cert-v01@openssh.com",
    "ecdsa-sha2-nistp256-cert-v01@openssh.com",
    "ecdsa-sha2-nistp384-cert-v01@openssh.com",
    "ecdsa-sha2-nistp521-cert-v01@openssh.com",
    "sk-ssh-ed25519-cert-v01@openssh.com",
    "sk-ecdsa-sha2-nistp256-cert-v01@openssh.com"
};

static uint32_t sc_be32(const uint8_t *data)
{
    return ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
           ((uint32_t)data[2] << 8) | (uint32_t)data[3];
}

static int sc_b64_value(char c)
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
    if (c == '+') {
        return 62;
    }
    if (c == '/') {
        return 63;
    }
    return -1;
}

static bool sc_key_fail(char *err, size_t err_len, const char *message)
{
    if (err != NULL && err_len > 0) {
        (void)snprintf(err, err_len, "%s", message);
    }
    return false;
}

static bool sc_type_allowed(const char *type)
{
    size_t i;

    for (i = 0; i < sizeof(sc_allowed_types) / sizeof(sc_allowed_types[0]);
         i++) {
        if (strcmp(type, sc_allowed_types[i]) == 0) {
            return true;
        }
    }
    return false;
}

int sc_b64_decode(const char *text, size_t text_len, uint8_t *out,
                  size_t out_len)
{
    size_t padding = 0;
    size_t i;
    size_t o = 0;

    if (text == NULL || out == NULL || text_len == 0 || text_len % 4 != 0) {
        return -1;
    }
    if (text[text_len - 1] == '=') {
        padding++;
    }
    if (text_len >= 2 && text[text_len - 2] == '=') {
        padding++;
    }
    if (padding > 2) {
        return -1;
    }
    if ((text_len / 4) * 3 - padding > out_len) {
        return -1;
    }

    for (i = 0; i < text_len; i += 4) {
        int v0 = sc_b64_value(text[i]);
        int v1 = sc_b64_value(text[i + 1]);
        int v2 = text[i + 2] == '=' ? -2 : sc_b64_value(text[i + 2]);
        int v3 = text[i + 3] == '=' ? -2 : sc_b64_value(text[i + 3]);

        if (v0 < 0 || v1 < 0) {
            return -1;
        }
        if (o >= out_len) {
            return -1;
        }
        out[o++] = (uint8_t)((v0 << 2) | (v1 >> 4));
        if (v2 == -2) {
            if (v3 != -2 || i + 4 != text_len) {
                return -1;
            }
            continue;
        }
        if (v2 < 0 || o >= out_len) {
            return -1;
        }
        out[o++] = (uint8_t)(((v1 & 0x0f) << 4) | (v2 >> 2));
        if (v3 == -2) {
            if (i + 4 != text_len) {
                return -1;
            }
            continue;
        }
        if (v3 < 0 || o >= out_len) {
            return -1;
        }
        out[o++] = (uint8_t)(((v2 & 0x03) << 6) | v3);
    }
    return (int)o;
}

bool sc_ssh_key_validate(const char *line, sc_ssh_key *out,
                         char *err, size_t err_len)
{
    char work[SC_KEY_LEN];
    char *type;
    char *blob;
    char *comment;
    char *p;
    size_t len;
    size_t i;
    size_t type_chars;
    size_t blob_chars;
    size_t comment_chars;
    size_t full_chars;
    uint8_t decoded[SC_KEY_LEN];
    int decoded_len;
    uint32_t type_len;
    size_t offset;
    int fields = 0;

    if (err != NULL && err_len > 0) {
        err[0] = '\0';
    }
    if (line == NULL || out == NULL) {
        return sc_key_fail(err, err_len, "missing SSH public key");
    }
    len = strlen(line);
    if (len == 0) {
        return sc_key_fail(err, err_len, "empty SSH public key");
    }
    if (len >= sizeof(work)) {
        return sc_key_fail(err, err_len, "SSH public key is too long");
    }
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)line[i];
        if (c == '\n' || c == '\r' || c == 0x7f ||
            (c < 0x20 && c != '\t')) {
            return sc_key_fail(err, err_len,
                               "SSH public key contains control characters");
        }
    }

    memcpy(work, line, len + 1);
    p = work;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    type = p;
    while (*p != '\0' && *p != ' ' && *p != '\t') {
        p++;
    }
    if (*p == '\0') {
        return sc_key_fail(err, err_len,
                           "SSH public key must contain a type and a blob");
    }
    *p++ = '\0';
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    blob = p;
    while (*p != '\0' && *p != ' ' && *p != '\t') {
        p++;
    }
    if (*p != '\0') {
        *p++ = '\0';
        while (*p == ' ' || *p == '\t') {
            p++;
        }
    }
    comment = p;
    len = strlen(comment);
    while (len > 0 && (comment[len - 1] == ' ' || comment[len - 1] == '\t')) {
        comment[--len] = '\0';
    }

    if (*blob == '\0') {
        return sc_key_fail(err, err_len, "SSH public key has no base64 blob");
    }
    type_chars = strlen(type);
    blob_chars = strlen(blob);
    comment_chars = strlen(comment);
    if (type_chars >= sizeof(out->type) ||
        blob_chars >= sizeof(out->blob) ||
        comment_chars >= sizeof(out->comment) ||
        type_chars + 1 + blob_chars >= sizeof(out->normalized)) {
        return sc_key_fail(err, err_len, "SSH public key fields are too long");
    }
    full_chars = type_chars + 1 + blob_chars;
    if (comment_chars > 0) {
        full_chars += 1 + comment_chars;
    }
    if (full_chars >= sizeof(out->full)) {
        return sc_key_fail(err, err_len, "SSH public key fields are too long");
    }
    if (!sc_type_allowed(type)) {
        return sc_key_fail(err, err_len, "unsupported SSH key type");
    }

    decoded_len = sc_b64_decode(blob, strlen(blob), decoded, sizeof(decoded));
    if (decoded_len < 0) {
        return sc_key_fail(err, err_len,
                           "SSH public key blob is not valid base64");
    }
    if (decoded_len < 4) {
        return sc_key_fail(err, err_len, "SSH public key blob is truncated");
    }
    type_len = sc_be32(decoded);
    if (type_len == 0 || type_len > 64 ||
        (size_t)type_len + 4 > (size_t)decoded_len ||
        type_len != strlen(type) ||
        memcmp(decoded + 4, type, type_len) != 0) {
        return sc_key_fail(err, err_len,
                           "SSH public key blob does not match its type");
    }

    offset = 4 + type_len;
    while (offset < (size_t)decoded_len) {
        uint32_t field_len;
        if ((size_t)decoded_len - offset < 4) {
            return sc_key_fail(err, err_len,
                               "SSH public key blob has a truncated field");
        }
        field_len = sc_be32(decoded + offset);
        offset += 4;
        if (field_len > (size_t)decoded_len - offset) {
            return sc_key_fail(err, err_len,
                               "SSH public key blob has an oversized field");
        }
        offset += field_len;
        fields++;
        if (fields > 32) {
            return sc_key_fail(err, err_len,
                               "SSH public key blob has too many fields");
        }
    }
    if (fields == 0) {
        return sc_key_fail(err, err_len,
                           "SSH public key blob has no key material");
    }
    if (strcmp(type, "ssh-ed25519") == 0) {
        uint32_t field_len;
        if (fields != 1) {
            return sc_key_fail(err, err_len,
                               "ed25519 key must have exactly one field");
        }
        field_len = sc_be32(decoded + 4 + type_len);
        if (field_len != 32) {
            return sc_key_fail(err, err_len,
                               "ed25519 key must be 32 bytes");
        }
    }

    memcpy(out->type, type, type_chars + 1);
    memcpy(out->blob, blob, blob_chars + 1);
    memcpy(out->comment, comment, comment_chars + 1);
    memcpy(out->normalized, type, type_chars);
    out->normalized[type_chars] = ' ';
    memcpy(out->normalized + type_chars + 1, blob, blob_chars + 1);
    memcpy(out->full, type, type_chars);
    out->full[type_chars] = ' ';
    memcpy(out->full + type_chars + 1, blob, blob_chars);
    if (comment_chars > 0) {
        out->full[type_chars + 1 + blob_chars] = ' ';
        memcpy(out->full + type_chars + 2 + blob_chars, comment,
               comment_chars + 1);
    } else {
        out->full[type_chars + 1 + blob_chars] = '\0';
    }
    return true;
}
