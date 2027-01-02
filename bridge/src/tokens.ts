import * as Effect from "effect/Effect";
import * as Option from "effect/Option";
import * as Schema from "effect/Schema";
import { Keyring } from "./keyring.ts";
import { Network } from "./network.ts";
import { renamed } from "./renamed.ts";
import { Dictionary, anything } from "./schemas.ts";

/** A sign-in as it's kept. Extensions hand over everything but the dates, and get it back unchanged. */
export const Token = Schema.Struct({
  accessToken: Schema.String,
  refreshToken: anything, idToken: anything, expiresIn: anything, scope: anything,
  updatedAt: anything, providerName: anything, clientId: anything, revocationEndpoint: anything,
});
export interface Token extends Schema.Schema.Type<typeof Token> {}

const Tokens = Schema.fromJsonString(Schema.Record(Schema.String, Token));
const Secrets = Schema.fromJsonString(Dictionary);

const openSaved = Effect.fnUntraced(function* (account: string) {
  const keyring = yield* Keyring;
  return renamed(
    yield* keyring.password("Cuebar Extensions", account),
    [yield* keyring.password("Bloodcast Extensions", account)],
  );
});

export interface TokenStore {
  readonly get: (id: string) => Token | undefined;
  readonly entries: () => ReadonlyArray<readonly [string, Token]>;
  readonly set: (id: string, token: Token) => Effect.Effect<void>;
  readonly remove: (id: string) => Effect.Effect<void>;
}

/** Sign-ins of one extension, kept in the system keyring. Without a keyring they last for one run. */
export const tokenStore = Effect.fn("Tokens.open")(function* (account: string | undefined) {
  const entry = account ? Option.getOrUndefined(yield* Effect.option(openSaved(account))) : undefined;
  const saved = entry ? yield* entry.get.pipe(
    Effect.flatMap((text) => Schema.decodeUnknownEffect(Tokens)(text ?? "{}")),
    Effect.orElseSucceed(() => ({})),
  ) : {};
  const tokens = new Map<string, Token>(Object.entries(saved));
  const save = Effect.suspend(() => {
    if (!entry) return Effect.void;
    return Effect.ignore(tokens.size ? entry.set(JSON.stringify(Object.fromEntries(tokens))) : entry.remove);
  });
  const store: TokenStore = {
    get: (id) => tokens.get(id),
    entries: () => [...tokens],
    set: (id, token) => Effect.suspend(() => { tokens.set(id, token); return save; }),
    remove: (id) => Effect.suspend(() => tokens.delete(id) ? save : Effect.void),
  };
  return store;
});

export class SecretsNotSaved extends Schema.TaggedError<SecretsNotSaved>()("SecretsNotSaved", { message: Schema.String }) {}

export interface SecretStore {
  readonly load: Effect.Effect<Dictionary, never, Keyring>;
  readonly save: (values: Dictionary) => Effect.Effect<void, SecretsNotSaved, Keyring>;
}

/** Password preferences. Saving fails loudly, because there is no plain text fallback. */
export function secretStore(account: string | undefined): SecretStore {
  let known: Dictionary | undefined = account ? undefined : {};
  const entry = openSaved(`${account}:preferences`);
  return {
    load: Effect.suspend(() => known ? Effect.succeed(known) : entry.pipe(
      Effect.flatMap(({ get }) => get),
      Effect.flatMap((text) => Schema.decodeUnknownEffect(Secrets)(text ?? "{}")),
      Effect.orElseSucceed((): Dictionary => ({})),
      Effect.tap((values) => Effect.sync(() => { known = values; })),
    )),
    save: (values) => Effect.gen(function* () {
      if (account) {
        const saved = yield* entry;
        yield* Object.keys(values).length ? saved.set(JSON.stringify(values)) : Effect.asVoid(saved.remove);
      }
      known = values;
    }).pipe(Effect.mapError(() => new SecretsNotSaved({ message: "Couldn’t save to the system keyring. Unlock it and try again." }))),
  };
}

/** Tells a provider to forget a sign-in. There's nothing to do about one that doesn't answer. */
export const revoke = Effect.fn("Tokens.revoke")(function* ({ revocationEndpoint, clientId, refreshToken, accessToken }: Token) {
  if (!revocationEndpoint || !clientId) return;
  const url = yield* Effect.try({ try: () => new URL(String(revocationEndpoint)), catch: () => "invalid" as const });
  if (url.protocol !== "https:" || url.username || url.password || url.hash) return;
  const network = yield* Network;
  yield* network.request(url, {
    method: "POST", redirect: "error",
    body: new URLSearchParams({
      token: String(refreshToken ?? accessToken), token_type_hint: refreshToken ? "refresh_token" : "access_token", client_id: String(clientId),
    }),
  });
}, (request) => request.pipe(Effect.scoped, Effect.timeout("10 seconds"), Effect.ignore));
