# Cuebar Raycast bridge

Bun 1.5+ sidecar for discovering and running trusted Raycast extensions. The launcher searches Raycast's online catalog and also ships a [bundled catalog](STORE.md) for offline use. There’s no web view or Raycast installation required.

```sh
# From the directory containing bridge/
bun install --cwd bridge --frozen-lockfile --ignore-scripts
(cd bridge && bun run typecheck && bun test)
bun bridge/bridge.ts "$HOME/.cuebar/extensions" "$HOME/.cuebar/state"
```

The Mac app compiles the bridge ahead of time:

```sh
bun compile --trim --aot-allow-code-from-disk bridge/bridge.ts --outfile Bridge
(cd bridge && BRIDGE="$PWD/../Bridge" bun test)
```

The compiled bridge has no JIT. It interprets extension code, and an extension that replaces built-in methods such as `Array.prototype.push` fails there. Adding missing methods works.

Use a separate, private state directory. The two paths are arguments, not hardcoded defaults.

## Prepare extensions offline from the launcher

Each immediate subdirectory of the extensions root should be a real directory containing one extension, for example:

```text
extensions/
  base64/
    package.json
    assets/command-icon.png
    src/index.tsx
    src/encode.tsx
    src/util/index.ts
    node_modules/
```

`package.json` must declare `commands` with `name`, `title` and `mode` (`view`, `no-view`, or `menu-bar` on macOS and Windows). Entries are resolved as `src/<name>` or `src/<name>/index` with a `.tsx`, `.ts`, `.jsx` or `.js` suffix. Malformed manifests, missing entries, hidden folders, symlinked extension directories and other modes are skipped.

Review the source, manifest, lockfile and dependency tree. If the extension uses packages other than React and `@raycast/api`, prepare them **before launching**, e.g. `npm ci --omit=dev --ignore-scripts` in the reviewed extension folder when it has an npm lockfile. `@raycast/utils` is an extension dependency, not a bridge shim.

## Online Store

`market` requests use Raycast’s `store_listings` and `store_listings/search` endpoints. They return a sequence-tagged `market` snapshot followed by `artwork` updates. Search text is sent to Raycast, not stored on disk. The cache contains public images, not release URLs. Canceled searches cannot replace newer results.

Only `remote-install`, after a native confirmation, downloads a release. It must match the selected public listing and publisher. The bridge only fetches archives from `extensions.raycast-releases.com`, checks archive paths, size and structure, and installs without executing package scripts. Limits are 24 MiB downloaded, 64 MiB unpacked, 16 MiB per file and 2,048 entries, and a refused install says which one it hit. Programs, and scripts in `assets` that start with `#!`, get permission to run. Nothing else does, whatever the archive says.

A `.bloodcast-release` receipt distinguishes these root-level JS commands from local source folders. It holds a hash of the whole folder and one of each code file. It detects changes; it is not a publisher signature.

- **A command runs while the code of its release is unchanged.** Code is every shipped file outside `assets`, and the programs, scripts and libraries inside it. A file added outside `assets` counts too when Bun could load or follow it: JavaScript, `.node`, `.wasm`, `package.json`, `tsconfig.json`, `bunfig.toml`, or a name without an extension that takes the place of a shipped file.
- **Extensions may write everything else**: pictures and data in `assets`, and new files anywhere. So a changed picture or data file goes unnoticed, and so does a program that an extension adds to its own `assets`. Only the release's own code, which is checked, decides what to do with those.
- **Uninstall deletes only an unchanged folder.** The app moves any other copy to the Trash.

Receipts from version 0.6 and earlier have only the hash of the whole folder. A copy that still matches gets a new receipt, and permission for its programs, before its next command runs. One that doesn't match has to be reinstalled.

`updates` asks Raycast for the listing of each installed release, at its publisher's address, and answers `{"topic":"updates","items":[{"id":"…"}]}` with the ones built from another commit. `changed: true` marks a copy whose code has changed. `remote-update`, after a native confirmation, fetches the listing again and applies every check of an install. The publisher has to be the same. The new version is complete before the host ends the extension's running commands and swaps the folders. If that fails, or the app stops in between, the earlier version goes back in place, at the latest when the host next starts.

**Trust boundary:** `list` inspects manifests and file metadata; only `run` starts a command. The bridge bundles it in memory with Bun and runs it in a disposable child process with the extension folder as its working directory. This separates lifecycle and console output, **not permissions**. Code and dependencies have the user's filesystem, clipboard, process and network access. Of the app's environment they get a short list in `src/environment.ts`, with what ordinary command line tools need, so keys in other variables stay out. They can perform side effects, start other processes, or transmit data. Do not point this at unreviewed extensions. The host discards ordinary child stdout/stderr. An error shows the message the extension gave it, as at most 140 characters of plain text. `src/reason.ts` takes out file paths, stack traces, addresses after the host name, password preferences and anything that looks like a key. Code that can't be loaded gets a generic message. Extension-defined rows, details and notifications are intentionally sent to the caller; don't log the protocol.

## Configuration and state

Provide `<state-dir>/<folder>/preferences.json` as a JSON object. The desktop app uses `~/.cuebar/storage` as the state directory by default. Declared settings use manifest defaults, then top-level settings, then optional `$commands` overrides:

```json
{
  "defaultAction": "copy",
  "upperCaseLetters": false,
  "$commands": {
    "generate": { "upperCaseLetters": true }
  }
}
```

Required arguments must be set before launch. When a required preference is missing, the command's settings open first and it runs once they're saved. Background runs stop instead. `Configure Extension` opens an editor for supported command and extension preferences without evaluating the extension. Password preferences, and text preferences named like a secret, are kept in the system keyring as `<folder>:preferences` and never sent back to the app. Saving one fails without a keyring. `getPreferenceValues()` reads the resolved settings, including at module initialization. `environment.supportPath`, `storage.json` (LocalStorage) and `cache.json` (Cache) use this same per-folder directory. `cache.json` also has the form fields with `storeValue`, unsent drafts and dialogs answered with “Don’t ask again”, in namespaces that start with `$`. Password fields are never among them. Other extension state, including the last content of each menu bar item, is local **plaintext**; protect it and keep it out of version control. Commands that run at the same time share `storage.json` and `cache.json`. Every change reads the file again under a lock, `<file>.lock`, which is an empty SQLite file because the system releases its lock when a process is killed. Cache subscriptions work within a command, without LRU eviction.

## NDJSON

Write one JSON object per line on stdin. Read stdout continuously, not as a fixed one-reply-per-request RPC. A view may publish additional snapshots when hooks, async calls or timers update. Each view snapshot replaces the previous one; omitted fields default to empty/false. Keep stdin open while interacting.

```jsonl
{"op":"list"}
{"op":"run","id":"http-status-codes/index","args":{}}
{"op":"search","text":"not found"}
{"op":"action","index":0,"action":1}
{"op":"run","id":"uuid-generator/generate","args":{"numberOfUUIDsToGenerate":"2"}}
{"op":"back"}
{"op":"close"}
```

Wait for the updated rows before acting. `list` returns `items` with `id` (`folder/command`), `title`, `subtitle` (extension title), `icon` (absolute local file or empty) and `mode`. View rows use `id`, `title`, `subtitle`, `icon` and `actions` (ordered titles). For example:

```json
{"items":[{"id":"27","title":"404","subtitle":"Not Found","icon":"","actions":["Open in Browser","Copy Code"]}],"placeholder":"Filter by code or description","detail":"","message":"","done":false}
```

An explicit `closeMainWindow()` adds `hide: true` to the final reply. A no-view command can finish its work before the launcher hides. Ordinary completion returns to the launcher.

A page that calls `closeMainWindow()` or `popToRoot()` is done for the app, and `{"topic":"busy"}` follows because its process goes on. It can still send `notice` messages. It ends when it has nothing left to do, or after five minutes, and then `rest` follows. Its React tree is taken away three seconds after its last action, so that timers on the page don't keep it running. With `PopToRootType.Suspended` the page stays and `{"topic":"hide"}` only closes the launcher. `back` on the first page and `close` still kill the process at once. The app sends `close` itself when a command hasn't shown anything yet, or doesn't answer `back` within a second.

The app also sends `select`, `more`, `choose` (dropdown), `field` and `submit` (forms), `confirm` and `auth`. `index` and `action` are zero-based positions in the most recent snapshot. `back` pops a pushed view, or finishes the root. `close` and a new `run` cancel the previous worker; `done:true` ends a command, not the host. `no-view` commands return their last HUD/toast in `message`. `style` is `success`, `failure`, `animated`, `hidden` (dismiss) or `quiet` (footer only), and is omitted for a HUD. `buttons` has the titles of up to two buttons. The app answers with `{"op":"toast","action":0}` when one is chosen, and without `action` when the toast is gone. A command that's done stays for that answer, the same way as after `closeMainWindow()`, and `busy` and `notice` carry the `id` to answer to. Leaving the command by hand ends it and takes the buttons away. A toast still showing after 100 ms arrives early as `{"topic":"toast"}`. An `error` is safe to display; an action error can leave the current view usable.

Commands without a page run next to the open one, one process per command. `refresh` runs a scheduled or menu bar command, `pick` runs a menu item by its `key`, `restore` returns the saved menu bar item, `forget` removes it and `live` keeps a menu updating until stdin closes. They answer with `{"topic":"bar"}` (menu as JSON in `view`, empty to remove it), `subtitle` and `notice`, and `{"topic":"rest"}` when none are left. `{"topic":"launch"}` means a command opened another command's page, which replaces the current one. Background runs stop after a minute and show no messages.

## Compatibility

- Real React hooks and effects via a custom reconciler. `List`, `Grid`, `Detail` and `Form` send their full description as a JSON string in `view`: sections, accessories, tags, split details, markdown blocks, metadata, empty views, pagination, action sections and shortcuts. macOS and Windows draw it with native controls. Linux does too. The plain `items`, `groups` and `detail` next to it are for the rows, actions and keyboard. A form has a `page` that changes only with the form, so a field keeps what was typed. `Action.Push` and `useNavigation` preserve the previous screen when navigating back.
- Images can be built-in icons, emoji, files, `https` addresses or `data:` URLs, with tint, mask, theme and fallback. macOS draws Raycast’s icon names with SF Symbols from [data/raycast-icons.txt](../data/raycast-icons.txt). Windows draws them with Segoe MDL2 Assets from [data/raycast-icons-windows.txt](../data/raycast-icons-windows.txt). Linux draws them with the system's symbolic icons, or a character where there is none, from [data/raycast-icons-linux.txt](../data/raycast-icons-linux.txt). The app downloads remote images itself, up to 10 MB each and without cookies.
- `getFrontmostApplication` asks the app with `{"topic":"frontmost"}`, because the launcher itself is in front. On Linux it needs X11. `getSelectedFinderItems` reads the Finder, which macOS asks permission for once, or File Explorer. With several tabs in one File Explorer window it can read the wrong one. `getDefaultApplication` works on all three.
- `BrowserExtension` and `WindowManagement` exist, but every call fails with a message that says so, and `environment.canAccess` is false for both.
- Raycast's old names, such as `ListItem` and `OpenInBrowserAction`, are in `src/legacy.ts`.
- On macOS, `getApplications()` scans the launcher's application folders on demand. Pass a file path or URL to list its handlers through NSWorkspace. Linux and Windows return an empty list.
- Copied and pasted files are forwarded to the native launcher. So is anything copied with `concealed` or `transient`, because only the launcher can add the marks that keep it out of clipboard histories: `org.nspasteboard.ConcealedType` and `TransientType` on macOS, `ExcludeClipboardContentFromMonitorProcessing`, `CanIncludeInClipboardHistory` and `CanUploadToCloudClipboard` on Windows, and `x-kde-passwordManagerHint` on Linux.
- Text clipboard, file/URL opening and Finder reveal use argument arrays and stdin, not a shell. Paste is forwarded to the native launcher. Rich clipboard history and OCR are launcher commands, not extension APIs.
- `showHUD` closes the launcher, as Raycast documents. `searchText` fills the search field whenever it changes, except when it only repeats what was typed a moment before.
- An `ActionPanel.Submenu` is a section of the actions. One with `onOpen` is a single action that opens a page with its choices, and choosing one goes back.
- A form with `enableDrafts` keeps what was typed until it's sent, and the next run gets it as `draftValues`. Raycast offers the draft in its search instead. Like there, only the first page of a command has drafts.
- The shortcut of a toast action is ignored.
- `confirmAlert` shows a native dialog and waits for the answer. Linux shows its icon only when it's a file, and Windows only when it doesn't have to be downloaded. **Configure Extension** can bring back dialogs that were told not to ask again. Quick Look, creating quicklinks and snippets, and AI tools are unsupported. Compiled helpers that ship in a release can start, but no public extension with one has been tried. `getSelectedText` and similar calls reject the way Raycast does when nothing is selected.
- `MenuBarExtra` commands appear in the macOS menu bar, or in the Windows notification area, with sections, submenus, alternates and shortcuts. Each open menu gets its own bridge, because macOS blocks the app while a menu is open. `launchCommand` opens commands of the same extension directly and asks once per command of another. `interval` runs commands in the background after the user has run them once, and `updateCommandMetadata` changes the subtitle in search.
- `AI.ask` sends `{"topic":"ai","seq":1}` to the app, which answers with `{"op":"ai"}` and the provider from Settings: a name for Ollama, OpenAI and Anthropic, or the `argv` of a command line tool. The prompt stays in the bridge. `model` and `creativity` are ignored, and the whole answer arrives as one `data` event. Background runs can't ask.
- `getSelectedText` sends `{"topic":"selection"}` on macOS and Windows, and reads the primary selection on Linux.
- On macOS and Windows, OAuth uses Raycast’s own redirect addresses, because providers accept no others. The browser goes through `raycast.com/redirect`, and the app catches the `raycast://oauth` answer for that one sign-in. On Windows it registers that scheme only while the sign-in is open. Extensions that use Raycast’s OAuth proxy, such as Linear and GitHub, exchange their tokens through it. Tokens are kept per extension in the system keyring and stay there when you uninstall it, so log out first with **Configure Extension**. Linux still needs a provider that accepts a loopback redirect (`http://127.0.0.1:<port>/oauth/callback`).

## Checks with public extensions

`bun test` uses disposable local fixtures, not external services. `test/upstream.ts` is a separate opt-in Linux smoke test. It was exercised against reviewed files from [raycast/extensions at 5a645249](https://github.com/raycast/extensions/tree/5a64524918e1af26a582bb33d608cf535dd84329/extensions): `http-status-codes/index` search and copy, `base64/encode` and `base64/index` live conversion, `uuid-generator/generate` and `uuid-generator/viewHistory` persistence and copy.

To reproduce, prepare those three extension folders at that revision with their lockfile dependencies as above. Run from `bridge/` with `xclip`, `xauth` and Xvfb installed. Use the isolated display; this test intentionally changes its clipboard.

```sh
BRIDGE_UPSTREAM=/absolute/path/to/extensions xvfb-run -a bun test ./test/upstream.ts
```
