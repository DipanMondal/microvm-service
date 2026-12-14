#!/usr/bin/env bash
set -euo pipefail
DEMO="${1:?manager_demo executable required}"
BUSYBOX="${2:?BusyBox executable required}"
BASE="$(mktemp -d)"
cleanup() {
    local status=$?
    trap - EXIT
    if ! rmdir -- "$BASE"; then
        echo "[ERROR] Retained instance directory: $BASE" >&2
        status=1
    fi
    exit "$status"
}
trap cleanup EXIT
"$DEMO" "$BASE" "$BUSYBOX"
