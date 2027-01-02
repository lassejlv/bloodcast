This is a Rust package (`Cargo.toml`, `src/`, `tests/`). `build.rs` compiles the native code in `native/`.
Run `cargo fmt --check`, `cargo clippy --locked --all-targets --all-features -- -D warnings` and `cargo test --locked` after edits. After edits in `bridge`, run `bun run typecheck` and `bun test` there.
See [docs/development.md](docs/development.md) for system packages, the bridge tests and packaging.

## Map

| Folder | What it holds |
| --- | --- |
| `src/app` | State, the event loop, navigation, commands and what gets drawn. `native.rs` declares every native function |
| `src/search` | The catalog of rows, ranking, apps and files. `fsearch` is copied from upstream, so keep its formatting |
| `src/features/answers` | Calculator, units, currencies, dates and questions |
| `src/features/ai` | Ask AI, its chats, and the Codex and Claude tools |
| `src/features/saved` | What people keep: clipboard history, notes, snippets, quicklinks and AI commands |
| `src/features/emoji` | The emoji page and its search |
| `src/features/desktop` | Moving and switching windows, system commands, uninstalling apps |
| `src/features/intents.rs` | Reads a typed sentence and picks the home rows from all of the above |
| `src/extensions` | The app's side of extensions: the bridge process, its messages and the Store |
| `bridge` | The Bun side of extensions, in TypeScript and Effect. `bridge.ts` starts `src/host.ts`, or `src/worker.ts` for each running command. `store/` holds the bundled extensions |
| `native` | One folder per system: AppKit, GTK and Win32 |
| `native/windows` | The launcher in C, one file per topic, and extension pages, menus and the tray in C++. The C files share `panel.h`, and all of them share `launcher.h` |
| `native/linux` | The launcher in C, one file per topic. All of them share `launcher.h` |
| `data`, `icons` | Shipped with the app. `scripts/emoji.py` and `scripts/places.py` write `data/emoji.txt` and `data/places.txt` |
| `scripts/macos` | Building, signing, notarizing and releasing the Mac app |

## Where new code goes

- **Feature**: a file in the matching `src/features` folder, declared in `src/main.rs`. Its page goes in `Page` (`src/app/state.rs`) and `refresh` (`src/app/navigation.rs`), its command in `run_command` (`src/app/commands.rs`).
- **Native view**: a file in `native/<system>`, listed in `build.rs`. A function Rust calls needs a declaration in `src/app/native.rs` and a version on every system, or a `cfg` there.
- **Extension API**: the `api` object in `bridge/src/worker.ts`. Components are in `views.ts`, `forms.ts` and `bars.ts`. Messages are declared in `bridge/src/protocol.ts`, and the app reads them in `src/extensions/protocol.rs`. Extensions get promises and plain errors, never Effects, which is what `boundary.ts` is for.
- **Bridge service**: files, the network, the keyring and other programs are only reached through `files.ts`, `network.ts`, `keyring.ts` and `processes.ts`, so tests can replace them. Import Effect as `effect/<Module>`, because the `effect` barrel slows down every command when the bridge runs from source.
- **Test**: `tests/<topic>_tests.rs`, declared in `src/main.rs` so it can reach private code. Bridge tests are `bridge/test/<topic>.test.ts`, native Mac tests `tests/macos`, native Linux tests `tests/linux`.

## Paths installed apps rely on

`bridge/bridge.ts`, `bridge/runtime.sh`, `bridge/store`, `data` and `icons` are looked up at run time under the app's resources or `CUEBAR_ASSETS`. Keep them where they are.

The app was called Bloodcast up to version 0.5. `src/app/renamed.rs` and `bridge/src/renamed.ts` carry over what people have from it. Names that still say Bloodcast, like the bundle identifier and the receipts in installed extensions, are stored on people's computers, so don't rename them.
