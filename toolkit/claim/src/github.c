/*
 * Key-list helpers and offline/mock GitHub key loading for servea-claim.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "servea_claim.h"

#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define SC_KEY_ENTRY_LIMIT 64
#define SC_HTTP_BUFFER_LIMIT (SC_MAX_KEYS_BYTES + 65536)

void sc_key_list_init(sc_key_list *list)
{
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

void sc_key_list_free(sc_key_list *list)
{
    int i;

    if (list == NULL) {
        return;
    }
    for (i = 0; i < list->count; i++) {
        free(list->items[i].full);
        free(list->items[i].normalized);
    }
    free(list->items);
    sc_key_list_init(list);
}

int sc_key_list_add(sc_key_list *list, const char *line,
                    char *err, size_t err_len)
{
    sc_ssh_key key;
    int i;

    if (list == NULL || line == NULL) {
        (void)snprintf(err, err_len, "invalid key list");
        return 1;
    }
    if (!sc_ssh_key_validate(line, &key, err, err_len)) {
        return 1;
    }
    for (i = 0; i < list->count; i++) {
        if (strcmp(list->items[i].normalized, key.normalized) == 0) {
            return 0;
        }
    }
    if (list->count >= SC_KEY_ENTRY_LIMIT) {
        (void)snprintf(err, err_len, "too many SSH keys");
        return 1;
    }
    if (list->count == list->capacity) {
        int capacity = list->capacity == 0 ? 4 : list->capacity * 2;
        sc_key_entry *items = realloc(list->items,
                                      (size_t)capacity * sizeof(*items));
        if (items == NULL) {
            (void)snprintf(err, err_len, "out of memory");
            return 1;
        }
        list->items = items;
        list->capacity = capacity;
    }
    list->items[list->count].full = strdup(key.full);
    list->items[list->count].normalized = strdup(key.normalized);
    if (list->items[list->count].full == NULL ||
        list->items[list->count].normalized == NULL) {
        free(list->items[list->count].full);
        free(list->items[list->count].normalized);
        list->items[list->count].full = NULL;
        list->items[list->count].normalized = NULL;
        (void)snprintf(err, err_len, "out of memory");
        return 1;
    }
    list->count++;
    return 0;
}

static int sc_key_list_load_buffer(sc_key_list *list, const char *data,
                                   size_t len, char *err, size_t err_len)
{
    char *copy;
    char *save = NULL;
    char *line;
    int result = 0;

    copy = malloc(len + 1);
    if (copy == NULL) {
        (void)snprintf(err, err_len, "out of memory");
        return 1;
    }
    memcpy(copy, data, len);
    copy[len] = '\0';

    for (line = strtok_r(copy, "\n", &save); line != NULL;
         line = strtok_r(NULL, "\n", &save)) {
        char *p = line;
        char *end;

        while (*p == ' ' || *p == '\t') {
            p++;
        }
        end = p + strlen(p);
        while (end > p && (end[-1] == '\r' || end[-1] == ' ' ||
                           end[-1] == '\t')) {
            *--end = '\0';
        }
        if (*p == '\0' || *p == '#') {
            continue;
        }
        if (sc_key_list_add(list, p, err, err_len) != 0) {
            result = 1;
            break;
        }
    }
    free(copy);
    return result;
}

int sc_key_list_load_file(sc_key_list *list, const char *path,
                          char *err, size_t err_len)
{
    FILE *handle;
    char *buffer;
    size_t len;
    int result;

    handle = fopen(path, "re");
    if (handle == NULL) {
        (void)snprintf(err, err_len, "cannot open %s: %s",
                       path, strerror(errno));
        return 1;
    }
    buffer = malloc(SC_MAX_KEYS_BYTES + 1);
    if (buffer == NULL) {
        (void)snprintf(err, err_len, "out of memory");
        (void)fclose(handle);
        return 1;
    }
    len = fread(buffer, 1, SC_MAX_KEYS_BYTES, handle);
    if (len == SC_MAX_KEYS_BYTES && fgetc(handle) != EOF) {
        (void)snprintf(err, err_len, "%s is too large", path);
        free(buffer);
        (void)fclose(handle);
        return 1;
    }
    if (ferror(handle)) {
        (void)snprintf(err, err_len, "cannot read %s: %s",
                       path, strerror(errno));
        free(buffer);
        (void)fclose(handle);
        return 1;
    }
    buffer[len] = '\0';
    (void)fclose(handle);
    result = sc_key_list_load_buffer(list, buffer, len, err, err_len);
    free(buffer);
    return result;
}

static int sc_socket_write_all(int fd, const char *buffer, size_t len)
{
    size_t offset = 0;

    while (offset < len) {
        ssize_t written = send(fd, buffer + offset, len - offset, 0);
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

static int sc_parse_http_url(const char *url, char *host, size_t host_len,
                             char *port, size_t port_len,
                             char *path, size_t path_len,
                             char *err, size_t err_len)
{
    const char *p;
    const char *host_start;
    const char *host_end;
    size_t len;

    if (strncmp(url, "http://", 7) != 0) {
        (void)snprintf(err, err_len, "only http:// URLs are supported");
        return 1;
    }
    p = url + 7;
    host_start = p;
    while (*p != '\0' && *p != '/' && *p != ':') {
        p++;
    }
    host_end = p;
    if (host_end == host_start) {
        (void)snprintf(err, err_len, "URL has no host");
        return 1;
    }
    len = (size_t)(host_end - host_start);
    if (len >= host_len) {
        (void)snprintf(err, err_len, "URL host is too long");
        return 1;
    }
    memcpy(host, host_start, len);
    host[len] = '\0';

    if (*p == ':') {
        const char *port_start = ++p;
        while (*p >= '0' && *p <= '9') {
            p++;
        }
        if (p == port_start) {
            (void)snprintf(err, err_len, "URL port is invalid");
            return 1;
        }
        len = (size_t)(p - port_start);
        if (len >= port_len) {
            (void)snprintf(err, err_len, "URL port is too long");
            return 1;
        }
        memcpy(port, port_start, len);
        port[len] = '\0';
    } else {
        (void)snprintf(port, port_len, "80");
    }

    if (*p != '\0' && *p != '/') {
        (void)snprintf(err, err_len, "URL path is invalid");
        return 1;
    }
    if (*p == '\0') {
        (void)snprintf(path, path_len, "/");
    } else if (strlen(p) >= path_len) {
        (void)snprintf(err, err_len, "URL path is too long");
        return 1;
    } else {
        (void)snprintf(path, path_len, "%s", p);
    }
    return 0;
}

static bool sc_header_has_chunked(const char *headers, const char *end)
{
    const char *p = headers;

    while (p < end) {
        const char *eol = strstr(p, "\r\n");
        size_t len = eol != NULL ? (size_t)(eol - p) : (size_t)(end - p);
        if (len >= 18 && strncasecmp(p, "Transfer-Encoding:", 18) == 0 &&
            strstr(p, "chunked") != NULL &&
            (size_t)(strstr(p, "chunked") - p) < len) {
            return true;
        }
        if (eol == NULL || eol >= end) {
            break;
        }
        p = eol + 2;
    }
    return false;
}

static long long sc_header_content_length(const char *headers, const char *end)
{
    const char *p = headers;

    while (p < end) {
        const char *eol = strstr(p, "\r\n");
        size_t len = eol != NULL ? (size_t)(eol - p) : (size_t)(end - p);
        if (len >= 15 && strncasecmp(p, "Content-Length:", 15) == 0) {
            return strtoll(p + 15, NULL, 10);
        }
        if (eol == NULL || eol >= end) {
            break;
        }
        p = eol + 2;
    }
    return -1;
}

static int sc_http_fetch(const char *url, char **body, size_t *body_len,
                         char *err, size_t err_len)
{
    char host[256];
    char port[16];
    char path[2048];
    char request[4096];
    struct addrinfo hints;
    struct addrinfo *addresses = NULL;
    struct addrinfo *address;
    int fd = -1;
    char *response = NULL;
    size_t response_len = 0;
    size_t capacity = 65536;
    char *header_end;
    char *payload;
    size_t payload_len;
    long long content_length;
    char *result = NULL;
    int status;

    if (sc_parse_http_url(url, host, sizeof(host), port, sizeof(port),
                          path, sizeof(path), err, err_len) != 0) {
        return 1;
    }
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &addresses) != 0) {
        (void)snprintf(err, err_len, "cannot resolve %s", host);
        return 1;
    }
    for (address = addresses; address != NULL; address = address->ai_next) {
        fd = socket(address->ai_family, address->ai_socktype,
                    address->ai_protocol);
        if (fd < 0) {
            continue;
        }
        if (connect(fd, address->ai_addr, address->ai_addrlen) == 0) {
            break;
        }
        (void)close(fd);
        fd = -1;
    }
    freeaddrinfo(addresses);
    if (fd < 0) {
        (void)snprintf(err, err_len, "cannot connect to %s:%s", host, port);
        return 1;
    }

    if (snprintf(request, sizeof(request),
                 "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: servea-claim/%s\r\n"
                 "Connection: close\r\n\r\n",
                 path, host, SC_VERSION) >= (int)sizeof(request)) {
        (void)snprintf(err, err_len, "HTTP request is too long");
        (void)close(fd);
        return 1;
    }
    if (sc_socket_write_all(fd, request, strlen(request)) != 0) {
        (void)snprintf(err, err_len, "cannot send HTTP request: %s",
                       strerror(errno));
        (void)close(fd);
        return 1;
    }

    response = malloc(capacity);
    if (response == NULL) {
        (void)snprintf(err, err_len, "out of memory");
        (void)close(fd);
        return 1;
    }
    for (;;) {
        ssize_t n;
        if (response_len + 1 >= capacity) {
            char *grown;
            if (capacity >= SC_HTTP_BUFFER_LIMIT) {
                (void)snprintf(err, err_len, "HTTP response is too large");
                free(response);
                (void)close(fd);
                return 1;
            }
            capacity *= 2;
            grown = realloc(response, capacity);
            if (grown == NULL) {
                (void)snprintf(err, err_len, "out of memory");
                free(response);
                (void)close(fd);
                return 1;
            }
            response = grown;
        }
        n = recv(fd, response + response_len, capacity - response_len - 1, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            (void)snprintf(err, err_len, "cannot read HTTP response: %s",
                           strerror(errno));
            free(response);
            (void)close(fd);
            return 1;
        }
        if (n == 0) {
            break;
        }
        response_len += (size_t)n;
    }
    (void)close(fd);
    response[response_len] = '\0';

    if (strncmp(response, "HTTP/", 5) != 0) {
        (void)snprintf(err, err_len, "invalid HTTP response");
        free(response);
        return 1;
    }
    status = atoi(strchr(response, ' ') != NULL ?
                  strchr(response, ' ') + 1 : "0");
    if (status != 200) {
        (void)snprintf(err, err_len, "HTTP status %d from %s", status, host);
        free(response);
        return 1;
    }
    header_end = strstr(response, "\r\n\r\n");
    if (header_end == NULL) {
        (void)snprintf(err, err_len, "HTTP response has no headers");
        free(response);
        return 1;
    }
    if (sc_header_has_chunked(response, header_end)) {
        (void)snprintf(err, err_len,
                       "chunked HTTP responses are not supported; "
                       "use a file or a Content-Length mirror");
        free(response);
        return 1;
    }
    payload = header_end + 4;
    payload_len = response_len - (size_t)(payload - response);
    content_length = sc_header_content_length(response, header_end);
    if (content_length >= 0 && (unsigned long long)content_length < payload_len) {
        payload_len = (size_t)content_length;
    }
    result = malloc(payload_len + 1);
    if (result == NULL) {
        (void)snprintf(err, err_len, "out of memory");
        free(response);
        return 1;
    }
    memcpy(result, payload, payload_len);
    result[payload_len] = '\0';
    free(response);
    *body = result;
    *body_len = payload_len;
    return 0;
}

static int sc_https_fetch(const char *url, char **body, size_t *body_len,
                          char *err, size_t err_len)
{
    int fds[2];
    pid_t pid;
    int status = 0;
    char *buffer;
    size_t len = 0;
    size_t capacity = 65536;
    int read_failed = 0;

    if (pipe(fds) != 0) {
        (void)snprintf(err, err_len, "cannot create pipe: %s",
                       strerror(errno));
        return 1;
    }
    pid = fork();
    if (pid < 0) {
        (void)snprintf(err, err_len, "cannot fork curl: %s",
                       strerror(errno));
        (void)close(fds[0]);
        (void)close(fds[1]);
        return 1;
    }
    if (pid == 0) {
        (void)close(fds[0]);
        if (dup2(fds[1], STDOUT_FILENO) < 0) {
            _exit(126);
        }
        (void)close(fds[1]);
        execlp("curl", "curl", "-fsSL", "--max-time", "20", url,
               (char *)NULL);
        _exit(127);
    }
    (void)close(fds[1]);

    buffer = malloc(capacity);
    if (buffer == NULL) {
        (void)snprintf(err, err_len, "out of memory");
        (void)close(fds[0]);
        (void)waitpid(pid, &status, 0);
        return 1;
    }
    for (;;) {
        ssize_t n;
        if (len + 1 >= capacity) {
            char *grown;
            if (capacity >= SC_HTTP_BUFFER_LIMIT) {
                (void)snprintf(err, err_len, "HTTPS response is too large");
                read_failed = 1;
                break;
            }
            capacity *= 2;
            grown = realloc(buffer, capacity);
            if (grown == NULL) {
                (void)snprintf(err, err_len, "out of memory");
                read_failed = 1;
                break;
            }
            buffer = grown;
        }
        n = read(fds[0], buffer + len, capacity - len - 1);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            (void)snprintf(err, err_len, "cannot read curl output: %s",
                           strerror(errno));
            read_failed = 1;
            break;
        }
        if (n == 0) {
            break;
        }
        len += (size_t)n;
    }
    (void)close(fds[0]);
    if (waitpid(pid, &status, 0) < 0) {
        (void)snprintf(err, err_len, "cannot wait for curl: %s",
                       strerror(errno));
        free(buffer);
        return 1;
    }
    if (read_failed) {
        free(buffer);
        return 1;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        (void)snprintf(err, err_len,
                       "curl could not fetch %s (install curl or pass "
                       "--github-keys-file)", url);
        free(buffer);
        return 1;
    }
    buffer[len] = '\0';
    *body = buffer;
    *body_len = len;
    return 0;
}

int sc_key_list_load_source(sc_key_list *list, const char *source,
                            char *err, size_t err_len)
{
    char *body = NULL;
    size_t body_len = 0;
    int result;

    if (source == NULL || *source == '\0') {
        (void)snprintf(err, err_len, "empty key source");
        return 1;
    }
    if (strncmp(source, "file://", 7) == 0) {
        return sc_key_list_load_file(list, source + 7, err, err_len);
    }
    if (strncmp(source, "http://", 7) == 0) {
        if (sc_http_fetch(source, &body, &body_len, err, err_len) != 0) {
            return 1;
        }
        result = sc_key_list_load_buffer(list, body, body_len, err, err_len);
        free(body);
        return result;
    }
    if (strncmp(source, "https://", 8) == 0) {
        if (sc_https_fetch(source, &body, &body_len, err, err_len) != 0) {
            return 1;
        }
        result = sc_key_list_load_buffer(list, body, body_len, err, err_len);
        free(body);
        return result;
    }
    return sc_key_list_load_file(list, source, err, err_len);
}
