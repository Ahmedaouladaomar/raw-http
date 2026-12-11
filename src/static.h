#ifndef STATIC_H
#define STATIC_H

#include <stddef.h>

#define STATIC_MAX_PATH_BYTES 1024 // max length of a URL path or file path

/*
 * Turns a URL path into a safe file path under 'root'.
 * Strips the query string, rejects "..", and maps a path ending in '/'
 * to its index.html: "/" -> "www/index.html", "/a.css" -> "www/a.css".
 *
 * Parameters:
 *   root     - Folder whose files are served, e.g. "www".
 *   url_path - Request path from the parser; starts with '/'.
 *   out      - Destination buffer for the file path.
 *   cap      - Size of 'out' in bytes.
 *
 * Returns:
 *   0 on success, or -1 if the path is unsafe or too long (respond 400).
 */
int static_resolve_path(const char *root, const char *url_path, char *out, size_t cap);

/*
 * Sends a complete response for 'file_path': the file with status 200,
 * or an error response (403, 404, 500) if it can't be served.
 * Only regular files are served; directories get 404.
 *
 * Parameters:
 *   client_fd - The open client socket file descriptor to write to.
 *   file_path - Path from static_resolve_path().
 *
 * Returns:
 *   The HTTP status code sent, for logging.
 */
int static_serve(int client_fd, const char *file_path);

#endif
