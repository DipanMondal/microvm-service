
#!/usr/bin/env bash

set -euo pipefail

DEMO="${1:?rootfs_demo executable required}"
BUSYBOX="${2:?BusyBox binary required}"
EXPECTED="${3:-0}"

BASE="$(mktemp -d)"

cleanup() {
    local status=$?

    trap - EXIT

    if ! rmdir -- "$BASE"; then
        echo "[ERROR] Instance directory not empty" >&2
        echo "[INFO] Inspect retained files: $BASE" >&2

        if [ "$status" -eq 0 ]; then
            status=1
        fi
    fi

    exit "$status"
}

trap cleanup EXIT

echo "[INFO] Temporary instance base: $BASE"

"$DEMO" "$BASE" "$BUSYBOX" "$EXPECTED"
