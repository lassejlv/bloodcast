import type { Entry } from "@napi-rs/keyring";
import * as Context from "effect/Context";
import * as Effect from "effect/Effect";
import * as Layer from "effect/Layer";
import * as Schema from "effect/Schema";

export class KeyringError extends Schema.TaggedError<KeyringError>()("KeyringError", { cause: Schema.Defect() }) {}

/** One saved value in the system keyring. */
export interface Credential<A> {
  readonly get: Effect.Effect<A | undefined, KeyringError>;
  readonly set: (value: A) => Effect.Effect<void, KeyringError>;
  /** Whether there was anything to remove. */
  readonly remove: Effect.Effect<boolean, KeyringError>;
}

/** What the bridge uses of an entry from `@napi-rs/keyring`. Every call can throw, for example on a locked keyring. */
export type RawEntry = Pick<Entry, "getPassword" | "setPassword" | "getSecret" | "setSecret" | "deleteCredential">;

const attempt = <A>(run: () => A) => Effect.try({ try: run, catch: (cause) => new KeyringError({ cause }) });

export const passwordOf = (entry: RawEntry): Credential<string> => ({
  get: attempt(() => entry.getPassword() ?? undefined),
  set: (value) => attempt(() => entry.setPassword(value)),
  remove: attempt(() => entry.deleteCredential()),
});

export const secretOf = (entry: RawEntry): Credential<Uint8Array> => ({
  get: attempt(() => {
    const kept = entry.getSecret();
    if (!kept) return undefined;
    const bytes = Uint8Array.from(kept);
    kept.fill(0);
    return bytes;
  }),
  set: (value) => attempt(() => entry.setSecret(value)),
  remove: attempt(() => entry.deleteCredential()),
});

// Windows keeps at most 2560 bytes per credential, and sign-in tokens are often longer.
// Longer values are spread over numbered credentials, and the main one says how many there are.
const partBytes = 2400;
// The marker is part of what's stored, so it keeps the app's old name.
const marker = "bloodcast-parts:";

export function splitPassword(
  open: (account: string) => Effect.Effect<Credential<Uint8Array>, KeyringError>, account: string,
): Credential<string> {
  const entry = open(account);
  const part = (i: number) => open(`${account}:part${i}`);
  const countOf = (bytes: Uint8Array | undefined) => {
    const text = bytes && Buffer.from(bytes).toString();
    return text?.startsWith(marker) ? Number(text.slice(marker.length)) : 0;
  };
  const erase = Effect.fnUntraced(function* (from: number, to: number) {
    for (let i = from; i < to; i++) yield* (yield* part(i)).remove;
  });
  return {
    get: Effect.gen(function* () {
      const bytes = yield* (yield* entry).get;
      if (!bytes) return undefined;
      const count = countOf(bytes);
      if (!count) return Buffer.from(bytes).toString();
      const parts: Uint8Array[] = [];
      for (let i = 0; i < count; i++) {
        const found = yield* (yield* part(i)).get;
        if (!found) return yield* new KeyringError({ cause: new Error("Missing part") });
        parts.push(found);
      }
      return Buffer.concat(parts).toString();
    }),
    set: Effect.fnUntraced(function* (value) {
      const main = yield* entry;
      const old = countOf(yield* main.get);
      const bytes = Buffer.from(value);
      const count = bytes.length > partBytes ? Math.ceil(bytes.length / partBytes) : 0;
      for (let i = 0; i < count; i++) yield* (yield* part(i)).set(bytes.subarray(i * partBytes, (i + 1) * partBytes));
      yield* main.set(count ? Buffer.from(marker + count) : bytes);
      yield* erase(count, old);
    }),
    remove: Effect.gen(function* () {
      const main = yield* entry;
      yield* erase(0, countOf(yield* main.get));
      return yield* main.remove;
    }),
  };
}

/** The system keyring: Keychain, Credential Manager or a Secret Service. */
export class Keyring extends Context.Service<Keyring, {
  readonly password: (service: string, account: string) => Effect.Effect<Credential<string>, KeyringError>;
  readonly secret: (service: string, account: string) => Effect.Effect<Credential<Uint8Array>, KeyringError>;
}>()("@cuebar/Keyring") {
  static readonly from = (connect: (account: string, service: string) => RawEntry, split = false) => {
    const secret = (service: string, account: string) => attempt(() => secretOf(connect(account, service)));
    return Keyring.of({
      secret,
      password: (service, account) => split ? Effect.succeed(splitPassword((id) => secret(service, id), account))
        : attempt(() => passwordOf(connect(account, service))),
    });
  };

  static readonly layer = Layer.sync(Keyring, () => Keyring.from((account, service) => {
    // Loading this opens a native library, which most commands never need.
    const keyring: typeof import("@napi-rs/keyring") = require("@napi-rs/keyring");
    return process.platform === "win32" ? new keyring.Entry(service, account)
      : new keyring.Entry(service, account, { linux: { store: "secret-service" } });
  }, process.platform === "win32"));
}
