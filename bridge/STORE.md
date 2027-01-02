# Offline Raycast extension catalog

This is a curated local collection, not a proxy for the Raycast Store. It contains 20 MIT-licensed source adaptations with 25 runnable commands. There are no downloads, npm installs, post-install scripts or app launches during browsing, installation or removal. The shipped bridge dependencies suffice.

## Host integration

`store(extensionsRoot, request)` in `src/store.ts` is an Effect that never waits, so it also runs with `Effect.runSync`. Pass a dedicated extensions directory, separate from both the application bundle and the state directory. Confirm changes in the native app **before** calling `install` or `uninstall`. Refresh the command list after a successful change.

```jsonl
{"op":"store"}
{"op":"install","id":"http-status-codes"}
{"op":"uninstall","id":"http-status-codes"}
```

Every response has `items`, with an optional success `message` or `error`. Each item has `id`, `title`, `subtitle`, local absolute `icon`, `author`, pinned upstream `source` URL, `commands` (titles), `installed`, and `managed`. The source link is for attribution and inspection, never fetched by the store.

- `installed: false` means the destination is free. The installer copies verified bytes into a private staging directory and renames it into place. It never merges or updates an existing installation.
- `installed: true, managed: true` means the folder carries a matching installation receipt and exactly matches the reviewed files. Removal moves the folder aside, checks it again, then deletes that copy. No command state or preferences are removed.
- `installed: true, managed: false` means the destination is occupied but not safe to remove. Examples include manual copies, edits, added files (including hidden files), missing files, symlinks, hard-linked files, or a different revision. Preserve the folder; the user can inspect or move it manually.

## Review and attribution

Sources, authors and icons come from [raycast/extensions at 5a64524918e1af26a582bb33d608cf535dd84329](https://github.com/raycast/extensions/tree/5a64524918e1af26a582bb33d608cf535dd84329/extensions). Each folder corresponds to the same upstream slug and includes the repository MIT notice (Copyright © 2021 Raycast). Number Formatter also includes Tobias Boner's MIT notice in `LICENSE.extension`. Manifest contributor credits are preserved. Manifests are reduced to supported commands, preferences and metadata; icons are resized to 128 px. Build tooling, unused commands, generated types and dependency trees are not distributed.

| Extension / author | Shipped behavior and adaptations |
| --- | --- |
| `base64` / DanielSinclair | `index`, `encode`, `decode`. Interactive conversion and clipboard replacement. Uses Node `Buffer` and synchronous conversion instead of `js-base64` and `usePromise`. Reads the initial clipboard once, restricts browser actions to HTTP(S), and handles failures without echoing exception details. |
| `climbing-grade-converter` / mrtartuf0 | `index`. Uses the upstream bouldering tables and shows copyable examples instead of separate example actions. Try `7b+`, `V5` or `Font 4`. Bare numbers mean V-scale. No YDS conversion. |
| `code-review-emojis` / russellyeo | `index`. Searches the upstream review guide. Displays the emoji in the title and copies it instead of pasting or opening the guide. |
| `decimal-2-time` / rhuk | `dectime`. Converts decimal hours to time and back. Accepts a launch argument and live edits. Rejects invalid minutes and seconds and only copies on request. |
| `dice-and-coin` / yonbergman | `toss-coin`, `throw-dice`. Uses Node `randomInt` and reports the result immediately. No animation delays, custom die or clipboard changes. |
| `http-status-codes` / Alex_ | `index`. Local status lookup from Node's HTTP table, copy code and explicitly open MDN. Removed image preferences, fetching and `tempy` file clipboard code. |
| `json-format` / destiner | `formatClipboard`. Replaces valid clipboard JSON with indented JSON. Uses `JSON.parse` only for validation and the upstream text formatter to preserve large numbers. No JavaScript evaluation, auto-paste or selection access. `indent` defaults to two spaces. Rejects input over 1 million characters, nesting beyond 128 formatter levels and output over 4 million characters. |
| `list-randomizer` / quuu | `index`. Shuffles comma-separated entries with the upstream Durstenfeld shuffle. Copy one item, copy the list or shuffle again. Removed file history and trash actions. |
| `number-formatter` / dydent | `format-number`. Grouped, compact and scientific results with locale and decimal preferences. Removed the Raycast-only preferences action. |
| `percentage-calculator` / theapache64 | `percentage-calculator`. Compares two nonnegative numbers. Shows the answer in each row instead of a Raycast accessory. Omits undefined percentages. Copy one answer, its equation or all results. |
| `playback-duration-calculator` / nathanwijaya | `quick-calculate-duration`. Enter `MM:SS` or `HH:MM:SS` and a speed such as `1.5` in text fields instead of a dropdown. Copy the new duration, time saved or added, and local finish time. Rounds once to whole seconds. |
| `px-to-rem-converter` / raulanatol | `index`. Upstream conversion logic and copy actions, with configurable base pixel size. |
| `random-color` / srcrip | `random-color`. Generates a pastel hex value and copies it by default. Omitted the separate unsupported grid and batch helper. |
| `reading-time` / fromserg | `clipboard-reading-time`. Reads the clipboard once. Shows and copies only the estimate and word count, not the original text. `readingSpeed` defaults to 200 words per minute. |
| `strftime-cheatsheet` / antonengelhardt | `search-format-codes`. Searches the bundled directives by name, description or example. Combines examples with descriptions and copies the directive without pasting or opening a browser. |
| `thermo-convert` / kud | `convert`. Uses the upstream conversion functions. Type a suffix (`C`, `F`, `K`, `R`, `Ré`) instead of using a dropdown. Bare numbers use `defaultUnit`, initially Celsius. Copy a formatted value, a number or six decimal places. |
| `tip-calculator` / Visual-Studio-Coder | `calculate-tip`. Splits a bill and tip among a positive whole number of people. Adds copy actions and group totals. Currency symbol and position preferences are optional. |
| `unix-timestamp` / destiner | `current-timestamp`. Copies seconds or milliseconds. Awaits the clipboard write; omitted form commands and their unused helpers. |
| `url-tools` / huzef44 | `encode`, `decode`. URI component conversion in place on the clipboard. Reports invalid input and clipboard failures. |
| `uuid-generator` / jmaeso | `generate`, `viewHistory`. UUID v4 via Node `randomUUID` instead of `uuid`, with local history and copy actions. Omitted other generators and the unsupported confirmation-dependent bulk-clear action. Failed deletion reports a toast, not the raw exception. |

The review covered the distributed command sources and their transitive local imports. They use only the bridge's `@raycast/api`, React, and Node built-ins. None starts a process, fetches remote data or evaluates a script directly. Only explicit browser actions open external pages. Clipboard commands may read, display or overwrite text, and paste actions may send keystrokes via the bridge. UUID history persists locally in plaintext even after uninstall. Do not log protocol payloads. Running extensions still grants the user's permissions; this store is not a sandbox.

## Integrity and checks

`store/checksums.json` is the allowlist of reviewed slugs and SHA-256 digests for every distributed file. Ship `src/store.ts` and the complete `store/` tree unchanged, preserving filenames, line endings and bytes. Only update the allowlist after reviewing the corresponding source, assets, metadata and notices. It verifies the payload against the trusted application bundle, not against external signatures. The receipt binds a local installation to its folder, revision and filesystem identity. Restored backups or copies may require manual removal. Use a user-owned directory and one writer; this does not defend against another process with the same privileges racing filesystem operations or replacing the application itself.

Run `bun test` from `bridge/`. `test/store.test.ts` checks catalog integrity, lifecycle, conflicts, symlinks and edited bundles. On Linux and macOS, that suite and `test/catalog.test.ts` exercise all 25 commands through the NDJSON host with temporary installations and clipboard executables. For an additional native X11 check, point the existing `test/upstream.ts` smoke test at a disposable extensions root containing installed `base64`, `http-status-codes` and `uuid-generator`, as described in the bridge README.
