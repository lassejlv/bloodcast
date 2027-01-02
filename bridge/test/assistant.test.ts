import test from "node:test";
import assert from "node:assert/strict";
import * as ConfigProvider from "effect/ConfigProvider";
import * as Effect from "effect/Effect";
import * as assistant from "../src/assistant.ts";
import { Network } from "../src/network.ts";
import { outcome } from "./effects.ts";

type Send = (url: string | URL, options: RequestInit) => Promise<Response>;

const ask = (question: { provider: string; prompt: string }, env: Record<string, string>, send: Send) =>
  Effect.runPromise(outcome(assistant.ask({ ...question, seconds: 60 }).pipe(Effect.map((text) => ({ text })))).pipe(
    Effect.provideService(Network, Network.from(send)),
    Effect.provideService(ConfigProvider.ConfigProvider, ConfigProvider.fromEnv({ env })),
  ));
const headers = (options: RequestInit) => new Headers(options.headers);

test("local queries stay on loopback, without credentials or cloud fallback", async () => {
  let calls = 0;
  const result = await ask({ provider: "ollama", prompt: "Hello" }, { CUEBAR_OPENAI_KEY: "fixture" }, async (url, options) => {
    calls++;
    assert.equal(url, "http://127.0.0.1:11434/api/generate");
    assert.equal(headers(options).get("Authorization"), null);
    assert.equal(JSON.parse(String(options.body)).prompt, "Hello");
    assert.equal(options.redirect, "error");
    return Response.json({ response: "Hi" });
  });
  assert.deepEqual(result, { text: "Hi" });
  assert.equal(calls, 1);
});

test("cloud requests require credentials, never follow redirects and never log diagnostics", async () => {
  for (const provider of ["openai", "anthropic"]) {
    let calls = 0;
    const send: Send = async (_url, options) => {
      calls++;
      assert.equal(options.redirect, "error");
      return Response.json({ error: "sensitive details" }, { status: 401 });
    };
    const query = { provider, prompt: "Example" };
    assert.ok((await ask(query, {}, send)).error);
    assert.equal(calls, 0);
    const env = { [`CUEBAR_${provider.toUpperCase()}_KEY`]: "test-placeholder" };
    const result = await ask(query, env, send);
    assert.ok(result.error);
    assert.match(result.error, /401/);
    assert.doesNotMatch(result.error, /sensitive|placeholder/);
    assert.equal(calls, 1);
  }
});
