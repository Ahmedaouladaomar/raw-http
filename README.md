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
(400, 403, 404, 405, 431, 500). Each client is served on its own thread.

```sh
curl -v http://localhost:8080/about.html
```

## Benchmarks: concurrency models

Three versions of the server, same code apart from how clients are handled:
**single-threaded** (one client at a time), **fork** (one process per client,
tag `stage-4-fork`) and **threads** (one thread per client, tag `stage-4-threads`).

![Benchmark charts: requests per second for a small file, throughput for a 1 MB file, requests per second with 100 idle clients connected, and memory per idle connection, for single-threaded, fork and threads](assets/benchmark.svg)

| Test | Single-threaded | fork | threads |
|---|---|---|---|
| 756 B file, 1 client (req/s) | 22,454 | 10,197 | 13,728 |
| 756 B file, 8 clients (req/s) | 85,632 | 39,328 | 66,938 |
| 756 B file, 64 clients (req/s) | 86,850 | 40,541 | 59,034 |
| 1 MB file, 8 clients (GB/s) | 4.7 | 12.2 | 13.7 |
| 756 B file, 8 clients + 100 idle (req/s) | 0 (blocked) | 39,304 | 66,147 |
| Memory per idle connection | n/a | 31.7 KB | 12.3 KB |

What it shows:

- **Single-threaded** is fastest per request: no process or thread to create.
  But one slow or idle client blocks everyone, and it uses one core, so large
  files get a third of the throughput.
- **threads** beat **fork** on every test: creating a thread is much cheaper than
  creating a process, and threads share memory instead of copying it.
- **fork** isolates clients: a crash kills one child, while a crash in a thread
  kills the whole server.
- Both concurrent versions need one process or thread per connection, which
  does not scale to thousands of idle clients. That is the job of the event
  loop (next stage).

Method: 4-core Linux VM, `gcc -O2` without sanitizers, logs discarded, a new
connection per request, all three with the listen backlog set to `SOMAXCONN`,
median of 3 runs of 2 s each, with the load generator on the same machine.

## Roadmap

- [x] Blocking echo server
- [x] HTTP request parsing
- [x] Static file serving
- [x] Multiple clients (fork / threads)
- [ ] Event loop (kqueue)
- [ ] Keep-alive, timeouts, benchmarks
