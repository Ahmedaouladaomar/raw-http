// Accepts one client at a time, reads and parses one HTTP request,
// logs it, sends a fixed response, and closes the connection.

#include "http.h"
#include <arpa/inet.h>  // htons, htonl, inet_ntop
#include <errno.h>      // errno, EINTR
#include <netinet/in.h> // struct sockaddr_in, INADDR_ANY
#include <signal.h>     // signal, SIGPIPE
#include <stdio.h>      // printf, perror
#include <string.h>     // memset, strlen
#include <sys/socket.h> // socket, bind, listen, accept, setsockopt
#include <unistd.h>     // read, write, close

#define PORT 8080  // port number for the server
#define BACKLOG 16 // queued connections waiting for accept()

// write() may send fewer bytes than asked (a "partial write"), so loop
// until everything is sent. Returns 0 on success, -1 on error (errno set).
static int write_all(int fd, const char *buf, size_t len)
{
    size_t sent = 0;
    while (sent < len)
    {
        ssize_t n = write(fd, buf + sent, len - sent); // number of bytes written
        if (n < 0)
        {
            if (errno == EINTR)
                continue; // interrupted by a signal: retry
            return -1;    // real error, e.g. EPIPE, ECONNRESET
        }
        sent += (size_t)n;
    }
    return 0;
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
        fprintf(stderr, "request too large\n");
        return;
    }

    // Parse only the header section, not the whole buffer
    if (http_parse_request(buf, header_len, &req) < 0)
    {
        fprintf(stderr, "bad request\n");
        return;
    }

    // Log what we parsed
    printf("%s %s %s\n", req.method, req.path, req.version);
    for (size_t i = 0; i < req.header_count; i++)
        printf("  %s: %s\n", req.headers[i].key, req.headers[i].value);

    // Fixed response for now; real status codes and files come in Stage 3
    const char *response =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/plain\r\n"
        "Content-Length: 3\r\n"
        "Connection: close\r\n"
        "\r\n"
        "OK\n";

    if (write_all(client_fd, response, strlen(response)) < 0)
        perror("write");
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
