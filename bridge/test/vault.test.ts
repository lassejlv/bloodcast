import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test, { type TestContext } from "node:test";
import * as Effect from "effect/Effect";
import { Keyring } from "../src/keyring.ts";
import { vault as request } from "../src/vault.ts";
import { type Connect, boundary, keyring } from "./effects.ts";

const vault = (state: string, { op, payload }: { op: string; payload?: unknown }, connect: Connect) =>
  boundary.sync(request(state, { op, payload }).pipe(Effect.provideService(Keyring, keyring(connect))));

function fixture(t: TestContext) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "cuebar-"));
  t.after(() => fs.rmSync(root, { recursive: true, force: true }));
  const state = path.join(root, "state");
  const keys = new Map<string, Buffer>();
  const connect: Connect = (id) => ({
    getSecret: () => keys.has(id) ? Array.from(keys.get(id) ?? []) : null,
    setSecret: (key) => { keys.set(id, Buffer.from(key)); },
    deleteCredential: () => keys.delete(id),
  });
  const run = (op: string, payload?: unknown) => vault(state, { op, payload }, connect);
  return { state, keys, connect, run, file: path.join(state, "clipboard.vault") };
}

test("no state or key is created on first load or invalid input", (t) => {
  const { state, keys, run } = fixture(t);
  assert.deepEqual(run("vault-load"), {});
  for (const value of [undefined, {}, "\ud800", "é".repeat(16 * 1024 * 1024 + 1)]) {
    assert.ok(run("vault-save", value).error);
  }
  assert.ok(run("other").error);
  assert.equal(keys.size, 0);
  assert.equal(fs.existsSync(state), false);
});

test("a history saved by Bloodcast opens after its folder moved, and its key moves along", (t) => {
  const { state: root } = fixture(t);
  const credentials = new Map<string, Buffer>();
  const connect: Connect = (account, service) => {
    const id = `${service}/${account}`;
    return {
      getSecret: () => credentials.has(id) ? Array.from(credentials.get(id) ?? []) : null,
      setSecret(key) { assert.ok(key instanceof Uint8Array); credentials.set(id, Buffer.from(key)); },
      deleteCredential: () => credentials.delete(id),
    };
  };
  const services = () => [...credentials.keys()].map((id) => id.split("/")[0]);
  const old: Connect = (account) => connect(account, "Bloodcast Clipboard");
  const moves: [string, string, Connect][] = [
    [".bloodcast", ".cuebar", old],
    ["chosen", "chosen", old],
    // The folder can stay where it is for a while when it couldn't move at first.
    [".bloodcast", ".cuebar", connect],
  ];
  for (const [from, to, save] of moves) {
    const before = path.join(root, from, "storage");
    const after = path.join(root, to, "storage");
    assert.deepEqual(vault(before, { op: "vault-save", payload: '["kept"]' }, save), {});
    fs.renameSync(path.join(root, from), path.join(root, to));
    const locked: Connect = (account, service) => ({ ...connect(account, service), setSecret() { throw new Error("locked"); } });
    assert.deepEqual(vault(after, { op: "vault-load" }, locked), { payload: '["kept"]' });
    assert.equal(credentials.size, 1);
    assert.deepEqual(vault(after, { op: "vault-load" }, connect), { payload: '["kept"]' });
    assert.deepEqual(services(), ["Cuebar Clipboard"]);
    assert.deepEqual(vault(after, { op: "vault-save", payload: '["new"]' }, connect), {});
    assert.deepEqual(vault(after, { op: "vault-load" }, connect), { payload: '["new"]' });
    assert.deepEqual(vault(after, { op: "vault-clear" }, connect), {});
    assert.equal(credentials.size, 0);
    fs.rmSync(path.join(root, to), { recursive: true });
  }
});

test("history round-trips as opaque UTF-8 with fresh encryption for every save", (t) => {
  const { state, keys, file, run } = fixture(t);
  const payload = ' [ "æøå", "📋", {"future":true} ]\n';
  assert.deepEqual(run("vault-save", payload), {});
  const first = fs.readFileSync(file);
  assert.ok(!first.includes(payload));
  assert.deepEqual(run("vault-load"), { payload });
  assert.deepEqual(run("vault-save", payload), {});
  assert.ok(!first.equals(fs.readFileSync(file)));
  assert.equal(keys.size, 1);
  assert.deepEqual(fs.readdirSync(state), ["clipboard.vault"]);
  if (process.platform !== "win32") {
    assert.equal(fs.statSync(state).mode & 0o077, 0);
    assert.equal(fs.statSync(file).mode & 0o077, 0);
  }
  const limit = `"${"a".repeat(32 * 1024 * 1024 - 2)}"`;
  assert.deepEqual(run("vault-save", limit), {});
  assert.ok(run("vault-load").payload === limit);
});

test("damaged or oversized ciphertext never returns clipboard data", (t) => {
  const { run, file } = fixture(t);
  run("vault-save", '["example"]');
  const data = fs.readFileSync(file);
  data[data.length - 1] = (data[data.length - 1] ?? 0) ^ 1;
  fs.writeFileSync(file, data);
  for (const size of [data.length, 8, 33 * 1024 * 1024]) {
    fs.truncateSync(file, size);
    const result = run("vault-load");
    assert.ok(result.error);
    assert.equal(result.payload, undefined);
  }
});

test("missing or locked keyrings never cause a plaintext fallback or key replacement", (t) => {
  const { run, keys, state, file } = fixture(t);
  const locked = () => { throw new Error("private error details"); };
  const request = { op: "vault-save", payload: '["example"]' };
  const result = vault(state, request, () => ({ getSecret: () => null, setSecret: locked }));
  assert.ok(result.error && !result.error.includes("private"));
  assert.ok(!fs.existsSync(file));
  run("vault-save", request.payload);
  const data = fs.readFileSync(file);
  assert.ok(vault(state, request, locked).error);
  keys.clear();
  assert.ok(run("vault-load").error);
  assert.ok(run("vault-save", "[]").error);
  assert.equal(keys.size, 0);
  assert.ok(fs.readFileSync(file).equals(data));
});

test("disabling removes only this state's copy and key and can be retried", (t) => {
  const { state, keys, run, connect, file } = fixture(t);
  const second = path.join(state, "other");
  run("vault-save", "[1]");
  const settings = path.join(state, "settings.json");
  fs.writeFileSync(settings, "{}");
  assert.deepEqual(vault(second, { op: "vault-save", payload: "[2]" }, connect), {});
  const locked = () => { throw new Error(); };
  assert.ok(vault(state, { op: "vault-clear" }, locked).error);
  assert.equal(fs.existsSync(file), false);
  assert.equal(keys.size, 2);
  assert.deepEqual(run("vault-clear"), {});
  assert.deepEqual(run("vault-clear"), {});
  assert.equal(keys.size, 1);
  assert.deepEqual(run("vault-load"), {});
  assert.deepEqual(vault(second, { op: "vault-load" }, connect), { payload: "[2]" });
  assert.equal(fs.readFileSync(settings, "utf8"), "{}");
  assert.deepEqual(run("vault-save", "[]"), {});
  assert.deepEqual(run("vault-load"), { payload: "[]" });
});
