import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import test from "node:test";
import { extension, type Reply, written } from "./bridge.ts";

const limit = { timeout: 20000 };

// What extensions ask for and once got no answer to.

test("toast buttons run their action, also after the command is done", limit, async (t) => {
  const { dir, send, run, page, act, done, topic, until } = extension(t, {
    "list.tsx": `
      import { Action, ActionPanel, List, popToRoot, showToast, Toast } from "@raycast/api";
      const fail = () => showToast({ style: Toast.Style.Failure, title: "Upload failed", message: "No network",
        primaryAction: { title: "Retry", onAction: (toast) => { toast.style = Toast.Style.Success; toast.title = "Uploaded"; toast.message = undefined; toast.primaryAction = undefined; } },
        secondaryAction: { title: "Explain", onAction: () => { throw new Error("The server said no"); } } });
      export default () => <List><List.Item title="File" actions={<ActionPanel>
        <Action title="Upload" onAction={fail}/><Action title="Leave" onAction={async () => { await fail(); await popToRoot(); }}/>
      </ActionPanel>}/></List>;`,
    "copy.ts": `
      import fs from "node:fs";
      import { showHUD } from "@raycast/api";
      export default () => showHUD("Created", { primaryAction: { title: "Undo", onAction: () => fs.writeFileSync("undone", "yes") } });`,
  });
  run("list");
  await page();
  act(0);
  const failed = await until((reply) => reply.message);
  assert.deepEqual([failed.message, failed.style, failed.buttons], ["Upload failed: No network", "failure", ["Retry", "Explain"]]);
  send({ op: "toast", id: "", action: 0 });
  const retried = await until((reply) => reply.message === "Uploaded");
  assert.deepEqual([retried.style, retried.buttons], ["success", ["Explain"]]);

  act(1);
  const last = await done();
  assert.deepEqual([last.message, last.buttons, last.working], ["Upload failed: No network", ["Retry", "Explain"], undefined]);
  const { id } = await topic("busy");
  send({ op: "toast", id, action: 1 });
  assert.deepEqual(await topic("notice"), { topic: "notice", id, message: "The server said no", style: "failure", view: undefined });
  await topic("rest");

  for (const [action, undone] of [[undefined, false], [0, true]] as const) {
    run("copy");
    assert.deepEqual((await done()).buttons, ["Undo"]);
    const { id } = await topic("busy");
    send({ op: "toast", id, ...(action === undefined ? {} : { action }) });
    await topic("rest");
    assert.equal(fs.existsSync(path.join(dir, "extensions", "sample", "undone")), undone);
  }
});

test("leaving a command by hand ends it, with or without buttons on its toast", limit, async (t) => {
  const { send, run, page, act, done, until } = extension(t, { "list.tsx": `
    import { Action, ActionPanel, List, showToast } from "@raycast/api";
    export default () => <List><List.Item title="File" actions={<ActionPanel>
      <Action title="Save" onAction={() => showToast({ title: "Saved", primaryAction: { title: "Undo", onAction() {} } })}/>
    </ActionPanel>}/></List>;` });
  run("list");
  await page();
  act();
  await until((reply) => reply.buttons);
  send({ op: "back" });
  await done();
  run("list");
  // Nothing in between, so no process was kept.
  assert.equal((await until(() => true)).items?.[0]?.title, "File");
});

test("the search field follows searchText without getting in the way of typing", limit, async (t) => {
  const { send, run, page, act, until } = extension(t, { "search.tsx": `
    import { useState } from "react";
    import { Action, ActionPanel, List } from "@raycast/api";
    export default function Search() {
      const [text, setText] = useState("start");
      const [slow, setSlow] = useState(false);
      return <List searchText={text} filtering={false} onSearchTextChange={(next) => slow ? setTimeout(() => setText(next), 150) : setText(next)}>
        <List.Item title={"has " + text} actions={<ActionPanel>
          <Action title="Empty" onAction={() => setText("")}/><Action title="Slow" onAction={() => setSlow(true)}/>
        </ActionPanel>}/>
      </List>;
    }` });
  run("search");
  const first = await page();
  assert.deepEqual([first.input, first.reset], ["start", true]);
  send({ op: "search", text: "starts" });
  const typed = await until((reply) => reply.items?.[0]?.title === "has starts");
  assert.deepEqual([typed.input, typed.reset], ["starts", undefined]);
  act(0);
  const emptied = await until((reply) => reply.items?.[0]?.title === "has ");
  assert.deepEqual([emptied.input, emptied.reset], ["", true]);
  act(1);
  await page();
  send({ op: "search", text: "a" });
  await new Promise((resolve) => setTimeout(resolve, 75));
  send({ op: "search", text: "ab" });
  const late: Reply[] = [];
  await until((reply) => { late.push(reply); return reply.items?.[0]?.title === "has ab"; });
  assert.ok(late.some((reply) => reply.items?.[0]?.title === "has a"));
  assert.ok(late.every((reply) => !reply.reset));
});

test("a submenu that loads when it's opened gets a page, and choosing something goes back", limit, async (t) => {
  const { send, run, page, act, until } = extension(t, { "move.tsx": `
    import { useState } from "react";
    import { Action, ActionPanel, Detail, List, showToast } from "@raycast/api";
    function Move({ name }) {
      const [lists, setLists] = useState([]);
      return <ActionPanel.Submenu title="Move to…" onOpen={() => new Promise((resolve) => setTimeout(() => { setLists(["Inbox", "Later"]); resolve(); }, 50))}>
        {lists.map((list) => <Action key={list} title={list} onAction={() => showToast({ title: name + " to " + list })}/>)}
        {lists.length > 0 && <ActionPanel.Section title="More"><Action.Push title="New…" target={<Detail markdown="New list"/>}/></ActionPanel.Section>}
      </ActionPanel.Submenu>;
    }
    const panel = (name) => <ActionPanel><Action title="Open" onAction={() => {}}/><Move name={name}/>
      <ActionPanel.Submenu title="Copy"><Action title="As Text" onAction={() => {}}/></ActionPanel.Submenu></ActionPanel>;
    export default () => <List><List.Item title="One" actions={panel("One")}/><List.Item title="Two" actions={panel("Two")}/></List>;` });
  run("move");
  assert.deepEqual((await page()).items[1].actions, ["Open", "Move to…", "As Text"]);
  act(1, 1);
  const waiting = await page();
  assert.deepEqual([waiting.title, waiting.loading, waiting.depth, waiting.items.length], ["Move to…", true, 1, 0]);
  const loaded = await until((reply) => reply.items?.length && !reply.loading);
  assert.deepEqual(loaded.items.map(({ title }: Reply) => title), ["Inbox", "Later", "New…"]);
  assert.deepEqual(loaded.groups, ["", "", "More"]);
  send({ op: "search", text: "lat" });
  assert.equal((await until((reply) => reply.items?.length === 1)).items[0].title, "Later");
  act(0, 0);
  const moved = await until((reply) => reply.message);
  assert.deepEqual([moved.message, moved.depth, moved.items.length], ["Two to Later", 0, 2]);
  act(1, 0);
  await until((reply) => reply.items?.length === 3 && !reply.loading);
  act(0, 2);
  const pushed = await until((reply) => reply.detail === "New list");
  assert.equal(pushed.depth, 1);
  send({ op: "back" });
  assert.equal((await until((reply) => reply.depth === 0)).items.length, 2);
});

test("a HUD closes the launcher, and the action goes on", limit, async (t) => {
  const { dir, run, page, act, done, topic } = extension(t, {
    "list.tsx": `
      import fs from "node:fs";
      import { Action, ActionPanel, List, PopToRootType, showHUD } from "@raycast/api";
      export default () => <List><List.Item title="Row" actions={<ActionPanel>
        <Action title="Say" onAction={async () => { await showHUD("Done"); await new Promise((resolve) => setTimeout(resolve, 300)); fs.writeFileSync("after", "yes"); }}/>
        <Action title="Stay" onAction={() => showHUD("Still here", { popToRootType: PopToRootType.Suspended })}/>
      </ActionPanel>}/></List>;`,
    "plain.ts": 'import { showHUD } from "@raycast/api"; export default () => showHUD("Plain");',
  });
  run("list");
  await page();
  act(0);
  assert.deepEqual(await done(), { done: true, hide: true, message: "Done", view: undefined });
  await written(path.join(dir, "extensions", "sample", "after"));
  await topic("rest");
  run("list");
  await page();
  act(1);
  await topic("hide");
  assert.equal((await page()).message, "Still here");
  run("plain");
  assert.deepEqual(await done(), { done: true, hide: true, message: "Plain", view: undefined });
});

const form = `
  import { useRef, useState } from "react";
  import { Action, ActionPanel, Form, popToRoot } from "@raycast/api";
  export default function Command({ draftValues }) {
    const name = useRef(null);
    const [heard, setHeard] = useState("");
    return <Form enableDrafts actions={<ActionPanel><Action.SubmitForm title="Send" onSubmit={async (values) => {
      if (!values.name) { name.current.focus(); return false; }
      await popToRoot();
    }}/></ActionPanel>}>
      <Form.Description text={JSON.stringify([draftValues ?? null, draftValues?.day instanceof Date, heard])}/>
      <Form.TextField id="name" title="Name" ref={name} defaultValue={draftValues?.name}/>
      <Form.Dropdown id="kind" title="Kind" storeValue onChange={setHeard}><Form.Dropdown.Item value="a" title="A"/><Form.Dropdown.Item value="b" title="B"/></Form.Dropdown>
      <Form.DatePicker id="day" title="Day" storeValue/>
      <Form.PasswordField id="pin" title="PIN" storeValue/>
    </Form>;
  }`;

const shown = ({ view }: Reply) => {
  const [text, ...fields] = view.fields;
  return { told: JSON.parse(text.text), fields: Object.fromEntries(fields.map(({ id, value }: Reply) => [id, value])), focused: fields.map(({ focused }: Reply) => focused) };
};

test("forms remember stored values, keep a draft until it's sent and move the cursor", limit, async (t) => {
  const { state, send, run, page, until, done } = extension(t, { "form.tsx": form });
  const change = async (id: string, value: unknown) => {
    send({ op: "field", id, event: "change", value, revision: 1 });
    await page();
  };
  const day = "2026-12-24T12:00:00.000Z";
  run("form");
  assert.deepEqual(shown(await page()).told, [null, false, ""]);
  send({ op: "submit", action: 0 });
  const refused = await until((reply) => reply.jump);
  assert.deepEqual(shown(refused).focused, [1, undefined, undefined, undefined]);
  assert.equal(refused.items[refused.selected].id, "name");
  await change("kind", "b");
  await change("day", day);
  await change("name", "Las");
  await change("pin", "1234");
  send({ op: "close" });
  await done();
  assert.doesNotMatch(fs.readFileSync(path.join(state, "cache.json"), "utf8"), /1234/);

  run("form");
  const drafted = shown(await page());
  assert.deepEqual(drafted.told.slice(0, 2), [{ name: "Las", kind: "b", day }, true]);
  assert.equal(drafted.fields.name, "Las");
  await change("kind", "b");
  await change("day", day);
  send({ op: "submit", action: 0 });
  await done();

  run("form");
  let sent = shown(await page());
  if (sent.told[2] !== "b") sent = shown(await page());
  assert.deepEqual(sent.told, [null, false, "b"]);
  assert.deepEqual([sent.fields.kind, sent.fields.day, sent.fields.name], ["b", day, ""]);
  assert.doesNotMatch(fs.readFileSync(path.join(state, "cache.json"), "utf8"), /1234/);
});

test("going back calls onPop, however the page was opened", limit, async (t) => {
  const { send, run, page, act, until } = extension(t, { "pages.tsx": `
    import { useState } from "react";
    import { Action, ActionPanel, Detail, List, useNavigation } from "@raycast/api";
    function Inner() { const { pop } = useNavigation(); return <Detail markdown="Inner" actions={<ActionPanel><Action title="Back" onAction={pop}/></ActionPanel>}/>; }
    export default function Pages() {
      const { push } = useNavigation();
      const [count, setCount] = useState(0);
      const more = () => setCount((count) => count + 1);
      return <List><List.Item title={"back " + count} actions={<ActionPanel>
        <Action title="Hook" onAction={() => push(<Inner/>, more)}/><Action.Push title="Action" target={<Inner/>} onPop={more}/>
      </ActionPanel>}/></List>;
    }` });
  run("pages");
  await page();
  act(0);
  await until((reply) => reply.detail === "Inner");
  send({ op: "back" });
  await until((reply) => reply.items?.[0]?.title === "back 1");
  act(1);
  await until((reply) => reply.detail === "Inner");
  act(0);
  await until((reply) => reply.items?.[0]?.title === "back 2");
});

test("dialogs show their icon and buttons, and can be told not to ask again", limit, async (t) => {
  const { send, run, done, topic, until, page } = extension(t, { "ask.ts": `
    import { Alert, Icon, confirmAlert, showHUD } from "@raycast/api";
    export default async () => showHUD(String(await confirmAlert({
      title: "Empty the list?", message: "This can't be undone.", icon: Icon.Trash, rememberUserChoice: true,
      primaryAction: { title: "Empty", style: Alert.ActionStyle.Destructive }, dismissAction: { title: "Keep It" },
    })));` });
  const answer = async (remember: boolean) => {
    run("ask");
    const question = await topic("confirm");
    send({ op: "confirm", id: "", accepted: true, remember });
    assert.equal((await done()).message, "true");
    return question;
  };
  const { text, cancel, icon, style, remember } = await answer(false);
  assert.deepEqual([text, cancel, JSON.parse(icon), style, remember], ["Empty", "Keep It", { symbol: "Trash" }, "destructive", true]);
  await answer(true);
  run("ask");
  assert.equal((await until((reply) => reply.done || reply.topic === "confirm")).message, "true");
  run("ask", { configure: true });
  assert.deepEqual((await page()).items[0].actions, ["Reset Confirmation Dialogs"]);
  send({ op: "action", index: 0, action: 0 });
  await done();
  await answer(false);
});
