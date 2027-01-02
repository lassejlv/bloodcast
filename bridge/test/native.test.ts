import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test, { type TestContext } from "node:test";
import { pathToFileURL } from "node:url";
import * as Context from "effect/Context";
import * as Effect from "effect/Effect";
import { makeBoundary } from "../src/boundary.ts";
import { getDefaultApplication, getSelectedFinderItems } from "../src/native.ts";
import { type Finished, Processes } from "../src/processes.ts";
import { services } from "./effects.ts";

/** Answers for the programs of the system, so nothing asks for permission or reads a real window. */
function programs(answer: (program: string, args: ReadonlyArray<string>, input: unknown) => Partial<Finished>) {
  const run: Processes["Service"]["run"] = (program, args, { input }) =>
    Effect.sync(() => ({ code: 0, output: "", errors: "", cutShort: false, ...answer(program, args, input) }));
  return makeBoundary(Context.add(services, Processes, { run }));
}

const front = (path: string, bundleId = "") => ({ name: "Files", localizedName: "Files", path, bundleId, handle: "42" });

test("selected files come from the Finder or File Explorer, and only when that's in front", async () => {
  const mac = process.platform === "darwin";
  const files = mac ? ["/tmp/a b.txt", "/tmp/æ.txt"] : ["C:\\a b.txt", "C:\\æ.txt"];
  const asked: unknown[] = [];
  const { promise } = programs((_, args, input) => {
    asked.push(mac ? args[1] : input);
    return { output: mac ? JSON.stringify(files.map((file) => pathToFileURL(file).href)) : files.map((file) => `${file}\r\n`).join("") };
  });
  const message = (error: unknown) => error instanceof Error ? error.message : "";
  if (process.platform === "linux") {
    await assert.rejects(promise(getSelectedFinderItems(front("/usr/bin/nautilus"))), (error) => /Linux/.test(message(error)));
    return;
  }
  const finder = mac ? front("/System/Library/CoreServices/Finder.app", "com.apple.finder") : front("C:\\Windows\\explorer.exe");
  assert.deepEqual(await promise(getSelectedFinderItems(finder)), files.map((path) => ({ path })));
  assert.deepEqual(asked, [mac ? "JavaScript" : "42"]);
  for (const other of [front("/Applications/Notes.app", "com.apple.Notes"), undefined]) {
    await assert.rejects(promise(getSelectedFinderItems(other)), (error) => /frontmost/.test(message(error)));
  }
  assert.equal(asked.length, 1);
});

test("a refused permission says where to allow it", { skip: process.platform !== "darwin" }, async () => {
  const { promise } = programs(() => ({ code: 1, errors: "execution error: Error: Not authorized to send Apple events to Finder. (-1743)" }));
  await assert.rejects(promise(getSelectedFinderItems(front("", "com.apple.finder"))), /Privacy & Security → Automation/);
});

test("the default application on Linux comes from its desktop entry", { skip: process.platform !== "linux" }, async (t: TestContext) => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "cuebar-data-"));
  const before = process.env.XDG_DATA_HOME;
  process.env.XDG_DATA_HOME = dir;
  t.after(() => {
    if (before === undefined) delete process.env.XDG_DATA_HOME;
    else process.env.XDG_DATA_HOME = before;
    fs.rmSync(dir, { recursive: true, force: true });
  });
  fs.mkdirSync(path.join(dir, "applications"));
  const entry = path.join(dir, "applications", "org.test.Editor.desktop");
  fs.writeFileSync(entry, "[Desktop Entry]\nName=Editor\nExec=editor %f\n");
  const { promise } = programs((_, [, kind, value]) => ({
    output: kind === "filetype" ? "text/plain\n" : value === "text/plain" || value === "x-scheme-handler/https" ? "org.test.Editor.desktop\n" : "",
  }));
  const app = { name: "Editor", localizedName: "Editor", path: entry, bundleId: "org.test.Editor" };
  assert.deepEqual(await promise(getDefaultApplication("/tmp/a.txt")), app);
  assert.deepEqual(await promise(getDefaultApplication("https://example.com")), app);
  await assert.rejects(promise(getDefaultApplication("mailto:a@example.com")), /No application/);
});

test("getApplications skips application folders that don't exist", {
  skip: process.platform !== "darwin", timeout: 20000,
}, (t) => {
  // #given
  const home = fs.mkdtempSync(path.join(os.tmpdir(), "cuebar-home-"));
  t.after(() => fs.rmSync(home, { recursive: true, force: true }));
  // the home folder is read once at startup, so ask a fresh process without ~/Applications
  const script = `const { boundary } = require(${JSON.stringify(path.join(import.meta.dir, "effects.ts"))});
    const { getApplications } = require(${JSON.stringify(path.join(import.meta.dir, "../src/native.ts"))});
    boundary.promise(getApplications()).then((apps) => process.stdout.write(JSON.stringify(apps.map((app) => app.bundleId))))`;

  // #when
  const ids = JSON.parse(execFileSync(process.execPath, ["-e", script], { env: { ...process.env, HOME: home }, encoding: "utf8" }));

  // #then
  assert.ok(ids.includes("com.apple.TextEdit"));
});
