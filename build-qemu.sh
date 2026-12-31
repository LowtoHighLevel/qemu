#!/usr/bin/env bash

set -euo pipefail

# Locate the QEMU source directory.
QEMU_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="$QEMU_DIR/build"

cd "$QEMU_DIR"

echo "=== Configuring LTHLv2 QEMU ==="

./configure \
    --target-list=lthl-softmmu \
    --enable-debug \
    --disable-werror \
    --enable-slirp

echo "=== Building LTHLv2 QEMU ==="

ninja -C "$BUILD_DIR" qemu-system-lthl qemu-img

echo
echo "=== Build complete ==="
echo "Executable: $BUILD_DIR/qemu-system-lthl"
