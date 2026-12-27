# Building Bloodcast

You need [Blood 0.0.24](https://github.com/anomalyco/blood/releases/tag/v0.0.24). Extensions run on [Bun](https://bun.com) 1.5 or newer, and the Mac app needs it to build. Run everything from the repository root.

If you have [just](https://just.systems), run `just` to see shortcuts for everything below, such as `just ci`, `just run` and `just upgrade 0.0.25`.

## macOS

You need an Apple silicon Mac with the Xcode 27 command line tools or newer.

```sh
./mac-app
open dist/Bloodcast.app
```

To install it, quit the running copy first:

```sh
ditto dist/Bloodcast.app /Applications/Bloodcast.app
```

This build is signed locally, not notarized, and doesn't update itself.

It runs on macOS 15 and newer. Liquid Glass needs macOS 26, and older versions get vibrancy and standard menus. Reduce Motion and Reduce Transparency are respected.

To check local shortcuts against the system keyboard layouts without changing your input source, run this from the repository root on macOS.

```sh
clang -fobjc-arc -framework Cocoa -framework Carbon tests/macos/ShortcutKeyTests.m -o /tmp/bloodcast-shortcuts
/tmp/bloodcast-shortcuts
```

## Linux

On Ubuntu:

```sh
sudo apt install clang pkg-config libgtk-3-dev libx11-dev libglib2.0-bin
export BLOOD_CC="$PWD/linux-cc"
blood build
bun install --cwd bridge --frozen-lockfile --ignore-scripts
./bloodcast
```

Extensions that use the clipboard need `xclip` or `wl-clipboard`. Reading text from images needs `tesseract-ocr`.

## Windows

You need Clang, the MSVC build tools and a recent Windows SDK. In a developer shell:

```powershell
blood build
bun install --cwd bridge --frozen-lockfile --ignore-scripts
.\bloodcast.exe
```

Reading text from images uses Windows OCR. If that isn't available, Bloodcast falls back to Tesseract on `PATH`.

The launcher fades and slides in, menus and toasts animate, and **Transparency** uses acrylic blur. Reduce Motion and turning transparency off in Windows are respected.

## Rust version

Every `.blood` file has a Rust version next to it with the same name, and [Cargo.toml](../Cargo.toml) and [build.rs](../build.rs) stand in for `package.blood`. It uses the same `native`, `bridge`, `icons` and `data`. `./mac-app`, `just` and the release workflow still build the Blood version.

You need Rust 1.91 or newer and the packages listed above for your system, except Blood. On Linux, `BLOOD_CC` isn't needed. On Windows, use the MSVC toolchain in a developer shell with `clang-cl` on `PATH`.

```sh
bun install --cwd bridge --frozen-lockfile --ignore-scripts
cargo run
```

`cargo run` finds the icons and the bridge by itself. To start `target/release/bloodcast` directly, set `BLOODCAST_ASSETS` to the repository root.

On macOS, extensions and Apple Intelligence need two helpers next to the program:

```sh
cargo build
bun compile --trim --aot-allow-code-from-disk bridge/bridge.cjs --outfile target/debug/Bridge
swiftc -target arm64-apple-macos15 -parse-as-library -O native/macos/Assistant.swift -o target/debug/Assistant
```

Check a change with:

```sh
cargo fmt --check
cargo clippy --locked --all-targets --all-features -- -D warnings
cargo test --locked
cargo test --locked --release bench_search -- --ignored --nocapture --test-threads=1
```

## Tests

```sh
blood check && blood test && blood lint bloodcast
bun install --cwd bridge --frozen-lockfile --ignore-scripts
(cd bridge && bun test)
```

On Linux, set `BLOOD_CC` as above first.

## Releasing

Run `just release`, or run the [release workflow](../.github/workflows/release.yml) by hand from the Actions tab. `just release` needs the [GitHub CLI](https://cli.github.com) and releases what's on `origin/main`, so push first. You don't pick a version: [@danfq/nextver](https://www.npmjs.com/package/@danfq/nextver) reads the Conventional Commits since the last `v*` tag and picks the next one. A breaking change bumps the major version, a `feat` the minor one, and anything else the patch. Minor and patch stay single digits, so `0.1.9` is followed by `0.2.0`. The workflow builds the Mac app, signs and notarizes it, then creates the tag and the release with the downloads, the update feed and grouped notes. Nothing is published if the build fails, so just run it again. It also fails when there are no commits since the last release.

Turn off **Publish** to test signing without releasing anything. The build is kept as a workflow artifact instead.

Publishing a release tagged like `v0.1.0` by hand still works and builds exactly that version. It stays a pre-release until the downloads are attached.

To build a release on your own Mac, run `just release-local` with the signing environment set. It picks the version the same way. The downloads land in `dist/release`, the notes in `dist/RELEASE_NOTES.md`, and the script prints the tag to publish. Set `BLOODCAST_VERSION` to override the version.

`bun compile` turns the bridge into one machine-code program, so nobody needs Bun installed on a Mac. The release attaches it as its own download, and [bridge/runtime.sh](../bridge/runtime.sh) fetches it the first time something needs it and checks its hash. The Bun version is pinned in the workflow.

It needs the `APPLE_TEAM_ID` variable and these secrets:

| Secret | What it is |
| --- | --- |
| `APPLE_CERTIFICATE_P12_BASE64` | Developer ID certificate and private key |
| `APPLE_CERTIFICATE_PASSWORD` | Password for that file |
| `APPLE_NOTARY_KEY_P8_BASE64`, `APPLE_NOTARY_KEY_ID`, `APPLE_NOTARY_ISSUER_ID` | App Store Connect team key |
| `SPARKLE_ED_PRIVATE_KEY` | Signs updates, and has to match `SUPublicEDKey` in [Info.plist](../native/macos/Info.plist) |

Keep a backup of the Sparkle key. Without it, installed copies can't update.

## Finding your way around

Start at [src/main.blood](../src/main.blood).

| Folder | What's in it |
| --- | --- |
| [src/app](../src/app) | State, events, navigation and what gets drawn |
| [src/search](../src/search) | Ranking, apps and files |
| [src/features](../src/features) | Clipboard, notes, snippets, math, AI and windows |
| [src/extensions](../src/extensions) | Extensions and the Store |
| [native](../native) | AppKit, GTK and Win32 |
| [bridge](../bridge) | Runs extensions on Bun, with its own tests |
| [scripts/macos](../scripts/macos) | Signing, notarizing and packaging |

Blood keeps all the state. The native code draws it and sends input back. The bridge only starts when something needs it, like an extension, the Store, Ollama, cloud AI or encrypted history, and stops after 20 idle seconds.
