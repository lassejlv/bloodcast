import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import test from "node:test";
import * as Context from "effect/Context";
import * as Effect from "effect/Effect";
import { makeBoundary } from "../src/boundary.ts";
import { type Credential, Keyring, secretOf, splitPassword } from "../src/keyring.ts";
import * as oauth from "../src/oauth.ts";
import * as tokens from "../src/tokens.ts";
import { type Connect, boundary, entryOf, keyring as keep, services } from "./effects.ts";

type SignIn = (url: string, scheme: string) => Promise<string>;

const createOAuth = (open: (url: string) => Promise<void> | never = async () => {}, signIn?: SignIn) => boundary.sync(oauth.createOAuth(boundary, {
  open: (url) => Effect.tryPromise(async () => open(url)),
  signIn: signIn && ((url, scheme) => Effect.promise(() => signIn(url, scheme))),
}));

// The stores with a keyring of the test's own, as plain calls.
const using = (connect: Connect) => makeBoundary(Context.add(services, Keyring, keep(connect))).sync;
const tokenStore = (account: string | undefined, connect: Connect) => {
  const sync = using(connect);
  const store = sync(tokens.tokenStore(account));
  return { get: store.get, set: (id: string, token: tokens.Token) => sync(store.set(id, token)), delete: (id: string) => sync(store.remove(id)) };
};
const secretStore = (account: string, connect: Connect) => {
  const sync = using(connect);
  const store = tokens.secretStore(account);
  return { load: () => sync(store.load), save: (values: Record<string, unknown>) => sync(store.save(values)) };
};
const plain = (entry: Credential<string>) => ({
  getPassword: () => boundary.sync(entry.get) ?? null,
  setPassword: (value: string) => boundary.sync(entry.set(value)),
  deleteCredential: () => boundary.sync(entry.remove),
});

const options = { endpoint: "https://provider.invalid/authorize", clientId: "desktop", scope: "read" };

test("PKCE opens a browser URL, rejects bad callbacks and accepts one matching loopback response", { timeout: 5000 }, async () => {
  const responses: [number, string][] = [];
  let opened = new URL("about:blank");
  const OAuth = createOAuth(async (url) => {
    opened = new URL(url);
    const callback = String(opened.searchParams.get("redirect_uri"));
    const state = opened.searchParams.get("state");
    for (const query of ["?code=invalid&state=wrong", `?code=a&code=b&state=${state}`, `?code=abc&state=${state}`]) {
      const response = await fetch(callback + query);
      responses.push([response.status, await response.text()]);
    }
  });
  const client = new OAuth.PKCEClient({ providerName: "Test", redirectMethod: OAuth.RedirectMethod.Web });
  const request = await client.authorizationRequest({ ...options, extraParameters: { prompt: "select_account" } });
  assert.match(request.redirectURI, /^http:\/\/127\.0\.0\.1:\d+\/oauth\/callback$/);
  const url = new URL(request.toURL());
  assert.equal(url.searchParams.get("code_challenge"), createHash("sha256").update(request.codeVerifier).digest("base64url"));
  assert.equal(url.searchParams.get("code_challenge_method"), "S256");
  assert.equal(url.searchParams.get("prompt"), "select_account");
  assert.ok(!url.href.includes(request.codeVerifier));
  assert.deepEqual(await client.authorize(request), { authorizationCode: "abc" });
  assert.equal(opened.href, url.href);
  assert.deepEqual(responses.map(([status]) => status), [400, 400, 200]);
  assert.ok(responses.every(([, text]) => !text.includes("abc") && !text.includes(request.state)));
  await assert.rejects(client.authorize(request));
});

test("authorization rejects unsafe endpoints and redirects; denial does not leak provider errors", { timeout: 5000 }, async () => {
  let opened = 0;
  const OAuth = createOAuth(async (url) => {
    opened++;
    const params = new URL(url).searchParams;
    const response = await fetch(params.get("redirect_uri") + `?error=secret-provider-error&state=${params.get("state")}`);
    assert.ok(!(await response.text()).includes("secret-provider-error"));
  });
  const client = new OAuth.PKCEClient({ providerName: "Example" });
  await assert.rejects(client.authorizationRequest({ ...options, endpoint: "http://provider.invalid" }));
  await assert.rejects(client.authorizationRequest({ ...options, extraParameters: { client_secret: "invalid" } }));
  const request = await client.authorizationRequest(options);
  const malicious = new URL(request.toURL());
  malicious.searchParams.set("redirect_uri", "https://some.invalid/oauth");
  await assert.rejects(client.authorize({ url: malicious.href }));
  assert.equal(opened, 0);
  const next = await client.authorizationRequest(options);
  await assert.rejects(client.authorize(next), (error) => error instanceof Error && !error.message.includes("secret-provider-error"));
  assert.equal(opened, 1);
});

test("tokens are scoped to a provider within this worker and removed locally", async () => {
  const OAuth = createOAuth();
  const client = new OAuth.PKCEClient({ providerName: "Test" });
  await client.setTokens({ access_token: "fake", refresh_token: "test-only", expires_in: 0, scope: ["read", "write"] });
  const tokens = await new OAuth.PKCEClient({ providerName: "Test" }).getTokens();
  assert.equal(tokens?.accessToken, "fake");
  assert.equal(tokens?.refreshToken, "test-only");
  assert.equal(tokens?.scope, "read write");
  assert.equal(tokens?.isExpired(), true);
  assert.equal(await new OAuth.PKCEClient({ providerName: "Other" }).getTokens(), undefined);
  assert.equal(await new (createOAuth().PKCEClient)({ providerName: "Test" }).getTokens(), undefined);
  await client.removeTokens();
  assert.equal(await client.getTokens(), undefined);
});

test("app sign-in uses Raycast's redirect addresses and accepts only its own answer", async () => {
  const linear = { endpoint: "https://linear.oauth.raycast.com/authorize", clientId: "id", scope: "read" };
  let reply = (_state: string) => "";
  const asked: [URL, string][] = [];
  const signIn: SignIn = async (url, scheme) => { asked.push([new URL(url), scheme]); return reply(String(new URL(url).searchParams.get("state"))); };
  const OAuth = createOAuth(() => assert.fail("opened a plain browser page"), signIn);
  const expected = {
    Web: ["https://raycast.com/redirect?packageName=Extension", "raycast"],
    App: ["raycast://oauth?package_name=Extension", "raycast"],
    AppURI: ["com.raycast:/oauth?package_name=Extension", "com.raycast"],
  } as const;
  for (const method of ["Web", "App", "AppURI"] as const) {
    const [address, scheme] = expected[method];
    const client = new OAuth.PKCEClient({ providerName: "Linear", redirectMethod: OAuth.RedirectMethod[method] });
    const request = await client.authorizationRequest(linear);
    assert.equal(request.redirectURI, address);
    assert.equal(JSON.parse(Buffer.from(request.state, "base64url").toString()).providerName, "Linear");
    reply = (state) => `${scheme}:${method === "AppURI" ? "/" : "//"}oauth?code=abc&package_name=Extension&state=${state}`;
    assert.deepEqual(await client.authorize(request), { authorizationCode: "abc" });
    assert.equal(asked.at(-1)?.[0].searchParams.get("redirect_uri"), address);
    assert.equal(asked.at(-1)?.[1], scheme);
  }
  const client = new OAuth.PKCEClient({ providerName: "Linear", redirectMethod: OAuth.RedirectMethod.Web });
  const wrong: ((state: string) => string)[] = [
    () => "", () => "raycast://oauth?code=abc&state=wrong", () => "raycast://oauth?code=abc",
    (state) => `raycast://extensions?code=abc&state=${state}`, (state) => `other://oauth?code=abc&state=${state}`,
    (state) => `raycast://oauth?code=a&code=b&state=${state}`, (state) => `raycast://oauth?error=secret&state=${state}`,
  ];
  for (const bad of wrong) {
    reply = bad;
    await assert.rejects(client.authorize(await client.authorizationRequest(linear)), (error) => error instanceof Error && !/secret/.test(error.message));
  }
  await assert.rejects(client.authorizationRequest({ ...linear, extraParameters: { redirect_uri: "https://evil.example/redirect" } }));
  const short = await client.authorizationRequest({ ...linear, extraParameters: { redirect_uri: "https://raycast.com/redirect/extension" } });
  assert.equal(short.redirectURI, "https://raycast.com/redirect/extension");
});

test("long values are split over credentials that Windows can store", () => {
  const kept = new Map<string, Buffer>();
  const open = (id: string) => Effect.succeed(secretOf(entryOf({
    getSecret: () => kept.has(id) ? Array.from(kept.get(id) ?? []) : null,
    setSecret(bytes) { assert.ok(bytes.length <= 2560); kept.set(id, Buffer.from(bytes)); },
    deleteCredential: () => kept.delete(id),
  })));
  const splitEntry = (...args: Parameters<typeof splitPassword>) => plain(splitPassword(...args));
  const entry = splitEntry(open, "sample");
  assert.equal(entry.getPassword(), null);
  for (const value of ["short", "æ".repeat(6000), "x".repeat(3000), "short again"]) {
    entry.setPassword(value);
    assert.equal(splitEntry(open, "sample").getPassword(), value);
  }
  assert.equal(kept.size, 1);
  entry.setPassword("y".repeat(9000));
  assert.equal(entry.deleteCredential(), true);
  assert.equal(kept.size, 0);
});

test("sign-ins and passwords saved by Bloodcast carry over once and stay gone after a log out", () => {
  const keyring = new Map<string, string>();
  const connect: Connect = (account, service) => {
    const id = `${service}/${account}`;
    return {
      getPassword: () => keyring.get(id) ?? null,
      setPassword: (value) => { keyring.set(id, value); },
      deleteCredential: () => keyring.delete(id),
    };
  };
  keyring.set("Bloodcast Extensions/linear", JSON.stringify({ linear: { accessToken: "kept" } }));
  keyring.set("Bloodcast Extensions/linear:preferences", JSON.stringify({ "extension:token": "typed" }));
  const locked: Connect = (account, service) => ({ ...connect(account, service), setPassword() { throw new Error("locked"); } });
  assert.equal(tokenStore("linear", locked).get("linear")?.accessToken, "kept");
  assert.equal(keyring.size, 2);
  assert.equal(tokenStore("linear", connect).get("linear")?.accessToken, "kept");
  assert.deepEqual(secretStore("linear", connect).load(), { "extension:token": "typed" });
  assert.deepEqual([...keyring.keys()], ["Cuebar Extensions/linear", "Cuebar Extensions/linear:preferences"]);
  keyring.set("Bloodcast Extensions/linear", "{}");
  tokenStore("linear", connect).delete("linear");
  secretStore("linear", connect).save({});
  assert.equal(keyring.size, 0);
  assert.equal(tokenStore("linear", connect).get("linear"), undefined);
});

test("saved sign-ins survive a new run, stay per extension and are erased on log out", async () => {
  const keyring = new Map<string, string>();
  const connect: Connect = (account) => ({
    getPassword: () => keyring.get(account) ?? null,
    setPassword: (value) => { keyring.set(account, value); },
    deleteCredential: () => keyring.delete(account),
  });
  tokenStore("linear", connect).set("linear", { accessToken: "kept" });
  assert.equal(tokenStore("linear", connect).get("linear")?.accessToken, "kept");
  assert.equal(tokenStore("github", connect).get("linear"), undefined);
  assert.equal(tokenStore(undefined, connect).get("linear"), undefined);
  tokenStore("linear", connect).delete("linear");
  assert.equal(keyring.size, 0);
  const locked = tokenStore("linear", () => { throw new Error("locked"); });
  locked.set("linear", { accessToken: "for now" });
  assert.equal(locked.get("linear")?.accessToken, "for now");
});
