const test = require("node:test");
const assert = require("node:assert/strict");
const { ask } = require("../src/assistant.cjs");

test("local queries stay on loopback, without credentials or cloud fallback", async () => {
  let calls = 0;
  const result = await ask({ provider: "ollama", prompt: "Hello" }, undefined, { BLOODCAST_OPENAI_KEY: "fixture" }, async (url, options) => {
    calls++;
    assert.equal(url, "http://127.0.0.1:11434/api/generate");
    assert.equal(options.headers.Authorization, undefined);
    assert.equal(JSON.parse(options.body).prompt, "Hello");
    assert.equal(options.redirect, "error");
    return Response.json({ response: "Hi" });
  });
  assert.deepEqual(result, { text: "Hi" });
  assert.equal(calls, 1);
});

test("cloud requests require credentials, never follow redirects and never log diagnostics", async () => {
  for (const provider of ["openai", "anthropic"]) {
    let calls = 0;
    const send = async (url, options) => {
      calls++;
      assert.equal(options.redirect, "error");
      return Response.json({ error: "sensitive details" }, { status: 401 });
    };
    const query = { provider, prompt: "Example" };
    assert.ok((await ask(query, undefined, {}, send)).error);
    assert.equal(calls, 0);
    const env = { [`BLOODCAST_${provider.toUpperCase()}_KEY`]: "test-placeholder" };
    const result = await ask(query, undefined, env, send);
    assert.match(result.error, /401/);
    assert.doesNotMatch(result.error, /sensitive|placeholder/);
    assert.equal(calls, 1);
  }
});
