import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";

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
