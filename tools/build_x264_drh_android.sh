#!/bin/sh
# Cross-compiles patched x264 (third_party/x264-drh-mode.patch) for Android arm64-v8a
# into build/x264-drh-android-arm64/libx264.a for GamePad front camera H.264 encoding.
set -e
cd "$(dirname "$0")/.."
X=build/x264-drh-android-arm64
[ -f "$X/libx264.a" ] && { echo "$X/libx264.a is already built"; exit 0; }

NDK="${ANDROID_NDK_HOME:-$HOME/.local/share/virtual-wii-u-toolchain/android/sdk/ndk/27.2.12479018}"
HOST_TAG="darwin-x86_64"
[ -d "$NDK/toolchains/llvm/prebuilt/darwin-arm64" ] && HOST_TAG="darwin-arm64"
[ -d "$NDK/toolchains/llvm/prebuilt/linux-x86_64" ] && HOST_TAG="linux-x86_64"
TOOL="$NDK/toolchains/llvm/prebuilt/$HOST_TAG/bin"

mkdir -p "$X"
git -C "$X" init -q 2>/dev/null || true
git -C "$X" fetch -q --depth 1 https://code.videolan.org/videolan/x264.git b35605ace3ddf7c1a5d67a2eb553f034aef41d55
git -C "$X" checkout -q FETCH_HEAD
git -C "$X" apply "$PWD/third_party/x264-drh-mode.patch"

(
    cd "$X"
    CC="$TOOL/aarch64-linux-android29-clang" \
    AS="$TOOL/aarch64-linux-android29-clang" \
    AR="$TOOL/llvm-ar" \
    RANLIB="$TOOL/llvm-ranlib" \
    STRIP="$TOOL/llvm-strip" \
    ./configure \
        --host=aarch64-linux-android \
        --enable-static \
        --enable-pic \
        --disable-cli \
        --disable-opencl \
        --disable-asm \
        --bit-depth=8
    make -j"$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 8)" libx264.a
)
ls -la "$X/libx264.a"
