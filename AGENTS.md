# Servea - Agent & Contributor Guidelines

## Project Overview
Servea is an open-source (GPLv3) decentralized & hybrid server hosting toolkit. It allows anyone on Linux or Windows (via WSL2) to safely host sandboxed workloads, prevent hardware spoofing/crypto-mining abuse, and connect via lightweight WireGuard/reverse-proxy tunnels.

## Tech Stack & Coding Standards
- **Core Toolkit (`/toolkit`)**: Pure C11 (`-std=c11 -Wall -Wextra -Werror`). Zero bloated runtime dependencies. Keep binaries small, fast, and portable.
- **Windows Bootstrapper (`/win-bootstrap`)**: Clean PowerShell / C11 wrapper for WSL2 + `.wslconfig` setup.
- **Relay (`/relay`)**: Lightweight tunnel & caching configs (WireGuard / Caddy / FRP).
- **Hub (`/hub`)**: Marketplace, Auth, Escrow, and Payment adapters.

## Directory Structure
- `/toolkit` — Core C11 binaries (`servea-bench`, `servea-guard`, `servea-claim`)
- `/win-bootstrap` — Windows WSL2 & debloat automation scripts
- `/relay` — DigitalOcean relay & proxy configs
- `/hub` — Web platform & payment adapters
- `/tests` — Automated unit and integration tests

## Mandatory Workflow
1. Work strictly one Milestone (`M1`, `M2`, etc.) at a time.
2. Every binary must compile cleanly with `-std=c11 -Wall -Wextra -Werror`.
3. Write automated tests for every feature and ensure `make test` passes.
4. Once a milestone is verified and all tests pass, immediately `git add`, `git commit`, and `git push`.
