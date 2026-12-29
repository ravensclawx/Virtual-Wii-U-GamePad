#!/bin/sh
# Cross-compiles minimal static FFmpeg (libavcodec + libavutil, H.264 decoder only, ARM64 NEON)
# for Android arm64-v8a into build/ffmpeg-h264-android-arm64/ for true 0-frame-delay GamePad decoding.
set -e
cd "$(dirname "$0")/.."
PREFIX="$PWD/build/ffmpeg-h264-android-arm64"
SRC="$PWD/build/ffmpeg-h264-src"
[ -f "$PREFIX/lib/libavcodec.a" ] && [ -f "$PREFIX/lib/libavutil.a" ] && {
    echo "$PREFIX/lib/libavcodec.a is already built"
    exit 0
}

NDK="${ANDROID_NDK_HOME:-$HOME/.local/share/virtual-wii-u-toolchain/android/sdk/ndk/27.2.12479018}"
HOST_TAG="darwin-x86_64"
[ -d "$NDK/toolchains/llvm/prebuilt/darwin-arm64" ] && HOST_TAG="darwin-arm64"
[ -d "$NDK/toolchains/llvm/prebuilt/linux-x86_64" ] && HOST_TAG="linux-x86_64"
TOOL="$NDK/toolchains/llvm/prebuilt/$HOST_TAG/bin"

if [ ! -f "$SRC/configure" ]; then
    rm -rf "$SRC"
    mkdir -p "$SRC"
    git -C "$SRC" init -q
    git -C "$SRC" fetch -q --depth 1 https://github.com/FFmpeg/FFmpeg.git n7.1.1
    git -C "$SRC" checkout -q FETCH_HEAD
fi

mkdir -p "$PREFIX"
(
    cd "$SRC"
    ./configure \
        --prefix="$PREFIX" \
        --target-os=android \
        --arch=aarch64 \
        --enable-cross-compile \
        --cc="$TOOL/aarch64-linux-android29-clang" \
        --cxx="$TOOL/aarch64-linux-android29-clang++" \
        --ar="$TOOL/llvm-ar" \
        --ranlib="$TOOL/llvm-ranlib" \
        --strip="$TOOL/llvm-strip" \
        --nm="$TOOL/llvm-nm" \
        --enable-static \
        --disable-shared \
        --enable-pic \
        --enable-neon \
        --enable-asm \
        --disable-programs \
        --disable-doc \
        --disable-debug \
        --disable-everything \
        --disable-avdevice \
        --disable-avformat \
        --disable-swresample \
        --disable-swscale \
        --disable-avfilter \
        --disable-network \
        --disable-autodetect \
        --disable-zlib \
        --disable-bzlib \
        --disable-iconv \
        --disable-vulkan \
        --enable-avcodec \
        --enable-avutil \
        --enable-decoder=h264,hevc
    make -j"$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 8)"
    make install
)
ls -lh "$PREFIX/lib/libavcodec.a" "$PREFIX/lib/libavutil.a"
