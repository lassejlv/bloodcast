import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test, { type TestContext } from "node:test";
import * as bridge from "./bridge.ts";

function fixture(t: TestContext, sources: Record<string, string>, manifest: object = {}, env: Record<string, string> = {}) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "bridge-"));
  const root = path.join(dir, "extensions");
  const extension = path.join(root, "sample");
  const state = path.join(dir, "state");
  function write(file: string, data: string) {
    const target = path.join(dir, file);
    fs.mkdirSync(path.dirname(target), { recursive: true });
    fs.writeFileSync(target, data, { mode: 0o700 });
  }
  for (const [file, source] of Object.entries(sources)) {
    write(`extensions/sample/src/${file}`, source);
  }
  write("extensions/sample/package.json", JSON.stringify({
    name: "fixture",
    title: "Test Extension",
    commands: Object.keys(sources).map((file) => ({
      name: file.split(".")[0], title: file, mode: file.endsWith("tsx") ? "view" : "no-view",
    })),
    ...manifest,
  }));
  const host = spawn(bridge.command, bridge.args(root, state), {
    cwd: dir,
    env: { ...process.env, PATH: `${dir}${path.delimiter}${process.env.PATH}`, WAYLAND_DISPLAY: "", ...env },
  });
  let stderr = "";
  host.stderr.on("data", (chunk) => { stderr += chunk; });
  const replies = bridge.linesOf(host);
  t.after(async () => {
    host.stdin.end();
    await bridge.clean(dir, host);
    assert.equal(stderr, "");
  });
  async function send(request?: object) {
    if (request) host.stdin.write(`${JSON.stringify(request)}\n`);
    const line = await replies.next();
    assert.ok(!line.done, "host terminated");
    return bridge.parse(line.value);
  }
  return { dir, extension, write, send };
}

test("discovery reads only manifest data and ignores unsafe or unsupported entries", async (t) => {
  const { send, extension, write } = fixture(t, { "run.ts": 'throw new Error("secret");' }, {
    icon: "logo.png",
    commands: [
      { name: "run", mode: "no-view", title: "Run" },
      { name: "run", mode: "menu-bar", title: "Background" },
      { name: "../run", mode: "view" },
      { name: "missing", mode: "view" },
    ],
  });
  write("extensions/sample/assets/logo.png", "");
  write("extensions/malformed/package.json", "not JSON");
  assert.deepEqual(await send({ op: "list" }), { items: [{
    id: "sample/run", title: "Run", subtitle: "Test Extension",
    icon: path.join(extension, "assets/logo.png"), mode: "no-view",
  }] });
  assert.ok((await send({ op: "run", id: "sample/../run" })).error);
});

test("no-view runs receive arguments and preferences, share durable storage and suppress extension logs", async (t) => {
  const { send, write } = fixture(t, {
    "run.ts": `
      import { LocalStorage, showHUD, getPreferenceValues } from "@raycast/api";
      const { prefix, suffix } = getPreferenceValues();
      export default async ({ arguments: { input } }) => {
        console.log("secret");
        console.error("secret");
        process.stdout.write("secret");
        await LocalStorage.setItem("saved", prefix + input + suffix);
        await showHUD("Saved");
      }`,
    "read.js": `
      const { LocalStorage, showToast, Toast } = require("@raycast/api");
      module.exports = async () => {
        await showToast(Toast.Style.Success, "Value", await LocalStorage.getItem("saved"));
      }`,
    "fail.js": `throw new Error("secret");`,
  }, { preferences: [{ name: "prefix", default: "Default" }, { name: "suffix", default: "!" }] });
  write("state/sample/preferences.json", '{"prefix":"Hello " }');
  assert.deepEqual(await send({ op: "run", id: "sample/run", args: { input: "world" } }),
    { done: true, hide: true, message: "Saved" });
  assert.deepEqual(await send({ op: "run", id: "sample/read" }),
    { done: true, message: "Value: Hello world!", style: "success" });
  const failure = await send({ op: "run", id: "sample/fail" });
  assert.ok(failure.done && failure.error);
  assert.doesNotMatch(failure.error, /secret/);
});

test("getApplications exposes installed Mac apps and filters handlers for files and URLs", {
  skip: process.platform !== "darwin", timeout: 10000,
}, async (t) => {
  // #given
  const { send, write, dir } = fixture(t, { "apps.js": `
    const { getApplications, showHUD } = require("@raycast/api");
    module.exports = async ({ arguments: { file } }) => {
      const installed = await getApplications();
      const editor = installed.find(app => app.bundleId === "com.apple.TextEdit");
      const handlers = async input => (await getApplications(input))
        .map(app => app.bundleId)
        .filter(id => ["com.apple.TextEdit", "com.apple.Safari", "com.apple.calculator"].includes(id));
      await showHUD(JSON.stringify([
        editor?.name, editor?.path, await handlers(file), await handlers(new URL("https://example.com")),
      ]));
    }` });
  write("sample file.rtf", "{\\rtf1 hello}");

  // #when
  const result = await send({ op: "run", id: "sample/apps", args: { file: path.join(dir, "sample file.rtf") } });

  // #then
  assert.deepEqual(result, { done: true, hide: true, message: JSON.stringify([
    "TextEdit", "/System/Applications/TextEdit.app", ["com.apple.TextEdit"], ["com.apple.Safari"],
  ]) });
});

test("search filters items, hooks update actions and detail navigation preserves list state", async (t) => {
  const { send } = fixture(t, { "list.tsx": `
    import { List, ActionPanel, Action, Detail, useNavigation } from "@raycast/api";
    import { useState } from "react";
    function Actions({ value, increment }) {
      const { push } = useNavigation();
      return <ActionPanel><ActionPanel.Section>
        <Action title="Increase" onAction={increment}/>
        <Action title="More" onAction={() => push(<Detail markdown={"## Count: " + value}
          actions={<ActionPanel><Action title="Reset" onAction={() => {}} /></ActionPanel>} />)} />
      </ActionPanel.Section></ActionPanel>;
    }
    export default function Example() {
      const [value, set] = useState(0);
      return <List searchBarPlaceholder="Search examples">
        <List.Section>
          <List.Item title="One"/>
          <List.Item id="second" title="Two" subtitle={{value:String(value)}} keywords={["number"]}
            actions={<Actions value={value} increment={() => set(value + 1)} />}
            detail={<List.Item.Detail markdown="## Item"/>}/>
        </List.Section>
      </List>
    }` });
  const first = await send({ op: "run", id: "sample/list" });
  assert.equal(first.placeholder, "Search examples");
  assert.equal(first.items.length, 2);
  const result = await send({ op: "search", text: "NUM" });
  assert.deepEqual(result.items, [{
    id: "second", title: "Two", subtitle: "0", icon: "", actions: ["Increase", "More", "Show Details"],
  }]);
  const action = (number: number) => send({ op: "action", index: 0, action: number });
  assert.equal((await action(0)).items[0].subtitle, "1");
  const pushed = await action(1);
  assert.equal(pushed.detail, "## Count: 1");
  assert.deepEqual(pushed.items[0].actions, ["Reset"]);
  const popped = await send({ op: "back" });
  assert.equal(popped.items.length, 1);
  assert.equal(popped.items[0].subtitle, "1");
  assert.equal((await action(2)).detail, "## Item");
  assert.deepEqual(await send({ op: "close" }), { done: true });
});

test("clipboard receives plain text on stdin and opener receives a single URL argument", {
  skip: process.platform !== "linux",
}, async (t) => {
  const { send, write, dir } = fixture(t, {
    "list.tsx": `
      import { List, ActionPanel, Action, Icon } from "@raycast/api";
      export default function ListCommand() {
        return <List><List.Item title="Example" icon={Icon.Link} actions={
          <ActionPanel>
            <Action.CopyToClipboard content="hello & $HOME"/>
            <Action.OpenInBrowser url="https://example.com/?a=1&b=$HOME"/>
          </ActionPanel>
        }/></List>
      }`,
    "read.ts": `
      import { Clipboard, showHUD } from "@raycast/api";
      export default async () => showHUD((await Clipboard.read()).text);
    `,
  });
  write("xclip", `#!/bin/sh
    case "$*" in *-out*) cat "${dir}/clip";; *) cat > "${dir}/clip";; esac`);
  write("xdg-open", `#!/bin/sh\n[ "$#" -eq 1 ] && printf '%s' "$1" > "${dir}/opened"`);
  const open = { op: "run", id: "sample/list" };
  assert.deepEqual((await send(open)).items[0].actions, ["Copy to Clipboard", "Open in Browser"]);
  assert.ok((await send({ op: "action", index: 0, action: 0 })).done);
  assert.equal((await send({ op: "run", id: "sample/read" })).message, "hello & $HOME");
  await send(open);
  assert.ok((await send({ op: "action", index: 0, action: 1 })).done);
  assert.equal(fs.readFileSync(path.join(dir, "opened"), "utf8"), "https://example.com/?a=1&b=$HOME");
});

test("custom searches, asynchronous hook updates and cache subscriptions produce new snapshots", async (t) => {
  const { send } = fixture(t, { "dynamic.tsx": `
    import { Cache, List, ActionPanel, Action } from "@raycast/api";
    import { useState, useSyncExternalStore, useEffect } from "react";
    const cache = new Cache({ namespace: "results" });
    export default function Example() {
      const [input, update] = useState("");
      const value = useSyncExternalStore(cache.subscribe, () => cache.get("text"));
      useEffect(() => {
        if (input) setTimeout(() => cache.set("text", input.split("").reverse().join("")), 30);
      }, [input]);
      return <List onSearchTextChange={update}>
        <List.Item title={value || "Waiting"} subtitle={String(input.length)}/>
      </List>
    }` });
  assert.equal((await send({ op: "run", id: "sample/dynamic" })).items[0].title, "Waiting");
  assert.equal((await send({ op: "search", text: "abc" })).items[0].subtitle, "3");
  assert.equal((await send()).items[0].title, "cba");
  assert.deepEqual(await send({ op: "back" }), { done: true, message: "" });
});

test("required preferences and arguments are checked before loading the source", async (t) => {
  const { send, write } = fixture(t, { "run.ts": `
    import { showToast, Toast, getPreferenceValues } from "@raycast/api";
    export default async () => {
      const toast = await showToast({ title: "Saving", style: Toast.Style.Animated });
      toast.title = getPreferenceValues().example;
      toast.style = Toast.Style.Success;
    }` }, {
    commands: [{ name: "run", mode: "no-view", preferences: [{ name: "example", required: true }],
      arguments: [{ name: "input", required: true }] }],
  });
  const run = { op: "run", id: "sample/run" };
  const setup = await send({ ...run, args: { input: "abc" } });
  assert.match(setup.detail, /needs a few settings/);
  assert.deepEqual(setup.items.map(({ title }: bridge.Reply) => title), ["example · Command", "Save and Continue"]);
  await send({ op: "field", id: "command:example", event: "change", value: "Typed", revision: 1 });
  assert.equal((await send({ op: "submit", action: 0 })).message, "Typed");
  write("state/sample/preferences.json", '{"$commands":{"run":{"example":"Saved"}}}');
  assert.match((await send(run)).error, /arguments/);
  assert.equal((await send({ ...run, args: { input: "abc" } })).message, "Saved");
});

test("toasts keep their style, update while a command runs and end with it", async (t) => {
  const { send } = fixture(t, {
    "slow.ts": `
      import { showToast, Toast } from "@raycast/api";
      export default async () => {
        const toast = await showToast({ title: "Uploading", style: Toast.Style.Animated });
        await new Promise(resolve => setTimeout(resolve, 250));
        toast.style = Toast.Style.Failure;
        toast.title = "Upload failed";
      }`,
    "forgotten.ts": `
      import { showToast, Toast } from "@raycast/api";
      export default () => showToast({ title: "Working", style: Toast.Style.Animated });`,
    "view.tsx": `
      import { List, ActionPanel, Action, showToast, Toast } from "@raycast/api";
      let toast;
      export default () => <List><List.Item title="One" actions={<ActionPanel>
        <Action title="Start" onAction={async () => { toast = await showToast({ title: "Saving", style: Toast.Style.Animated }); }}/>
        <Action title="Finish" onAction={() => { toast.style = Toast.Style.Success; }}/>
        <Action title="Hide" onAction={() => toast.hide()}/>
      </ActionPanel>}/></List>;`,
  });
  assert.deepEqual(await send({ op: "run", id: "sample/slow" }), { topic: "toast", message: "Uploading", style: "animated" });
  assert.deepEqual(await send(), { done: true, message: "Upload failed", style: "failure" });
  assert.deepEqual(await send({ op: "run", id: "sample/forgotten" }), { done: true, message: "Working" });
  assert.equal((await send({ op: "run", id: "sample/view" })).style, undefined);
  const action = async (number: number) => {
    const { message, style } = await send({ op: "action", index: 0, action: number });
    return { message, style };
  };
  assert.deepEqual(await action(0), { message: "Saving", style: "animated" });
  assert.deepEqual(await action(1), { message: "Saving", style: "success" });
  assert.deepEqual(await action(2), { message: "", style: "hidden" });
});

test("closing a view cancels timers and a failed action does not stop the host", async (t) => {
  const { send } = fixture(t, {
    "timer.tsx": `
      import { useEffect } from "react";
      import { List, showHUD } from "@raycast/api";
      export default function Timer() {
        useEffect(() => { setInterval(() => showHUD("stale"), 100); }, []);
        return <List><List.Item title="Timer"/></List>;
      }`,
    "wait.ts": `
      import { showHUD } from "@raycast/api";
      export default async () => {
        await new Promise(resolve => setTimeout(resolve, 150));
        await showHUD("complete");
      }`,
  });
  assert.equal((await send({ op: "run", id: "sample/timer" })).items[0].title, "Timer");
  const invalid = await send({ op: "action", index: 99, action: 0 });
  assert.ok(invalid.error && !invalid.done);
  assert.equal((await send({ op: "close" })).done, true);
  assert.equal((await send({ op: "run", id: "sample/wait" })).message, "complete");
});

test("closeMainWindow lets a no-view command finish before hiding the launcher", async (t) => {
  const { send } = fixture(t, { "player.js": `
    const { closeMainWindow, showHUD } = require("@raycast/api");
    module.exports = async () => {
      await closeMainWindow({ clearRootSearch: true });
      await new Promise(resolve => setTimeout(resolve, 20));
      await showHUD("Playback changed");
    };` });
  assert.deepEqual(await send({ op: "run", id: "sample/player" }),
    { done: true, hide: true, message: "Playback changed" });
});

test("a view can explicitly close the launcher from an action", async (t) => {
  const { send } = fixture(t, { "player.tsx": `
    import { Action, ActionPanel, List, closeMainWindow } from "@raycast/api";
    export default function Player() {
      return <List><List.Item title="Track" actions={
        <ActionPanel><Action title="Play" onAction={() => closeMainWindow()} /></ActionPanel>
      } /></List>;
    }` });
  const page = await send({ op: "run", id: "sample/player" });
  assert.equal(page.items[0].title, "Track");
  assert.deepEqual(await send({ op: "action", index: 0, action: 0 }),
    { done: true, hide: true, message: "" });
});

test("extensions never see the keys of the AI providers", async (t) => {
  const { send } = fixture(t, { "env.js": `
    const { showHUD } = require("@raycast/api");
    module.exports = () => showHUD(Object.keys(process.env).filter((name) => name.startsWith("CUEBAR_")).join());` }, {},
  { CUEBAR_OPENAI_KEY: "secret", CUEBAR_ANTHROPIC_KEY: "secret", CUEBAR_OPENAI_MODEL: "model" });
  assert.equal((await send({ op: "run", id: "sample/env" })).message, "");
});
