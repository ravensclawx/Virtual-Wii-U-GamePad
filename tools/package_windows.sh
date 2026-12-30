#!/usr/bin/env bash
# Package Virtual Wii U GamePad for Windows (MSYS2/MinGW64) into a standalone .zip archive.
# Usage: ./tools/package_windows.sh [build_dir] [dist_dir]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${1:-$ROOT/build}"
DIST_DIR="${2:-$ROOT/dist}"
VERSION="$(sed -n 's/^project(virtual-wii-u-gamepad VERSION \([0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")"

EXE="$BUILD_DIR/virtual-wii-u-gamepad.exe"
if [[ ! -f "$EXE" ]]; then
    echo "Error: $EXE not found. Build first with cmake --build $BUILD_DIR" >&2
    exit 1
fi

PKG_NAME="Virtual-Wii-U-GamePad-${VERSION}-Windows-x64"
STAGE="$DIST_DIR/$PKG_NAME"
rm -rf "$STAGE"
mkdir -p "$STAGE/firmware"

cp "$EXE" "$STAGE/"
cp "$ROOT/resources/firmware/rtw8822b_fw.bin" "$STAGE/firmware/"
cp "$ROOT/resources/firmware/NOTICE.txt" "$STAGE/firmware/"
cp "$ROOT/LICENSE" "$ROOT/README.md" "$STAGE/"

# Deploy Qt6 runtime & platform plugins
WINDEPLOYQT="$(command -v windeployqt6 || command -v windeployqt-qt6 || command -v windeployqt || true)"
if [[ -n "$WINDEPLOYQT" ]]; then
    echo "Running $WINDEPLOYQT"
    "$WINDEPLOYQT" --no-translations --compiler-runtime "$STAGE/virtual-wii-u-gamepad.exe"
fi

# Copy all non-Windows MinGW runtime/library DLLs (SDL3, FFmpeg, OpenSSL, libcurl, libusb, etc.)
copy_mingw_deps() {
    local bin="$1"
    while IFS= read -r dll; do
        [[ -z "$dll" || ! -f "$dll" ]] && continue
        case "$dll" in
            /c/Windows/*|/c/WINDOWS/*|C:/Windows/*|C:/WINDOWS/*) continue ;;
        esac
        local base
        base="$(basename "$dll")"
        if [[ ! -f "$STAGE/$base" ]]; then
            cp "$dll" "$STAGE/$base"
            copy_mingw_deps "$STAGE/$base"
        fi
    done < <(ldd "$bin" 2>/dev/null | awk '/=>/ {print $3}')
}
copy_mingw_deps "$STAGE/virtual-wii-u-gamepad.exe"

ZIP_PATH="$DIST_DIR/${PKG_NAME}.zip"
rm -f "$ZIP_PATH"
(cd "$DIST_DIR" && zip -qr "${PKG_NAME}.zip" "$PKG_NAME")

echo "Packaged Windows archive: $ZIP_PATH"
