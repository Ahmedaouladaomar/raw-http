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
make run
```

Then open http://localhost:8080 in a browser. The server serves files from `www/`
with the right `Content-Type`, and answers errors with real status codes
(400, 403, 404, 405, 431, 500). It handles one client at a time.

```sh
curl -v http://localhost:8080/about.html
```

## Roadmap

- [x] Blocking echo server
- [x] HTTP request parsing
- [x] Static file serving
- [ ] Multiple clients (fork / threads)
- [ ] Event loop (kqueue)
- [ ] Keep-alive, timeouts, benchmarks
