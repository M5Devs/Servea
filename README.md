# Servea

Servea is an open-source (GPLv3) decentralized and hybrid server hosting toolkit.
It lets anyone on Linux or Windows (via WSL2) host sandboxed workloads, resist
hardware spoofing and crypto-mining abuse, and connect through lightweight
WireGuard/reverse-proxy tunnels.

## Layout

| Path | Purpose |
| --- | --- |
| `toolkit/` | Core C11 binaries |
| `win-bootstrap/` | Windows WSL2 and `.wslconfig` bootstrap |
| `relay/` | Tunnel and caching configuration |
| `hub/` | Marketplace, auth, escrow and payment adapters |
| `tests/` | Unit and integration tests |

## Build

Requires a C11 compiler, GNU make, pthreads, and Python 3 for the integration
tests.

```sh
make          # build every toolkit binary
make test     # run unit and integration tests
make clean
```

The build uses `-std=c11 -Wall -Wextra -Werror`; warnings are errors.

## servea-bench (M1)

`servea-bench` measures real hardware performance instead of trusting static
identification strings, so a spoofed VM cannot inflate its reported specs.

- **CPU** — logical and physical core count plus a multi-threaded integer/float
  performance score.
- **RAM** — total, available, free, and actually allocatable memory in MB.
- **Disk** — 64 MB write/read with `fsync` and read-cache eviction, reported in
  MB/s, with the temporary file removed afterwards.
- **Network** — TCP handshake latency and HTTP download throughput against a
  configurable endpoint.

```sh
./toolkit/bench/servea-bench                 # human-readable report
./toolkit/bench/servea-bench --json          # JSON, schema "servea.bench.v1"
./toolkit/bench/servea-bench --skip-net      # offline run
./toolkit/bench/servea-bench --help
```

Exit codes: `0` all benchmarks succeeded, `1` invalid arguments, `2` one or
more benchmarks failed (JSON is still emitted with `"ok": false`).

## License

GPL-3.0-or-later. See `LICENSE`.
