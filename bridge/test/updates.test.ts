import assert from "node:assert/strict";
import { execFileSync, spawn } from "node:child_process";
import { createHash } from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test, { type TestContext } from "node:test";
import * as Effect from "effect/Effect";
import { runnable } from "../src/receipts.ts";
import * as bridge from "./bridge.ts";
import { boundary, releases } from "./effects.ts";
import { type ZipEntry, mocked, zip } from "./zip.ts";

const windows = process.platform === "win32";
const first = "a".repeat(40);
const second = "b".repeat(40);
const commands = [
  { name: "save", title: "Save", mode: "no-view" },
  { name: "tell", title: "Tell", mode: "no-view" },
];
const listing = (commit = first, changes: object = {}) => ({
  name: "sample", title: "Sample", description: "Writes files", status: "active", access: "public",
  author: { handle: "author" }, commands, commit_sha: commit, download_url: "https://extensions.raycast-releases.com/sample",
  store_url: "https://www.raycast.com/author/sample",
  source_url: `https://github.com/raycast/extensions/tree/${commit}/extensions/sample/`, ...changes,
});

const command = (body: string) => `
  const fs = require("node:fs"), path = require("node:path");
  const { execFileSync } = require("node:child_process");
  const { LocalStorage, environment, showHUD } = require("@raycast/api");
  module.exports.default = async () => { ${body} };`;
const manifest = (list: ReadonlyArray<object>) => JSON.stringify({ name: "sample", title: "Sample", commands: list });
/** A release with a command that writes into its own folder, and one that says which version it is. */
const release = (version: string, ...extra: ZipEntry[]): ZipEntry[] => [
  ["sample/package.json", manifest(commands)],
  ["sample/save.js", command(`
    fs.writeFileSync(path.join(environment.assetsPath, "history.json"), "[1]");
    fs.writeFileSync(path.join(environment.assetsPath, "new.json"), "{}");
    fs.mkdirSync(path.join(__dirname, "cache"), { recursive: true });
    fs.writeFileSync(path.join(__dirname, "cache/results.json"), "{}");
    await LocalStorage.setItem("kept", "yes");
    await showHUD("saved");`)],
  ["sample/tell.js", command(`await showHUD("${version} " + await LocalStorage.getItem("kept"));`)],
  ["sample/assets/history.json", "[]"],
  ["sample/node_modules/utility/index.js", "module.exports = 1;"],
  ...extra,
];

function fixture(t: TestContext) {
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), "updates-"));
  const root = path.join(dir, "extensions");
  const extension = path.join(root, "sample");
  t.after(() => bridge.clean(dir));
  const fetch = t.mock.method(globalThis, "fetch", mocked(async () => new Response(zip(release("one")))));
  const offer = (entries: ReadonlyArray<ZipEntry>) => fetch.mock.mockImplementation(mocked(async () => new Response(zip(entries))));
  const runs = () => boundary.sync(runnable(extension, "sample"));
  /** What a command says at the end, through a real host. */
  async function say(name: string): Promise<string> {
    const host = spawn(bridge.command, bridge.args(root, path.join(dir, "state")), { stdio: ["pipe", "pipe", "inherit"] });
    const lines = bridge.linesOf(host);
    host.stdin.write(`${JSON.stringify({ op: "run", id: `sample/${name}` })}\n`);
    const { message, error } = bridge.parse((await lines.next()).value ?? "");
    await bridge.stop(host);
    return error ?? message;
  }
  return { dir, root, extension, fetch, offer, runs, say };
}

/** Puts a release in place the way Bloodcast and Cuebar 0.6.0 did: private files, and one hash of everything. */
function installEarlier(extension: string, entries: ReadonlyArray<ZipEntry>, commit = first) {
  fs.mkdirSync(extension, { recursive: true });
  for (const [name, content] of entries) {
    const file = path.join(extension, name.slice("sample/".length));
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(file, content, { mode: 0o600 });
  }
  const item = {
    id: "sample", title: "Sample", subtitle: "Writes files", author: "author", source: listing(commit).source_url,
    storeUrl: "https://www.raycast.com/author/sample", commands: ["Save", "Tell"], icon: "",
  };
  const { dev, ino } = fs.lstatSync(extension, { bigint: true });
  const digest = createHash("sha256").update(JSON.stringify([item, String(dev), String(ino)]));
  const visit = (folder: string, depth: number) => {
    for (const name of fs.readdirSync(folder).sort()) {
      const file = path.join(folder, name);
      if (fs.statSync(file).isDirectory()) {
        digest.update(JSON.stringify([depth, name, "directory"]));
        visit(file, depth + 1);
      } else {
        const data = fs.readFileSync(file);
        digest.update(JSON.stringify([depth, name, data.length])).update(data);
      }
    }
  };
  visit(extension, 0);
  fs.writeFileSync(path.join(extension, ".bloodcast-release"), JSON.stringify({ item, digest: digest.digest("hex") }), { mode: 0o600 });
}

test("an extension that writes into its own folder keeps running", { timeout: 20000 }, async (t) => {
  const { root, say } = fixture(t);
  assert.ok((await releases.install(root, listing())).message);
  assert.equal(await say("save"), "saved");
  assert.equal(await say("save"), "saved");
  assert.equal(await say("tell"), "one yes");
  const [item] = releases.installed(root);
  assert.equal(item?.title, "Sample");
  assert.equal(item?.changed, undefined);
  // What it wrote isn't part of the release, so nothing deletes the folder without the Trash.
  assert.equal(item?.managed, false);
});

test("changed, removed and added code stops a release, and putting it back starts it again", async (t) => {
  const { root, extension, offer, runs } = fixture(t);
  offer(release("one", ["sample/assets/helper", "#!/bin/sh\necho help\n"], ["sample/assets/tool.py", "print(1)"],
    ["sample/assets/picture.png", "pixels"], ["sample/lib/index.js", "module.exports = 1;"]));
  assert.ok((await releases.install(root, listing())).message);
  assert.ok(runs());
  for (const name of ["save.js", "package.json", "node_modules/utility/index.js", "assets/helper", "assets/tool.py"]) {
    const file = path.join(extension, name);
    const original = fs.readFileSync(file);
    fs.appendFileSync(file, " ");
    assert.equal(runs(), false, name);
    assert.equal(releases.installed(root)[0]?.changed, true);
    fs.unlinkSync(file);
    assert.equal(runs(), false, name);
    fs.writeFileSync(file, original);
    assert.ok(runs(), name);
  }
  for (const name of ["save.ts", "save", "lib.js", "node_modules/utility/package.json", "node_modules/other/index.cjs", "tsconfig.json", "bunfig.toml"]) {
    const file = path.join(extension, name);
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(file, "{}");
    assert.equal(runs(), false, name);
    fs.unlinkSync(file);
    assert.ok(runs(), name);
  }
  for (const name of [".DS_Store", "log.txt", "cache/entry", "assets/downloaded.js"]) {
    const file = path.join(extension, name);
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(file, "#!");
    assert.ok(runs(), name);
  }
  fs.writeFileSync(path.join(extension, "assets/picture.png"), "other pixels");
  assert.ok(runs());
  if (windows) return;
  const assets = path.join(extension, "assets");
  fs.renameSync(assets, path.join(root, "moved"));
  fs.symlinkSync(path.join(root, "moved"), assets);
  assert.equal(runs(), false);
});

test("helpers can start, and nothing else gets permission to run", { skip: windows, timeout: 20000 }, async (t) => {
  const { dir, root, extension, offer, say } = fixture(t);
  const helpers: ZipEntry[] = [["sample/assets/helper", "#!/bin/sh\necho helped\n"]];
  const libraries: ZipEntry[] = [];
  // A program of this system, when there is a compiler to make one.
  const source = path.join(dir, "program.c");
  const build = (name: string, ...options: string[]) => {
    execFileSync("cc", [source, "-o", path.join(dir, name), ...options], { stdio: "ignore" });
    return fs.readFileSync(path.join(dir, name));
  };
  fs.writeFileSync(source, "#include <stdio.h>\nint main(void) { puts(\"compiled\"); return 0; }\n");
  let compiled = true;
  try {
    helpers.push(["sample/assets/compiled_raycast_swift/Tool", build("tool")]);
    libraries.push(["sample/assets/tool.dylib", build("tool.dylib", "-shared", "-fPIC")], ["sample/assets/tool.node", build("tool.node", "-shared", "-fPIC")]);
  } catch {
    compiled = false;
  }
  const run = (name: string) => `execFileSync(path.join(environment.assetsPath, "${name}")).toString().trim()`;
  const entries = release("one", ...helpers, ...libraries, ["sample/assets/marked.txt", "text", 0o100755], ["sample/node_modules/utility/cli.js", "#!/usr/bin/env node\n"])
    .map((entry): ZipEntry => entry[0] === "sample/tell.js"
      ? [entry[0], command(`await showHUD(${run("helper")}${compiled ? ` + " " + ${run("compiled_raycast_swift/Tool")}` : ""});`)] : entry);
  const verify = async () => {
    for (const [name] of entries) {
      const mode = fs.statSync(path.join(root, name)).mode & 0o777;
      assert.equal(mode, helpers.some(([helper]) => helper === name) ? 0o700 : 0o600, name);
    }
    assert.equal(await say("tell"), compiled ? "helped compiled" : "helped");
  };
  offer(entries);
  assert.ok((await releases.install(root, listing())).message);
  await verify();
  // A copy from an earlier version gets the same the first time it runs.
  fs.rmSync(extension, { recursive: true });
  installEarlier(extension, entries);
  assert.equal(await say("save"), "saved");
  await verify();
});

test("a failed install says why", async (t) => {
  const { root, fetch, offer } = fixture(t);
  const reason = async (entries: ReadonlyArray<ZipEntry>) => {
    offer(entries);
    return (await releases.install(root, listing())).error ?? "";
  };
  assert.match(await reason(release("one", ["sample/assets/large", Buffer.alloc(17 * 1024 * 1024)])), /too large.*16 MB/);
  const big = Buffer.alloc(15 * 1024 * 1024);
  assert.match(await reason(release("one", ...[1, 2, 3, 4, 5].map((i): ZipEntry => [`sample/assets/${i}`, big]))), /too large.*64 MB/);
  assert.match(await reason(release("one", ...Array.from({ length: 2100 }, (_, i): ZipEntry => [`sample/data/${i}`, ""]))), /too many files.*2,048/);
  assert.match(await reason([["sample/package.json", manifest([{ name: "ask", mode: "tool" }])], ["sample/ask.js", "1"]]), /can’t run any/);
  assert.match(await reason(release("one", ["sample/../outside", "x"])), /damaged or unsafe/);
  fetch.mock.mockImplementation(mocked(async () => new Response("x", { headers: { "Content-Length": `${25 * 1024 * 1024}` } })));
  assert.match((await releases.install(root, listing())).error ?? "", /too large.*24 MB/);
  fetch.mock.mockImplementation(mocked(async () => new Response(null, { status: 403 })));
  assert.match((await releases.install(root, listing())).error ?? "", /Download failed/);
  assert.equal(fs.existsSync(root), false);
});

test("an extension with only menu bar commands installs where those work", { timeout: 20000 }, async (t) => {
  const { dir, root, offer } = fixture(t);
  const bar = [{ name: "bar", title: "Clock", mode: "menu-bar" }];
  offer([["sample/package.json", manifest(bar)], ["sample/bar.js", `
    const { jsx } = require("react/jsx-runtime");
    const { MenuBarExtra } = require("@raycast/api");
    module.exports.default = () => jsx(MenuBarExtra, { title: "Noon" });`]]);
  const result = await releases.install(root, listing(first, { commands: bar }));
  if (process.platform === "linux") return assert.match(result.error ?? "", /can’t run any/);
  assert.ok(result.message, result.error);
  assert.deepEqual(releases.installed(root)[0]?.commands, ["Clock"]);
  const host = spawn(bridge.command, bridge.args(root, path.join(dir, "state")), { stdio: ["pipe", "pipe", "inherit"] });
  const lines = bridge.linesOf(host);
  host.stdin.write(`${JSON.stringify({ op: "run", id: "sample/bar" })}\n`);
  for (;;) {
    const { value, done } = await lines.next();
    assert.ok(!done, "host stopped");
    const reply = bridge.parse(value);
    if (reply.topic !== "bar") continue;
    assert.equal(JSON.parse(reply.view).title, "Noon");
    break;
  }
  await bridge.stop(host);
});

test("an update replaces the code in place and keeps storage", { timeout: 20000 }, async (t) => {
  const { root, extension, offer, say } = fixture(t);
  assert.ok((await releases.install(root, listing())).message);
  await say("save");
  offer(release("two"));
  let quits = 0;
  const result = await releases.update(root, listing(second), Effect.sync(() => {
    quits++;
    assert.match(fs.readFileSync(path.join(extension, "tell.js"), "utf8"), /one/);
  }));
  assert.equal(result.message, "Updated Sample.", result.error);
  assert.equal(quits, 1);
  assert.equal(await say("tell"), "two yes");
  assert.equal(releases.installed(root)[0]?.source, listing(second).source_url);
  assert.deepEqual(fs.readdirSync(root), ["sample"]);
  // Like in Raycast, the folder starts fresh. What should last belongs in storage.
  assert.equal(fs.existsSync(path.join(extension, "cache")), false);
});

test("copies from Bloodcast and Cuebar 0.6.0 run, may write to their folder from then on, and update", { timeout: 30000 }, async (t) => {
  const { root, extension, offer, say, runs } = fixture(t);
  installEarlier(extension, release("old"));
  assert.ok(releases.installed(root)[0]?.managed);
  assert.equal(await say("save"), "saved");
  assert.equal(await say("tell"), "old yes");
  fs.appendFileSync(path.join(extension, "tell.js"), " ");
  assert.equal(runs(), false);
  offer(release("new"));
  assert.ok((await releases.update(root, listing(second))).message);
  assert.equal(await say("tell"), "new yes");

  // One that never ran on this version, and one that an earlier version had already stopped.
  for (const change of [() => {}, () => fs.writeFileSync(path.join(extension, "assets/written.json"), "{}")]) {
    fs.rmSync(extension, { recursive: true });
    installEarlier(extension, release("old"));
    change();
    assert.ok((await releases.update(root, listing(second))).message);
    assert.equal(await say("tell"), "new yes");
    assert.ok(releases.installed(root)[0]?.managed);
  }
});

test("the installed version still works after an update that fails", { timeout: 30000 }, async (t) => {
  const { root, extension, fetch, offer, runs, say } = fixture(t);
  installEarlier(extension, release("old"));
  const fails = async (changes: object, expected: RegExp, quit = Effect.void) => {
    assert.match((await releases.update(root, listing(second, changes), quit)).error ?? "", expected);
    assert.deepEqual(fs.readdirSync(root), ["sample"]);
    assert.ok(runs());
  };
  const before = fetch.mock.callCount();
  await fails({ store_url: "https://www.raycast.com/other/sample" }, /another publisher/);
  await fails({ kill_listed_at: "today" }, /not available/);
  assert.equal(fetch.mock.callCount(), before);
  await fails({ download_url: "https://example.invalid/sample" }, /Download failed/);
  offer(release("new").slice(1));
  await fails({}, /damaged or unsafe/);
  offer(release("new", ["sample/assets/large", Buffer.alloc(17 * 1024 * 1024)]));
  await fails({}, /too large/);
  offer(release("new"));
  // The new version is ready, and goes missing right before it's moved into place.
  await fails({}, /installed version hasn’t changed/, Effect.sync(() => {
    for (const name of fs.readdirSync(root)) if (name.startsWith(".release-")) fs.rmSync(path.join(root, name), { recursive: true });
  }));
  assert.equal(await say("tell"), "old undefined");
});

test("an update that was cut off is undone or finished at the next start", { timeout: 20000 }, async (t) => {
  const { root, extension, say } = fixture(t);
  installEarlier(extension, release("old"));
  fs.renameSync(extension, path.join(root, ".update-sample"));
  assert.equal(await say("tell"), "old undefined");
  assert.deepEqual(fs.readdirSync(root), ["sample"]);
  fs.cpSync(extension, path.join(root, ".update-sample"), { recursive: true });
  releases.recover(root);
  assert.deepEqual(fs.readdirSync(root), ["sample"]);
  assert.equal(await say("tell"), "old undefined");
});

test("only Store copies can be updated", async (t) => {
  const { root, extension, fetch } = fixture(t);
  assert.ok((await releases.update(root, listing())).error);
  fs.mkdirSync(extension, { recursive: true });
  fs.writeFileSync(path.join(extension, "package.json"), "{}");
  assert.ok((await releases.update(root, listing())).error);
  assert.deepEqual(fs.readdirSync(extension), ["package.json"]);
  assert.equal(fetch.mock.callCount(), 0);
});

// A compiled bridge can't load the stand-in for the network.
test("the host ends an extension's running commands for an update", { skip: Boolean(process.env.BRIDGE), timeout: 30000 }, async (t) => {
  const { dir, root, extension, say } = fixture(t);
  const pid = path.join(dir, "pid");
  const waiting = [...commands, { name: "wait", title: "Wait", mode: "no-view" }];
  const entries = (version: string): ZipEntry[] => [
    ...release(version).slice(1), ["sample/package.json", manifest(waiting)],
    ["sample/wait.js", command(`fs.writeFileSync(process.env.PID_FILE, String(process.pid)); await new Promise((done) => setTimeout(done, 60000));`)],
  ];
  installEarlier(extension, entries("old"));
  const archive = path.join(dir, "release.zip");
  fs.writeFileSync(archive, zip(entries("new")));
  const network = path.join(dir, "network.ts");
  fs.writeFileSync(network, `
    globalThis.fetch = async (url) => String(url) === "https://backend.raycast.com/api/v1/extensions/author/sample"
      ? Response.json(${JSON.stringify(listing(second))})
      : new Response(Bun.file(${JSON.stringify(archive)}));`);
  const host = spawn(bridge.command, ["--preload", network, ...bridge.args(root, path.join(dir, "state"))], {
    env: { ...process.env, PID_FILE: pid }, stdio: ["pipe", "pipe", "inherit"],
  });
  t.after(() => bridge.stop(host));
  const lines = bridge.linesOf(host);
  const send = async (request: object, topic: string) => {
    host.stdin.write(`${JSON.stringify(request)}\n`);
    for (;;) {
      const { value, done } = await lines.next();
      assert.ok(!done, "host stopped");
      const reply = bridge.parse(value);
      if (reply.topic === topic) return reply;
    }
  };
  assert.deepEqual((await send({ op: "updates" }, "updates")).items, [{ id: "sample" }]);
  host.stdin.write(`${JSON.stringify({ op: "refresh", id: "sample/wait", user: true })}\n`);
  while (!fs.existsSync(pid) || !fs.readFileSync(pid, "utf8")) await new Promise((resolve) => setTimeout(resolve, 20));
  const running = Number(fs.readFileSync(pid, "utf8"));
  const alive = () => {
    try {
      return process.kill(running, 0);
    } catch {
      return false;
    }
  };
  assert.ok(alive());
  const result = await send({ op: "remote-update", id: "sample" }, "release");
  assert.equal(result.message, "Updated Sample.", result.error);
  // Its end takes a moment to show. By itself the command would go on for a minute.
  while (alive()) await new Promise((resolve) => setTimeout(resolve, 20));
  assert.deepEqual((await send({ op: "updates" }, "updates")).items, []);
  assert.deepEqual(fs.readdirSync(root), ["sample"]);
  assert.equal(await say("tell"), "new undefined");
});
