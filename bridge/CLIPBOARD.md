# Local clipboard helpers

Call `vault(stateDir, request)` only for opted-in persistence. Use one host per private state directory. Don’t log the bridge protocol: requests and replies can contain unencrypted clipboard content.

- `vault-load` returns `{ payload }` or `{}` if there’s no saved history. On error, don’t save over the previous history.
- `vault-save` takes `payload`, an opaque JSON string up to 32 MiB in UTF-8. The caller owns its schema.
- `vault-clear` removes the saved history, its temporary file and its key. Stop sending saves before clearing. If key removal fails, unlock the credential store and repeat the clear.

Save and clear return `{}` on success. Failures return `{ error }`. Neither operation changes the system clipboard.

The file `clipboard.vault` uses AES-256-GCM with a fresh random nonce per write. The key lives in the OS credential store under **Cuebar Clipboard**, scoped to the absolute vault path. Moving the file won’t move the key, except from `~/.bloodcast` to `~/.cuebar`: the first read finds the key saved under the app’s old name and carries it over. Keep `@napi-rs/keyring` 2.1.3 and its native platform dependency installed. Linux requires a persistent Secret Service provider; there’s no plaintext or memory-only keyring fallback. This protects stored history, not a running session or other software with access to the same credentials.

`await ocr({ png })` accepts a base64 PNG without a data URL prefix. Install Tesseract with English data on the launcher’s `PATH`. The helper sends at most 4 MiB via stdin, waits up to 15 seconds and returns `{ text }` or `{ error }`. Output is limited to 256 KiB. It doesn’t use a network service or save an image file.

Run `bun test test/vault.test.cjs test/ocr.test.cjs` from `bridge/`. The vault tests use an in-memory credential mock. The real OCR test runs when Tesseract and its English data are available.
