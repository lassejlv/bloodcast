import crypto from "node:crypto";
import path from "node:path";
import * as Effect from "effect/Effect";
import * as Schema from "effect/Schema";
import { Files } from "./files.ts";
import { Keyring } from "./keyring.ts";
import { renamed } from "./renamed.ts";

const maxBytes = 32 * 1024 * 1024;
const version = Buffer.from("BCH1");
const keyBytes = 32;
const ivBytes = 12;
const tagBytes = 16;
const headerBytes = version.length + ivBytes + tagBytes;

/** Why the saved clipboard history can't be used, in words that are safe to show. */
export class VaultError extends Schema.TaggedError<VaultError>()("VaultError", { message: Schema.String }) {}

const failing = (message: string) => Effect.mapError(() => new VaultError({ message }));

const accountOf = (file: string) => crypto.createHash("sha256").update(file).digest("hex");

// The account is the path of the file, and the app moves ~/.bloodcast to ~/.cuebar.
const openKey = Effect.fnUntraced(function* (file: string) {
  const keyring = yield* Keyring;
  const [service, oldService] = ["Cuebar Clipboard", "Bloodcast Clipboard"];
  const folder = path.dirname(path.dirname(file));
  const earlier = [yield* keyring.secret(oldService, accountOf(file))];
  if (path.basename(folder) === ".cuebar") {
    const account = accountOf(path.join(path.dirname(folder), ".bloodcast", path.relative(folder, file)));
    earlier.push(yield* keyring.secret(oldService, account), yield* keyring.secret(service, account));
  }
  return renamed(yield* keyring.secret(service, accountOf(file)), earlier);
});

function encrypt(key: Uint8Array, payload: string): Buffer {
  const iv = crypto.randomBytes(ivBytes);
  const cipher = crypto.createCipheriv("aes-256-gcm", key, iv);
  cipher.setAAD(version);
  const ciphertext = cipher.update(payload, "utf8");
  const end = cipher.final();
  return Buffer.concat([version, iv, cipher.getAuthTag(), ciphertext, end]);
}

function decrypt(key: Uint8Array, data: Buffer): string {
  if (!data.subarray(0, version.length).equals(version)) throw new Error("Unknown version");
  const iv = data.subarray(version.length, version.length + ivBytes);
  const tag = data.subarray(version.length + ivBytes, headerBytes);
  const decipher = crypto.createDecipheriv("aes-256-gcm", key, iv, { authTagLength: tagBytes });
  decipher.setAAD(version);
  decipher.setAuthTag(tag);
  const plaintext = decipher.update(data.subarray(headerBytes));
  decipher.final();
  return plaintext.toString("utf8");
}

const write = Effect.fnUntraced(function* (file: string, data: Buffer) {
  const files = yield* Files;
  const tmp = `${file}.tmp`;
  yield* files.remove(tmp);
  yield* files.write(tmp, data, { fresh: true, flush: true }).pipe(
    Effect.andThen(files.rename(tmp, file)),
    Effect.ensuring(Effect.ignore(files.remove(tmp))),
  );
});

/** The key of a history file. A new one is only made when there's no history that needs the old one. */
const takeKey = Effect.fnUntraced(function* (file: string, exists: boolean) {
  const entry = yield* openKey(file);
  const kept = yield* entry.get;
  if (kept !== undefined || exists) return kept;
  const fresh = new Uint8Array(crypto.randomBytes(keyBytes));
  yield* entry.set(fresh);
  return fresh;
});

/** Runs a step with the key, and wipes the key from memory afterwards. */
const withKey = <A, E, R>(file: string, exists: boolean, use: (key: Uint8Array) => Effect.Effect<A, E, R>) => Effect.acquireUseRelease(
  takeKey(file, exists).pipe(failing("Couldn’t access the system keyring. Make sure it’s available and unlocked.")),
  (key): Effect.Effect<A, E | VaultError, R> => key?.length === keyBytes ? use(key) : Effect.fail(new VaultError({ message: "The clipboard history key is missing or invalid." })),
  (key) => Effect.sync(() => { key?.fill(0); }),
);

/** Whether there's a history file, after checking that it could be one. */
const look = Effect.fnUntraced(function* (file: string) {
  const files = yield* Files;
  const info = yield* files.lstat(file).pipe(failing("Couldn’t access the clipboard history file."));
  if (info && (!info.isFile() || info.size < headerBytes || info.size > headerBytes + maxBytes)) {
    return yield* new VaultError({ message: "Invalid clipboard history file." });
  }
  return info !== undefined;
});

const fileIn = (stateDir: string) => path.resolve(stateDir, "clipboard.vault");

/** The saved history, or nothing when there is none. */
export const load = Effect.fn("Vault.load")(function* (stateDir: string) {
  const files = yield* Files;
  const file = fileIn(stateDir);
  if (!(yield* look(file))) return undefined;
  return yield* withKey(file, true, (key) => files.read(file).pipe(
    Effect.flatMap((data) => Effect.try({ try: () => decrypt(key, data), catch: (cause) => cause })),
    failing("Couldn’t decrypt clipboard history."),
  ));
});

export const save = Effect.fn("Vault.save")(function* (stateDir: string, payload: unknown) {
  if (typeof payload !== "string" || !payload.isWellFormed() || Buffer.byteLength(payload) > maxBytes) {
    return yield* new VaultError({ message: "Clipboard history must be UTF-8 text up to 32 MiB." });
  }
  const files = yield* Files;
  const file = fileIn(stateDir);
  const exists = yield* look(file);
  if (!exists) yield* files.makeFolder(stateDir).pipe(failing("Couldn’t access the clipboard history file."));
  yield* withKey(file, exists, (key) => Effect.try({ try: () => encrypt(key, payload), catch: (cause) => cause }).pipe(
    Effect.flatMap((data) => write(file, data)),
    failing("Couldn’t save encrypted clipboard history."),
  ));
});

/** Removes the saved history first and its key after, so a locked keyring never leaves readable history. */
export const clear = Effect.fn("Vault.clear")(function* (stateDir: string) {
  const files = yield* Files;
  const file = fileIn(stateDir);
  yield* files.remove(file).pipe(Effect.andThen(files.remove(`${file}.tmp`)), failing("Couldn’t access the clipboard history file."));
  yield* openKey(file).pipe(
    Effect.flatMap((entry) => entry.remove),
    failing("Couldn’t remove the clipboard history key. Unlock the system keyring and try again."),
  );
});

export type VaultReply = { readonly payload?: string; readonly error?: string };

/** Answers a request from the app about the saved clipboard history. */
export const vault = (stateDir: string, request: { readonly op: string; readonly payload?: unknown }): Effect.Effect<VaultReply, never, Files | Keyring> => {
  const answer = (): Effect.Effect<VaultReply, VaultError, Files | Keyring> => {
    switch (request.op) {
      case "vault-load": return load(stateDir).pipe(Effect.map((payload) => payload === undefined ? {} : { payload }));
      case "vault-save": return save(stateDir, request.payload).pipe(Effect.as({}));
      case "vault-clear": return clear(stateDir).pipe(Effect.as({}));
      default: return Effect.fail(new VaultError({ message: "Unknown clipboard history operation." }));
    }
  };
  return answer().pipe(Effect.catchTag("VaultError", ({ message }) => Effect.succeed({ error: message })));
};
