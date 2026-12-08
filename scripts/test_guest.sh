
#!/usr/bin/env bash

set -euo pipefail

RUNNER="${1:?VM runner executable required}"
EXPECTED="${2:-0}"

case "$EXPECTED" in
    0|23) ;;
    *)
        echo "Unsupported test exit code"
        exit 1
        ;;
esac

BUSYBOX="$(command -v busybox)"

TEST_DIR="$(mktemp -d)"
ROOTFS="$TEST_DIR/rootfs"
CONSOLE="$TEST_DIR/console.log"

cleanup() {
    status=$?

    if [ "$status" -eq 0 ]; then
        rm -rf -- "$TEST_DIR"
    else
        echo "[INFO] Test files retained: $TEST_DIR"
    fi
}

trap cleanup EXIT

echo "[INFO] Preparing private guest filesystem"

mkdir -p "$ROOTFS"/{bin,sbin,etc,dev,proc,sys,tmp,root,run}

chmod 1777 "$ROOTFS/tmp"

install -m 755 "$BUSYBOX" "$ROOTFS/bin/busybox"

ln -s busybox "$ROOTFS/bin/sh"
ln -s busybox "$ROOTFS/bin/uname"
ln -s busybox "$ROOTFS/bin/cat"

cat > "$ROOTFS/etc/passwd" <<'PASSWD'
root:x:0:0:root:/root:/bin/sh
PASSWD

cat > "$ROOTFS/etc/group" <<'GROUP'
root:x:0:
GROUP

cat > "$ROOTFS/smoke.sh" <<'GUEST'
#!/bin/sh

set -eu

echo "Hello from the libkrun microVM!"

uname -r > /guest-kernel
uname -m > /guest-architecture

printf 'GUEST_WORKLOAD_OK\n' > /guest-result

echo "Guest workload completed"
GUEST

printf 'exit %s\n' "$EXPECTED" >> "$ROOTFS/smoke.sh"

chmod 755 "$ROOTFS/smoke.sh"

touch "$CONSOLE"

echo "[INFO] Host kernel: $(uname -r)"

STATUS=0

timeout --kill-after=2s 30s \
    "$RUNNER" "$ROOTFS" "$CONSOLE" \
    || STATUS=$?

echo "[INFO] VM exit code: $STATUS"

echo "===== GUEST CONSOLE ====="
cat "$CONSOLE"
echo "========================="

if [ "$STATUS" -ne "$EXPECTED" ]; then
    echo "[FAIL] Unexpected VM exit code"
    exit 1
fi

if ! grep -Fxq "GUEST_WORKLOAD_OK" \
    "$ROOTFS/guest-result"; then

    echo "[FAIL] Guest completion marker missing"
    exit 1
fi

echo "[PASS] Guest kernel: $(cat "$ROOTFS/guest-kernel")"

echo "[PASS] Guest architecture: $(cat "$ROOTFS/guest-architecture")"

echo "[PASS] Guest workload execution"
echo "[PASS] Exit code propagation"
echo "MICROVM INTEGRATION TEST: PASSED"
