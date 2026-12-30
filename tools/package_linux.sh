#!/usr/bin/env bash
# Package Virtual Wii U GamePad for Linux into a portable tarball with udev rules and .desktop entry.
# Usage: ./tools/package_linux.sh [build_dir] [dist_dir]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${1:-$ROOT/build}"
DIST_DIR="${2:-$ROOT/dist}"
VERSION="$(sed -n 's/^project(virtual-wii-u-gamepad VERSION \([0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")"
ARCH="$(uname -m)"

BIN="$BUILD_DIR/virtual-wii-u-gamepad"
if [[ ! -x "$BIN" ]]; then
    echo "Error: $BIN not found. Build first with cmake --build $BUILD_DIR" >&2
    exit 1
fi

PKG_NAME="Virtual-Wii-U-GamePad-${VERSION}-Linux-${ARCH}"
STAGE="$DIST_DIR/$PKG_NAME"
rm -rf "$STAGE"
mkdir -p "$STAGE/firmware"

cp "$BIN" "$STAGE/virtual-wii-u-gamepad"
chmod +x "$STAGE/virtual-wii-u-gamepad"
cp "$ROOT/resources/firmware/rtw8822b_fw.bin" "$STAGE/firmware/"
cp "$ROOT/resources/firmware/NOTICE.txt" "$STAGE/firmware/"
cp "$ROOT/resources/99-virtual-wii-u-gamepad.rules" "$STAGE/"
cp "$ROOT/resources/virtual-wii-u-gamepad.desktop" "$STAGE/"
cp "$ROOT/LICENSE" "$ROOT/README.md" "$STAGE/"

TAR_PATH="$DIST_DIR/${PKG_NAME}.tar.gz"
rm -f "$TAR_PATH"
tar -C "$DIST_DIR" -czf "$TAR_PATH" "$PKG_NAME"

echo "Packaged Linux archive: $TAR_PATH"
