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

## servea-guard (M2)

`servea-guard` supervises a workload, samples CPU and RSS telemetry, and
terminates sustained CPU abuse such as crypto miners while allowing short
legitimate bursts.

```sh
./toolkit/guard/servea-guard -- ./my-workload            # launch and supervise
./toolkit/guard/servea-guard --pid 1234                  # attach to a process
./toolkit/guard/servea-guard --json -- ./my-workload     # JSON events
./toolkit/guard/servea-guard --dry-run -- ./my-workload  # report only
./toolkit/guard/servea-guard --block-mining-ports -- ./my-workload
```

- Samples every `--interval-ms` (default 1000) and emits newline-delimited
  `servea.guard.v1` events with CPU percent, RSS, and policy state.
- When CPU stays above `--cpu-threshold` (default 95%) for `--sustained-sec`
  (default 300), sends `SIGTERM` to the process group, waits `--grace-ms`
  (default 500), then sends `SIGKILL` if it is still running.
- `--rlimit-as-mb`, `--rlimit-nproc`, and `--rlimit-cpu-sec` apply rlimits to
  the launched command; cgroup v2 memory/CPU limits are detected and reported.
- `--block-mining-ports` watches `/proc/net/tcp` and `/proc/net/tcp6` for
  connections to Stratum ports 3333, 4444, 5555, 7777, and 14444.
- Exit codes: `0` workload exited on its own, `1` invalid arguments or setup
  error, `2` terminated by the guard for abuse or policy violation.

## Host bootstrappers (M3)

### Windows (`win-bootstrap/servea-win-prep.ps1`)

```powershell
.\win-bootstrap\servea-win-prep.ps1 -Mode Easy -MemoryGB 4 -Processors 2
.\win-bootstrap\servea-win-prep.ps1 -Mode Easy -Distro auto -DryRun
.\win-bootstrap\servea-win-prep.ps1 -Mode Easy -HostRamGB 8 -HostCores 4 -DryRun
.\win-bootstrap\servea-win-prep.ps1 -Mode Advanced -Debloat
```

- Checks administrator rights, `wsl --status`, and the VirtualMachinePlatform
  feature.
- Merges a capped `[wsl2]` section into `%UserProfile%\.wslconfig` (`memory`,
  `processors`, `swap=0`), preserving unrelated sections and backing up the
  previous file.
- `-Distro auto` (default) reads host RAM and logical cores via CIM
  (`Win32_ComputerSystem` / `Win32_Processor`) and picks Alpine on hosts with
  <= 8 GB RAM or <= 4 cores, otherwise Debian. `Debian`, `Alpine`, and `Ubuntu`
  remain explicit overrides. `-HostRamGB` and `-HostCores` make the selection
  deterministic for `-DryRun` and tests.
- Sets AC power timeouts so the host does not sleep or hibernate.
- `-Debloat` creates a System Restore Point first, then runs Chris Titus Tech
  WinUtil (`https://christitus.com/win`) in unattended `-Config` mode with
  `win-bootstrap/ctt-server-preset.json` when online. If offline, or when
  `-UseCTT:$false` is passed, it applies the built-in server fallback from the
  same preset: telemetry/DiagTrack, GameDVR, Xbox services, OneDrive background
  sync, background apps, Storage Sense/Search Indexing, hibernation, and forced
  auto-reboot while users are logged on. Personal files are never touched.
- `-DryRun` prints the detected specs, the selected distro, and every planned
  CTT or fallback action without changing the host.
- `win-bootstrap/wslconfig.py` is the testable reference implementation of the
  `.wslconfig` merge logic.

### Linux (`toolkit/prep/servea-linux-prep.sh`)

```sh
sudo ./toolkit/prep/servea-linux-prep.sh --mode easy
sudo ./toolkit/prep/servea-linux-prep.sh --mode advanced --dry-run
./toolkit/prep/servea-linux-prep.sh --dry-run \
  --os-release tests/fixtures/os-release/alpine.txt --output-dir /tmp/servea
```

- Detects Debian/Ubuntu (apt), Alpine (apk), Arch (pacman), and Fedora/RHEL
  (dnf).
- Installs podman (or docker with `--runtime docker`), `wireguard-tools`, and
  build tools, then verifies cgroup v2.
- Writes `servea-guard.service` for systemd or an OpenRC `servea-guard` script
  on Alpine. The unit supervises `SERVEA_WORKLOAD` (default
  `/usr/local/bin/servea-node`) and reads overrides from
  `/etc/servea/guard.env`.
- `--dry-run` prints every action; `--output-dir` redirects service files for
  testing or packaging.

## One-time claim handover (M4)

`toolkit/claim/servea-claim` issues a one-time token, stores only its SHA-256
hash, and redeems it exactly once.

```sh
./toolkit/claim/servea-claim issue \
  --sandbox-id sb-123 --ttl-sec 900 --state-dir /var/lib/servea/claims --json

./toolkit/claim/servea-claim redeem \
  --token "$TOKEN" --owner alice \
  --ssh-key "ssh-ed25519 AAAA..." \
  --auth-keys /home/alice/.ssh/authorized_keys \
  --state-dir /var/lib/servea/claims --json
```

- Tokens are 32 random bytes from `/dev/urandom`, encoded URL-safe. State files
  contain only the hash (as the filename), sandbox ID, and expiry, and are
  created `0600` inside a `0700` directory.
- Redeem atomically renames the active state file before touching
  `authorized_keys`, so concurrent attempts cannot redeem twice. The token is
  burned even if the later key write fails.
- `authorized_keys` is written `0600` in a `0700` parent, and duplicate keys are
  skipped.
- `--github-user USER` fetches `https://github.com/USER.keys` through the system
  `curl`; use `--github-keys-file` or `--github-keys-url` (`file://` or
  `http://`) for offline hosts and tests.
- JSON output uses the `servea.claim.v1` schema. Exit codes: `0` success,
  `1` bad arguments/setup, `2` invalid, expired, or already-burned token.

## DigitalOcean relay (M4)

```sh
./relay/servea-relay.sh --dry-run --output-dir /tmp/relay --domain example.com
sudo ./relay/servea-relay.sh --domain servea.net --subnet 10.66.0.0/24
```

- Generates `wg0.conf` (hub at `10.66.0.1/24`, UDP 51820) plus `add-peer` and
  `remove-peer` helpers that allocate the next free `10.66.0.x/32` address and
  can generate WireGuard keys.
- Generates a `Caddyfile` with automatic HTTPS for `*.<domain>`, zstd/gzip
  compression, immutable caching for static assets, security headers, and
  per-IP rate limiting (requires the `caddy-ratelimit` module).
- Generates `servea-relay-fw.sh`, which blocks outbound SMTP (`25`, plus `465`
  and `587` unless `--allow-smtp-submission`) and Stratum ports `3333`, `4444`,
  `5555`, `7777`, and `14444` with nftables (or ufw).
- `--dry-run` prints the bundle; `--output-dir` writes it for testing or
  packaging. Existing `wg0.conf` files are preserved unless `--force` is used.

## Servea Hub (M5)

`hub/` is a zero-npm Python 3 + SQLite marketplace backend with a vanilla
HTML/CSS/JS dashboard. It consumes real `servea.bench.v1` output and issues
one-time handover tokens through the compiled `servea-claim` binary.

```sh
make
python3 -m hub.app --host 127.0.0.1 --port 8000 --db hub/servea-hub.db --dev
# open http://127.0.0.1:8000/
```

- `hub/db.py` — SQLite models for users, nodes, deals and payment sessions.
- `hub/auth.py` — pluggable OAuth (GitHub, Google, mock), phone verification,
  pure-Python RFC 6238 TOTP, and the 24-hour anti-bot gate.
- `hub/market.py` — bench validation, P2P/DO broker nodes, haggling and
  DigitalOcean EGP pricing: `(usd * fx) + gateway_fee + margin`.
- `hub/payments.py` — Kashier, Paymob and mock adapters with HMAC-SHA256
  webhook verification, escrow capture, and `servea-claim issue` handover.
- `hub/app.py` / `hub/static/` — REST API and responsive dashboard.

Key API routes:

| Route | Purpose |
| --- | --- |
| `GET /api/nodes` | Verified marketplace listings |
| `POST /api/nodes` | Register a node with a real bench document |
| `POST /api/nodes/<id>/offers` | Client offer |
| `POST /api/deals/<id>/counter` | Host counter-offer |
| `POST /api/deals/<id>/accept` | Finalize (eligible users only) |
| `POST /api/deals/<id>/checkout` | Create a Kashier/Paymob/mock session |
| `POST /api/payments/webhook/<provider>` | HMAC-verified payment webhook |
| `GET /api/deals/<id>/claim?user_id=<id>` | Fetch the one-time claim token |
| `POST /api/auth/oauth` | OAuth login (mock provider for local tests) |
| `POST /api/auth/phone/request` / `verify` | Phone verification |
| `POST /api/auth/totp/setup` / `confirm` | TOTP 2FA |

Users may browse and haggle immediately. Accepting a deal, starting checkout,
and claiming a server require `phone_verified`, `totp_enabled`, and 24 hours
since account creation; otherwise the API returns `403` with
`account_not_eligible`. `--dev` enables `POST /api/dev/pay` so the dashboard
can simulate a signed mock payment; leave it off in production.

## License

GPL-3.0-or-later. See `LICENSE`.
