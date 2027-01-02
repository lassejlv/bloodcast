import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import test from "node:test";
import { extension, written } from "./bridge.ts";

const limit = { timeout: 20000 };

test("work after closing the window finishes, whether the action waits for it or not", limit, async (t) => {
  const { dir, run, page, act, done, topic } = extension(t, { "player.tsx": `
    import fs from "node:fs";
    import { Action, ActionPanel, List, closeMainWindow, showToast, Toast } from "@raycast/api";
    const later = (name) => new Promise((resolve) => setTimeout(() => { fs.writeFileSync(name, "done"); resolve(); }, 600));
    export default () => <List><List.Item title="Track" actions={<ActionPanel>
      <Action title="Wait" onAction={async () => {
        await closeMainWindow();
        await later("waited");
        await showToast({ style: Toast.Style.Success, title: "Saved" });
      }}/>
      <Action title="Forget" onAction={() => { closeMainWindow(); later("forgotten"); }}/>
      <Action title="Fail" onAction={async () => { await closeMainWindow(); await later("failed"); throw new Error("The player is gone"); }}/>
    </ActionPanel>}/></List>;` });
  const file = (name: string) => path.join(dir, "extensions", "sample", name);
  for (const [action, name] of ["waited", "forgotten", "failed"].entries()) {
    run("player");
    await page();
    act(action);
    assert.deepEqual(await done(), { done: true, hide: true, message: "", view: undefined });
    if (name === "waited") assert.deepEqual(await topic("notice"), { topic: "notice", id: `sample/player#${action + 1}`, message: "Saved", style: "success", view: undefined });
    if (name === "failed") assert.deepEqual(await topic("notice"), { topic: "notice", id: `sample/player#${action + 1}`, message: "The player is gone", style: "failure", view: undefined });
    assert.equal(await written(file(name)), "done");
    await topic("rest");
  }
});

test("a command that closed its window stops once nothing is left to do, also with a timer on its page", limit, async (t) => {
  const { dir, run, page, act, done, topic } = extension(t, { "clock.tsx": `
    import fs from "node:fs";
    import { useEffect } from "react";
    import { Action, ActionPanel, List, closeMainWindow } from "@raycast/api";
    export default function Clock() {
      useEffect(() => {
        const timer = setInterval(() => fs.appendFileSync("ticks", "."), 50);
        return () => clearInterval(timer);
      }, []);
      return <List><List.Item title="Now" actions={<ActionPanel><Action title="Close" onAction={() => closeMainWindow()}/></ActionPanel>}/></List>;
    }` });
  run("clock");
  await page();
  act();
  await done();
  await topic("busy");
  await topic("rest");
  const ticks = path.join(dir, "extensions", "sample", "ticks");
  const size = fs.statSync(ticks).size;
  await new Promise((resolve) => setTimeout(resolve, 300));
  assert.equal(fs.statSync(ticks).size, size);
});

test("closing a command by hand stops its work at once", limit, async (t) => {
  const { dir, send, run, page, act, done } = extension(t, { "slow.tsx": `
    import fs from "node:fs";
    import { Action, ActionPanel, List } from "@raycast/api";
    export default () => <List><List.Item title="Work" actions={<ActionPanel>
      <Action title="Start" onAction={() => { fs.writeFileSync("started", ""); setTimeout(() => fs.writeFileSync("late", ""), 700); }}/>
    </ActionPanel>}/></List>;` });
  const file = (name: string) => path.join(dir, "extensions", "sample", name);
  for (const op of ["close", "back"]) {
    run("slow");
    await page();
    act();
    await written(file("started"));
    send({ op });
    await done();
    await new Promise((resolve) => setTimeout(resolve, 1000));
    assert.ok(!fs.existsSync(file("late")), op);
  }
});

test("a command that never answers can be closed, and the next one runs", limit, async (t) => {
  const { send, run, page, act, done } = extension(t, {
    "stuck.tsx": `
      import { Action, ActionPanel, List } from "@raycast/api";
      export default () => <List><List.Item title="Stuck" actions={<ActionPanel><Action title="Hang" onAction={() => { for (;;); }}/></ActionPanel>}/></List>;`,
    "loading.tsx": "for (;;);",
    "next.ts": 'import { showHUD } from "@raycast/api"; export default () => showHUD("fine");',
  });
  run("stuck");
  await page();
  act();
  send({ op: "back" });
  send({ op: "close" });
  assert.equal((await done()).error, undefined);
  run("loading");
  send({ op: "close" });
  await done();
  run("next");
  assert.equal((await done()).message, "fine");
});

test("failures say what the extension said", limit, async (t) => {
  const { run, page, act, done, until } = extension(t, {
    "missing.ts": 'export default async () => { throw new Error("Could not find ffmpeg. Install it with brew install ffmpeg"); };',
    "odd.ts": "export default async () => { throw undefined; };",
    "render.tsx": 'export default () => { throw new Error("API rate limit reached"); };',
    "act.tsx": `
      import { Action, ActionPanel, List } from "@raycast/api";
      export default () => <List><List.Item title="Row" actions={<ActionPanel>
        <Action title="Read" onAction={async () => { throw new Error("Missing config file /Users/someone/Library/Application Support/Tool/config.json"); }}/>
      </ActionPanel>}/></List>;`,
  });
  run("missing");
  assert.equal((await done()).error, "Could not find ffmpeg. Install it with brew install ffmpeg");
  run("odd");
  assert.equal((await done()).error, "Extension command failed.");
  run("render");
  assert.equal((await done()).error, "API rate limit reached");
  run("act");
  await page();
  act();
  assert.equal((await until((reply) => reply.error)).error, "Missing config file config.json");
});

test("the values of password preferences never show up in an error", limit, async (t) => {
  const { run, done } = extension(t, {
    "login.ts": `
      import { getPreferenceValues } from "@raycast/api";
      export default async () => { throw new Error("Rejected hunter2 for lasse"); };`,
  }, { preferences: [{ name: "pass", type: "password", default: "hunter2" }] });
  run("login");
  assert.equal((await done()).error, "Rejected ••• for lasse");
});

test("stray errors are shown and don't stop a page", limit, async (t) => {
  const { send, run, page, until } = extension(t, { "stray.tsx": `
    import { useEffect } from "react";
    import { List } from "@raycast/api";
    export default function Stray() {
      useEffect(() => {
        Promise.reject(new Error("Sync is offline"));
        setTimeout(() => { throw new Error("Tick went wrong"); }, 200);
      }, []);
      return <List><List.Item title="Still here"/></List>;
    }` });
  run("stray");
  await until((reply) => reply.message === "Sync is offline" && reply.style === "failure");
  await until((reply) => reply.message === "Tick went wrong" && reply.style === "failure");
  send({ op: "search", text: "still" });
  assert.equal((await page()).items[0].title, "Still here");
});

test("a command without a page reports a stray error instead of stopping without a reason", limit, async (t) => {
  const { run, done } = extension(t, {
    "timer.ts": 'export default () => new Promise(() => { setTimeout(() => { throw new Error("Lost the connection"); }, 20); });',
  });
  run("timer");
  assert.equal((await done()).error, "Lost the connection");
});

test("extensions get only the variables that ordinary tools need", limit, async (t) => {
  const { run, done } = extension(t, { "env.ts": `
    import { execFileSync } from "node:child_process";
    import { showHUD } from "@raycast/api";
    const { LC_TIME, HTTPS_PROXY, no_proxy, NO_PROXY } = process.env;
    export default () => showHUD(JSON.stringify({ names: Object.keys(process.env), kept: [LC_TIME, HTTPS_PROXY, no_proxy ?? NO_PROXY], tool: execFileSync(process.platform === "win32" ? "where" : "which", ["bun"], { encoding: "utf8" }) }));` }, {}, {
    OTHER_FAKE_KEY: "secret", AWS_SECRET_ACCESS_KEY: "secret", CUEBAR_OPENAI_KEY: "secret", CUEBAR_OPENAI_MODEL: "model",
    LC_TIME: "da_DK.UTF-8", HTTPS_PROXY: "http://proxy.test:8080", no_proxy: "localhost",
  });
  run("env");
  const { names, kept, tool } = JSON.parse((await done()).message);
  // Names only. This runs with somebody's real environment, and its values don't belong in a test's output.
  assert.deepEqual(names.filter((name: string) => /KEY|TOKEN|SECRET|CUEBAR/i.test(name)), []);
  assert.ok(names.some((name: string) => name.toUpperCase() === "PATH"));
  assert.ok(names.some((name: string) => name === "HOME" || name === "USERPROFILE"));
  assert.deepEqual(kept, ["da_DK.UTF-8", "http://proxy.test:8080", "localhost"]);
  assert.match(tool, /bun/);
});
