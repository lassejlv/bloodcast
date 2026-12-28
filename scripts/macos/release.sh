#!/usr/bin/env bash
# Build the signed macOS downloads and the update feed into dist/release.
set -euo pipefail
cd "$(dirname "$0")/../.."
[[ -n "${SPARKLE_ED_PRIVATE_KEY:-}" ]] || { echo "Missing SPARKLE_ED_PRIVATE_KEY." >&2; exit 1; }

nextver=1.1.0
sparkle=2.11.1
sparkle_sha=d1ab0b72bb04127d1bc3c530a65521a69399149c772d18937e4b5a18a73ade98
app=dist/Bloodcast.app
out=dist/release
name=Bloodcast-macos-arm64

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# compute the next version from conventional commits since the last v* tag,
# unless one is given, like a manually published tag
if [[ -z "${BLOODCAST_VERSION:-}" ]]; then
    # ci checks out every tag already
    [[ -n "${CI:-}" ]] || git fetch --quiet --tags
    latest=$(git tag --list 'v*' --sort=-v:refname | head -n 1)
    current=${latest#v}
    [[ -n "$current" ]] || current=$(sed -n 's/^version = "\(.*\)"$/\1/p' Cargo.toml)
    # nextver reads and bumps a json manifest, so give it a throwaway one
    printf '{"version":"%s"}\n' "$current" > "$work/manifest.json"
    # in actions this also sets the version and tag step outputs
    # rollover keeps minor and patch to one digit, so 0.1.9 becomes 0.2.0
    bun x "@danfq/nextver@$nextver" --rollover --manifest "$work/manifest.json" --notes "$work/notes.md"
    BLOODCAST_VERSION=$(sed -n 's/.*"version": *"\([^"]*\)".*/\1/p' "$work/manifest.json")
    [[ -n "${RELEASE_NOTES:-}" ]] || RELEASE_NOTES=$(cat "$work/notes.md")
    export RELEASE_NOTES
fi
version=$BLOODCAST_VERSION
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Use a version like 0.1.0, not $version." >&2; exit 1; }
# app.sh stamps Info.plist from this
export BLOODCAST_VERSION

fetch() {
    curl -fsSL --retry 3 -o "$work/$1.tar.xz" "$2"
    echo "$3  $work/$1.tar.xz" | shasum -a 256 -c -
    mkdir "$work/$1"
    tar -xf "$work/$1.tar.xz" -C "$work/$1"
}
fetch sparkle "https://github.com/sparkle-project/Sparkle/releases/download/$sparkle/Sparkle-$sparkle.tar.xz" "$sparkle_sha"

./scripts/macos/app.sh
# Only extensions need the compiled bridge and it is most of the size, so the
# app downloads it the first time something does. See bridge/runtime.sh.
mkdir "$work/bridge" "$work/extensions" "$work/storage"
mv "$app/Contents/MacOS/Bridge" "$work/bridge/Bridge"
{ cat bridge/BUN-LICENSE.md; for file in bridge/node_modules/*/LICENSE bridge/node_modules/@*/*/LICENSE; do printf '\n\n%s\n\n' "$(dirname "${file#bridge/node_modules/}")"; cat "$file"; done; } > "$work/bridge/LICENSES.txt"
args=(--force --sign "$APPLE_SIGN_IDENTITY" --options runtime --timestamp)
[[ -z "${APPLE_SIGNING_KEYCHAIN:-}" ]] || args+=(--keychain "$APPLE_SIGNING_KEYCHAIN")
codesign "${args[@]}" --entitlements native/macos/Bridge.entitlements "$work/bridge/Bridge"
ditto -c -k "$work/bridge" "$work/bridge.zip"
./scripts/macos/notarize.sh "$work/bridge.zip"
echo '{"op":"store"}' | "$work/bridge/Bridge" "$work/extensions" "$work/storage" "$app/Contents/Resources/bridge/store" > "$work/reply"
grep -q '"uuid-generator"' "$work/reply" || { echo "The extension bridge didn't answer." >&2; exit 1; }
rm -rf "$out"
mkdir -p "$out"
bridge=Bloodcast-extensions-macos-arm64.tar.xz
tar -cJf "$out/$bridge" -C "$work/bridge" Bridge LICENSES.txt
printf '%s\n%s\n' "https://github.com/vestergaardtechnology/bloodcast/releases/download/v$version/$bridge" \
    "$(shasum -a 256 "$out/$bridge" | cut -d ' ' -f 1)" > "$app/Contents/Resources/bridge/download.txt"

mkdir -p "$app/Contents/Frameworks" "$app/Contents/Resources/licenses"
ditto "$work/sparkle/Sparkle.framework" "$app/Contents/Frameworks/Sparkle.framework"
# Only sandboxed apps use Sparkle's XPC services, and only Xcode uses its headers.
for part in XPCServices Headers PrivateHeaders Modules; do
    rm -rf "$app/Contents/Frameworks/Sparkle.framework/$part" "$app/Contents/Frameworks/Sparkle.framework/Versions/B/$part"
done
find "$app/Contents/Frameworks" -type f -print0 | while IFS= read -r -d '' file; do
    if lipo -archs "$file" 2>/dev/null | grep -q x86_64; then lipo "$file" -thin arm64 -output "$file.arm64" && mv "$file.arm64" "$file"; fi
done
cp "$work/sparkle/LICENSE" "$app/Contents/Resources/licenses/Sparkle.txt"
cp src/search/fsearch/LICENSE "$app/Contents/Resources/licenses/fsearch.txt"
./scripts/macos/sign.sh "$app"

mkdir "$work/dmg"
ditto "$app" "$work/dmg/Bloodcast.app"
ln -s /Applications "$work/dmg/Applications"
# hdiutil sometimes reports "Resource busy" while macOS still scans the new files.
for try in 1 2 3 4 5; do
    hdiutil create -ov -volname Bloodcast -srcfolder "$work/dmg" -format ULMO "$out/$name.dmg" && break
    [[ $try != 5 ]] || exit 1
    sleep $((try * 5))
done
args=(--sign "$APPLE_SIGN_IDENTITY" --timestamp)
[[ -z "${APPLE_SIGNING_KEYCHAIN:-}" ]] || args+=(--keychain "$APPLE_SIGNING_KEYCHAIN")
codesign "${args[@]}" "$out/$name.dmg"
./scripts/macos/notarize.sh "$out/$name.dmg"

ditto -c -k --keepParent "$app" "$out/$name.zip"
signature=$(printf '%s' "$SPARKLE_ED_PRIVATE_KEY" | "$work/sparkle/bin/sign_update" --ed-key-file - -p "$out/$name.zip")
python3 scripts/macos/appcast.py "$version" "$out/$name.zip" "$signature" > "$out/appcast.xml"
xmllint --noout "$out/appcast.xml"
(cd "$out" && shasum -a 256 "$name.dmg" "$name.zip" "$bridge" > SHA256SUMS.txt)
# kept out of dist/release since everything in there is uploaded
printf '%s\n' "${RELEASE_NOTES:-}" > dist/RELEASE_NOTES.md
echo "Built Bloodcast $version in $out, publish it as v$version"
