#!/usr/bin/env bash
# Sign an assembled app from the inside out, then notarize and staple it.
set -euo pipefail
cd "$(dirname "$0")/../.."
app=${1:?Usage: sign.sh /path/to/Cuebar.app}
[[ "${APPLE_TEAM_ID:-}" =~ ^[A-Z0-9]{10}$ && -n "${APPLE_SIGN_IDENTITY:-}" ]] || { echo "Set APPLE_TEAM_ID and APPLE_SIGN_IDENTITY." >&2; exit 1; }

args=(--force --sign "$APPLE_SIGN_IDENTITY" --options runtime --timestamp)
[[ -z "${APPLE_SIGNING_KEYCHAIN:-}" ]] || args+=(--keychain "$APPLE_SIGNING_KEYCHAIN")
sparkle="$app/Contents/Frameworks/Sparkle.framework"

while IFS= read -r -d '' file; do
    [[ "$(file -b "$file")" != Mach-O* ]] || codesign "${args[@]}" "$file"
done < <(find "$app/Contents/Resources" -type f -print0)
codesign "${args[@]}" "$sparkle/Versions/B/Autoupdate"
codesign "${args[@]}" "$sparkle/Versions/B/Updater.app"
codesign "${args[@]}" "$sparkle"
codesign "${args[@]}" "$app/Contents/MacOS/Assistant"
codesign "${args[@]}" --entitlements native/macos/Cuebar.entitlements "$app"

while IFS= read -r -d '' file; do
    [[ "$(file -b "$file")" == Mach-O* ]] || continue
    details=$(codesign --display --verbose=4 "$file" 2>&1)
    [[ "$details" == *"Authority=Developer ID Application:"* && "$details" == *"TeamIdentifier=$APPLE_TEAM_ID"* &&
       "$details" == *"runtime"* && "$details" == *"Timestamp="* ]] || { echo "Not signed for release: $file" >&2; exit 1; }
done < <(find "$app" -type f -print0)
codesign --verify --deep --strict --verbose=2 "$app"

archive=$(mktemp -d)
trap 'rm -rf "$archive"' EXIT
ditto -c -k --keepParent "$app" "$archive/app.zip"
./scripts/macos/notarize.sh "$archive/app.zip"
xcrun stapler staple "$app"
xcrun stapler validate "$app"
spctl --assess --type execute --verbose=2 "$app"
