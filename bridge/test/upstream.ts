import assert from "node:assert/strict";
import { spawn, execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import * as bridge from "./bridge.ts";

const extensions = process.env.BRIDGE_UPSTREAM ?? "";
const enabled = extensions && process.platform === "linux" && process.env.DISPLAY;
test("pinned upstream commands with an isolated X11 clipboard", {
  skip: !enabled, timeout: 15000,
}, async (t) => {
  const state = fs.mkdtempSync(path.join(os.tmpdir(), "upstream-"));
  const child = spawn(bridge.command, bridge.args(extensions, state), {
    env: { ...process.env, WAYLAND_DISPLAY: "" },
  });
  const replies = bridge.linesOf(child);
  t.after(() => {
    child.stdin.end();
    fs.rmSync(state, { recursive: true, force: true });
  });
  async function send(request: object, ready: (reply: bridge.Reply) => unknown = () => true) {
    child.stdin.write(`${JSON.stringify(request)}\n`);
    for (;;) {
      const { value = "" } = await replies.next();
      const event = bridge.parse(value);
      assert.ok(!event.error, event.error);
      if (ready(event)) return event;
    }
  }
  const run = (id: string, args = {}) => ({ op: "run", id, args });
  const action = (action: number) => ({ op: "action", index: 0, action });
  const clipboard = () => execFileSync("xclip", ["-selection", "clipboard", "-out"], { encoding: "utf8" });

  const list = await send(run("http-status-codes/index"));
  assert.ok(list.items.length > 40);
  const search = await send({ op: "search", text: "not found" });
  assert.equal(search.items[0].title, "404");
  assert.equal(search.items[0].actions[1], "Copy Code");
  assert.equal((await send(action(1))).done, true);
  assert.equal(clipboard(), "404");

  const encoded = await send(run("base64/encode"));
  assert.equal(encoded.message, "Copied to clipboard");
  assert.equal(clipboard(), "NDA0");
  await send(run("base64/index"), ({ items }) => items?.some((item: bridge.Reply) => item.subtitle === "404"));
  await send({ op: "search", text: "hello" }, ({ items }) => items?.[0]?.subtitle === "aGVsbG8=");
  await send(action(0), ({ done }) => done);
  assert.equal(clipboard(), "aGVsbG8=");

  const generated = await send(run("uuid-generator/generate", { numberOfUUIDsToGenerate: "2" }));
  assert.match(generated.message, /Copied 2 new UUIDs/);
  const ids = clipboard().trim().split(/\r?\n/);
  assert.equal(ids.length, 2);
  const history = await send(run("uuid-generator/viewHistory"), ({ items }) => items?.length === 2);
  assert.deepEqual(history.items.map(({ title }: bridge.Reply) => title), ids.reverse());
  await send(action(0), ({ done }) => done);
  assert.equal(clipboard(), ids[0]);
});
