# raw-http

HTTP/1.1 server in C, built from scratch on raw POSIX sockets.

## Build

```sh
make          # build into build/server
make run      # start the server on port 8080
make clean    # remove build output
```

Requires `clang` and `make` (macOS or Linux).

## Usage

```sh
nc localhost 8080
```

The server currently echoes back everything it receives, one client at a time.

## Roadmap

- [x] Blocking echo server
- [ ] HTTP request parsing
- [ ] Static file serving
- [ ] Multiple clients (fork / threads)
- [ ] Event loop (kqueue)
- [ ] Keep-alive, timeouts, benchmarks
