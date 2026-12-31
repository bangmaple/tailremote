#!/bin/sh
# Builds the shared connection library (clients/core) for the Android app. Needs the NDK and the Rust targets below.
set -e
cd "$(dirname "$0")/../core"
NDK=${ANDROID_NDK_HOME:-$(ls -d "${ANDROID_HOME:-$HOME/Android/Sdk}"/ndk/* | sort -V | tail -1)}
BIN=$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin | head -1)
OUT=../android/app/src/main/jniLibs
for pair in aarch64:arm64-v8a x86_64:x86_64; do
    arch=${pair%%:*}
    upper=$(echo "$arch" | tr a-z A-Z)
    clang=$BIN/$arch-linux-android29-clang
    env "CARGO_TARGET_${upper}_LINUX_ANDROID_LINKER=$clang" "CC_${arch}_linux_android=$clang" "AR_${arch}_linux_android=$BIN/llvm-ar" \
        "RUSTFLAGS=-C link-arg=-Wl,-z,max-page-size=16384" \
        cargo rustc -q --release --lib --crate-type cdylib --target "$arch-linux-android"
    mkdir -p "$OUT/${pair##*:}"
    cp "${CARGO_TARGET_DIR:-target}/$arch-linux-android/release/libtailremote_core.so" "$OUT/${pair##*:}/"
done
