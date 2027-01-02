import assert from "node:assert/strict";
import { type ChildProcess, spawn } from "node:child_process";
import { once } from "node:events";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test, { type TestContext } from "node:test";
import * as Context from "effect/Context";
import { makeBoundary } from "../src/boundary.ts";
import { Keyring } from "../src/keyring.ts";
import { preferenceData } from "../src/state.ts";
import { secretStore } from "../src/tokens.ts";
import * as bridge from "./bridge.ts";
import { type Connect, keyring, services } from "./effects.ts";

function project(t: TestContext, source: string, manifest: object = {}, command: object = {}) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "bridge-advanced-"));
  const state = path.join(dir, "state");
  const assets = path.join(dir, "assets");
  const entry = path.join(dir, "example.tsx");
  fs.mkdirSync(assets);
  fs.mkdirSync(state);
  fs.writeFileSync(entry, source);
  let running: ChildProcess | undefined;
  t.after(() => bridge.clean(dir, running));
  function worker(configure = false) {
    const child = spawn(bridge.command, bridge.worker, {
      cwd: dir,
      stdio: ["ignore", "ignore", "ignore", "ipc"],
      env: { ...process.env, NODE_ENV: "production" },
    });
    running?.kill();
    running = child;
    async function send(request: object): Promise<bridge.Reply> {
      const reply = once(child, "message");
      child.send(request);
      return (await reply)[0];
    }
    return {
      run: () => send({
        command: { name: "example", mode: "view", ...command }, manifest, args: {},
        entry, assets, state, configure, folder: "sample",
      }),
      search: (text: string) => send({ op: "search", text }),
      action: (index: number, action = 0) => send({ op: "action", index, action }),
      back: () => send({ op: "back" }),
    };
  }
  return { state, assets, worker };
}

test("grid filters local assets and preserves actions, item hints and column count", { timeout: 5000 }, async (t) => {
  const { assets, worker } = project(t, `
    import { Grid, Action, ActionPanel, showHUD } from "@raycast/api";
    export default () => <Grid columns={3} fit={Grid.Fit.Contain} inset={Grid.Inset.Small}>
      <Grid.Section>
        <Grid.Item content={{ value: { source: "tile.png" }, tooltip: "Example" }} id="local"
          actions={<ActionPanel><Action title="Pick" onAction={() => showHUD("Selected")}/></ActionPanel>}/>
        <Grid.Item content="https://example.org/not-downloaded.png" title="Remote" />
      </Grid.Section>
    </Grid>`);
  const tile = path.join(assets, "tile.png");
  fs.writeFileSync(tile, "fixture");
  const view = worker();
  const grid = await view.run();
  assert.equal(grid.grid, true);
  assert.equal(grid.columns, 3);
  assert.equal(grid.items[0].icon, tile);
  assert.equal(grid.items[1].icon, "");
  assert.equal((await view.search("example")).items.length, 1);
  assert.equal((await view.action(0)).message, "Selected");
});

test("forms cancel drafts, commit controlled edits, toggle fields, validate and submit typed values", { timeout: 6000 }, async (t) => {
  const { worker } = project(t, `
    import { useState } from "react";
    import { Form, Action, ActionPanel, showHUD } from "@raycast/api";
    export default function Command() {
      const [name, setName] = useState("Alice");
      const [error, setError] = useState("");
      return <Form actions={<ActionPanel>
        <Action.SubmitForm title="Send" onSubmit={async values => {
          if (!values.name) { setError("Missing name"); return false; }
          await showHUD(JSON.stringify(values));
        }}/>
      </ActionPanel>}>
        <Form.TextField id="name" title="Name" value={name} error={error}
          onChange={(value) => { setName(value); setError(""); }} />
        <Form.Checkbox id="enabled" label="Enabled"/>
        <Form.Dropdown id="kind" title="Kind">
          <Form.Dropdown.Section title="Types">
            <Form.Dropdown.Item title="Small" value="s"/>
            <Form.Dropdown.Item title="Large" value="l"/>
          </Form.Dropdown.Section>
        </Form.Dropdown>
        <Form.TextArea id="memo" title="Memo" defaultValue="Hi"/>
      </Form>
    }`);
  const form = worker();
  const start = await form.run();
  assert.equal(start.items[0].subtitle, "Alice");
  assert.equal(start.items[4].title, "Send");
  const editor = await form.action(0);
  assert.equal(editor.input, "Alice");
  assert.equal(editor.depth, 1);
  await form.search("draft");
  assert.equal((await form.back()).items[0].subtitle, "Alice");
  await form.action(0);
  await form.search("");
  await form.action(0);
  assert.match((await form.action(4)).items[0].subtitle, /Missing name/);
  await form.action(0);
  await form.search("Bob");
  const edited = await form.action(0);
  assert.equal(edited.depth, 0);
  assert.equal(edited.items[0].subtitle, "Bob");
  await form.action(1);
  const choices = await form.action(2);
  assert.equal(choices.items[1].title, "Large");
  await form.action(1);
  const result = await form.action(4);
  assert.deepEqual(JSON.parse(result.message), { name: "Bob", enabled: true, kind: "l", memo: "Hi" });
});

test("password fields never show values and reach the extension on submit", { timeout: 5000 }, async (t) => {
  const { worker } = project(t, `
    import { Form, Action, ActionPanel, showHUD } from "@raycast/api";
    export default () => <Form actions={<ActionPanel><Action.SubmitForm onSubmit={({ value }) => showHUD("length " + value.length)}/></ActionPanel>}>
      <Form.PasswordField title="Credential" id="value" defaultValue="must-not-appear" />
    </Form>`);
  const form = worker();
  const editor = [await form.run(), await form.action(0), await form.search("typed-secret")];
  for (const view of editor) assert.doesNotMatch(JSON.stringify(view), /must-not-appear|typed-secret/);
  assert.equal(editor[1]?.secret, true);
  const edited = await form.action(0);
  assert.doesNotMatch(JSON.stringify(edited), /typed-secret/);
  assert.equal((await form.action(1)).message, "length 12");
});

test("password preferences go to the keyring, survive a blank form and can be removed", () => {
  const state = fs.mkdtempSync(path.join(os.tmpdir(), "bridge-secret-"));
  const kept = new Map<string, string>();
  const connect: Connect = (account) => ({
    getPassword: () => kept.get(account) ?? null, setPassword: (value) => { kept.set(account, value); }, deleteCredential: () => kept.delete(account),
  });
  const using = (connect: Connect) => makeBoundary(Context.add(services, Keyring, keyring(connect)));
  const file = path.join(state, "preferences.json");
  fs.writeFileSync(file, JSON.stringify({ token: "old-plain", name: "Lasse" }));
  const open = () => {
    const { fields, save } = using(connect).sync(preferenceData({
      state, command: { name: "run" }, secrets: secretStore("sample"),
      manifest: { preferences: [{ name: "token", title: "Token", type: "password", required: true }, { name: "name", title: "Name", type: "textfield" }] },
    }));
    return { fields, save: (values: Record<string, unknown>) => using(connect).sync(save(values)) };
  };
  const token = () => open().fields[0]?.resolved;
  assert.equal(token(), "old-plain");
  open().save({ "extension:token": "new-secret", "extension:name": "Lasse" });
  assert.deepEqual([...kept.keys()], ["sample:preferences"]);
  assert.deepEqual(JSON.parse(fs.readFileSync(file, "utf8")), { name: "Lasse" });
  open().save({ "extension:token": undefined, "extension:name": "Lasse" });
  assert.equal(token(), "new-secret");
  open().save({ "extension:token": "" });
  assert.equal(token(), undefined);
  assert.equal(kept.size, 0);
  const locked = using(() => { throw new Error("locked"); });
  assert.throws(() => locked.sync(secretStore("sample").save({ a: "secret" })),
    (error) => error instanceof Error && /keyring/.test(error.message) && !error.message.includes("secret"));
  fs.rmSync(state, { recursive: true });
});

test("configuration skips source evaluation, preserves unknown keys and writes only the intended scope", { timeout: 6000 }, async (t) => {
  const { state, worker } = project(t, `
    import fs from "node:fs";
    import { environment, getPreferenceValues, showHUD } from "@raycast/api";
    fs.writeFileSync(environment.supportPath + "/ran", "yes");
    export default () => showHUD(getPreferenceValues().display + "-" + getPreferenceValues().format);
  `, {
    preferences: [
      { name: "display", title: "Display", type: "textfield", required: true },
      { name: "secret", title: "Credential", type: "password" },
    ],
  }, {
    mode: "no-view",
    preferences: [{ name: "format", title: "Format", type: "dropdown", default: "short",
      data: [{ title: "Short", value: "short" }, { title: "Long", value: "long" }] }],
  });
  const settings = path.join(state, "preferences.json");
  const previous = { custom: 12, secret: "not-for-ui", $commands: { other: { debug: true }, example: { extra: 3 } } };
  fs.writeFileSync(settings, JSON.stringify(previous));
  const form = worker(true);
  const first = await form.run();
  assert.ok(!fs.existsSync(path.join(state, "ran")));
  assert.doesNotMatch(JSON.stringify(first), /not-for-ui/);
  assert.equal(first.items[1].subtitle, "••••••••");
  assert.equal(first.items[2].subtitle, "Short");
  assert.match((await form.action(3)).message, /required/i);
  await form.action(0);
  await form.search("Friendly");
  await form.action(0);
  await form.action(2);
  await form.action(1);
  assert.ok((await form.action(3)).done);
  assert.deepEqual(JSON.parse(fs.readFileSync(settings, "utf8")), {
    ...previous, display: "Friendly", $commands: { ...previous.$commands, example: { extra: 3, format: "long" } },
  });
  assert.equal((await worker().run()).message, "Friendly-long");
});

test("the grid accessory action opens searchable choices and applies the selection", { timeout: 5000 }, async (t) => {
  const { worker } = project(t, `
    import { useState } from "react";
    import { Grid } from "@raycast/api";
    export default function Command() {
      const [selected, select] = useState("red");
      return <Grid searchBarAccessory={<Grid.Dropdown tooltip="Select color" value={selected} onChange={select}>
        <Grid.Dropdown.Item title="Red" value="red" />
        <Grid.Dropdown.Item title="Blue" value="blue" />
      </Grid.Dropdown>}>
        <Grid.Item title={selected} content={{ color: selected }} />
      </Grid>
    }`);
  const grid = worker();
  assert.equal((await grid.run()).items[0].actions[0], "Select color");
  await grid.action(0);
  assert.equal((await grid.search("blue")).items.length, 1);
  assert.equal((await grid.action(0)).items[0].title, "blue");
});

test("tag and date pickers submit arrays and Dates and reject invalid input", { timeout: 5000 }, async (t) => {
  const { worker } = project(t, `
    import { Form, ActionPanel, Action, showHUD } from "@raycast/api";
    export default () => <Form actions={<ActionPanel><Action.SubmitForm
      onSubmit={({tags, day}) => showHUD(tags.join(",") + ":" + day.getUTCDate())}/></ActionPanel>}>
      <Form.TagPicker title="Tags" id="tags">
        <Form.TagPicker.Item title="One" value="first" />
        <Form.TagPicker.Item title="Two" value="second" />
      </Form.TagPicker>
      <Form.DatePicker title="Date" id="day" type={Form.DatePicker.Type.Date} />
    </Form>`);
  const form = worker();
  await form.run();
  await form.action(0);
  await form.action(1);
  await form.action(2);
  await form.action(0);
  await form.action(1);
  await form.search("not a date");
  assert.match((await form.action(0)).message, /valid date/);
  await form.search("2025-04-21");
  await form.action(0);
  assert.equal((await form.action(2)).message, "first,second:21");
});

test("OAuth token storage is exposed only to the current worker, never written into state", { timeout: 5000 }, async (t) => {
  const { worker, state } = project(t, `
    import { OAuth, showHUD } from "@raycast/api";
    const client = new OAuth.PKCEClient({ providerName: "Unit", redirectMethod: OAuth.RedirectMethod.Web });
    export default async function Command() {
      if (await client.getTokens()) throw new Error("unexpected persisted tokens");
      await client.setTokens({ accessToken: "fixture-token", expiresIn: 3600 });
      const stored = await client.getTokens();
      if (stored.accessToken === "fixture-token" && !stored.isExpired()) await showHUD("OK");
    }`, {}, { mode: "no-view" });
  for (let i = 0; i < 2; i++) assert.deepEqual(await worker().run(), { done: true, hide: true, message: "OK" });
  assert.deepEqual(fs.readdirSync(state), []);
});
