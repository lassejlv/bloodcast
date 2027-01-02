import { createHash, randomBytes } from "node:crypto";
import { createServer, type IncomingMessage, type Server, type ServerResponse } from "node:http";
import * as Deferred from "effect/Deferred";
import * as Effect from "effect/Effect";
import * as Exit from "effect/Exit";
import * as Schema from "effect/Schema";
import * as Scope from "effect/Scope";
import type { Boundary } from "./boundary.ts";
import type { Keyring } from "./keyring.ts";
import type { Network } from "./network.ts";
import { revoke, tokenStore } from "./tokens.ts";

const RedirectMethod = {
  Web: "web", App: "app", AppURI: "appURI", Loopback: "loopback",
  ClientIdMetadataDocument: "clientIdMetadataDocument",
} as const;
const clientIdMetadataDocument = "https://www.raycast.com/.well-known/oauth-client-metadata/raycast.json";
const webRedirect = "https://raycast.com/redirect?packageName=Extension";
const redirects: Readonly<Record<string, string>> = {
  web: webRedirect,
  app: "raycast://oauth?package_name=Extension",
  appURI: "com.raycast:/oauth?package_name=Extension",
  clientIdMetadataDocument: "com.raycast:/oauth",
};
const random = () => randomBytes(32).toString("base64url");

export class OAuthError extends Schema.TaggedError<OAuthError>()("OAuthError", { message: Schema.String }) {}

const fail = (message: string) => new OAuthError({ message });
const invalid = () => fail("OAuth requires an HTTPS provider and a PKCE loopback redirect.");

interface RequestOptions {
  readonly endpoint: string;
  readonly clientId?: string;
  readonly scope?: string;
  readonly extraParameters?: Readonly<Record<string, string>>;
}

interface AuthorizationRequest {
  readonly clientId: string;
  readonly codeVerifier: string;
  readonly codeChallenge: string;
  readonly state: string;
  readonly redirectURI: string;
  readonly toURL: () => string;
}

interface Authorized {
  readonly authorizationCode: string;
}

/** A sign-in that was prepared and waits for the extension to start it. */
interface Pending {
  readonly request: AuthorizationRequest;
  readonly authorize: (input: unknown) => Effect.Effect<Authorized, OAuthError>;
  readonly close: Effect.Effect<void>;
}

export interface OAuthOptions {
  /** Opens a page in the browser. */
  readonly open: (url: string) => Effect.Effect<void, unknown>;
  /** Hears when a sign-in starts and ends. */
  readonly onAuth?: (active: boolean) => Effect.Effect<void>;
  /** Signs in through the app, and answers with the address it caught. Empty when the person gave up. */
  readonly signIn?: ((url: string, scheme: string) => Effect.Effect<string>) | undefined;
  /** Whose sign-ins to keep. Without one they last for this run. */
  readonly account?: string | undefined;
}

const providerURL = Effect.fnUntraced(function* (endpoint: unknown) {
  const url = URL.parse(String(endpoint));
  if (!url || url.protocol !== "https:" || url.username || url.password || url.hash ||
      url.searchParams.has("client_secret") || url.searchParams.has("code_verifier")) return yield* invalid();
  return url;
});

/** The address of the sign-in page, with everything the provider's answer is checked against. */
const buildRequest = Effect.fnUntraced(function* (
  { endpoint, scope, extraParameters = {} }: RequestOptions, clientId: string, redirectURI: string, state: string,
) {
  const url = yield* providerURL(endpoint);
  for (const [key, value] of Object.entries(extraParameters)) {
    if (key === "client_secret" || key === "code_verifier") return yield* invalid();
    url.searchParams.set(key, value);
  }
  const codeVerifier = random();
  const codeChallenge = createHash("sha256").update(codeVerifier).digest("base64url");
  const required = {
    response_type: "code", client_id: clientId, redirect_uri: redirectURI,
    code_challenge: codeChallenge, code_challenge_method: "S256", state,
  };
  for (const [key, value] of Object.entries(required)) url.searchParams.set(key, value);
  if (scope) url.searchParams.set("scope", scope);
  const request: AuthorizationRequest = { clientId, codeVerifier, codeChallenge, state, redirectURI, toURL: () => url.href };
  return { url, required, request };
});

/** The address an extension wants to open. It can pass the request itself, or change the address first. */
const targetOf = (input: unknown, request: AuthorizationRequest) => providerURL(
  input === request ? request.toURL() : typeof input === "object" && input !== null && "url" in input ? input.url : undefined,
);

const listen = Effect.callback<Server, OAuthError>((resume) => {
  const server = createServer();
  server.once("error", () => resume(Effect.fail(fail("Could not open the authorization page."))));
  server.listen(0, "127.0.0.1", () => resume(Effect.succeed(server.unref())));
});

/** A sign-in whose answer comes back to a small server on this computer. */
const createRequest = Effect.fn("OAuth.createRequest")(function* (options: RequestOptions, open: OAuthOptions["open"]) {
  const { clientId } = options;
  if (!clientId) return yield* invalid();
  yield* providerURL(options.endpoint);
  const scope = yield* Scope.make();
  const close = Scope.close(scope, Exit.void);
  const answer = yield* Deferred.make<Authorized, OAuthError>();
  let waiting = false;
  return yield* Effect.gen(function* () {
    yield* Effect.addFinalizer(() => Deferred.fail(answer, fail("Authorization cancelled or expired.")));
    const server = yield* Effect.acquireRelease(listen, (server) => Effect.sync(() => { server.close(); }));
    const address = server.address();
    if (!address || typeof address === "string") return yield* invalid();
    const host = `127.0.0.1:${address.port}`;
    const { url, required, request } = yield* buildRequest(options, clientId, `http://${host}/oauth/callback`, random());

    server.on("request", (req: IncomingMessage, res: ServerResponse) => {
      res.setHeader("Cache-Control", "no-store");
      res.setHeader("Referrer-Policy", "no-referrer");
      res.setHeader("Content-Security-Policy", "default-src 'none'");
      res.setHeader("Content-Type", "text/plain; charset=utf-8");
      res.setHeader("Connection", "close");
      const [path, query] = (req.url ?? "").split("?", 2);
      const params = new URLSearchParams(query);
      const valid = waiting && req.method === "GET" && req.headers.host === host && path === "/oauth/callback" &&
        params.getAll("state").length === 1 && params.get("state") === request.state;
      const denied = params.has("error");
      const code = params.getAll("code").length === 1 ? params.get("code") : null;
      if (!valid || (!denied && !code)) {
        res.writeHead(400).end("Invalid authorization response.");
        return;
      }
      waiting = false;
      res.end(denied ? "Authorization declined." : "Authorization complete. You can close this tab.");
      Effect.runFork((denied || !code ? Deferred.fail(answer, fail("Authorization declined."))
        : Deferred.succeed(answer, { authorizationCode: code })).pipe(Effect.andThen(close)));
    });
    // A browser tab can stay open forever.
    yield* close.pipe(Effect.delay("2 minutes"), Effect.forkIn(scope));

    const pending: Pending = {
      request, close,
      authorize: (input) => Effect.gen(function* () {
        const target = yield* targetOf(input, request);
        if (!server.listening || url.origin !== target.origin || url.pathname !== target.pathname) return yield* invalid();
        for (const [key, value] of Object.entries(required)) {
          if (target.searchParams.getAll(key).length !== 1 || target.searchParams.get(key) !== value) return yield* invalid();
        }
        waiting = true;
        const browser = open(target.href).pipe(Effect.mapError(() => fail("Could not open the authorization page.")));
        const [authorized] = yield* Effect.all([Deferred.await(answer), browser], { concurrency: 2 });
        return authorized;
      }).pipe(Effect.ensuring(close)),
    };
    return pending;
  }).pipe(Scope.provide(scope), Effect.onError(() => close));
});

/**
 * A sign-in through Raycast's own redirect addresses, because providers accept no others. Its page reads the state as
 * base64 JSON and passes the answer on to raycast://oauth, which the app catches for this one sign-in.
 */
const createAppRequest = Effect.fn("OAuth.createAppRequest")(function* (
  options: RequestOptions, method: string | undefined, providerName: string, signIn: NonNullable<OAuthOptions["signIn"]>,
) {
  const clientId = options.clientId || (method === RedirectMethod.ClientIdMetadataDocument ? clientIdMetadataDocument : undefined);
  if (!clientId) return yield* invalid();
  const { redirect_uri: custom, ...extraParameters } = options.extraParameters ?? {};
  const redirectURI = custom ?? redirects[method ?? ""] ?? webRedirect;
  const scheme = redirectURI.startsWith("com.raycast:/") ? "com.raycast" : "raycast";
  if (!/^(https:\/\/(www\.)?raycast\.com\/redirect\b|raycast:\/\/oauth\b|com\.raycast:\/oauth\b)/.test(redirectURI)) return yield* invalid();
  const state = Buffer.from(JSON.stringify({ id: random(), flavor: "release", providerName })).toString("base64url");
  const { request } = yield* buildRequest({ ...options, extraParameters }, clientId, redirectURI, state);
  const expected = { code_challenge: request.codeChallenge, state };
  const pending: Pending = {
    request, close: Effect.void,
    authorize: Effect.fnUntraced(function* (input) {
      const target = yield* targetOf(input, request);
      for (const [key, value] of Object.entries(expected)) {
        if (target.searchParams.getAll(key).length !== 1 || target.searchParams.get(key) !== value) return yield* invalid();
      }
      const answer = yield* signIn(target.href, scheme);
      if (!answer) return yield* fail("Authorization cancelled.");
      const reply = URL.parse(answer);
      if (!reply) return yield* invalid();
      const params = reply.searchParams;
      const place = reply.host || reply.pathname.replace(/^\/+/, "");
      if (reply.protocol !== `${scheme}:` || place !== "oauth" || params.getAll("state").length !== 1 || params.get("state") !== state) {
        return yield* invalid();
      }
      if (params.has("error")) return yield* fail("Authorization declined.");
      const code = params.get("code");
      if (params.getAll("code").length !== 1 || !code) return yield* invalid();
      return { authorizationCode: code };
    }),
  };
  return pending;
});

interface ClientOptions {
  readonly providerName: string;
  readonly providerId?: string;
  readonly providerIcon?: unknown;
  readonly description?: unknown;
  readonly redirectMethod?: string;
  readonly revocationEndpoint?: string;
}

/** Tokens as Raycast names them, or as a provider's answer does. */
interface TokenOptions {
  readonly accessToken?: unknown; readonly access_token?: unknown;
  readonly refreshToken?: unknown; readonly refresh_token?: unknown;
  readonly idToken?: unknown; readonly id_token?: unknown;
  readonly expiresIn?: unknown; readonly expires_in?: unknown;
  readonly scope?: unknown;
}

/** Raycast's `OAuth`, which extensions sign in with. */
export const createOAuth = Effect.fn("OAuth.make")(function* (boundary: Boundary<Keyring | Network>, options: OAuthOptions) {
  const { open, signIn, onAuth = () => Effect.void } = options;
  const tokens = yield* tokenStore(options.account);

  class PKCEClient {
    readonly providerName: string;
    readonly providerId: string;
    readonly providerIcon: unknown;
    readonly description: unknown;
    readonly redirectMethod: string | undefined;
    readonly revocationEndpoint: string | undefined;
    #pending: Pending | undefined;
    #clientId: string | undefined;

    constructor({ providerName, providerId = providerName, providerIcon, description, redirectMethod, revocationEndpoint }: ClientOptions) {
      this.providerName = providerName;
      this.providerId = providerId;
      this.providerIcon = providerIcon;
      this.description = description;
      this.redirectMethod = redirectMethod;
      this.revocationEndpoint = revocationEndpoint;
    }

    async authorizationRequest(request: RequestOptions) {
      if (this.#pending) await boundary.promise(this.#pending.close);
      this.#pending = await boundary.promise(signIn && this.redirectMethod !== RedirectMethod.Loopback
        ? createAppRequest(request, this.redirectMethod, this.providerName, signIn)
        : createRequest(request, open));
      this.#clientId = this.#pending.request.clientId;
      return this.#pending.request;
    }

    authorize(input: unknown) {
      const pending = this.#pending;
      this.#pending = undefined;
      return boundary.promise(!pending ? Effect.fail(invalid()) : Effect.acquireUseRelease(
        onAuth(true), () => pending.authorize(input), () => onAuth(false),
      ));
    }

    async setTokens(given: TokenOptions) {
      const accessToken = given.accessToken ?? given.access_token;
      if (typeof accessToken !== "string" || !accessToken) throw new Error("Missing access token.");
      await boundary.promise(tokens.set(this.providerId, {
        accessToken,
        refreshToken: given.refreshToken ?? given.refresh_token,
        idToken: given.idToken ?? given.id_token,
        expiresIn: given.expiresIn ?? given.expires_in,
        scope: Array.isArray(given.scope) ? given.scope.join(" ") : given.scope,
        updatedAt: Date.now(),
        providerName: this.providerName,
        clientId: this.#clientId ?? tokens.get(this.providerId)?.clientId,
        revocationEndpoint: this.revocationEndpoint,
      }));
    }

    async getTokens() {
      const token = tokens.get(this.providerId);
      if (!token) return undefined;
      const { accessToken, refreshToken, idToken, expiresIn, scope } = token;
      const updatedAt = Number(token.updatedAt);
      return {
        accessToken, refreshToken, idToken, expiresIn, scope, updatedAt: new Date(updatedAt),
        isExpired: () => expiresIn != null && Date.now() >= updatedAt + Number(expiresIn) * 1000,
      };
    }

    async removeTokens() {
      const token = tokens.get(this.providerId);
      await boundary.promise(tokens.remove(this.providerId));
      if (token) boundary.start(revoke(token));
    }
  }
  return { PKCEClient, RedirectMethod, clientIdMetadataDocument };
});
