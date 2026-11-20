// Accepts one client at a time and sends back every byte it receives
// until the client closes the connection.

#include <arpa/inet.h>  // htons, htonl, inet_ntop
#include <errno.h>      // errno, EINTR
#include <netinet/in.h> // struct sockaddr_in, INADDR_ANY
#include <signal.h>     // signal, SIGPIPE
#include <stdio.h>      // printf, perror
#include <string.h>     // memset
#include <sys/socket.h> // socket, bind, listen, accept, setsockopt
#include <unistd.h>     // read, write, close

#define PORT 8080     // port number for the server
#define BACKLOG 16    // queued connections waiting for accept()
#define BUF_SIZE 4096 // bytes per read(); bounds the stack buffer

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

// Echo loop for one connected client. Returns when the client hangs up
// or an error occurs. The caller owns client_fd and closes it.
static void handle_client(int client_fd)
{
    char buf[BUF_SIZE];
    for (;;)
    {
        // read() returns >0 bytes read, 0 at EOF (peer closed), -1 on error.
        // It returns whatever has arrived so far, not a full "message".
        ssize_t n = read(client_fd, buf, sizeof buf);
        if (n == 0)
            return;
        if (n < 0)
        {
            if (errno == EINTR)
                continue;
            perror("read");
            return;
        }
        if (write_all(client_fd, buf, (size_t)n) < 0)
        {
            perror("write");
            return;
        }
    }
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
    printf("echo server listening on port %d\n", PORT);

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
