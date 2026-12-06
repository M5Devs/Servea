#!/bin/sh
# servea-linux-prep.sh - prepare a Linux host to run Servea.
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Detects the distribution family (Debian/Ubuntu, Alpine, Arch, Fedora/RHEL),
# installs the container runtime, WireGuard tools, and build tools, verifies
# cgroup v2, and installs a servea-guard systemd unit or OpenRC service.
#
# Safe by default: --dry-run prints every action without changing the host.
# --output-dir redirects generated service files, which is useful for tests
# and packaging.

set -eu

SCRIPT_NAME=$(basename "$0")

MODE=easy
DRY_RUN=0
OS_RELEASE=/etc/os-release
SERVICE_USER=
OUTPUT_DIR=
ASSUME_YES=0
RUNTIME=auto
GUARD_BIN=/usr/local/bin/servea-guard
WORKLOAD=/usr/local/bin/servea-node

usage() {
    cat <<EOF
Usage: $SCRIPT_NAME [options]

Prepare this Linux host to run Servea: install container, WireGuard, and build
dependencies, verify cgroup v2, and install a servea-guard service.

Options:
  --mode easy|advanced   easy (default) applies safe defaults; advanced prints
                         the full plan and lets you review it before applying
  --dry-run              print every command without changing the host; with
                         --output-dir, still writes service files there
  --os-release PATH      read distro metadata from PATH (default: /etc/os-release)
  --user USER            account that owns the service (default: sudo user, the
                         current user, or "servea" when run as root)
  --output-dir DIR       write service files to DIR instead of the system path
  --runtime RUNTIME      container runtime: auto, podman, or docker
  --guard-bin PATH       path to servea-guard (default: /usr/local/bin/servea-guard)
  --workload PATH        workload supervised by the unit
                         (default: /usr/local/bin/servea-node)
  --yes, -y              do not prompt in advanced mode
  --help, -h             show this help

Exit codes: 0 success, 1 unexpected failure, 2 invalid usage or unsupported host.
EOF
}

info() { printf '[prep] %s\n' "$*"; }
warn() { printf '[prep] warning: %s\n' "$*" >&2; }
die() { printf '%s: error: %s\n' "$SCRIPT_NAME" "$*" >&2; exit 2; }
plan() { printf '[dry-run] %s\n' "$*"; }

run() {
    if [ "$DRY_RUN" -eq 1 ]; then
        plan "$*"
    else
        info "running: $*"
        "$@"
    fi
}

while [ $# -gt 0 ]; do
    case "$1" in
        --mode)
            [ $# -ge 2 ] || die "--mode needs a value"
            MODE=$2
            shift 2
            ;;
        --mode=*)
            MODE=${1#*=}
            shift
            ;;
        --dry-run)
            DRY_RUN=1
            shift
            ;;
        --os-release)
            [ $# -ge 2 ] || die "--os-release needs a value"
            OS_RELEASE=$2
            shift 2
            ;;
        --os-release=*)
            OS_RELEASE=${1#*=}
            shift
            ;;
        --user)
            [ $# -ge 2 ] || die "--user needs a value"
            SERVICE_USER=$2
            shift 2
            ;;
        --user=*)
            SERVICE_USER=${1#*=}
            shift
            ;;
        --output-dir)
            [ $# -ge 2 ] || die "--output-dir needs a value"
            OUTPUT_DIR=$2
            shift 2
            ;;
        --output-dir=*)
            OUTPUT_DIR=${1#*=}
            shift
            ;;
        --runtime)
            [ $# -ge 2 ] || die "--runtime needs a value"
            RUNTIME=$2
            shift 2
            ;;
        --runtime=*)
            RUNTIME=${1#*=}
            shift
            ;;
        --guard-bin)
            [ $# -ge 2 ] || die "--guard-bin needs a value"
            GUARD_BIN=$2
            shift 2
            ;;
        --guard-bin=*)
            GUARD_BIN=${1#*=}
            shift
            ;;
        --workload)
            [ $# -ge 2 ] || die "--workload needs a value"
            WORKLOAD=$2
            shift 2
            ;;
        --workload=*)
            WORKLOAD=${1#*=}
            shift
            ;;
        --yes|-y)
            ASSUME_YES=1
            shift
            ;;
        --help|-h)
            usage
            exit 0
            ;;
        --)
            shift
            break
            ;;
        -*)
            die "unknown option: $1"
            ;;
        *)
            die "unexpected argument: $1"
            ;;
    esac
done
[ $# -eq 0 ] || die "unexpected argument: $1"

case "$MODE" in
    easy|advanced) ;;
    *) die "--mode must be easy or advanced" ;;
esac
case "$RUNTIME" in
    auto|podman|docker) ;;
    *) die "--runtime must be auto, podman, or docker" ;;
esac

if [ -z "$SERVICE_USER" ]; then
    if [ -n "${SUDO_USER:-}" ]; then
        SERVICE_USER=$SUDO_USER
    elif [ "$(id -u)" -ne 0 ]; then
        SERVICE_USER=${USER:-servea}
    else
        SERVICE_USER=servea
    fi
fi
case "$SERVICE_USER" in
    ''|*[!A-Za-z0-9_.-]*) die "invalid user name: $SERVICE_USER" ;;
esac

if [ "$DRY_RUN" -eq 0 ] && [ "$(id -u)" -ne 0 ]; then
    die "must run as root (use sudo), or pass --dry-run"
fi

[ -r "$OS_RELEASE" ] || die "cannot read os-release file: $OS_RELEASE"

os_value() {
    key=$1
    sed -n "s/^${key}=//p" "$OS_RELEASE" | tail -n 1 | tr -d '"' | tr -d "'"
}

OS_ID=$(os_value ID | tr 'A-Z' 'a-z')
OS_LIKE=$(os_value ID_LIKE | tr 'A-Z' 'a-z')
OS_NAME=$(os_value PRETTY_NAME)
[ -n "$OS_NAME" ] || OS_NAME=$(os_value NAME)

FAMILY=
case "$OS_ID" in
    ubuntu|debian|linuxmint|pop|raspbian|neon) FAMILY=debian ;;
    alpine) FAMILY=alpine ;;
    arch|archlinux|manjaro|endeavouros) FAMILY=arch ;;
    fedora|rhel|centos|rocky|almalinux|ol|oracle) FAMILY=fedora ;;
esac
if [ -z "$FAMILY" ]; then
    case " $OS_LIKE " in
        *" debian "*|*" ubuntu "*) FAMILY=debian ;;
        *" alpine "*) FAMILY=alpine ;;
        *" arch "*) FAMILY=arch ;;
        *" fedora "*|*" rhel "*|*" centos "*) FAMILY=fedora ;;
        *) die "unsupported distribution: ${OS_NAME:-$OS_ID}" ;;
    esac
fi

DETECTED_RUNTIME=
if command -v podman >/dev/null 2>&1; then
    DETECTED_RUNTIME=podman
elif command -v docker >/dev/null 2>&1; then
    DETECTED_RUNTIME=docker
fi
if [ "$RUNTIME" = auto ]; then
    RUNTIME=${DETECTED_RUNTIME:-podman}
fi

CGROUP_V2=0
if [ -f /sys/fs/cgroup/cgroup.controllers ]; then
    CGROUP_V2=1
fi

case "$FAMILY" in
    debian) PKG_MGR=apt-get ;;
    alpine) PKG_MGR=apk ;;
    arch) PKG_MGR=pacman ;;
    fedora) PKG_MGR=dnf ;;
esac

PKG_UPDATE=
case "$FAMILY" in
    debian) PKG_UPDATE="apt-get update" ;;
    alpine) PKG_UPDATE="apk update" ;;
    arch) PKG_UPDATE="pacman -Syu --noconfirm" ;;
    fedora) PKG_UPDATE="" ;;
esac

case "$FAMILY:$RUNTIME" in
    debian:docker) PKG_INSTALL="apt-get install -y docker.io wireguard-tools build-essential" ;;
    alpine:docker) PKG_INSTALL="apk add --no-cache docker wireguard-tools build-base" ;;
    arch:docker) PKG_INSTALL="pacman -S --noconfirm --needed docker wireguard-tools base-devel" ;;
    fedora:docker) PKG_INSTALL="dnf install -y docker wireguard-tools gcc make" ;;
    debian:*) PKG_INSTALL="apt-get install -y podman wireguard-tools build-essential" ;;
    alpine:*) PKG_INSTALL="apk add --no-cache podman wireguard-tools build-base" ;;
    arch:*) PKG_INSTALL="pacman -S --noconfirm --needed podman wireguard-tools base-devel" ;;
    fedora:*) PKG_INSTALL="dnf install -y podman wireguard-tools gcc make" ;;
esac

if [ -n "$OUTPUT_DIR" ]; then
    SERVICE_DIR=$OUTPUT_DIR
elif [ "$FAMILY" = alpine ]; then
    SERVICE_DIR=/etc/init.d
else
    SERVICE_DIR=/etc/systemd/system
fi

if [ "$FAMILY" = alpine ]; then
    SERVICE_NAME=servea-guard
    SERVICE_MODE=0755
else
    SERVICE_NAME=servea-guard.service
    SERVICE_MODE=0644
fi
SERVICE_PATH=$SERVICE_DIR/$SERVICE_NAME

if [ "$FAMILY" = alpine ]; then
    SERVICE_CONTENT=$(cat <<EOF
#!/sbin/openrc-run
# Generated by servea-linux-prep.sh. Re-run the script to refresh.
name="servea-guard"
description="Servea sandbox supervisor"
command="$GUARD_BIN"
command_args="--json --interval-ms 1000 --cpu-threshold 95 --sustained-sec 300 --block-mining-ports -- $WORKLOAD"
command_user="$SERVICE_USER"
command_background=true
pidfile="/run/\${RC_SVCNAME}.pid"
output_log="/var/log/servea-guard.log"
error_log="/var/log/servea-guard.err"

depend() {
    need net
    after firewall
}
EOF
)
else
    SERVICE_CONTENT=$(cat <<EOF
[Unit]
Description=Servea sandbox supervisor (servea-guard)
Documentation=https://github.com/M5Devs/Servea
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
User=$SERVICE_USER
Environment=SERVEA_WORKLOAD=$WORKLOAD
Environment=SERVEA_GUARD_ARGS=--json --interval-ms 1000 --cpu-threshold 95 --sustained-sec 300 --block-mining-ports
EnvironmentFile=-/etc/servea/guard.env
ExecStart=$GUARD_BIN \$SERVEA_GUARD_ARGS -- \$SERVEA_WORKLOAD
Restart=on-failure
RestartSec=5s
KillMode=mixed
TimeoutStopSec=15s
NoNewPrivileges=true
PrivateTmp=true

[Install]
WantedBy=multi-user.target
EOF
)
fi

print_plan() {
    printf '\n'
    info "host: ${OS_NAME:-$OS_ID} (family: $FAMILY)"
    info "package manager: $PKG_MGR"
    info "container runtime: $RUNTIME"
    if [ "$CGROUP_V2" -eq 1 ]; then
        info "cgroup v2: available"
    else
        info "cgroup v2: not detected (Servea needs the unified hierarchy)"
    fi
    info "service user: $SERVICE_USER"
    info "service file: $SERVICE_PATH"
    printf '[prep] planned commands:\n'
    if [ -n "$PKG_UPDATE" ]; then
        printf '  %s\n' "$PKG_UPDATE"
    fi
    printf '  %s\n' "$PKG_INSTALL"
    printf '  modprobe wireguard (best effort)\n'
    if [ "$FAMILY" = alpine ]; then
        printf '  rc-update add servea-guard default\n'
        printf '  rc-service servea-guard start\n'
    else
        printf '  systemctl daemon-reload\n'
        printf '  systemctl enable --now servea-guard\n'
    fi
    printf '\n'
}

if [ "$MODE" = advanced ]; then
    print_plan
    if [ "$DRY_RUN" -eq 0 ] && [ "$ASSUME_YES" -eq 0 ]; then
        if [ -t 0 ]; then
            printf 'Apply these changes? [y/N] '
            read -r reply
            case "$reply" in
                y|Y|yes|YES) ;;
                *) info "aborted by user"; exit 0 ;;
            esac
        else
            warn "stdin is not a terminal; proceeding without confirmation"
        fi
    fi
else
    info "detected ${OS_NAME:-$OS_ID} ($FAMILY); runtime=$RUNTIME; service=$SERVICE_PATH"
fi

if [ "$CGROUP_V2" -eq 1 ]; then
    info "cgroup v2 detected"
else
    warn "cgroup v2 not detected; Servea resource limits need the unified hierarchy"
fi

if [ -n "$PKG_UPDATE" ]; then
    run $PKG_UPDATE
fi
run $PKG_INSTALL

if command -v modprobe >/dev/null 2>&1; then
    if [ "$DRY_RUN" -eq 1 ]; then
        plan "modprobe wireguard"
    else
        modprobe wireguard 2>/dev/null || warn "could not load wireguard (it may be built into the kernel)"
    fi
else
    warn "modprobe not found; skipping wireguard module load"
fi

if [ "$DRY_RUN" -eq 1 ] && [ -z "$OUTPUT_DIR" ]; then
    info "would write $SERVICE_PATH:"
    printf '%s\n' "$SERVICE_CONTENT"
else
    if [ "$DRY_RUN" -eq 1 ]; then
        plan "write $SERVICE_PATH"
    else
        info "writing $SERVICE_PATH"
    fi
    mkdir -p "$SERVICE_DIR"
    printf '%s\n' "$SERVICE_CONTENT" > "$SERVICE_PATH"
    chmod "$SERVICE_MODE" "$SERVICE_PATH"
fi

if [ "$DRY_RUN" -eq 1 ]; then
    info "dry-run complete; no system files were changed"
else
    if [ "$FAMILY" = alpine ]; then
        info "next: rc-update add servea-guard default && rc-service servea-guard start"
    else
        info "next: systemctl daemon-reload && systemctl enable --now servea-guard"
    fi
fi
