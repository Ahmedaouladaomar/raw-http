// Accepts one client at a time, reads and parses one HTTP request,
// logs it, sends a fixed response, and closes the connection.

#include "http.h"
#include <arpa/inet.h>  // htons, htonl, inet_ntop
#include <errno.h>      // errno, EINTR, ENOENT, EACCES
#include <fcntl.h>      // open, O_RDONLY
#include <netinet/in.h> // struct sockaddr_in, INADDR_ANY
#include <signal.h>     // signal, SIGPIPE
#include <stdio.h>      // printf, perror
#include <string.h>     // memset, strlen, strrchr
#include <strings.h>    // strcasecmp
#include <sys/socket.h> // socket, bind, listen, accept, setsockopt
#include <sys/stat.h>   // fstat, struct stat, S_ISREG
#include <unistd.h>     // read, write, close

#define PORT 8080              // port number for the server
#define BACKLOG 16             // queued connections waiting for accept()
#define DOC_ROOT "www"         // folder whose files are served
#define MAX_PATH_BYTES 1024    // max length of a URL path or file path
#define FILE_CHUNK_BYTES 16384 // bytes read from a file per read() call

#define ARRAY_LEN(arr) (sizeof(arr) / sizeof(arr[0])) // length of a given array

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
// Fallback to "application/octet-stream" (raw bytes) when unknown or missing extensions.
static const char *content_type_for(const char *file_path)
{
    const char *dot = strrchr(file_path, '.');   // last '.'
    const char *slash = strrchr(file_path, '/'); // last '/'

    // No dot, or the dot belongs to a folder name ("www/v1.2/file")
    if (dot == NULL || (slash != NULL && dot < slash))
        return "application/octet-stream";

    const char *ext = dot + 1;
    size_t count = ARRAY_LEN(MIME_TYPES);
    for (size_t i = 0; i < count; i++)
    {
        if (strcasecmp(ext, MIME_TYPES[i].ext) == 0) // ".PNG" matches too
            return MIME_TYPES[i].type;
    }
    return "application/octet-stream";
}

// Serves one HTTP request: read, parse, log, respond. Returns on success
// or on any error. The caller owns client_fd and closes it.
static void handle_client(int client_fd)
{
    char buf[HTTP_MAX_HEADER_BYTES];
    size_t header_len;
    struct http_request req;

    // Read until the end of the headers ("\r\n\r\n")
    enum http_read_status status = http_read_request(client_fd, buf, sizeof buf, &header_len);

    switch (status)
    {
    case HTTP_READ_OK:
        break;
    case HTTP_READ_CLOSED:
        return; // client left before sending a full request
    case HTTP_READ_ERROR:
        perror("read");
        return;
    case HTTP_READ_TOO_LARGE:
        http_send_error(client_fd, 431, "Request Header Fields Too Large");
        return;
    }

    // Parse only the header section, not the whole buffer
    if (http_parse_request(buf, header_len, &req) < 0)
    {
        http_send_error(client_fd, 400, "Bad Request");
        return;
    }

    if (strcmp(req.method, "GET") != 0)
    {
        http_send_error(client_fd, 405, "Method Not Allowed");
        return;
    }

    // req.path is const (a view into the request buffer), so work on a copy
    char path[MAX_PATH_BYTES];
    int path_len = snprintf(path, sizeof path, "%s", req.path);
    if (path_len < 0 || (size_t)path_len >= sizeof path)
    {
        http_send_error(client_fd, 400, "Bad Request"); // path too long
        return;
    }

    // Drop the query string: "/index.html?v=2" -> "/index.html"
    char *query = strchr(path, '?');
    if (query != NULL)
        *query = '\0';

    // Block directory traversal like "/../Makefile"
    if (strstr(path, "..") != NULL)
    {
        http_send_error(client_fd, 400, "Bad Request");
        return;
    }

    // "/" -> "www/index.html", "/about.html" -> "www/about.html"
    char file_path[MAX_PATH_BYTES];
    int file_len;
    if (path[strlen(path) - 1] == '/') // never empty: parser checked it starts with '/'
        file_len = snprintf(file_path, sizeof file_path, "%s%sindex.html", DOC_ROOT, path);
    else
        file_len = snprintf(file_path, sizeof file_path, "%s%s", DOC_ROOT, path);

    if (file_len < 0 || (size_t)file_len >= sizeof file_path)
    {
        http_send_error(client_fd, 400, "Bad Request"); // file path too long
        return;
    }

    // Log what we parsed
    printf("%s %s %s\n", req.method, req.path, req.version);
    for (size_t i = 0; i < req.header_count; i++)
        printf("  %s: %s\n", req.headers[i].key, req.headers[i].value);

    // open() returns a new fd, or -1 with errno saying why
    int file_fd = open(file_path, O_RDONLY);
    if (file_fd < 0)
    {
        if (errno == ENOENT || errno == ENOTDIR)
            http_send_error(client_fd, 404, "Not Found"); // no such file
        else if (errno == EACCES)
            http_send_error(client_fd, 403, "Forbidden"); // no permission
        else
        {
            perror("open");
            http_send_error(client_fd, 500, "Internal Server Error");
        }
        return;
    }

    // fstat() fills 'st' with the file's type, size, permissions...
    struct stat st;
    if (fstat(file_fd, &st) < 0)
    {
        perror("fstat");
        http_send_error(client_fd, 500, "Internal Server Error");
        close(file_fd);
        return;
    }

    // Only serve regular files (a directory like www/css is not one)
    if (!S_ISREG(st.st_mode))
    {
        http_send_error(client_fd, 404, "Not Found");
        close(file_fd);
        return;
    }

    const char *content_type = content_type_for(file_path);

    size_t file_size = (size_t)st.st_size; // S_ISREG passed, so size is >= 0

    if (http_send_headers(client_fd, 200, "OK", content_type, file_size) < 0)
    {
        perror("write");
        close(file_fd);
        return;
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
}

// Creates a TCP socket listening on the given port.
// Returns the listening fd, or -1 on error (nothing leaked).
static int create_listener(unsigned short port)
{
    // socket() returns a new file descriptor, or -1 (e.g. EMFILE: too many fds).
    // AF_INET = IPv4, SOCK_STREAM = TCP.
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        perror("socket");
        return -1;
    }

    // Allow rebinding the port right after a restart; otherwise bind()
    // can fail with EADDRINUSE while old connections sit in TIME_WAIT.
    int yes = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes) < 0)
    {
        perror("setsockopt");
        close(fd);
        return -1;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY); // all interfaces, network byte order
    addr.sin_port = htons(port);              // host -> network byte order

    // bind() attaches the address to the socket. Fails with EADDRINUSE if
    // another process owns the port, EACCES for privileged ports (<1024).
    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) < 0)
    {
        perror("bind");
        close(fd);
        return -1;
    }

    // listen() marks the socket as passive: the kernel now completes TCP
    // handshakes and queues up to BACKLOG connections for accept().
    if (listen(fd, BACKLOG) < 0)
    {
        perror("listen");
        close(fd);
        return -1;
    }
    return fd;
}

int main(void)
{
    // Flush log lines immediately even when stdout isn't a terminal
    // so logs show up in order.
    setvbuf(stdout, NULL, _IOLBF, 0);

    // Writing to a socket the peer already closed raises SIGPIPE, which kills
    // the process by default. Ignore it so write() fails with EPIPE instead.
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR)
    {
        perror("signal");
        return 1;
    }

    int listen_fd = create_listener(PORT);
    if (listen_fd < 0)
        return 1;
    printf("http server listening on port %d\n", PORT);

    for (;;)
    {
        struct sockaddr_in client;
        socklen_t client_len = sizeof client; // in: buffer size, out: actual size

        // accept() blocks until a client connects, then returns a NEW fd for
        // that connection. listen_fd keeps listening for the next one.
        int client_fd = accept(listen_fd, (struct sockaddr *)&client, &client_len);
        if (client_fd < 0)
        {
            if (errno != EINTR)
                perror("accept");
            continue; // one failed accept shouldn't stop the server
        }

        char ip[INET_ADDRSTRLEN];

        // Converting binary IPv4 network address into human-readable text string
        if (inet_ntop(AF_INET, &client.sin_addr, ip, sizeof ip) == NULL)
        {
            snprintf(ip, sizeof ip, "?");
        }
        printf("connected: %s:%d\n", ip, ntohs(client.sin_port));

        handle_client(client_fd);

        if (close(client_fd) < 0)
            perror("close");
        printf("disconnected: %s:%d\n", ip, ntohs(client.sin_port));
    }
}
