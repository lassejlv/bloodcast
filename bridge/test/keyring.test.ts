import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import * as Context from "effect/Context";
import * as Effect from "effect/Effect";
import * as Layer from "effect/Layer";
import { makeBoundary } from "../src/boundary.ts";
import { Keyring } from "../src/keyring.ts";
import { tokenStore } from "../src/tokens.ts";
import { vault } from "../src/vault.ts";
import { services } from "./effects.ts";

// Every entry has a random account, so this never meets the ones of an installed app.
const real = { skip: !process.env.BRIDGE_KEYRING && "Set BRIDGE_KEYRING=1 to let this test use your system keyring." };

const live = Effect.runSync(Effect.scoped(Layer.build(Keyring.layer)));
const { sync } = makeBoundary(Context.merge(services, live));
const keyring = Context.get(live, Keyring);

test("a long sign-in saved by Bloodcast moves in the real keyring and is erased on log out", real, () => {
  const account = `bridge-test-${randomUUID()}`;
  const old = sync(keyring.password("Bloodcast Extensions", account));
  const current = sync(keyring.password("Cuebar Extensions", account));
  const accessToken = "æ".repeat(3000);
  try {
    sync(old.set(JSON.stringify({ linear: { accessToken } })));
    const store = sync(tokenStore(account));
    assert.equal(store.get("linear")?.accessToken, accessToken);
    assert.equal(sync(old.get), undefined);
    assert.equal(sync(tokenStore(account)).get("linear")?.accessToken, accessToken);
    sync(store.remove("linear"));
    assert.equal(sync(current.get), undefined);
  } finally {
    sync(Effect.ignore(old.remove));
    sync(Effect.ignore(current.remove));
  }
});

test("clipboard history round-trips with its key in the real keyring", real, () => {
  const state = fs.mkdtempSync(path.join(os.tmpdir(), "bridge-keyring-"));
  try {
    assert.deepEqual(sync(vault(state, { op: "vault-save", payload: '["kept"]' })), {});
    assert.deepEqual(sync(vault(state, { op: "vault-load" })), { payload: '["kept"]' });
    assert.deepEqual(sync(vault(state, { op: "vault-clear" })), {});
    assert.deepEqual(fs.readdirSync(state), []);
  } finally {
    sync(vault(state, { op: "vault-clear" }));
    fs.rmSync(state, { recursive: true, force: true });
  }
});
