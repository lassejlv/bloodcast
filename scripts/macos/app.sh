#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
app=dist/Cuebar.app
bin="$app/Contents/Resources"
rm -rf "$app"
cargo build --release --locked
mkdir -p "$bin/icons" "$bin/bridge" "$app/Contents/MacOS"
cp target/release/cuebar "$app/Contents/MacOS/Cuebar"
swiftc -target arm64-apple-macos26.0 -parse-as-library -O native/macos/Assistant.swift -o "$app/Contents/MacOS/Assistant"
codesign --force --sign - "$app/Contents/MacOS/Assistant"
cp icons/*.png "$bin/icons/"
cp -R data "$bin/"
cp bridge/runtime.sh "$bin/bridge/"
cp -R bridge/store "$bin/bridge/"
bun install --cwd bridge --frozen-lockfile --ignore-scripts
bun compile --trim --aot-allow-code-from-disk bridge/bridge.cjs --outfile "$app/Contents/MacOS/Bridge"
codesign --force --sign - "$app/Contents/MacOS/Bridge"
cp native/macos/Info.plist "$app/Contents/Info.plist"
if [ -n "${CUEBAR_VERSION:-}" ]; then
    plutil -replace CFBundleShortVersionString -string "$CUEBAR_VERSION" "$app/Contents/Info.plist"
    plutil -replace CFBundleVersion -string "$CUEBAR_VERSION" "$app/Contents/Info.plist"
fi
if [ -f icons/Cuebar.icns ]; then cp icons/Cuebar.icns "$app/Contents/Resources/"; fi
codesign --force --sign - "$app"
printf '%s\n' "Built $app"
