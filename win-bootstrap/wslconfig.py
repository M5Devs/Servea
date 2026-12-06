#!/usr/bin/env python3
"""Generate or update a .wslconfig file for Servea hosts.

This is the testable reference implementation of the merge logic used by
servea-win-prep.ps1. It preserves unrelated sections and keys, replaces the
managed [wsl2] values, and keeps the output stable and idempotent.

SPDX-License-Identifier: GPL-3.0-or-later
"""

from __future__ import annotations

import argparse
import re
import sys
from typing import Optional

MANAGED_KEYS = ("memory", "processors", "swap")
SECTION_RE = re.compile(r"^\[(.+)\]$")


def swap_value(swap_gb: int) -> str:
    """Render the swap value: ``0`` disables swap, otherwise ``<n>GB``."""
    return "0" if swap_gb == 0 else f"{swap_gb}GB"


def render(memory_gb: int, processors: int, swap_gb: int = 0) -> str:
    """Render a fresh .wslconfig with a managed [wsl2] section."""
    return (
        "[wsl2]\n"
        f"memory={memory_gb}GB\n"
        f"processors={processors}\n"
        f"swap={swap_value(swap_gb)}\n"
    )


def merge(existing: str, memory_gb: int, processors: int, swap_gb: int = 0) -> str:
    """Merge managed values into an existing .wslconfig.

    Other sections and keys are preserved. Managed keys are moved directly
    below the [wsl2] header so the result is deterministic.
    """
    managed = [
        f"memory={memory_gb}GB",
        f"processors={processors}",
        f"swap={swap_value(swap_gb)}",
    ]
    lines = (
        existing.replace("\r\n", "\n").replace("\r", "\n").split("\n")
        if existing
        else []
    )
    output: list[str] = []
    in_wsl2 = False
    found_wsl2 = False
    inserted = False

    for line in lines:
        stripped = line.strip()
        match = SECTION_RE.match(stripped)
        if match:
            section = match.group(1).strip().lower()
            if section == "wsl2":
                in_wsl2 = True
                found_wsl2 = True
                output.append(line)
                if not inserted:
                    output.extend(managed)
                    inserted = True
                continue
            in_wsl2 = False
        if in_wsl2 and "=" in stripped:
            key = stripped.split("=", 1)[0].strip().lower()
            if key in MANAGED_KEYS:
                continue
        output.append(line)

    if not found_wsl2:
        if output and output[-1].strip():
            output.append("")
        output.append("[wsl2]")
        output.extend(managed)

    while output and not output[-1].strip():
        output.pop()
    return "\n".join(output) + "\n"


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Generate or update a .wslconfig for Servea hosts.",
    )
    parser.add_argument("--memory-gb", type=int, required=True,
                        help="WSL2 memory cap in GB")
    parser.add_argument("--processors", type=int, required=True,
                        help="logical processors assigned to WSL2")
    parser.add_argument("--swap-gb", type=int, default=0,
                        help="swap in GB (0 disables swap)")
    parser.add_argument("--existing", help="existing .wslconfig to merge")
    parser.add_argument("--output", help="write the result here instead of stdout")
    parser.add_argument("--dry-run", action="store_true",
                        help="print the result without writing --output")
    return parser


def main(argv: Optional[list[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if not 1 <= args.memory_gb <= 1024:
        parser.error("--memory-gb must be between 1 and 1024")
    if not 1 <= args.processors <= 256:
        parser.error("--processors must be between 1 and 256")
    if not 0 <= args.swap_gb <= 64:
        parser.error("--swap-gb must be between 0 and 64")

    existing = ""
    if args.existing:
        with open(args.existing, "r", encoding="utf-8") as handle:
            existing = handle.read()

    content = merge(existing, args.memory_gb, args.processors, args.swap_gb)
    if args.output and not args.dry_run:
        with open(args.output, "w", encoding="ascii", newline="\n") as handle:
            handle.write(content)
    sys.stdout.write(content)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
