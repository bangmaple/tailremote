#!/bin/sh
# Run on the Mac: builds ~/Applications/TailRemote.app
set -e
cd "$(dirname "$0")"
. "$HOME/.cargo/env"
cargo build --release
app="$HOME/Applications/TailRemote.app"
rm -rf "$app"
mkdir -p "$app/Contents/MacOS"
cp target/release/tailremote-gpui "$app/Contents/MacOS/TailRemote"
cat > "$app/Contents/Info.plist" <<'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleName</key><string>TailRemote</string>
<key>CFBundleExecutable</key><string>TailRemote</string>
<key>CFBundleIdentifier</key><string>local.tailremote.gpui</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleVersion</key><string>1</string>
<key>NSHighResolutionCapable</key><true/>
<key>NSCameraUsageDescription</key><string>Sends your camera to the remote computer.</string>
<key>NSMicrophoneUsageDescription</key><string>Sends your microphone to the remote computer.</string>
</dict></plist>
EOF
# A fixed identity (see mksign.sh) keeps the microphone and camera permissions across rebuilds.
kc="$HOME/Library/Keychains/tailremote-signing.keychain-db"
if [ -f "$kc" ]; then
    security unlock-keychain -p "$(cat "$HOME/.config/tailremote/signing.pw")" "$kc"
    codesign --force --keychain "$kc" -s "TailRemote Local Signing" "$app"
else
    codesign --force -s - "$app"
fi
echo "$app"
