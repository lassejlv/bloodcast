import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { createHash } from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test, { type TestContext } from "node:test";
import * as bridge from "./bridge.ts";
import { crc32, deflateRawSync } from "node:zlib";
import { releases } from "./effects.ts";

type ZipEntry = readonly [file: string, content: string | Buffer, mode?: number];

function zip(entries: ReadonlyArray<ZipEntry>) {
  const files: Buffer[] = [];
  const table: Buffer[] = [];
  let offset = 0;
  for (const [file, content, mode = 0o100644] of entries) {
    const name = Buffer.from(file);
    const bytes = typeof content === "string" ? Buffer.from(content) : content;
    const compressed = deflateRawSync(bytes);
    const header = Buffer.alloc(30);
    header.writeUInt32LE(0x04034b50);
    header.writeUInt16LE(20, 4);
    header.writeUInt16LE(8, 8);
    header.writeUInt32LE(crc32(bytes), 14);
    header.writeUInt32LE(compressed.length, 18);
    header.writeUInt32LE(bytes.length, 22);
    header.writeUInt16LE(name.length, 26);
    const record = Buffer.alloc(46);
    record.writeUInt32LE(0x02014b50);
    record.writeUInt16LE(0x314, 4);
    header.copy(record, 6, 4);
    record.writeUInt32LE(mode * 65536, 38);
    record.writeUInt32LE(offset, 42);
    files.push(header, name, compressed);
    table.push(record, name);
    offset += header.length + name.length + compressed.length;
  }
  const end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50);
  end.writeUInt16LE(entries.length, 8);
  end.writeUInt16LE(entries.length, 10);
  end.writeUInt32LE(Buffer.concat(table).length, 12);
  end.writeUInt32LE(offset, 16);
  return Buffer.concat([...files, ...table, end]);
}

/** Bun's `fetch` also has a `preconnect`, which nothing here uses. */
const mocked = (answer: () => Promise<Response>) => Object.assign(answer, { preconnect() {} });

const commands = [
  { name: "words", title: "Generate Words", mode: "no-view" },
  { name: "browse", title: "Browse", mode: "view" },
];
const listing = {
  name: "sample", title: "Example", description: "Offline command", status: "active", access: "public",
  author: { handle: "Author" }, commands,
  download_url: "https://extensions.raycast-releases.com/example?test=not-for-display",
  store_url: "https://www.raycast.com/Author/sample?test=not-for-display",
  source_url: "https://github.com/raycast/extensions/tree/main/extensions/sample/",
};
const bundled: ZipEntry[] = [
  ["sample/package.json", JSON.stringify({ name: "sample", title: "Sample", icon: "icon.png", commands })],
  ["sample/assets/icon.png", "icon"],
  ["sample/node_modules/.raycast-shared-dependencies", "{}"],
  ["sample/node_modules/utility/index.js", 'module.exports = "Loaded";'],
  ["sample/words.js", `
    require("node:fs").writeFileSync(process.env.RUN_MARKER, "ran");
    const {showHUD}=require("@raycast/api");
    module.exports.default=async()=>showHUD(require("utility"));`],
  ["sample/browse.js", `
    const {jsx}=require("react/jsx-runtime");
    const {List}=require("@raycast/api");
    module.exports.default=()=>jsx(List,{children:jsx(List.Item,{title:"Item"})});`],
];

function fixture(t: TestContext) {
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), "releases-"));
  const root = path.join(dir, "extensions");
  const extension = path.join(root, "sample");
  t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
  const fetch = t.mock.method(globalThis, "fetch", mocked(async () => new Response(zip(bundled))));
  return { dir, root, extension, fetch };
}

test("installs a ZIP without evaluating it and runs both prebuilt modes through the host", { timeout: 10000 }, async (t) => {
  const { dir, root, extension, fetch } = fixture(t);
  const marker = path.join(dir, "marker");
  const state = path.join(dir, "state");
  const host = spawn(bridge.command, bridge.args(root, state),
    { env: { ...process.env, RUN_MARKER: marker } });
  t.after(() => host.stdin.end());
  const lines = bridge.linesOf(host);
  async function send(request: object) {
    host.stdin.write(`${JSON.stringify(request)}\n`);
    return bridge.parse((await lines.next()).value ?? "");
  }
  assert.deepEqual(releases.installed(root), []);
  const result = await releases.install(root, listing);
  assert.ok(result.message, result.error);
  assert.equal(fetch.mock.callCount(), 1);
  assert.ok((await releases.install(root, listing)).error);
  assert.equal(fetch.mock.callCount(), 1);
  const [item] = releases.installed(root);
  assert.ok(item?.installed && item.remote && item.managed);
  assert.equal(item.id, "sample");
  assert.equal(item.icon, path.join(extension, "assets/icon.png"));
  assert.deepEqual(item.commands, ["Generate Words", "Browse"]);
  assert.doesNotMatch(JSON.stringify(item), /not-for-display/);
  assert.doesNotMatch(fs.readFileSync(path.join(extension, ".bloodcast-release"), "utf8"), /not-for-display/);
  assert.deepEqual((await send({ op: "list" })).items.map((row: bridge.Reply) => row.id), ["sample/words", "sample/browse"]);
  assert.equal(fs.existsSync(marker), false);
  assert.equal((await send({ op: "run", id: "sample/words" })).message, "Loaded");
  assert.ok(fs.existsSync(marker));
  assert.equal((await send({ op: "run", id: "sample/browse" })).items[0].title, "Item");
  await send({ op: "close" });
  const file = path.join(extension, "words.js");
  const original = fs.readFileSync(file);
  fs.unlinkSync(marker);
  fs.appendFileSync(file, "\n");
  assert.ok((await send({ op: "run", id: "sample/words" })).error);
  assert.equal(fs.existsSync(marker), false);
  fs.writeFileSync(file, original);
  fs.writeFileSync(path.join(state, "sample/settings"), "keep");
  assert.ok(releases.uninstall(root, "sample").message);
  assert.equal(fs.readFileSync(path.join(state, "sample/settings"), "utf8"), "keep");
  assert.deepEqual(releases.installed(root), []);
  assert.deepEqual(fs.readdirSync(root), []);
});

test("validates destination, listing status and exact HTTPS download origin before network access", async (t) => {
  const { root, extension, fetch } = fixture(t);
  for (const change of [
    { name: "../sample" }, { name: ".." }, { name: "NUL" }, { name: "sample/other" },
    { access: "private" }, { status: "disabled" }, { kill_listed_at: "yesterday" },
    { download_url: "http://extensions.raycast-releases.com/bundle" },
    { download_url: "blob:https://extensions.raycast-releases.com/bundle" },
    { download_url: "https://extensions.raycast-releases.com.invalid/bundle" },
    { download_url: "https://extensions.raycast-releases.com:444/bundle" },
    { download_url: "https://user@extensions.raycast-releases.com/bundle" },
  ]) assert.ok((await releases.install(root, { ...listing, ...change })).error);
  assert.equal(fs.existsSync(root), false);
  fs.mkdirSync(extension, { recursive: true });
  assert.ok((await releases.install(root, listing)).error);
  assert.ok(releases.uninstall(root, listing.name).error);
  assert.ok(releases.uninstall(root, "../sample").error);
  assert.equal(fetch.mock.callCount(), 0);
  assert.deepEqual(fs.readdirSync(extension), []);
});

test("rejects oversized downloads, redirects and failures without returning the download URL", async (t) => {
  const { root, fetch } = fixture(t);
  for (const response of [
    () => new Response(null, { status: 302, headers: { location: "https://example.invalid" } }),
    () => new Response("test", { headers: { "Content-Length": `${512 * 1024 * 1024}` } }),
    () => new Response("not a zip"),
    () => { throw new Error(listing.download_url); },
  ]) {
    fetch.mock.mockImplementation(mocked(async () => response()));
    const result = await releases.install(root, listing);
    assert.equal(fetch.mock.calls.at(-1)?.arguments[1]?.redirect, "error");
    assert.ok(result.error);
    assert.doesNotMatch(result.error, /not-for-display/);
  }
  assert.equal(fs.existsSync(root), false);
});

test("invalid archive entries, unsupported commands and size bombs never reach the filesystem", async (t) => {
  const { root, fetch, dir } = fixture(t);
  const extras: ZipEntry[] = [
    ["sample/../escaped", "outside"], ["sample/../../escaped", "outside"],
    ["elsewhere/file", "other-root"], ["/sample/absolute", "absolute"],
    ["sample/link", "../../outside", 0o120777], ["sample/pipe", "", 0o010644],
    ["sample/assets\\file", "backslash"], ["sample/CON.txt", "device"],
    ["sample/invisible:other", "stream"], ["sample/.bloodcast-release", "fake"],
    ["sample/wordS.js", "case duplicate"], ["sample/package.json", "duplicate"],
    ["sample/assets", "file/directory conflict"], ["sample/end. ", "invalid suffix"],
    ["sample/large", Buffer.alloc(17 * 1024 * 1024)],
  ];
  for (const extra of extras) {
    fetch.mock.mockImplementation(mocked(async () => new Response(zip([...bundled, extra]))));
    assert.ok((await releases.install(root, listing)).error);
    assert.deepEqual(fs.readdirSync(dir), []);
  }
  const corrupt = zip(bundled);
  const sum = corrupt.indexOf(Buffer.from([0x50, 0x4b, 0x01, 0x02])) + 16;
  corrupt[sum] = (corrupt[sum] ?? 0) ^ 1;
  for (const data of [
    corrupt,
    zip(bundled.slice(0, 1)),
    zip([["sample/package.json", JSON.stringify({ name: "other", commands })], ...bundled.slice(1)]),
    zip([...bundled, ...Array.from({ length: 2049 }, (_, i): ZipEntry => [`sample/data/${i}`, ""])]),
  ]) {
    fetch.mock.mockImplementation(mocked(async () => new Response(data)));
    assert.ok((await releases.install(root, listing)).error);
    assert.deepEqual(fs.readdirSync(dir), []);
  }
});

test("never follows symlinks or replaces a destination created during download", async (t) => {
  const { dir, root, extension, fetch } = fixture(t);
  const outside = path.join(dir, "outside");
  fs.mkdirSync(outside);
  fs.symlinkSync(outside, root, "dir");
  assert.ok((await releases.install(path.join(root, "nested"), listing)).error);
  fs.unlinkSync(root);
  fs.mkdirSync(root);
  fs.symlinkSync(outside, extension, "dir");
  assert.ok((await releases.install(root, listing)).error);
  assert.ok(releases.uninstall(root, "sample").error);
  assert.equal(fetch.mock.callCount(), 0);
  fs.unlinkSync(extension);
  fetch.mock.mockImplementation(mocked(async () => {
    fs.mkdirSync(extension);
    fs.writeFileSync(path.join(extension, "mine"), "untouched");
    return new Response(zip(bundled));
  }));
  assert.ok((await releases.install(root, listing)).error);
  assert.deepEqual(fs.readdirSync(root), ["sample"]);
  assert.deepEqual(fs.readdirSync(extension), ["mine"]);
  assert.deepEqual(fs.readdirSync(outside), []);
});

test("hidden changes, receipt changes, copies and symlink substitutions invalidate ownership", async (t) => {
  const { dir, root, extension } = fixture(t);
  assert.ok((await releases.install(root, listing)).message);
  const copy = path.join(dir, "copy");
  fs.cpSync(root, copy, { recursive: true });
  assert.ok(releases.uninstall(copy, listing.name).error);
  for (const name of ["words.js", "node_modules/.raycast-shared-dependencies", ".bloodcast-release"]) {
    const target = path.join(extension, name);
    const original = fs.readFileSync(target);
    fs.appendFileSync(target, " ");
    assert.equal(releases.installed(root)[0]?.managed, false);
    assert.ok(releases.uninstall(root, listing.name).error);
    fs.writeFileSync(target, original);
  }
  const extra = path.join(extension, ".hidden");
  fs.writeFileSync(extra, "");
  assert.ok(releases.uninstall(root, "sample").error);
  fs.unlinkSync(extra);
  const icon = path.join(extension, "assets/icon.png");
  fs.unlinkSync(icon);
  fs.symlinkSync(path.join(copy, "sample/assets/icon.png"), icon);
  assert.ok(releases.uninstall(root, "sample").error);
  assert.equal(releases.installed(root)[0]?.icon, "");
  assert.ok(fs.lstatSync(icon).isSymbolicLink());
});

test("receipts written by earlier versions still hold", (t) => {
  const { root, extension } = fixture(t);
  const contents: [string, string][] = [["assets/icon.png", "icon"], ["package.json", "{}"], ["words.js", "code"]];
  fs.mkdirSync(path.join(extension, "assets"), { recursive: true });
  for (const [name, text] of contents) fs.writeFileSync(path.join(extension, name), text);
  // Installed copies are compared with this exact text, so neither its order nor its form can change.
  const item = `{"id":"sample","title":"Example","subtitle":"Offline command","author":"Author",` +
    `"source":"https://github.com/raycast/extensions","storeUrl":"https://www.raycast.com/Author/sample","commands":["Words"],"icon":"icon.png"}`;
  const { dev, ino } = fs.lstatSync(extension, { bigint: true });
  const digest = createHash("sha256").update(`[${item},"${dev}","${ino}"]`)
    .update(`[0,"assets","directory"]`).update(`[1,"icon.png",4]icon`).update(`[0,"package.json",2]{}`).update(`[0,"words.js",4]code`).digest("hex");
  fs.writeFileSync(path.join(extension, ".bloodcast-release"), `{"item":${item},"digest":"${digest}"}`);
  assert.deepEqual(releases.installed(root), [{
    ...JSON.parse(item), icon: path.join(extension, "assets/icon.png"), managed: true, installed: true, remote: true,
  }]);
  assert.ok(releases.uninstall(root, "sample").message);
});
