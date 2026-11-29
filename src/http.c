#include "http.h"

#include <string.h> // strchr, strpbrk, strlen, strcmp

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
