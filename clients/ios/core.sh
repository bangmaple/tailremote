#!/bin/sh
# Builds the shared connection library (clients/core) for the iPhone app, on a Mac with Xcode. Run it before the first build and after a change in clients/core.
set -e
cd "$(dirname "$0")"
HERE=$PWD
export IPHONEOS_DEPLOYMENT_TARGET=16.0
cd "${CORE:-../core}"
rustup target add aarch64-apple-ios aarch64-apple-ios-sim x86_64-apple-ios
for target in aarch64-apple-ios aarch64-apple-ios-sim x86_64-apple-ios; do
    cargo rustc -q --release --lib --crate-type staticlib --target $target
done
OUT=${CARGO_TARGET_DIR:-target}
mkdir -p "$HERE/lib/iphoneos" "$HERE/lib/iphonesimulator"
cp include/tailremote_core.h "$HERE/lib/"
cp "$OUT/aarch64-apple-ios/release/libtailremote_core.a" "$HERE/lib/iphoneos/"
lipo -create "$OUT/aarch64-apple-ios-sim/release/libtailremote_core.a" "$OUT/x86_64-apple-ios/release/libtailremote_core.a" -output "$HERE/lib/iphonesimulator/libtailremote_core.a"
