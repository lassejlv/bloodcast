const assert = require("node:assert/strict");
const { execFileSync } = require("node:child_process");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const test = require("node:test");

test("getApplications skips application folders that don't exist", {
  skip: process.platform !== "darwin", timeout: 20000,
}, (t) => {
  // #given
  const home = fs.mkdtempSync(path.join(os.tmpdir(), "bloodcast-home-"));
  t.after(() => fs.rmSync(home, { recursive: true, force: true }));
  // the home folder is read once at startup, so ask a fresh process without ~/Applications
  const script = `require(${JSON.stringify(path.join(__dirname, "../src/native.cjs"))}).getApplications()
    .then((apps) => process.stdout.write(JSON.stringify(apps.map((app) => app.bundleId))))`;

  // #when
  const ids = JSON.parse(execFileSync(process.execPath, ["-e", script], { env: { ...process.env, HOME: home }, encoding: "utf8" }));

  // #then
  assert.ok(ids.includes("com.apple.TextEdit"));
});
