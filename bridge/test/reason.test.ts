import assert from "node:assert/strict";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { reason } from "../src/reason.ts";

test("an error reads as its author wrote it", () => {
  for (const text of [
    "Could not find ffmpeg. Install it with brew install ffmpeg", "API rate limit reached",
    "Use /help or /quit", "Pick 24/7 and/or 1/2", "Kunne ikke gemme “Købmand”", "Invalid token provided", "Cannot read properties of undefined (reading 'map')",
  ]) assert.equal(reason(new Error(text)), text);
  assert.equal(reason("just text"), "just text");
  assert.equal(reason({ message: "from elsewhere" }), "from elsewhere");
  for (const nothing of [undefined, null, 12, {}, new Error(""), new Error("\n\t"), new Error("…")]) assert.equal(reason(nothing), undefined);
});

test("file paths become the name of the file", () => {
  for (const [text, shown] of [
    ["ENOENT: no such file or directory, open '/Users/lasse/Library/Application Support/Tool/config.json'", "ENOENT: no such file or directory, open 'config.json'"],
    ["Missing config file /Users/lasse/Library/Application Support/Tool/config.json", "Missing config file config.json"],
    [String.raw`Can't read C:\Users\Lasse V\AppData\tool.ini now`, "Can't read tool.ini now"],
    ["Nothing in ~/Documents/Work/ yet", "Nothing in a folder yet"],
    ["Bad module file:///opt/tool/index.js", "Bad module index.js"],
    [`Lost ${path.join(os.homedir(), "x", "y.txt")}`, "Lost y.txt"],
  ] as const) assert.equal(reason(new Error(text)), shown);
});

test("stack traces, colours and long texts are cut", () => {
  const { stack = "" } = new Error("It broke");
  assert.equal(reason(stack), "Error: It broke");
  assert.equal(reason(new Error("\u001b[31mred\u001b[0m alert\u202e")), "red alert");
  const long = reason(new Error("word ".repeat(200))) ?? "";
  assert.ok(long.length <= 141 && long.endsWith("word…"));
  assert.ok((reason(new Error("x ".repeat(50_000) + "/a ".repeat(50_000))) ?? "").length <= 141);
});

test("secrets never show", () => {
  for (const [text, shown] of [
    ["GET https://lasse:pw@api.example.com/v1/bot123:abc/send?token=abcdef failed", "GET api.example.com failed"],
    ["Rejected Bearer abcdefghijkl.mnop", "Rejected Bearer •••"],
    ["Wrong token a1b2c3d4e5 here", "Wrong token ••• here"],
    ["Bad api_key=12345 for you", "Bad api_key=••• for you"],
    ['{"password": "a b c"}', '{"password": •••}'],
    ["Wrong key sk-proj-abcdefghijklmnop", "Wrong key •••"],
    ["Wrong key 9f86d081884c7d659a2feaa0c55ad015", "Wrong key •••"],
  ] as const) assert.equal(reason(new Error(text)), shown);
  assert.equal(reason(new Error("hunter2 was refused"), ["hunter2", ""]), "••• was refused");
  const failed = Object.assign(new Error("Command failed: curl -u me:hunter2 example.com\ncurl: (6) Could not resolve host"), { cmd: "curl -u me:hunter2 example.com" });
  assert.equal(reason(failed), "Command failed: curl: (6) Could not resolve host");
});
