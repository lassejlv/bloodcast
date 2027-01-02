# Building Cuebar

You need [Rust](https://rustup.rs) 1.91 or newer. Extensions run on [Bun](https://bun.com) 1.5 or newer, and the Mac app needs it to build. Run everything from the repository root.

If you have [just](https://just.systems), run `just` to see shortcuts for everything below, such as `just ci` and `just run`.

## macOS

Cuebar requires an Apple silicon Mac running macOS 26 or newer. To build it, install the Xcode 27 command line tools or newer.

```sh
./scripts/macos/app.sh
open dist/Cuebar.app
```

To install it, quit the running copy first:

```sh
ditto dist/Cuebar.app /Applications/Cuebar.app
```

This build is signed locally, not notarized, and doesn't update itself.

Cuebar respects Reduce Motion and Reduce Transparency.

`icons/Cuebar.icns` leaves out the 16 and 32 px versions on purpose. macOS puts a black frame around those two, and scales down a larger one when they're missing.

To check local shortcuts against the system keyboard layouts without changing your input source, run this from the repository root on macOS.

```sh
clang -fobjc-arc -framework Cocoa -framework Carbon tests/macos/ShortcutKeyTests.m -o /tmp/cuebar-shortcuts
/tmp/cuebar-shortcuts
```

To check where the permission guide goes next to System Settings:

```sh
clang -fobjc-arc -framework Foundation tests/macos/GuidePlacementTests.m -o /tmp/cuebar-placement
/tmp/cuebar-placement
```

## Linux

On Ubuntu:

```sh
sudo apt install build-essential pkg-config libgtk-3-dev libjson-glib-dev libsoup-3.0-dev libx11-dev libglib2.0-bin
bun install --cwd bridge --frozen-lockfile --ignore-scripts
cargo run
```

Built-in extension icons come from the system's symbolic icons, so keep `adwaita-icon-theme` and `librsvg2-common` installed, also next to another theme. WebP pictures need `webp-pixbuf-loader`.

The native code has its own tests, which need a display:

```sh
cc tests/linux/extension_tests.c native/linux/*.c -lm -o /tmp/cuebar-extension \
  $(pkg-config --cflags --libs gtk+-3.0 json-glib-1.0 libsoup-3.0 x11)
CUEBAR_ASSETS=$PWD xvfb-run -a /tmp/cuebar-extension
```

Extensions that use the clipboard need `xclip` or `wl-clipboard`. Reading text from images needs `tesseract-ocr`.

## Windows

You need the MSVC build tools, a recent Windows SDK and the **C++ Clang tools** from the Visual Studio installer. A separately installed LLVM can be too old for the Visual Studio headers. Use the MSVC Rust toolchain in a developer shell with `clang-cl` on `PATH`:

```powershell
bun install --cwd bridge --frozen-lockfile --ignore-scripts
cargo run
```

Reading text from images uses Windows OCR. If that isn't available, Cuebar falls back to Tesseract on `PATH`.

The launcher fades and slides in, menus and toasts animate, and **Transparency** uses acrylic blur. Reduce Motion and turning transparency off in Windows are respected.

## Running without packaging

`cargo run` finds the icons and the bridge by itself. To start `target/release/cuebar` directly, set `CUEBAR_ASSETS` to the repository root.

On macOS, extensions and Apple Intelligence need two helpers next to the program:

```sh
cargo build
bun compile --trim --aot-allow-code-from-disk bridge/bridge.ts --outfile target/debug/Bridge
swiftc -target arm64-apple-macos26.0 -parse-as-library -O native/macos/Assistant.swift -o target/debug/Assistant
```

## Tests

```sh
cargo fmt --check
cargo clippy --locked --all-targets --all-features -- -D warnings
cargo test --locked
bun install --cwd bridge --frozen-lockfile --ignore-scripts
(cd bridge && bun run typecheck && bun test)
```

On Windows, set `BRIDGE_CLIPBOARD=1` to include the bridge tests that replace your clipboard. `BRIDGE_KEYRING=1` includes the one that saves and removes test entries in your system keyring. Set `BRIDGE` to a compiled bridge to run the tests against that instead of the source, which is worth doing after a change to the bridge: the compiled one has no JIT.

Every pull request and every push to `main` runs all of this on Linux, Windows and macOS, along with a release build and the native Mac tests, in the [checks workflow](../.github/workflows/checks.yml). A change that only touches `docs/` or Markdown files skips the three builds. **Checks passed** sums up the result, so it's the one check to require.

Run the search benchmarks with `cargo test --locked --release bench_search -- --ignored --nocapture --test-threads=1`.

## Releasing

Run `just release`, or run the [release workflow](../.github/workflows/release.yml) by hand from the Actions tab. `just release` needs the [GitHub CLI](https://cli.github.com) and releases what's on `origin/main`, so push first. You don't pick a version: [@danfq/nextver](https://www.npmjs.com/package/@danfq/nextver) reads the Conventional Commits since the last `v*` tag and picks the next one. A breaking change bumps the major version, a `feat` the minor one, and anything else the patch. Minor and patch stay single digits, so `0.1.9` is followed by `0.2.0`. The workflow builds the Mac app, signs and notarizes it, then creates the tag and the release with the downloads, the update feed and grouped notes. Nothing is published if the build fails, so just run it again. It also fails when there are no commits since the last release.

Turn off **Publish** to test signing without releasing anything. The build is kept as a workflow artifact instead.

Publishing a release tagged like `v0.1.0` by hand still works and builds exactly that version. It stays a pre-release until the downloads are attached.

To build a release on your own Mac, run `just release-local` with the signing environment set. It picks the version the same way. The downloads land in `dist/release`, the notes in `dist/RELEASE_NOTES.md`, and the script prints the tag to publish. Set `CUEBAR_VERSION` to override the version.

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

Start at [src/main.rs](../src/main.rs). [AGENTS.md](../AGENTS.md) has a longer map and says where new code goes.

| Folder | What's in it |
| --- | --- |
| [src/app](../src/app) | State, events, navigation and what gets drawn |
| [src/search](../src/search) | Ranking, apps and files |
| [src/features](../src/features) | Answers, AI, emoji, windows and system commands, and what people save: clipboard, notes and snippets |
| [src/extensions](../src/extensions) | Extensions and the Store |
| [native](../native) | AppKit, GTK and Win32 |
| [bridge](../bridge) | Runs extensions on Bun, in TypeScript and [Effect](https://effect.website), with its own tests |
| [scripts/macos](../scripts/macos) | Building, signing and notarizing the Mac app |

The Rust code keeps all the state. The native code draws it and sends input back. The bridge only starts when something needs it, like an extension, the Store, Ollama, cloud AI or encrypted history, and stops after 20 idle seconds.
