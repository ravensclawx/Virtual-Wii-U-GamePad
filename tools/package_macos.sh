#!/usr/bin/env bash
# Package Virtual Wii U GamePad into a self-contained macOS .app bundle and .dmg disk image.
# Usage: ./tools/package_macos.sh [build_dir] [dist_dir]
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

APP_NAME="Virtual Wii U GamePad.app"
STAGE="$DIST_DIR/macos-stage"
APP="$STAGE/$APP_NAME"
rm -rf "$STAGE"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources/firmware" "$APP/Contents/Frameworks"

cp "$BIN" "$APP/Contents/MacOS/virtual-wii-u-gamepad"
cp "$ROOT/resources/firmware/rtw8822b_fw.bin" "$APP/Contents/Resources/firmware/"
cp "$ROOT/resources/firmware/NOTICE.txt" "$APP/Contents/Resources/firmware/"
sed "s/@VWUG_VERSION@/$VERSION/g" "$ROOT/resources/Info.plist.in" > "$APP/Contents/Info.plist"

# Bundle Qt frameworks & plugins if macdeployqt is available
MACDEPLOYQT="$(command -v macdeployqt || true)"
if [[ -z "$MACDEPLOYQT" ]]; then
    MACDEPLOYQT="$(find "$HOME/.local/share/virtual-wii-u-toolchain" /opt/homebrew /usr/local -name macdeployqt -type f 2>/dev/null | head -n 1 || true)"
fi
if [[ -n "$MACDEPLOYQT" ]]; then
    echo "Running macdeployqt: $MACDEPLOYQT"
    "$MACDEPLOYQT" "$APP" -no-strip || true
fi

# Collect any remaining non-system dylibs (SDL3, FFmpeg, libusb, OpenSSL, etc.) recursively into Contents/Frameworks
resolve_dep() {
    local dep="$1"
    local owner="$2"
    if [[ "$dep" == /System/* || "$dep" == /usr/lib/* ]]; then
        return 1
    fi
    if [[ "$dep" == @executable_path/* || "$dep" == @loader_path/* ]]; then
        return 1
    fi
    if [[ "$dep" == @rpath/* ]]; then
        local rel="${dep#@rpath/}"
        if [[ -e "$APP/Contents/Frameworks/$rel" ]]; then
            return 1
        fi
        # Search owner's rpaths + common toolchain/Homebrew dirs
        local rpaths=()
        while IFS= read -r rp; do
            [[ -n "$rp" ]] && rpaths+=("$rp")
        done < <(otool -l "$owner" | awk '/cmd LC_RPATH/{f=1} f && /path /{print $2; f=0}')
        rpaths+=("$HOME/.local/share/virtual-wii-u-toolchain/mac-tools/lib" "/opt/homebrew/lib" "/usr/local/lib")
        for rp in "${rpaths[@]}"; do
            if [[ -f "$rp/$rel" ]]; then
                echo "$rp/$rel"
                return 0
            fi
        done
        return 1
    fi
    if [[ -f "$dep" ]]; then
        echo "$dep"
        return 0
    fi
    return 1
}

bundle_binary_deps() {
    local target="$1"
    local is_main="${2:-0}"
    while IFS= read -r dep; do
        [[ -z "$dep" ]] && continue
        local src
        if src="$(resolve_dep "$dep" "$target")"; then
            local base
            base="$(basename "$src")"
            local dst="$APP/Contents/Frameworks/$base"
            if [[ ! -f "$dst" ]]; then
                cp -L "$src" "$dst"
                chmod u+w "$dst"
                install_name_tool -id "@rpath/$base" "$dst"
                bundle_binary_deps "$dst" 0
            fi
            chmod u+w "$target"
            install_name_tool -change "$dep" "@rpath/$base" "$target"
        fi
    done < <(otool -L "$target" | tail -n +2 | awk '{print $1}')
}

chmod u+w "$APP/Contents/MacOS/virtual-wii-u-gamepad"
# Strip absolute dev rpaths and ensure @executable_path/../Frameworks is present
while IFS= read -r rp; do
    if [[ "$rp" != @* ]]; then
        install_name_tool -delete_rpath "$rp" "$APP/Contents/MacOS/virtual-wii-u-gamepad" 2>/dev/null || true
    fi
done < <(otool -l "$APP/Contents/MacOS/virtual-wii-u-gamepad" | awk '/cmd LC_RPATH/{f=1} f && /path /{print $2; f=0}')
install_name_tool -add_rpath "@executable_path/../Frameworks" "$APP/Contents/MacOS/virtual-wii-u-gamepad" 2>/dev/null || true

bundle_binary_deps "$APP/Contents/MacOS/virtual-wii-u-gamepad" 1

# Also fix any dylibs inside Contents/Frameworks that macdeployqt copied
for f in "$APP/Contents/Frameworks"/*.dylib; do
    [[ -f "$f" ]] && bundle_binary_deps "$f" 0
done

# Ad-hoc sign the entire app bundle so Apple Silicon runs it cleanly
codesign --force --deep --sign - "$APP"

# Build drag-and-drop DMG
DMG_PATH="$DIST_DIR/Virtual-Wii-U-GamePad-${VERSION}-macOS-${ARCH}.dmg"
rm -f "$DMG_PATH"
ln -s /Applications "$STAGE/Applications"
hdiutil create -volname "Virtual Wii U GamePad" -srcfolder "$STAGE" -ov -format UDZO "$DMG_PATH"
rm -f "$STAGE/Applications"

echo "Packaged macOS bundle:"
echo "  App: $APP"
echo "  DMG: $DMG_PATH"
