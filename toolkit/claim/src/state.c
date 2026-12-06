/*
 * Claim state files, atomic burn, and authorized_keys updates.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "servea_claim.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define SC_PATH_LEN 4096

static bool sc_is_shared_root(const char *path)
{
    static const char *const roots[] = {
        "/", "/tmp", "/var/tmp", "/home", "/root", "/usr",
        "/etc", "/var", "/opt", "/dev", "/proc", "/sys"
    };
    char buffer[SC_PATH_LEN];
    size_t len;
    size_t i;

    if (path == NULL) {
        return true;
    }
    len = strlen(path);
    if (len == 0 || len >= sizeof(buffer)) {
        return true;
    }
    memcpy(buffer, path, len + 1);
    while (len > 1 && buffer[len - 1] == '/') {
        buffer[--len] = '\0';
    }
    for (i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
        if (strcmp(buffer, roots[i]) == 0) {
            return true;
        }
    }
    return false;
}

static int sc_mkdir_p(const char *path, mode_t final_mode,
                      char *err, size_t err_len)
{
    char work[SC_PATH_LEN];
    size_t len;
    char *p;
    struct stat st;

    if (path == NULL || *path == '\0') {
        (void)snprintf(err, err_len, "empty directory path");
        return 1;
    }
    len = strlen(path);
    if (len >= sizeof(work)) {
        (void)snprintf(err, err_len, "directory path is too long");
        return 1;
    }
    memcpy(work, path, len + 1);
    while (len > 1 && work[len - 1] == '/') {
        work[--len] = '\0';
    }
    for (p = work + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(work, 0755) != 0 && errno != EEXIST) {
                (void)snprintf(err, err_len, "cannot create %s: %s",
                               work, strerror(errno));
                return 1;
            }
            *p = '/';
        }
    }
    if (mkdir(work, final_mode) != 0 && errno != EEXIST) {
        (void)snprintf(err, err_len, "cannot create %s: %s",
                       work, strerror(errno));
        return 1;
    }
    if (stat(work, &st) != 0 || !S_ISDIR(st.st_mode)) {
        (void)snprintf(err, err_len, "%s is not a directory", work);
        return 1;
    }
    return 0;
}

int sc_state_dir_prepare(const char *dir, char *err, size_t err_len)
{
    if (dir == NULL || *dir == '\0') {
        (void)snprintf(err, err_len, "state directory is required");
        return 1;
    }
    if (strlen(dir) >= SC_PATH_LEN - 128) {
        (void)snprintf(err, err_len, "state directory path is too long");
        return 1;
    }
    if (sc_is_shared_root(dir)) {
        (void)snprintf(err, err_len,
                       "state directory must be private, not %s", dir);
        return 1;
    }
    if (sc_mkdir_p(dir, 0700, err, err_len) != 0) {
        return 1;
    }
    if (chmod(dir, 0700) != 0) {
        (void)snprintf(err, err_len, "cannot secure %s: %s",
                       dir, strerror(errno));
        return 1;
    }
    return 0;
}

void sc_state_paths(const char *dir, const char *hash_hex, char *active,
                    size_t active_len, char *burned, size_t burned_len)
{
    int na = snprintf(active, active_len, "%s/%s.json", dir, hash_hex);
    int nb = snprintf(burned, burned_len, "%s/%s.burned", dir, hash_hex);

    if (na < 0 || (size_t)na >= active_len) {
        active[0] = '\0';
    }
    if (nb < 0 || (size_t)nb >= burned_len) {
        burned[0] = '\0';
    }
}

static int sc_write_all(int fd, const char *buffer, size_t len)
{
    size_t offset = 0;

    while (offset < len) {
        ssize_t written = write(fd, buffer + offset, len - offset);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (written == 0) {
            return -1;
        }
        offset += (size_t)written;
    }
    return 0;
}

static int sc_atomic_write(const char *path, const char *content, mode_t mode,
                           bool overwrite, char *err, size_t err_len)
{
    char temporary[SC_PATH_LEN];
    int fd;
    size_t len = strlen(content);

    if (!overwrite && access(path, F_OK) == 0) {
        (void)snprintf(err, err_len, "refusing to overwrite %s", path);
        return 1;
    }
    if (snprintf(temporary, sizeof(temporary), "%s.tmp.%ld",
                 path, (long)getpid()) >= (int)sizeof(temporary)) {
        (void)snprintf(err, err_len, "temporary path is too long");
        return 1;
    }
    fd = open(temporary, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
    if (fd < 0) {
        (void)snprintf(err, err_len, "cannot create %s: %s",
                       temporary, strerror(errno));
        return 1;
    }
    if (sc_write_all(fd, content, len) != 0) {
        (void)snprintf(err, err_len, "cannot write %s: %s",
                       temporary, strerror(errno));
        (void)close(fd);
        (void)unlink(temporary);
        return 1;
    }
    if (fchmod(fd, mode) != 0 || fsync(fd) != 0) {
        (void)snprintf(err, err_len, "cannot sync %s: %s",
                       temporary, strerror(errno));
        (void)close(fd);
        (void)unlink(temporary);
        return 1;
    }
    if (close(fd) != 0) {
        (void)snprintf(err, err_len, "cannot close %s: %s",
                       temporary, strerror(errno));
        (void)unlink(temporary);
        return 1;
    }
    if (rename(temporary, path) != 0) {
        (void)snprintf(err, err_len, "cannot install %s: %s",
                       path, strerror(errno));
        (void)unlink(temporary);
        return 1;
    }
    return 0;
}

int sc_state_write_record(const char *dir, const char *hash_hex,
                          const sc_state_record *rec,
                          char *err, size_t err_len)
{
    char path[SC_PATH_LEN];
    char content[512];

    if (dir == NULL || hash_hex == NULL || rec == NULL) {
        (void)snprintf(err, err_len, "invalid state record");
        return 1;
    }
    if (snprintf(path, sizeof(path), "%s/%s.json", dir, hash_hex) >=
        (int)sizeof(path)) {
        (void)snprintf(err, err_len, "state path is too long");
        return 1;
    }
    if (snprintf(content, sizeof(content),
                 "schema=%s\nsandbox_id=%s\nexpires_at=%lld\n",
                 SC_SCHEMA_ID, rec->sandbox_id, rec->expires_at) >=
        (int)sizeof(content)) {
        (void)snprintf(err, err_len, "state record is too long");
        return 1;
    }
    return sc_atomic_write(path, content, 0600, false, err, err_len);
}

int sc_state_read_record(const char *path, sc_state_record *rec,
                         char *err, size_t err_len)
{
    FILE *handle;
    char line[512];
    bool have_schema = false;
    bool have_sandbox = false;
    bool have_expiry = false;

    if (path == NULL || rec == NULL) {
        (void)snprintf(err, err_len, "invalid state path");
        return 1;
    }
    handle = fopen(path, "re");
    if (handle == NULL) {
        if (errno == ENOENT) {
            return 2;
        }
        (void)snprintf(err, err_len, "cannot open %s: %s",
                       path, strerror(errno));
        return 1;
    }
    while (fgets(line, sizeof(line), handle) != NULL) {
        size_t len = strlen(line);
        while (len > 0 &&
               (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (strncmp(line, "schema=", 7) == 0) {
            if (strcmp(line + 7, SC_SCHEMA_ID) != 0) {
                (void)snprintf(err, err_len, "unsupported state schema");
                (void)fclose(handle);
                return 1;
            }
            have_schema = true;
        } else if (strncmp(line, "sandbox_id=", 11) == 0) {
            size_t id_len = strlen(line + 11);
            if (id_len >= sizeof(rec->sandbox_id)) {
                (void)snprintf(err, err_len, "sandbox id is too long");
                (void)fclose(handle);
                return 1;
            }
            memcpy(rec->sandbox_id, line + 11, id_len + 1);
            have_sandbox = true;
        } else if (strncmp(line, "expires_at=", 11) == 0) {
            char *end = NULL;
            long long value;
            errno = 0;
            value = strtoll(line + 11, &end, 10);
            if (errno != 0 || end == line + 11 || *end != '\0') {
                (void)snprintf(err, err_len, "invalid state expiry");
                (void)fclose(handle);
                return 1;
            }
            rec->expires_at = value;
            have_expiry = true;
        }
    }
    if (ferror(handle)) {
        (void)snprintf(err, err_len, "cannot read %s: %s",
                       path, strerror(errno));
        (void)fclose(handle);
        return 1;
    }
    (void)fclose(handle);
    if (!have_schema || !have_sandbox || !have_expiry) {
        (void)snprintf(err, err_len, "incomplete state record");
        return 1;
    }
    return 0;
}

int sc_state_burn(const char *dir, const char *hash_hex,
                  char *err, size_t err_len)
{
    char active[SC_PATH_LEN];
    char burned[SC_PATH_LEN];

    if (dir == NULL || hash_hex == NULL) {
        (void)snprintf(err, err_len, "invalid burn request");
        return 1;
    }
    sc_state_paths(dir, hash_hex, active, sizeof(active),
                   burned, sizeof(burned));
    if (active[0] == '\0' || burned[0] == '\0') {
        (void)snprintf(err, err_len, "state path is too long");
        return 1;
    }
    if (rename(active, burned) != 0) {
        if (errno == ENOENT) {
            return 2;
        }
        (void)snprintf(err, err_len, "cannot burn token: %s",
                       strerror(errno));
        return 1;
    }
    (void)chmod(burned, 0600);
    return 0;
}

int sc_state_write_redeemed(const char *dir, const char *hash_hex,
                            const sc_redeem_record *rec,
                            char *err, size_t err_len)
{
    char path[SC_PATH_LEN];
    char content[768];

    if (dir == NULL || hash_hex == NULL || rec == NULL) {
        (void)snprintf(err, err_len, "invalid redeem record");
        return 1;
    }
    if (snprintf(path, sizeof(path), "%s/%s.redeemed", dir, hash_hex) >=
        (int)sizeof(path)) {
        (void)snprintf(err, err_len, "redeem path is too long");
        return 1;
    }
    if (snprintf(content, sizeof(content),
                 "schema=%s\nsandbox_id=%s\nowner=%s\n"
                 "redeemed_at=%lld\nkeys_added=%d\n",
                 SC_SCHEMA_ID, rec->sandbox_id, rec->owner,
                 rec->redeemed_at, rec->keys_added) >=
        (int)sizeof(content)) {
        (void)snprintf(err, err_len, "redeem record is too long");
        return 1;
    }
    return sc_atomic_write(path, content, 0600, true, err, err_len);
}

static bool sc_content_has_key(const char *content, const char *normalized)
{
    size_t normalized_len = strlen(normalized);
    const char *line = content;

    while (line != NULL && *line != '\0') {
        const char *eol = strchr(line, '\n');
        size_t len = eol != NULL ? (size_t)(eol - line) : strlen(line);

        while (len > 0 &&
               (line[len - 1] == '\r' || line[len - 1] == ' ' ||
                line[len - 1] == '\t')) {
            len--;
        }
        if (len >= normalized_len &&
            strncmp(line, normalized, normalized_len) == 0 &&
            (len == normalized_len || line[normalized_len] == ' ' ||
             line[normalized_len] == '\t')) {
            return true;
        }
        if (eol == NULL) {
            break;
        }
        line = eol + 1;
    }
    return false;
}

static int sc_auth_keys_parent(const char *auth_keys, char *parent,
                               size_t parent_len, char *err, size_t err_len)
{
    const char *slash = strrchr(auth_keys, '/');
    size_t len;
    char resolved[SC_PATH_LEN];

    if (slash == NULL) {
        (void)snprintf(err, err_len,
                       "auth-keys must be an absolute path");
        return 1;
    }
    if (slash == auth_keys) {
        (void)snprintf(err, err_len,
                       "auth-keys must live inside a private directory");
        return 1;
    }
    len = (size_t)(slash - auth_keys);
    if (len >= parent_len) {
        (void)snprintf(err, err_len, "auth-keys parent path is too long");
        return 1;
    }
    memcpy(parent, auth_keys, len);
    parent[len] = '\0';
    if (strcmp(parent, ".") == 0) {
        (void)snprintf(err, err_len,
                       "auth-keys must live inside a private directory");
        return 1;
    }
    if (sc_mkdir_p(parent, 0700, err, err_len) != 0) {
        return 1;
    }
    if (realpath(parent, resolved) == NULL) {
        (void)snprintf(err, err_len, "cannot resolve %s: %s",
                       parent, strerror(errno));
        return 1;
    }
    if (sc_is_shared_root(resolved)) {
        (void)snprintf(err, err_len,
                       "auth-keys parent must be private, not %s", resolved);
        return 1;
    }
    if (chmod(parent, 0700) != 0) {
        (void)snprintf(err, err_len, "cannot secure %s: %s",
                       parent, strerror(errno));
        return 1;
    }
    return 0;
}

int sc_auth_keys_append(const char *auth_keys, const sc_key_list *keys,
                        int *added, char *err, size_t err_len)
{
    char parent[SC_PATH_LEN];
    int fd = -1;
    char *existing = NULL;
    off_t size;
    size_t total = 0;
    int result = 1;
    int i;

    if (added != NULL) {
        *added = 0;
    }
    if (auth_keys == NULL || keys == NULL || added == NULL) {
        (void)snprintf(err, err_len, "invalid authorized_keys request");
        return 1;
    }
    if (sc_auth_keys_parent(auth_keys, parent, sizeof(parent),
                            err, err_len) != 0) {
        return 1;
    }
    fd = open(auth_keys, O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0) {
        (void)snprintf(err, err_len, "cannot open %s: %s",
                       auth_keys, strerror(errno));
        return 1;
    }
    if (fchmod(fd, 0600) != 0) {
        (void)snprintf(err, err_len, "cannot secure %s: %s",
                       auth_keys, strerror(errno));
        goto done;
    }
    if (flock(fd, LOCK_EX) != 0) {
        (void)snprintf(err, err_len, "cannot lock %s: %s",
                       auth_keys, strerror(errno));
        goto done;
    }
    size = lseek(fd, 0, SEEK_END);
    if (size < 0) {
        (void)snprintf(err, err_len, "cannot seek %s: %s",
                       auth_keys, strerror(errno));
        goto done;
    }
    if ((unsigned long long)size > SC_MAX_KEYS_BYTES) {
        (void)snprintf(err, err_len, "%s is too large", auth_keys);
        goto done;
    }
    existing = malloc((size_t)size + 1);
    if (existing == NULL) {
        (void)snprintf(err, err_len, "out of memory");
        goto done;
    }
    if (lseek(fd, 0, SEEK_SET) < 0) {
        (void)snprintf(err, err_len, "cannot seek %s: %s",
                       auth_keys, strerror(errno));
        goto done;
    }
    while (total < (size_t)size) {
        ssize_t n = read(fd, existing + total, (size_t)size - total);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            (void)snprintf(err, err_len, "cannot read %s: %s",
                           auth_keys, strerror(errno));
            goto done;
        }
        if (n == 0) {
            break;
        }
        total += (size_t)n;
    }
    existing[total] = '\0';

    if (total > 0 && existing[total - 1] != '\n') {
        if (sc_write_all(fd, "\n", 1) != 0) {
            (void)snprintf(err, err_len, "cannot write %s: %s",
                           auth_keys, strerror(errno));
            goto done;
        }
    }
    for (i = 0; i < keys->count; i++) {
        const char *full = keys->items[i].full;
        const char *normalized = keys->items[i].normalized;

        if (sc_content_has_key(existing, normalized)) {
            continue;
        }
        if (sc_write_all(fd, full, strlen(full)) != 0 ||
            sc_write_all(fd, "\n", 1) != 0) {
            (void)snprintf(err, err_len, "cannot write %s: %s",
                           auth_keys, strerror(errno));
            goto done;
        }
        (*added)++;
    }
    if (fsync(fd) != 0) {
        (void)snprintf(err, err_len, "cannot sync %s: %s",
                       auth_keys, strerror(errno));
        goto done;
    }
    result = 0;

done:
    free(existing);
    if (fd >= 0) {
        (void)flock(fd, LOCK_UN);
        (void)close(fd);
    }
    return result;
}
