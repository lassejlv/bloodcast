import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import test from "node:test";
import { extension } from "./bridge.ts";

const limit = { timeout: 30000 };

const sources = {
  "page.tsx": `
    import { useState } from "react";
    import { Action, ActionPanel, Cache, List, LocalStorage } from "@raycast/api";
    const cache = new Cache();
    export default function Page() {
      const [seen, setSeen] = useState("nothing");
      const read = async () => setSeen([await LocalStorage.getItem("run"), cache.get("run"), cache.has("run")].join());
      const save = async () => { await LocalStorage.setItem("page", "2"); cache.set("page", "2"); await read(); };
      return <List><List.Item title={seen} actions={<ActionPanel>
        <Action title="Read" onAction={read}/><Action title="Save" onAction={save}/>
      </ActionPanel>}/></List>;
    }`,
  "background.ts": `
    import { Cache, LocalStorage, updateCommandMetadata } from "@raycast/api";
    export default async () => {
      await LocalStorage.setItem("run", "1");
      new Cache().set("run", "1");
      await LocalStorage.removeItem("gone");
      await updateCommandMetadata({ subtitle: "saved" });
    };`,
  "many.ts": `
    import { Cache, LocalStorage, updateCommandMetadata } from "@raycast/api";
    export default async ({ arguments: args }) => {
      const cache = new Cache({ namespace: "many" });
      for (let i = 0; i < 100; i++) {
        await LocalStorage.setItem(args.from + i, i);
        cache.set(args.from + i, String(i));
      }
      await updateCommandMetadata({ subtitle: args.from });
    };`,
  "twin.ts": `
    import { launchCommand, LaunchType } from "@raycast/api";
    export default async () => {
      const cache = new (await import("@raycast/api")).Cache({ namespace: "many" });
      await launchCommand({ name: "many", type: LaunchType.Background, arguments: { from: "b" } });
      const { LocalStorage } = await import("@raycast/api");
      for (let i = 0; i < 100; i++) {
        await LocalStorage.setItem("a" + i, i);
        cache.set("a" + i, String(i));
      }
    };`,
};

test("a page and a background run keep each other's storage and cache, next to what was saved before", limit, async (t) => {
  const { state, send, run, page, act, topic, until } = extension(t, sources);
  fs.mkdirSync(state, { recursive: true });
  fs.writeFileSync(path.join(state, "storage.json"), '{"old":"kept","gone":"soon"}');
  fs.writeFileSync(path.join(state, "cache.json"), '{"default":{"old":"kept"},"other":{"a":"b"}}');
  const saved = (name: string) => JSON.parse(fs.readFileSync(path.join(state, name), "utf8"));
  run("page");
  await page();
  send({ op: "refresh", id: "sample/background" });
  await topic("rest");
  act(0);
  await until((reply) => reply.items?.[0]?.title === "1,1,true");
  act(1);
  await page();
  assert.deepEqual(saved("storage.json"), { old: "kept", run: "1", page: "2" });
  assert.deepEqual(saved("cache.json"), { default: { old: "kept", run: "1", page: "2" }, other: { a: "b" } });
});

test("two processes that write at the same time lose nothing", limit, async (t) => {
  const { state, run, until } = extension(t, sources);
  run("twin");
  const ended = new Set<string>();
  await until((reply) => { ended.add(reply.topic ?? "done"); return ended.has("done") && ended.has("rest"); });
  const keys = ["a", "b"].flatMap((from) => Array.from({ length: 100 }, (_, i) => from + i)).sort();
  assert.deepEqual(Object.keys(JSON.parse(fs.readFileSync(path.join(state, "storage.json"), "utf8"))).sort(), keys);
  assert.deepEqual(Object.keys(JSON.parse(fs.readFileSync(path.join(state, "cache.json"), "utf8")).many).sort(), keys);
  assert.deepEqual(fs.readdirSync(state).filter((name) => name.endsWith(".tmp")), []);
});
