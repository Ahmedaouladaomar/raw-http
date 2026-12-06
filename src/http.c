#include "http.h"
#include <string.h>    // strchr, strpbrk, strlen, strcmp
#include <errno.h>     // errno, EINTR
#include <unistd.h>    // read
#include <sys/types.h> // ssize_t
#include <stdio.h>

// Returns the next line starting at *cursor and moves *cursor past its "\r\n".
// The '\r' is overwritten with '\0', so the returned line is a C string.
// Returns NULL if the line is malformed or no "\r\n" appears before end.
static char *next_line(char **cursor, char *end)
{
    char *start = *cursor;
    char *p = start;
    while (p < end)
    {
        if (*p == '\r')
        {
            if (p + 1 < end && *(p + 1) == '\n')
            {
                *p = '\0';
                *cursor = p + 2;
                return start;
            }
            return NULL; // lone '\r' (or '\r' right at end)
        }
        if (*p == '\n' || *p == '\0')
        {
            return NULL; // lone '\n' or embedded NUL byte
        }
        p++;
    }

    return NULL; // reached end without finding "\r\n"
}

int http_parse_request(char *buf, size_t len, struct http_request *req)
{
    char *cursor = buf;
    char *end = buf + len;
    req->header_count = 0;

    // Request line: "METHOD PATH VERSION"
    char *first_line = next_line(&cursor, end);
    if (first_line == NULL)
        return -1;

    // First space ends the method
    char *sp1 = strchr(first_line, ' ');
    if (sp1 == NULL)
        return -1;
    *sp1 = '\0';
    char *method = first_line;

    // Second space ends the path
    char *path = sp1 + 1;
    char *sp2 = strchr(path, ' ');
    if (sp2 == NULL)
        return -1;
    *sp2 = '\0';

    // The rest is the version (an extra space would end up inside it and fail below)
    char *version = sp2 + 1;

    // Method: non-empty, uppercase letters only
    if (*method == '\0')
        return -1;
    for (char *p = method; *p != '\0'; p++)
    {
        if (*p < 'A' || *p > 'Z')
            return -1;
    }

    // Path: must start with '/' (this also rejects an empty path)
    if (path[0] != '/')
        return -1;

    // Version: only HTTP/1.0 and HTTP/1.1
    if (strcmp(version, "HTTP/1.1") != 0 && strcmp(version, "HTTP/1.0") != 0)
        return -1;

    req->method = method;
    req->path = path;
    req->version = version;

    // Headers: "Key: value" lines until an empty line
    while (1)
    {
        char *header_line = next_line(&cursor, end);
        if (header_line == NULL)
            return -1; // incomplete or malformed line

        if (*header_line == '\0')
            break; // empty line: end of headers

        // Limit: no free slot left for another header
        if (req->header_count == HTTP_MAX_HEADERS)
            return -1;

        // A line starting with space/tab is obsolete "line folding": reject
        if (*header_line == ' ' || *header_line == '\t')
            return -1;

        // Split at the first ':' into key and value
        char *colon = strchr(header_line, ':');
        if (colon == NULL)
            return -1;
        *colon = '\0';

        // Key: non-empty, no spaces or tabs ("Host :" is invalid)
        char *key = header_line;
        if (*key == '\0' || strpbrk(key, " \t") != NULL)
            return -1;

        // Value: skip leading spaces/tabs
        char *value = colon + 1;
        while (*value == ' ' || *value == '\t')
            value++;

        // Value: trim trailing spaces/tabs
        char *value_end = value + strlen(value);
        while (value_end > value && (value_end[-1] == ' ' || value_end[-1] == '\t'))
            value_end--;
        *value_end = '\0';

        // Store in the next free slot
        req->headers[req->header_count].key = key;
        req->headers[req->header_count].value = value;
        req->header_count++;
    }

    return 0; // reached the blank line: request is valid
}

// Searches for the end of the HTTP request in buf[0..len-1].
// Returns a pointer to the first '\r' of the "\r\n\r\n" sequence
// or NULL if not found. The search is limited to len bytes.
static char *search_end(char *buf, size_t len)
{
    char *p = buf;
    char *end = buf + len;

    while (p + 4 <= end)
    {
        if (p[0] == '\r' && p[1] == '\n' && p[2] == '\r' && p[3] == '\n')
            return p;
        p++;
    }

    // This means we reached the end of the buffer without finding "\r\n\r\n".
    return NULL;
}

enum http_read_status http_read_request(int client_fd, char *buf, size_t cap, size_t *header_len)
{
    size_t used = 0;

    while (1)
    {
        if (used == cap)
            return HTTP_READ_TOO_LARGE;

        ssize_t n = read(client_fd, buf + used, cap - used);

        if (n < 0)
        {
            if (errno == EINTR)
                continue;
            return HTTP_READ_ERROR;
        }

        if (n == 0)
            return HTTP_READ_CLOSED;

        used += (size_t)n;

        char *found = search_end(buf, used);

        if (found != NULL)
        {
            // Means we reached the end of the HTTP request: "\r\n\r\n" found.
            *header_len = (size_t)(found - buf) + 4;
            return HTTP_READ_OK;
        }
    }
}

int write_all(int fd, const char *buf, size_t len)
{
    size_t sent = 0;
    while (sent < len)
    {
        // write() may send fewer bytes than asked (a partial write)
        ssize_t n = write(fd, buf + sent, len - sent);

        if (n < 0)
        {
            if (errno == EINTR)
                continue; // interrupted by a signal before sending: retry
            return -1;    // real error (e.g. EPIPE, ECONNRESET); caller logs it
        }

        sent += (size_t)n;
    }

    // Every byte was written
    return 0;
}

int http_send_headers(int client_fd, int status_code, const char *status_text, const char *content_type, size_t content_length)
{
    char headers[HTTP_MAX_RESPONSE_HEADER_BYTES];

    int headers_length = snprintf(
        headers,
        sizeof(headers),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n"
        "\r\n",
        status_code, status_text, content_type, content_length);

    if (headers_length < 0 || (size_t)headers_length >= sizeof headers)
    {
        return -1;
    }

    if (write_all(client_fd, headers, headers_length) < 0)
        return -1;

    // At this point writing went right
    return 0;
}

int http_send_error(int client_fd, int status_code, const char *status_text)
{
    char body[HTTP_MAX_ERROR_BODY_BYTES];

    int body_len = snprintf(body, sizeof(body),
                            "<html><body><h1>%d %s</h1></body></html>\r\n",
                            status_code, status_text);

    if (body_len < 0 || (size_t)body_len >= sizeof(body))
        return -1;

    if (http_send_headers(client_fd, status_code, status_text, "text/html", (size_t)body_len) < 0)
        return -1;

    return write_all(client_fd, body, (size_t)body_len);
}
