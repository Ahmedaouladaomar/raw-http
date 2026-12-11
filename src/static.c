// Static file serving: maps URL paths to files under a root folder
// and streams them to the client with the right headers.

#include "static.h"
#include "http.h"
#include <errno.h>    // errno, EINTR, ENOENT, ENOTDIR, EACCES
#include <fcntl.h>    // open, O_RDONLY
#include <stdio.h>    // snprintf, perror, fprintf
#include <string.h>   // strchr, strrchr, strstr, strlen
#include <strings.h>  // strcasecmp
#include <sys/stat.h> // fstat, struct stat, S_ISREG
#include <unistd.h>   // read, close

#define FILE_CHUNK_BYTES 16384 // bytes read from a file per read() call

#define ARRAY_LEN(arr) (sizeof(arr) / sizeof(arr[0])) // number of elements in an array

// Maps a file extension to the Content-Type the browser needs.
struct mime_type
{
    const char *ext;  // without the dot, e.g. "html"
    const char *type; // e.g. "text/html; charset=utf-8"
};

static const struct mime_type MIME_TYPES[] = {
    {"html", "text/html; charset=utf-8"},
    {"htm", "text/html; charset=utf-8"},
    {"css", "text/css; charset=utf-8"},
    {"js", "text/javascript; charset=utf-8"},
    {"json", "application/json"},
    {"txt", "text/plain; charset=utf-8"},
    {"png", "image/png"},
    {"jpg", "image/jpeg"},
    {"jpeg", "image/jpeg"},
    {"gif", "image/gif"},
    {"svg", "image/svg+xml"},
    {"ico", "image/x-icon"},
};

// Returns the Content-Type for a file path, based on its extension.
// Falls back to "application/octet-stream" (raw bytes) when unknown or missing.
static const char *content_type_for(const char *file_path)
{
    const char *dot = strrchr(file_path, '.');   // last '.'
    const char *slash = strrchr(file_path, '/'); // last '/'

    // No dot, or the dot belongs to a folder name ("www/v1.2/file")
    if (dot == NULL || (slash != NULL && dot < slash))
        return "application/octet-stream";

    const char *ext = dot + 1;
    for (size_t i = 0; i < ARRAY_LEN(MIME_TYPES); i++)
    {
        if (strcasecmp(ext, MIME_TYPES[i].ext) == 0) // ".PNG" matches too
            return MIME_TYPES[i].type;
    }
    return "application/octet-stream";
}

int static_resolve_path(const char *root, const char *url_path, char *out, size_t cap)
{
    // url_path is const (a view into the request buffer), so we should work on a copy
    char path[STATIC_MAX_PATH_BYTES];
    int path_len = snprintf(path, sizeof path, "%s", url_path);
    if (path_len < 0 || (size_t)path_len >= sizeof path)
        return -1; // path too long

    // Drop the query string: "/index.html?v=2" -> "/index.html"
    char *query = strchr(path, '?');
    if (query != NULL)
        *query = '\0';

    // Block directory traversal like "/../Makefile"
    if (strstr(path, "..") != NULL)
        return -1;

    // "/" -> "www/index.html", "/about.html" -> "www/about.html"
    int out_len;
    if (path[strlen(path) - 1] == '/') // never empty: parser checked it starts with '/'
        out_len = snprintf(out, cap, "%s%sindex.html", root, path);
    else
        out_len = snprintf(out, cap, "%s%s", root, path);

    if (out_len < 0 || (size_t)out_len >= cap)
        return -1; // file path too long

    return 0;
}

// Sends an error response and returns its status code, so callers can
// write: return send_error(fd, 404, "Not Found");
static int send_error(int client_fd, int status_code, const char *status_text)
{
    http_send_error(client_fd, status_code, status_text);
    return status_code;
}

int static_serve(int client_fd, const char *file_path)
{
    // open() returns a new fd, or -1 with errno saying why
    int file_fd = open(file_path, O_RDONLY);
    if (file_fd < 0)
    {
        if (errno == ENOENT || errno == ENOTDIR)
            return send_error(client_fd, 404, "Not Found"); // no such file
        if (errno == EACCES)
            return send_error(client_fd, 403, "Forbidden"); // no permission
        perror("open");
        return send_error(client_fd, 500, "Internal Server Error");
    }

    // From here on, every return must close(file_fd) first

    // fstat() fills 'st' with the file's type, size, permissions...
    struct stat st;
    if (fstat(file_fd, &st) < 0)
    {
        perror("fstat");
        close(file_fd);
        return send_error(client_fd, 500, "Internal Server Error");
    }

    // Only serve regular files (a directory like www/css is not one)
    if (!S_ISREG(st.st_mode))
    {
        close(file_fd);
        return send_error(client_fd, 404, "Not Found");
    }

    size_t file_size = (size_t)st.st_size; // regular file, so size is >= 0

    if (http_send_headers(client_fd, 200, "OK", content_type_for(file_path), file_size) < 0)
    {
        perror("write");
        close(file_fd);
        return 200;
    }

    // Copy the file to the socket in chunks. Send exactly file_size bytes,
    // the amount promised in Content-Length, even if the file changes meanwhile.
    char chunk[FILE_CHUNK_BYTES];
    size_t remaining = file_size;
    while (remaining > 0)
    {
        size_t want = remaining < sizeof chunk ? remaining : sizeof chunk;
        ssize_t n = read(file_fd, chunk, want);
        if (n < 0)
        {
            if (errno == EINTR)
                continue;
            perror("read file");
            break; // headers are already sent: we can only stop
        }
        if (n == 0)
        {
            fprintf(stderr, "file shrank while sending: %s\n", file_path);
            break;
        }
        if (write_all(client_fd, chunk, (size_t)n) < 0)
        {
            perror("write");
            break; // client went away
        }
        remaining -= (size_t)n;
    }

    if (close(file_fd) < 0)
        perror("close");

    return 200;
}
