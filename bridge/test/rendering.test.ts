import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { once } from "node:events";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test, { type TestContext } from "node:test";
import * as bridge from "./bridge.ts";
import { createMarkup, type Theme } from "../src/markup.ts";

const plain = (value: unknown) => value === undefined ? undefined : JSON.parse(JSON.stringify(value));

function command(t: TestContext, source: string, context: object = {}, files: Record<string, string> = {}) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "bridge-rendering-"));
  const [assets, state, entry] = [path.join(dir, "assets"), path.join(dir, "state"), path.join(dir, "example.tsx")];
  fs.mkdirSync(assets);
  fs.mkdirSync(state);
  fs.writeFileSync(entry, source);
  for (const [name, text] of Object.entries(files)) {
    fs.mkdirSync(path.dirname(path.join(dir, name)), { recursive: true });
    fs.writeFileSync(path.join(dir, name), text);
  }
  const child = spawn(bridge.command, bridge.worker, {
    cwd: dir, stdio: ["ignore", "ignore", "ignore", "ipc"], env: { ...process.env, NODE_ENV: "production" },
  });
  t.after(() => bridge.clean(dir, child));
  // Replies can arrive back to back, so they wait here until a test asks for them.
  let replies: bridge.Reply[] = [];
  child.on("message", (reply: bridge.Reply) => { replies.push(reply); child.emit("reply"); });
  const next = async (): Promise<bridge.Reply> => {
    let reply: bridge.Reply | undefined;
    while (!(reply = replies.shift())) await once(child, "reply");
    return { ...reply, view: reply.view && JSON.parse(reply.view) };
  };
  return {
    next,
    send(request: object) { replies = []; child.send(request); return next(); },
    run() { return this.send({ command: { name: "example", mode: "view" }, manifest: {}, args: {}, entry, assets, state, folder: "sample", ...context }); },
  };
}

test("lists describe sections, icons, accessories, shortcuts and the filter", { timeout: 6000 }, async (t) => {
  const list = command(t, `
    import { useState } from "react";
    import { List, ActionPanel, Action, Icon, Color, Image } from "@raycast/api";
    export default function Command() {
      const [status, setStatus] = useState("all");
      return <List navigationTitle="Issues" searchBarAccessory={<List.Dropdown tooltip="Status" value={status} onChange={setStatus}>
        <List.Dropdown.Item title="All" value="all"/><List.Dropdown.Item title="Open" value="open"/></List.Dropdown>}>
        <List.Section title="Now" subtitle="1">
          <List.Item title="First" subtitle={status} icon={{ source: Icon.Circle, tintColor: Color.Red, mask: Image.Mask.Circle }}
            accessories={[{ tag: { value: "Bug", color: "#ff0000" } }, { date: new Date(Date.now() - 2 * 864e5) }, { text: "3", icon: Icon.Bubble }]}
            actions={<ActionPanel><ActionPanel.Section title="Edit">
              <Action title="Rename" icon={Icon.Pencil} shortcut={{ modifiers: ["cmd"], key: "r" }} onAction={() => {}}/>
              <Action title="Delete" style={Action.Style.Destructive} onAction={() => {}}/>
            </ActionPanel.Section></ActionPanel>}/>
        </List.Section>
        <List.Item title="Loose"/>
      </List>;
    }`);
  const first = await list.run();
  assert.equal(first.title, "Issues");
  assert.deepEqual(first.groups, ["Now", ""]);
  assert.deepEqual(first.choices, ["All", "Open"]);
  const [item, loose] = first.view.items;
  assert.deepEqual(first.view.sections.map(({ title, subtitle }: bridge.Reply) => [title, subtitle]), [["Now", "1"], ["", ""]]);
  assert.deepEqual([item.section, loose.section], [0, 1]);
  assert.deepEqual(item.image, { symbol: "Circle", tint: "red", mask: "circle" });
  assert.deepEqual(item.accessories.map(({ text, tag, color }: bridge.Reply) => [text, tag, color]),
    [["Bug", true, [255, 0, 0, 255]], ["2d", undefined, undefined], ["3", undefined, undefined]]);
  assert.deepEqual(item.actions[0], { title: "Rename", section: "Edit", image: { symbol: "Pencil" }, shortcut: { key: "r", modifiers: ["cmd"] } });
  assert.equal(item.actions[1].destructive, true);
  const chosen = await list.send({ op: "choose", index: 1 });
  assert.equal(chosen.choice, 1);
  assert.equal(chosen.view.items[0].subtitle, "open");
});

test("a shortcut for each system uses the one for this system", () => {
  const { shortcut } = createMarkup("/", "dark");
  const both = { macOS: { modifiers: ["cmd", "ctrl"], key: "d" }, Windows: { modifiers: ["ctrl", "shift"], key: "d" } };
  // Linux keyboards have the keys of a PC.
  assert.deepEqual(shortcut(both), process.platform === "darwin" ? both.macOS : both.Windows);
  assert.deepEqual(shortcut({ modifiers: ["cmd"], key: "r" }), { modifiers: ["cmd"], key: "r" });
});

test("split lists send the selected detail, report selection and load more pages", { timeout: 6000 }, async (t) => {
  const list = command(t, `
    import { useState } from "react";
    import { List } from "@raycast/api";
    export default function Command() {
      const [count, setCount] = useState(20);
      const [picked, setPicked] = useState("");
      return <List isShowingDetail navigationTitle={picked} onSelectionChange={setPicked}
        pagination={{ hasMore: count < 40, pageSize: 20, onLoadMore: () => setCount(40) }}>
        {Array.from({ length: count }, (_, i) => <List.Item key={i} id={"row-" + i} title={"Row " + i} detail={
          <List.Item.Detail markdown={"# Row " + i} metadata={<List.Item.Detail.Metadata>
            <List.Item.Detail.Metadata.TagList title="Kind"><List.Item.Detail.Metadata.TagList.Item text="A" color="#00ff00"/></List.Item.Detail.Metadata.TagList>
          </List.Item.Detail.Metadata>}/>}/>)}
      </List>;
    }`);
  const first = await list.run();
  assert.equal(first.view.split, true);
  // The detail is already next to the list, so there is nothing to open.
  assert.deepEqual(first.items[0].actions, []);
  assert.deepEqual(first.view.detail.markdown, [["h1", {}, "Row 0"]]);
  assert.deepEqual(first.view.detail.metadata, [{ type: "tags", title: "Kind", tags: [{ text: "A", color: [0, 255, 0, 255] }] }]);
  assert.equal((await list.next()).title, "row-0");
  const detail = await list.send({ op: "select", index: 2 });
  assert.equal(detail.topic, "detail");
  assert.equal(detail.selected, 2);
  assert.deepEqual(detail.view.markdown, [["h1", {}, "Row 2"]]);
  const settled = await list.next();
  assert.deepEqual([settled.title, settled.selected], ["row-2", 2]);
  assert.equal((await list.send({ op: "more" })).view.items.length, 40);
});

test("form fields keep their revision, validate and submit native values", { timeout: 6000 }, async (t) => {
  const form = command(t, `
    import { useState } from "react";
    import { Form, ActionPanel, Action, showToast } from "@raycast/api";
    export default function Command() {
      const [error, setError] = useState();
      return <Form actions={<ActionPanel><Action.SubmitForm title="Save" onSubmit={(v) => showToast({ title: JSON.stringify(v) })}/></ActionPanel>}>
        <Form.TextField id="name" title="Name" error={error} onBlur={(e) => setError(e.target.value ? undefined : "Required")}/>
        <Form.TagPicker id="tags" title="Tags"><Form.TagPicker.Item title="One" value="1"/><Form.TagPicker.Item title="Two" value="2"/></Form.TagPicker>
        <Form.DatePicker id="day" title="Day"/>
        <Form.Separator/>
        <Form.PasswordField id="pin" title="PIN" defaultValue="must-not-appear"/>
      </Form>;
    }`);
  const first = await form.run();
  assert.equal(first.form, true);
  assert.deepEqual(first.view.fields.map(({ kind }: bridge.Reply) => kind), ["text", "tags", "date", "separator", "password"]);
  assert.equal(first.view.fields[4].filled, true);
  assert.doesNotMatch(JSON.stringify(first), /must-not-appear/);
  const field = (id: string, event: string, value?: unknown, revision = 1) => form.send({ op: "field", id, event, value, revision });
  assert.equal((await field("name", "blur")).view.fields[0].error, "Required");
  const typed = (await field("name", "change", "Lasse", 7)).view.fields[0];
  assert.deepEqual([typed.value, typed.revision], ["Lasse", 7]);
  assert.deepEqual((await field("tags", "change", ["2"])).view.fields[1].value, ["2"]);
  assert.equal((await field("day", "change", "2026-12-26T10:00:00.000Z")).view.fields[2].value, "2026-12-26T10:00:00.000Z");
  assert.doesNotMatch(JSON.stringify(await field("pin", "change", "typed-secret")), /typed-secret/);
});

test("a form keeps its key while it changes, and another form gets its own", { timeout: 6000 }, async (t) => {
  const form = command(t, `
    import { Form, ActionPanel, Action } from "@raycast/api";
    const fields = <Form.TextField id="name" title="Name"/>;
    export default function Command() {
      return <Form actions={<ActionPanel><Action.Push title="Next" target={<Form>{fields}</Form>}/></ActionPanel>}>{fields}</Form>;
    }`);
  const { page } = (await form.run()).view;
  assert.ok(page);
  assert.equal((await form.send({ op: "field", id: "name", event: "change", value: "Lasse", revision: 1 })).view.page, page);
  const next = (await form.send({ op: "submit", action: 0 })).view;
  assert.equal(next.kind, "form");
  assert.notEqual(next.page, page);
});

test("sizes after an embedded picture stay out of its data", () => {
  const { markdown } = createMarkup("/", "dark");
  for (const gap of ["", " ", "  "]) {
    const svg = `<svg xmlns="http://www.w3.org/2000/svg">${gap}</svg>`;
    const url = `data:image/svg+xml;base64,${Buffer.from(svg).toString("base64")}`;
    const text = JSON.stringify(markdown(`![Meter](${url}?raycast-width=560)`));
    assert.ok(text.includes(`"${url}"`));
    assert.match(text, /"width":560/);
  }
});

test("copying and pasting a file hands its path to the launcher", { timeout: 6000 }, async (t) => {
  const list = command(t, `
    import { List, ActionPanel, Action, Clipboard, showToast } from "@raycast/api";
    import { pathToFileURL } from "node:url";
    import path from "node:path";
    const file = path.resolve("cat.gif");
    const tell = (run) => () => run().catch((error) => showToast({ title: error.message }));
    export default function Command() {
      return <List><List.Item title="Cat" actions={<ActionPanel>
        <Action title="Copy" onAction={tell(() => Clipboard.copy({ file }))}/>
        <Action title="Paste" onAction={tell(() => Clipboard.paste({ file: pathToFileURL(file).href }))}/>
        <Action title="Missing" onAction={tell(() => Clipboard.copy({ file: "gone.gif" }))}/>
      </ActionPanel>}/></List>;
    }`, {}, { "cat.gif": "GIF89a" });
  await list.run();
  const copied = await list.send({ op: "action", index: 0, action: 0 });
  assert.equal(copied.topic, "copy-file");
  assert.equal(path.isAbsolute(copied.text) && fs.readFileSync(copied.text, "utf8"), "GIF89a");
  await list.next();
  const pasted = await list.send({ op: "action", index: 0, action: 1 });
  assert.deepEqual([pasted.topic, pasted.text], ["paste-file", copied.text]);
  await list.next();
  assert.equal((await list.send({ op: "action", index: 0, action: 2 })).message, "File not found.");
});

test("a live page keeps its key and a new page gets another", { timeout: 6000 }, async (t) => {
  const detail = command(t, `
    import { useState } from "react";
    import { Detail, ActionPanel, Action } from "@raycast/api";
    export default function Command() {
      const [n, setN] = useState(0);
      return <Detail markdown={"Step " + n} actions={<ActionPanel>
        <Action title="Next" onAction={() => setN(n + 1)}/><Action.Push title="Open" target={<Detail markdown="Other"/>}/>
      </ActionPanel>}/>;
    }`);
  const first = (await detail.run()).view.detail;
  const second = (await detail.send({ op: "action", index: 0, action: 0 })).view.detail;
  const third = (await detail.send({ op: "action", index: 0, action: 1 })).view.detail;
  assert.notDeepEqual(second.markdown, first.markdown);
  assert.equal(second.page, first.page);
  assert.notEqual(third.page, first.page);
});

test("alerts wait for the user's answer", { timeout: 6000 }, async (t) => {
  const run = async (accepted: boolean) => {
    const alert = command(t, `
      import { confirmAlert, showHUD, Alert } from "@raycast/api";
      export default async () => showHUD(await confirmAlert({ title: "Delete?", message: "Gone for good",
        primaryAction: { title: "Delete", style: Alert.ActionStyle.Destructive } }) ? "deleted" : "kept");`,
    { command: { name: "example", mode: "no-view" } });
    const question = await alert.run();
    assert.deepEqual([question.topic, question.title, question.message, question.text, question.style],
      ["confirm", "Delete?", "Gone for good", "Delete", "destructive"]);
    return (await alert.send({ op: "confirm", accepted })).message;
  };
  assert.equal(await run(true), "deleted");
  assert.equal(await run(false), "kept");
});

test("markdown keeps structure, reads image sizes and leaves code untouched", () => {
  const { markdown } = createMarkup(os.tmpdir(), "dark");
  assert.deepEqual(markdown("one\ntwo<br>three"), [["p", {}, "one", " ", "two", ["br", {}], "three"]]);
  assert.deepEqual(markdown("`<b>x</b>`"), [["p", {}, ["code", {}, "<b>x</b>"]]]);
  assert.deepEqual(plain(markdown('<img src="https://example.com/a.png" width="40">').flat(3).find((part) => typeof part === "object" && "url" in part && part.url)), { url: "https://example.com/a.png", width: 40 });
  assert.equal(JSON.stringify(markdown("![x](http://example.com/a.png)")).includes("http://"), false);
});

test("images pick the theme, fall back and never leave https or the filesystem", (t) => {
  const assets = fs.mkdtempSync(path.join(os.tmpdir(), "bridge-images-"));
  t.after(() => fs.rmSync(assets, { recursive: true, force: true }));
  for (const name of ["icon.png", "icon@dark.png"]) fs.writeFileSync(path.join(assets, name), "");
  const drawn = (theme: Theme) => (value: unknown) => plain(createMarkup(assets, theme).image(value));
  const [dark, light] = [drawn("dark"), drawn("light")];
  assert.equal(dark("icon.png").file, path.join(assets, "icon@dark.png"));
  assert.equal(light("icon.png").file, path.join(assets, "icon.png"));
  assert.deepEqual(light({ source: { light: "https://a.example/l", dark: "https://a.example/d" } }), { url: "https://a.example/l" });
  assert.equal(dark("🎲").text, "🎲");
  assert.equal(dark({ source: "missing.png", fallback: "icon.png" }).file, path.join(assets, "icon@dark.png"));
  for (const source of ["http://a.example/x.png", "file:///etc/passwd", "missing.png", ""]) assert.equal(dark(source), undefined);
});

test("a view that waits for sign-in appears once access is granted", { timeout: 6000 }, async (t) => {
  const view = command(t, `
    import { use } from "react";
    import { List } from "@raycast/api";
    let access;
    function Issues() {
      access ??= new Promise((resolve) => setTimeout(() => resolve("granted"), 60));
      return <List><List.Item title={use(access)}/></List>;
    }
    export default Issues;`);
  assert.equal((await view.run()).view.items[0].title, "granted");
});

test("packages shipped with an extension share its React and API", { timeout: 6000 }, async (t) => {
  const view = command(t, `
    const { useGreeting } = require("shared-hooks");
    const { List, getSelectedText } = require("@raycast/api");
    const { useEffect, useState, createElement: h } = require("react");
    module.exports.default = () => {
      const [note, setNote] = useState("");
      useEffect(() => { getSelectedText().catch(() => setNote("none")); }, []);
      return h(List, null, h(List.Item, { title: useGreeting(), subtitle: note }));
    };`, { release: false }, {
    "node_modules/shared-hooks/package.json": '{"name":"shared-hooks","main":"index.js"}',
    "node_modules/shared-hooks/index.js": `
      const { useState } = require("react");
      const { environment } = require("@raycast/api");
      exports.useGreeting = () => useState("Hello " + environment.extensionName)[0];`,
  });
  let reply = await view.run();
  while (!reply.view?.items[0].subtitle) reply = reply.topic === "selection" ? await view.send({ op: "selection", text: "" }) : await view.next();
  assert.deepEqual([reply.view.items[0].title, reply.view.items[0].subtitle], ["Hello sample", "none"]);
});
