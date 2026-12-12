// raw-http: an HTTP/1.1 server serving static files from www/.
// The parent process accepts connections and forks one child per client.
// Each child reads and parses one request, sends the requested file or an
// error response, logs one line, closes the connection, and exits.

#include "http.h"
#include "static.h"
#include <arpa/inet.h>  // htons, htonl, inet_ntop
#include <errno.h>      // errno, EINTR
#include <netinet/in.h> // struct sockaddr_in, INADDR_ANY
#include <signal.h>     // signal, SIGPIPE, SIGCHLD
#include <stdio.h>      // printf, perror
#include <string.h>     // memset, strcmp
#include <sys/socket.h> // socket, bind, listen, accept, setsockopt
#include <unistd.h>     // fork, close, _exit

#define PORT 8080      // port number for the server
#define BACKLOG 16     // queued connections waiting for accept()
#define DOC_ROOT "www" // folder whose files are served

// Serves one HTTP request: read, parse, respond, log one line.
// 'client_ip' is only used for the log. The caller owns client_fd and closes it.
static void handle_client(int client_fd, const char *client_ip)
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
        printf("%s (headers too large) -> 431\n", client_ip);
        return;
    }

    // Parse only the header section, not the whole buffer
    if (http_parse_request(buf, header_len, &req) < 0)
    {
        http_send_error(client_fd, 400, "Bad Request");
        printf("%s (malformed request) -> 400\n", client_ip);
        return;
    }

    int code;
    char file_path[STATIC_MAX_PATH_BYTES];

    if (strcmp(req.method, "GET") != 0)
    {
        code = 405;
        http_send_error(client_fd, code, "Method Not Allowed");
    }
    else if (static_resolve_path(DOC_ROOT, req.path, file_path, sizeof file_path) < 0)
    {
        code = 400;
        http_send_error(client_fd, code, "Bad Request"); // unsafe or too-long path
    }
    else
    {
        code = static_serve(client_fd, file_path);
    }

    printf("%s %s %s -> %d\n", client_ip, req.method, req.path, code);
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

    // Children that exit would become zombies until the parent waits for them.
    // Ignoring SIGCHLD tells the kernel to remove them right away.
    if (signal(SIGCHLD, SIG_IGN) == SIG_ERR)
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

        // fork() duplicates this process. It returns twice:
        //   in the child:  0
        //   in the parent: the child's PID (> 0)
        //   on failure:    -1, in the parent only (no child was created)
        pid_t child_p = fork();

        if (child_p < 0)
        {
            perror("fork");

            if (close(client_fd) < 0)
                perror("close");

            continue;
        }

        if (child_p == 0)
        {
            // Child: serves this one client, then exits.
            // It never accepts, so it doesn't need the listening socket.
            if (close(listen_fd) < 0)
                perror("close");

            handle_client(client_fd, ip);

            if (close(client_fd) < 0)
                perror("close");

            // _exit, not return/exit: the child must never fall back into the
            // accept loop. It skips flushing stdio, which is fine because stdout
            // is line-buffered (setvbuf above), so every log line is already out.
            _exit(0);
        }

        // Parent: the child has its own copy of client_fd. Close ours, or the
        // parent leaks one fd per connection and the connection stays open
        // after the child closes its copy.
        if (close(client_fd) < 0)
            perror("close");
    }
}
