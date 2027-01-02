import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test, { type TestContext } from "node:test";
import * as bridge from "./bridge.ts";
import type { Reply } from "./bridge.ts";

interface Fixture {
  readonly manifest: object;
  readonly [file: string]: string | object;
}

const native = { skip: process.platform === "linux", timeout: 20000 };

function fixture(t: TestContext, extensions: Record<string, Fixture>) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "bridge-background-"));
  const root = path.join(dir, "extensions");
  const state = path.join(dir, "state");
  for (const [folder, { manifest, ...sources }] of Object.entries(extensions)) {
    const src = path.join(root, folder, "src");
    fs.mkdirSync(src, { recursive: true });
    for (const [file, source] of Object.entries(sources)) fs.writeFileSync(path.join(src, file), String(source));
    fs.writeFileSync(path.join(root, folder, "package.json"), JSON.stringify({ name: folder, title: folder, author: "tester", ...manifest }));
  }
  const host = spawn(bridge.command, bridge.args(root, state), { cwd: dir, stdio: ["pipe", "pipe", "inherit"] });
  const lines = bridge.linesOf(host);
  t.after(() => bridge.clean(dir, host));
  const send = (request: object) => host.stdin.write(`${JSON.stringify(request)}\n`);
  async function until(accept: (reply: Reply) => unknown): Promise<Reply> {
    for (;;) {
      const { value, done } = await lines.next();
      assert.ok(!done, "host stopped");
      const reply = bridge.parse(value);
      if (accept(reply)) return reply;
    }
  }
  const topic = (name: string) => until((reply) => reply.topic === name);
  const bar = async (): Promise<Reply> => { const { view, id } = await topic("bar"); return { id, ...(view ? JSON.parse(view) : { gone: true }) }; };
  return { state, send, until, topic, bar };
}

const counter = `
  import { useEffect, useState } from "react";
  import { LocalStorage, MenuBarExtra, environment, launchCommand, showHUD, Icon } from "@raycast/api";
  export default function Command() {
    const [count, setCount] = useState();
    useEffect(() => { LocalStorage.getItem("count").then((value) => setCount(Number(value ?? 0))); }, []);
    const add = async () => { await LocalStorage.setItem("count", count + 1); setCount(count + 1); };
    return <MenuBarExtra isLoading={count === undefined} title={String(count) + environment.launchType[0]} icon={Icon.Clock} tooltip="Counter">
      <MenuBarExtra.Item title="Plain"/>
      <MenuBarExtra.Section title="Change">
        <MenuBarExtra.Item title="Add" shortcut={{ modifiers: ["cmd"], key: "a" }} onAction={add}
          alternate={<MenuBarExtra.Item title="Say" onAction={() => showHUD("Hello")}/>}/>
      </MenuBarExtra.Section>
      <MenuBarExtra.Section/>
      <MenuBarExtra.Submenu title="More"><MenuBarExtra.Item title="Open" onAction={() => launchCommand({ name: "page", type: "userInitiated", context: { from: "bar" } })}/></MenuBarExtra.Submenu>
    </MenuBarExtra>;
  }`;
const page = `
  import { Detail } from "@raycast/api";
  export default ({ launchContext, arguments: args }) => <Detail markdown={"from " + launchContext?.from + " " + (args?.word ?? "")}/>;`;
const commands = [{ name: "counter", title: "Counter", mode: "menu-bar", interval: "10m" }, { name: "page", title: "Page", mode: "view" }];

test("menu bar commands describe their menu, run actions and come back after a restart", native, async (t) => {
  const { state, send, until, topic, bar } = fixture(t, { sample: { "counter.tsx": counter, "page.tsx": page, manifest: { commands } } });
  send({ op: "list" });
  assert.deepEqual((await until((reply) => reply.items)).items.map(({ mode, interval }: Reply) => [mode, interval]), [["menu-bar", 600], ["view", undefined]]);
  send({ op: "run", id: "sample/counter" });
  assert.ok((await until((reply) => reply.done)).done);
  let shown = await bar();
  while (!shown.title.startsWith("0")) shown = await bar();
  assert.equal(shown.title, "0u");
  assert.deepEqual(shown.image, { symbol: "Clock" });
  assert.deepEqual(shown.items.map(({ kind, title }: Reply) => title ?? kind), ["Plain", "separator", "Change", "Add", "separator", "More"]);
  const [plain, , , add, , more] = shown.items;
  assert.equal(plain.key, undefined);
  assert.deepEqual(add.shortcut, { key: "a", modifiers: ["cmd"] });
  await topic("rest");
  send({ op: "pick", id: "sample/counter", key: add.key });
  while (!shown.title.startsWith("1")) shown = await bar();
  await topic("rest");
  send({ op: "pick", id: "sample/counter", key: add.alternate.key });
  assert.equal((await topic("notice")).message, "Hello");
  await topic("rest");
  send({ op: "restore", id: "sample/counter" });
  assert.match((await bar()).title, /^1/);
  await topic("rest");
  send({ op: "refresh", id: "sample/counter" });
  while (shown.title !== "1b") shown = await bar();
  await topic("rest");
  send({ op: "pick", id: "sample/counter", key: more.items[0].key });
  assert.equal((await topic("launch")).id, "sample/page");
  assert.match((await until((reply) => reply.view && !reply.topic)).detail, /from bar/);
  send({ op: "forget", id: "sample/counter" });
  await topic("rest");
  assert.ok(!fs.existsSync(path.join(state, "sample", "menu-bar", "counter.json")));
});

test("a menu bar command that shows nothing leaves the menu bar", native, async (t) => {
  const { send, topic, bar } = fixture(t, { sample: {
    "empty.tsx": "export default () => null;", manifest: { commands: [{ name: "empty", title: "Empty", mode: "menu-bar" }] },
  } });
  send({ op: "run", id: "sample/empty" });
  assert.equal((await bar()).gone, true);
  await topic("rest");
});

const scripts = {
  "refresh.ts": `
    import { environment, updateCommandMetadata, showHUD } from "@raycast/api";
    export default async () => { await showHUD("quiet please"); await updateCommandMetadata({ subtitle: "Ran in " + environment.launchType }); };`,
  "caller.ts": `
    import { launchCommand, LaunchType, LocalStorage, showHUD } from "@raycast/api";
    export default async function Command({ arguments: { name, type, extensionName } }) {
      try {
        await launchCommand({ name, type, extensionName, ownerOrAuthorName: extensionName && "tester", arguments: { word: "hi" }, context: { from: "caller" } });
        await LocalStorage.setItem("after", "yes");
        await showHUD("opened");
      } catch (error) { await showHUD(error.message); }
    }`,
  "page.tsx": page,
  manifest: { commands: [
    { name: "refresh", title: "Refresh", mode: "no-view", interval: "1s" }, { name: "caller", title: "Caller", mode: "no-view" },
    { name: "page", title: "Page", mode: "view" }, { name: "bar", title: "Bar", mode: "menu-bar" },
  ] },
};

test("scheduled commands run quietly beside the open page and update their subtitle", { timeout: 10000 }, async (t) => {
  const { send, until } = fixture(t, { sample: scripts });
  send({ op: "run", id: "sample/page" });
  await until((reply) => reply.view);
  send({ op: "refresh", id: "sample/refresh" });
  const seen: Reply[] = [];
  await until((reply) => { seen.push(reply); return reply.topic === "rest"; });
  assert.deepEqual(seen.map(({ topic }) => topic), ["subtitle", "rest"]);
  assert.equal(seen[0]?.text, "Ran in background");
  send({ op: "list" });
  const [refresh] = (await until((reply) => reply.items?.[0]?.mode)).items;
  assert.deepEqual([refresh.interval, refresh.note], [10, "Ran in background"]);
  send({ op: "search", text: "" });
  assert.ok((await until((reply) => reply.view)).view);
});

test("commands open others with arguments and context, and finish what they were doing", { timeout: 10000 }, async (t) => {
  const { state, send, until, topic } = fixture(t, { sample: scripts });
  const call = (args: object) => send({ op: "run", id: "sample/caller", args });
  call({ name: "page", type: "userInitiated" });
  assert.deepEqual(await topic("launch"), { topic: "launch", id: "sample/page", title: "Page" });
  assert.match((await until((reply) => reply.view)).detail, /from caller hi/);
  const saved = path.join(state, "sample", "storage.json");
  while (!fs.existsSync(saved)) await new Promise((resolve) => setTimeout(resolve, 20));
  assert.equal(JSON.parse(fs.readFileSync(saved, "utf8")).after, "yes");
  call({ name: "missing", type: "userInitiated" });
  assert.match((await until((reply) => reply.message)).message, /isn’t installed/);
  call({ name: "page", type: "background" });
  assert.match((await until((reply) => reply.message)).message, /background/);
  call({ name: "refresh", type: "background" });
  assert.equal((await topic("subtitle")).text, "Ran in background");
});

test("opening another extension's command asks once", { timeout: 10000 }, async (t) => {
  const { send, until, topic } = fixture(t, { sample: scripts, other: { "page.tsx": page, manifest: { commands: [{ name: "page", title: "Elsewhere", mode: "view" }] } } });
  const call = () => send({ op: "run", id: "sample/caller", args: { name: "page", type: "userInitiated", extensionName: "other" } });
  call();
  assert.match((await topic("confirm")).title, /Elsewhere/);
  send({ op: "confirm", accepted: false });
  assert.match((await until((reply) => reply.message && !reply.topic)).message, /wasn’t opened/);
  call();
  await topic("confirm");
  send({ op: "confirm", accepted: true });
  assert.equal((await topic("launch")).id, "other/page");
  await until((reply) => reply.view);
  call();
  assert.equal((await until((reply) => ["confirm", "launch"].includes(reply.topic))).topic, "launch");
});

test("extensions ask AI through the app's provider, can stop and never do it in the background", { timeout: 15000 }, async (t) => {
  const { state, send, until, topic } = fixture(t, { sample: {
    "ask.ts": `
      import { AI, environment, showHUD, updateCommandMetadata } from "@raycast/api";
      export default async function Command({ arguments: { stop } }) {
        if (environment.launchType === "background") {
          return updateCommandMetadata({ subtitle: environment.canAccess(AI) + " " + await AI.ask("x").catch((error) => error.message) });
        }
        let heard = "";
        const controller = new AbortController();
        const answer = AI.ask("Name a colour", { creativity: AI.Creativity.Low, model: AI.Model["Any"], signal: controller.signal });
        answer.on("data", (text) => { heard += text; });
        if (stop) setTimeout(() => controller.abort(new Error("stopped")), 200);
        await showHUD(await answer.then((text) => text + "/" + heard + "/" + environment.canAccess(AI), (error) => error.message));
      }`,
    manifest: { commands: [{ name: "ask", title: "Ask", mode: "no-view", interval: "1m" }] },
  } });
  const tool = path.join(state, "..", "provider.cjs");
  fs.writeFileSync(tool, `const [, , target] = process.argv;
    if (target === "slow") setTimeout(() => {}, 20000);
    else { require("node:fs").writeFileSync(target, require("node:fs").readFileSync(0)); console.log(" teal "); }`);
  const prompt = path.join(state, "..", "prompt");
  const run = async (args: object, config: object) => {
    send({ op: "run", id: "sample/ask", args });
    const { seq } = await topic("ai");
    send({ op: "ai", seq, provider: "codex", cwd: path.dirname(tool), seconds: 10, ...config });
    return (await until((reply) => reply.done)).message;
  };
  assert.equal(await run({}, { argv: [process.execPath, tool, prompt] }), "teal/teal/true");
  assert.match(fs.readFileSync(prompt, "utf8"), /Do not use tools[^]*Name a colour$/);
  assert.equal(await run({}, { error: "Codex CLI not found." }), "Codex CLI not found.");
  assert.match(await run({}, { argv: ["/missing/tool"] }), /Couldn’t start/);
  assert.equal(await run({ stop: "yes" }, { argv: [process.execPath, tool, "slow"] }), "stopped");
  send({ op: "refresh", id: "sample/ask" });
  assert.match((await topic("subtitle")).text, /^false AI isn’t available in the background/);
});

test("a command missing settings asks for them, saves and then runs", native, async (t) => {
  const { send, until, topic, bar } = fixture(t, { sample: {
    "counter.tsx": counter, "show.tsx": `
      import { Detail, getPreferenceValues } from "@raycast/api";
      export default ({ arguments: { word } }) => <Detail markdown={"key " + getPreferenceValues().name + " " + word}/>;`,
    manifest: {
      preferences: [{ name: "name", title: "Name", type: "textfield", required: true }],
      commands: [...commands, { name: "show", title: "Show", mode: "view", arguments: [{ name: "word", type: "text" }] }],
    },
  } });
  send({ op: "refresh", id: "sample/counter" });
  await topic("rest");
  send({ op: "run", id: "sample/counter" });
  assert.equal((await topic("launch")).id, "sample/counter");
  const form = await until((reply) => reply.view && !reply.topic);
  assert.match(form.detail, /Counter needs a few settings/);
  send({ op: "back" });
  await until((reply) => reply.done);
  send({ op: "run", id: "sample/show", args: { word: "hi" } });
  await until((reply) => reply.view && !reply.topic);
  send({ op: "submit", action: 0 });
  assert.match((await until((reply) => reply.message)).message, /Name is required/);
  send({ op: "field", id: "extension:name", event: "change", value: "Lasse", revision: 1 });
  send({ op: "submit", action: 0 });
  await until((reply) => /^key Lasse hi/.test(reply.detail ?? ""));
  send({ op: "run", id: "sample/counter" });
  assert.equal((await bar()).id, "sample/counter");
});

test("only installed extension folders can be removed", { timeout: 10000 }, async (t) => {
  const { send, topic, until } = fixture(t, { sample: scripts });
  send({ op: "remove", id: "../state" });
  assert.match((await topic("release")).error, /isn’t installed/);
  send({ op: "remove", id: "missing" });
  assert.match((await topic("release")).error, /isn’t installed/);
  send({ op: "list" });
  assert.ok((await until((reply) => reply.items)).items.length);
});

test("selected text comes from the app, and an empty selection is an error", native, async (t) => {
  const { send, until, topic } = fixture(t, { sample: {
    "grab.ts": `
      import { getSelectedText, showHUD } from "@raycast/api";
      export default async () => showHUD(await getSelectedText().catch((error) => error.message));`,
    manifest: { commands: [{ name: "grab", title: "Grab", mode: "no-view" }] },
  } });
  for (const [text, message] of [["chosen words", "chosen words"], ["", "Unable to get selected text."]]) {
    send({ op: "run", id: "sample/grab" });
    await topic("selection");
    send({ op: "selection", id: "", text });
    assert.equal((await until((reply) => reply.done)).message, message);
  }
});
