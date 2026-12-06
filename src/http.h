#ifndef HTTP_H
#define HTTP_H
#include <stddef.h>
#define HTTP_MAX_HEADERS 32
#define HTTP_MAX_HEADER_BYTES 8192
#define HTTP_MAX_RESPONSE_HEADER_BYTES 1024
#define HTTP_MAX_ERROR_BODY_BYTES 128

enum http_read_status
{
    HTTP_READ_OK,
    HTTP_READ_CLOSED,    // client hung up before finishing
    HTTP_READ_TOO_LARGE, // no \r\n\r\n within the limit
    HTTP_READ_ERROR      // read() failed, errno is set
};

struct http_header
{
    const char *key;   // points to the buffer, example: "Host"
    const char *value; // points to the buffer, example: "localhost:8000"
};

struct http_request
{
    const char *method;                           // for example "GET"
    const char *path;                             // for  example "/index.html"
    const char *version;                          // for example "HTTP/1.1"
    struct http_header headers[HTTP_MAX_HEADERS]; // where to store key-value pairs of headers
    size_t header_count;                          // how many of the reserved 32 slots are used
};

/*
 * Reads raw HTTP request bytes from a socket until the end of the headers
 * (\r\n\r\n) is reached, or an error/limit occurs.
 *
 * Parameters:
 *   fd         - The open client socket file descriptor to read from.
 *   buf        - Destination buffer where incoming bytes will be stored.
 *   cap        - Maximum capacity of 'buf' in bytes (prevents buffer overflows).
 *   header_len - Output parameter: populated with the exact byte length of the
 *                headers (up to and including \r\n\r\n) upon success.
 *
 * Returns:
 *   An enum http_read_status indicating the result (HTTP_READ_OK,
 *   HTTP_READ_CLOSED, HTTP_READ_TOO_LARGE, or HTTP_READ_ERROR).
 */
enum http_read_status http_read_request(int fd, char *buf, size_t cap, size_t *header_len);

/*
 * Parses a raw HTTP request buffer into a structured http_request object.
 *
 * Parameters:
 *   buf - Mutable buffer containing the raw HTTP request headers.
 *   len - The valid length of the header data inside 'buf' (from header_len).
 *   req - Output parameter: pointer to the struct that will be populated with
 *         the parsed request line and headers.
 *
 * Returns:
 *   0 on success, or -1 if the HTTP syntax is malformed.
 */
int http_parse_request(char *buf, size_t len, struct http_request *req);

/*
 * Sends the status line and response headers, followed by the blank line
 * that ends them. Does not send a body: the caller sends exactly
 * 'content_length' bytes of body afterwards.
 *
 * Parameters:
 *   client_fd      - The open client socket file descriptor to write to.
 *   status_code    - HTTP status code, e.g. 200 or 404.
 *   status_text    - Reason phrase matching the code, e.g. "Not Found".
 *   content_type   - Value of the Content-Type header, e.g. "text/html".
 *   content_length - Size of the body in bytes (Content-Length header).
 *
 * Returns:
 *   0 on success, or -1 if the headers don't fit the buffer or writing fails.
 */
int http_send_headers(int client_fd, int status_code, const char *status_text, const char *content_type, size_t content_length);

/*
 * Sends a complete error response: headers plus a short HTML body
 * showing the status code and text.
 *
 * Parameters:
 *   client_fd   - The open client socket file descriptor to write to.
 *   status_code - HTTP error status code, e.g. 400, 404, 405.
 *   status_text - Reason phrase matching the code, e.g. "Bad Request".
 *
 * Returns:
 *   0 on success, or -1 if building or writing the response fails.
 */
int http_send_error(int client_fd, int status_code, const char *status_text);

/*
 * Writes all 'len' bytes from 'buf' to 'fd', looping over partial writes.
 *
 * Parameters:
 *   fd  - File descriptor to write to (e.g. a client socket).
 *   buf - Bytes to send.
 *   len - Number of bytes to send.
 *
 * Returns:
 *   0 once every byte is written, or -1 on error (errno is set).
 */
int write_all(int fd, const char *buf, size_t len);

#endif