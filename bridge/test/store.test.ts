import test, { type TestContext } from "node:test";
import * as bridge from "./bridge.ts";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import os from "node:os";
import { spawn } from "node:child_process";
import { store } from "./effects.ts";

function fixture(t: TestContext) {
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), "cuebar-store-"));
  t.after(() => bridge.clean(dir));
  const root = path.join(dir, "extensions");
  const state = path.join(dir, "state");
  const request = (op = "store", id?: unknown) => store(root, { op, id });
  return { dir, root, state, request };
}

test("catalog is offline and read-only; install and uninstall are scoped to reviewed files", (t) => {
  const { root, state, request } = fixture(t);
  const { items } = request();
  assert.equal(items.length, 20);
  assert.equal(fs.existsSync(root), false);
  for (const item of items) {
    assert.equal(item.installed, false);
    assert.equal(item.managed, false);
    assert.match(item.source, /^https:\/\/github\.com\/raycast\/extensions\/tree\/[a-f0-9]{40}\/extensions\//);
    assert.ok(item.title && item.author && item.subtitle && item.commands.length);
    assert.ok(path.isAbsolute(item.icon) && fs.existsSync(item.icon));
  }
  for (const name of ["../state", "/tmp", "constructor", "toString", "", null, ["base64"]]) {
    assert.ok(request("install", name).error);
    assert.ok(request("uninstall", name).error);
  }
  assert.equal(fs.existsSync(root), false);
  const result = request("install", "base64");
  assert.ok(result.message && !result.error);
  assert.ok(result.items.find((item) => item.id === "base64")?.managed);
  assert.ok(fs.existsSync(path.join(root, "base64", "LICENSE")));
  assert.ok(request("install", "base64").error);
  assert.ok(request("uninstall", "base64").message);
  assert.deepEqual(fs.readdirSync(root), []);
  assert.equal(fs.existsSync(state), false);
});

test("manual folders, changed contents and unexpected files are never overwritten or removed", (t) => {
  const { root, request } = fixture(t);
  const manual = path.join(root, "base64");
  fs.cpSync(path.resolve(import.meta.dir, "../store/base64"), manual, { recursive: true });
  const changes: [string, ((dir: string) => void) | null][] = [
    ["base64", null],
    ["url-tools", (dir) => fs.appendFileSync(path.join(dir, "src/encode.tsx"), "\n")],
    ["random-color", (dir) => fs.mkdirSync(path.join(dir, "my-data"))],
    ["unix-timestamp", (dir) => fs.writeFileSync(path.join(dir, ".hidden"), "payload")],
    ["number-formatter", (dir) => fs.unlinkSync(path.join(dir, "LICENSE"))],
  ];
  for (const [id, change] of changes) {
    const dir = path.join(root, id);
    if (change) {
      assert.ok(request("install", id).message);
      change(dir);
    }
    const item = request().items.find((entry) => entry.id === id);
    assert.ok(item?.installed && !item.managed);
    assert.ok(request("uninstall", id).error);
    assert.ok(request("install", id).error);
    assert.ok(fs.existsSync(dir));
  }
});

test("refuses symlinks in the root, destination, receipt or any installed subtree", (t) => {
  const { root, dir, request } = fixture(t);
  const outside = path.join(dir, "outside");
  fs.mkdirSync(outside);
  fs.symlinkSync(outside, root);
  assert.ok(request("install", "base64").error);
  assert.ok(store(path.join(root, "subdir"), { op: "install", id: "base64" }).error);
  fs.unlinkSync(root);
  fs.mkdirSync(root);
  fs.symlinkSync(outside, path.join(root, "base64"));
  assert.ok(request("install", "base64").error);
  assert.ok(request("uninstall", "base64").error);
  for (const [id, file] of [["url-tools", "src"], ["number-formatter", ".bloodcast-install"], ["unix-timestamp", "src/utils.ts"]] as const) {
    assert.ok(request("install", id).message);
    const target = path.join(root, id, file);
    fs.rmSync(target, { recursive: true });
    fs.symlinkSync(outside, target);
    assert.ok(request("uninstall", id).error);
    assert.ok(fs.lstatSync(target).isSymbolicLink());
  }
  assert.deepEqual(fs.readdirSync(outside), []);
});

test("unreviewed payloads fail closed and copied receipts do not transfer ownership", (t) => {
  const { root, dir, request } = fixture(t);
  const files = path.join(dir, "bundle");
  fs.cpSync(path.resolve(import.meta.dir, "../store"), path.join(files, "store"), { recursive: true });
  const isolated = { store: (root: string, request: { op: string; id: string }) => store(root, request, path.join(files, "store")) };
  const source = path.join(files, "store/base64/src/encode.tsx");
  fs.appendFileSync(source, "\n");
  assert.ok(isolated.store(root, { op: "install", id: "base64" }).error);
  assert.equal(fs.existsSync(root), false);
  fs.unlinkSync(source);
  fs.symlinkSync(path.resolve(import.meta.dir, "../store/base64/src/encode.tsx"), source);
  assert.ok(isolated.store(root, { op: "install", id: "base64" }).error);
  assert.equal(fs.existsSync(root), false);
  assert.ok(request("install", "base64").message);
  const copy = path.join(dir, "copy");
  fs.cpSync(root, copy, { recursive: true });
  assert.ok(store(copy, { op: "uninstall", id: "base64" }).error);
  assert.ok(fs.existsSync(path.join(copy, "base64")));
});

test("the runtime loads all twelve installed commands; uninstall preserves UUID history", {
  timeout: 60000, skip: bridge.clipboard.skip,
}, async (t) => {
  const { dir, root, state, request } = fixture(t);
  const all = request().items;
  for (const item of all) assert.ok(request("install", item.id).message);
  const { clipboard } = bridge;
  const read = () => clipboard.read();
  const write = (value: string) => clipboard.write(value);
  const host = spawn(bridge.command, bridge.args(root, state), {
    env: { ...process.env, ...clipboard.env(dir) },
  });
  t.after(() => bridge.clean(dir, host));
  const lines = bridge.linesOf(host);
  async function send(command: { op: string; id?: string; [key: string]: unknown }, ready: (reply: bridge.Reply) => unknown = () => true) {
    host.stdin.write(`${JSON.stringify(command)}\n`);
    for (;;) {
      const { value = "" } = await lines.next();
      const response = bridge.parse(value);
      assert.ok(!response.error, `${command.op} ${command.id ?? ""}: ${response.error}`);
      if (ready(response)) return response;
    }
  }
  const run = (id: string, ready?: (reply: bridge.Reply) => unknown) => send({ op: "run", id, args: {} }, ready);
  const search = (text: string) => send({ op: "search", text });
  const copy = (action = 0) => send({ op: "action", index: 0, action }, (event) => event.done);
  const catalog = await send({ op: "list" });
  assert.equal(catalog.items.length, 25);

  await run("http-status-codes/index");
  assert.equal((await search("not found")).items[0].title, "404");
  await copy(1);
  assert.equal(read(), "404");

  await run("base64/encode");
  assert.equal(read(), "NDA0");
  await run("base64/decode");
  assert.equal(read(), "404");
  await run("base64/index", (event) => event.items?.[0]?.subtitle === "NDA0");
  assert.equal((await search("Hello")).items[0].subtitle, "SGVsbG8=");
  await copy();
  assert.equal(read(), "SGVsbG8=");

  await run("px-to-rem-converter/index");
  assert.equal((await search("32")).items[0].title, "2rem");
  await copy();
  assert.equal(read(), "2rem");
  await run("number-formatter/format-number");
  const formatted = await search("123456");
  assert.equal(formatted.items[0].subtitle, "Grouped Number");
  await copy();
  assert.equal(read(), new Intl.NumberFormat().format(123456));

  await run("random-color/random-color");
  assert.match(read(), /^#[\da-f]{6}$/);
  await run("unix-timestamp/current-timestamp");
  assert.ok(Math.abs(Number(read()) - Date.now() / 1000) < 5);
  write("tæt /?");
  await run("url-tools/encode");
  assert.equal(read(), "t%C3%A6t%20%2F%3F");
  await run("url-tools/decode");
  assert.equal(read(), "tæt /?");

  await run("uuid-generator/generate");
  const uuid = read();
  assert.match(uuid, /^[\da-f]{8}-[\da-f]{4}-4[\da-f]{3}-[89ab][\da-f]{3}-[\da-f]{12}$/);
  assert.ok(request("uninstall", "uuid-generator").message);
  assert.ok(request("install", "uuid-generator").message);
  const history = await run("uuid-generator/viewHistory", (event) => event.items?.length);
  assert.equal(history.items[0].title, uuid);
  await send({ op: "close" });
  for (const item of all) assert.ok(request("uninstall", item.id).message);
  assert.deepEqual((await send({ op: "list" })).items, []);
});
