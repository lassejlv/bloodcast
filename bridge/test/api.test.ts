import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import test from "node:test";
import { clipboard, extension } from "./bridge.ts";

const limit = { timeout: 20000 };

test("closing the window and going back to the search take Raycast's options", limit, async (t) => {
  const { run, page, act, done, topic } = extension(t, { "pops.tsx": `
    import { Action, ActionPanel, Detail, List, PopToRootType, closeMainWindow, popToRoot } from "@raycast/api";
    const actions = <ActionPanel>
      <Action title="Close" onAction={() => closeMainWindow({ clearRootSearch: true, popToRootType: PopToRootType.Immediate })}/>
      <Action title="Keep" onAction={() => closeMainWindow({ popToRootType: PopToRootType.Suspended })}/>
      <Action title="Home" onAction={() => popToRoot({ clearSearchBar: true })}/>
      <Action.Push title="Open" target={<Detail markdown="Inner" actions={<ActionPanel><Action title="Home" onAction={() => popToRoot()}/></ActionPanel>}/>}/>
    </ActionPanel>;
    export default () => <List><List.Item title={Object.values(PopToRootType).join()} actions={actions}/></List>;` });
  run("pops");
  assert.equal((await page()).items[0].title, "default,immediate,suspended");
  act(0);
  assert.equal((await done()).hide, true);
  run("pops");
  await page();
  act(1);
  await topic("hide");
  assert.equal((await page()).detail, "");
  act(3);
  assert.equal((await page()).detail, "Inner");
  act(0);
  assert.equal((await done()).hide, undefined);
});

test("clearSearchBar empties the search field and tells the extension", limit, async (t) => {
  const { send, run, page, act, until, done } = extension(t, {
    "search.tsx": `
      import { useState } from "react";
      import { Action, ActionPanel, List, clearSearchBar } from "@raycast/api";
      export default function Search() {
        const [text, setText] = useState("");
        return <List onSearchTextChange={setText}><List.Item title={"typed:" + text} actions={<ActionPanel><Action title="Clear" onAction={() => clearSearchBar()}/></ActionPanel>}/></List>;
      }`,
    "quiet.ts": 'import { clearSearchBar, showHUD } from "@raycast/api"; export default async () => { await clearSearchBar({ forceScrollToTop: true }); await showHUD("fine"); };',
  });
  run("search");
  await page();
  send({ op: "search", text: "hello" });
  await until((reply) => reply.items?.[0]?.title === "typed:hello");
  act();
  const cleared = await until((reply) => reply.items?.[0]?.title === "typed:");
  assert.deepEqual([cleared.input, cleared.reset], ["", true]);
  run("quiet");
  assert.equal((await done()).message, "fine");
});

test("concealed copies go through the app and never through a plain clipboard tool", { ...limit, skip: clipboard.skip }, async (t) => {
  const { dir, run, page, act, topic, done } = extension(t, { "vault.tsx": `
    import { Action, ActionPanel, Clipboard, List } from "@raycast/api";
    export default () => <List><List.Item title="Login" actions={<ActionPanel>
      <Action.CopyToClipboard title="Password" content="hunter2" concealed/>
      <Action.CopyToClipboard title="Code" content={123456} transient/>
      <Action title="File" onAction={() => Clipboard.copy({ file: "package.json" }, { concealed: true })}/>
    </ActionPanel>}/></List>;` });
  if (process.platform !== "win32") fs.writeFileSync(path.join(dir, "clipboard"), "untouched");
  for (const [action, text] of ["hunter2", "123456"].entries()) {
    run("vault");
    await page();
    act(action);
    assert.deepEqual(await topic("copy"), { topic: "copy", text, view: undefined });
    assert.equal((await done()).error, undefined);
  }
  run("vault");
  await page();
  act(2);
  const file = await topic("copy-file");
  assert.equal(path.basename(file.text), "package.json");
  assert.equal(file.concealed, true);
  if (process.platform !== "win32") assert.equal(clipboard.read(), "untouched");
});

test("the app behind the launcher is known, also when asked twice at once", limit, async (t) => {
  const { send, run, until, topic, done } = extension(t, { "front.ts": `
    import { getFrontmostApplication, showHUD } from "@raycast/api";
    export default async () => {
      const apps = await Promise.all([getFrontmostApplication(), getFrontmostApplication()]).catch((error) => error.message);
      await showHUD(JSON.stringify(apps));
    };` });
  const app = { name: "TextEdit", localizedName: "TextEdit", path: "/System/Applications/TextEdit.app", bundleId: "com.apple.TextEdit" };
  run("front");
  await topic("frontmost");
  await topic("frontmost");
  send({ op: "frontmost", id: "", app: { ...app, handle: "12" } });
  assert.deepEqual(JSON.parse((await done()).message), [app, app]);
  run("front");
  await topic("frontmost");
  send({ op: "frontmost", id: "" });
  assert.match((await until((reply) => reply.done)).message, /frontmost/);
});

test("the default application of a file is found", { ...limit, skip: process.platform === "linux" }, async (t) => {
  const { dir, run, done } = extension(t, { "opener.ts": `
    import { getDefaultApplication, showHUD } from "@raycast/api";
    export default async ({ arguments: { file } }) => showHUD(JSON.stringify(await getDefaultApplication(file).catch((error) => error.message)));` });
  const file = path.join(dir, "note.txt");
  fs.writeFileSync(file, "hello");
  run("opener", { args: { file } });
  const app = JSON.parse((await done()).message);
  assert.ok(app.name && fs.existsSync(app.path), JSON.stringify(app));
  run("opener", { args: { file: "https://example.com/a?b=c" } });
  const browser = JSON.parse((await done()).message);
  assert.ok(browser.name && fs.existsSync(browser.path), JSON.stringify(browser));
  const odd = path.join(dir, "note.cuebar-unknown");
  fs.writeFileSync(odd, "hello");
  run("opener", { args: { file: odd } });
  assert.match(JSON.parse((await done()).message), /No application/);
});

test("browser tabs and window management exist and say that they don't work yet", limit, async (t) => {
  const { run, done } = extension(t, { "later.ts": `
    import { BrowserExtension, WindowManagement, environment, showHUD } from "@raycast/api";
    const said = (call) => call.then(() => "worked", (error) => error.message);
    export default async () => showHUD(JSON.stringify([
      environment.canAccess(BrowserExtension), environment.canAccess(WindowManagement), WindowManagement.DesktopType.FullScreen,
      await said(BrowserExtension.getTabs()), await said(BrowserExtension.getContent({ format: "text" })),
      await said(WindowManagement.getActiveWindow()), await said(WindowManagement.getWindowsOnActiveDesktop()),
      await said(WindowManagement.getDesktops()), await said(WindowManagement.setWindowBounds({ id: "1", bounds: "fullscreen" })),
    ]));` });
  run("later");
  const [tabs, windows, kind, ...messages] = JSON.parse((await done()).message);
  assert.deepEqual([tabs, windows, kind], [false, false, "FullScreen"]);
  assert.equal(messages.length, 6);
  for (const message of messages) assert.match(message, /Cuebar/);
});

test("names from older versions of Raycast's API still work", limit, async (t) => {
  const { run, page, done } = extension(t, {
    "old.tsx": `
      import { ActionPanel, ActionPanelItem, ActionPanelSection, CopyToClipboardAction, ImageMask, List, ListItem, ListSection, OpenInBrowserAction, PushAction, render, Detail } from "@raycast/api";
      function Command() {
        return <List><ListSection title="Old"><ListItem title="Row" icon={{ source: "https://example.com/a.png", mask: ImageMask.Circle }} actions={<ActionPanel><ActionPanelSection>
          <OpenInBrowserAction url="https://example.com"/>
          <CopyToClipboardAction content="x"/>
          <PushAction title="More" target={<Detail markdown="More"/>}/>
          <ActionPanelItem title="Plain" onAction={() => {}}/>
        </ActionPanelSection></ActionPanel>}/></ListSection></List>;
      }
      render(<Command/>);`,
    "form.tsx": `
      import { ActionPanel, Form, FormCheckbox, FormDropdown, FormDropdownItem, FormTextField, SubmitFormAction } from "@raycast/api";
      export default () => <Form actions={<ActionPanel><SubmitFormAction title="Send" onSubmit={() => {}}/></ActionPanel>}>
        <FormTextField id="a" title="A"/><FormCheckbox id="b" label="B"/>
        <FormDropdown id="c" title="C"><FormDropdownItem value="1" title="One"/></FormDropdown>
      </Form>;`,
    "data.ts": `
      import { AlertActionStyle, ToastStyle, getLocalStorageItem, preferences, randomId, setLocalStorageItem, showHUD, allLocalStorageItems, unstable_AI } from "@raycast/api";
      export default async () => {
        await setLocalStorageItem("a", "1");
        await showHUD(JSON.stringify([await getLocalStorageItem("a"), await allLocalStorageItems(), ToastStyle.Failure, AlertActionStyle.Destructive, preferences.name.value, typeof randomId(), typeof unstable_AI.ask]));
      };`,
  }, { preferences: [{ name: "name", type: "textfield", default: "Lasse" }] });
  run("old");
  const list = await page();
  assert.deepEqual(list.groups, ["Old"]);
  assert.deepEqual(list.items[0].actions, ["Open in Browser", "Copy to Clipboard", "More", "Plain"]);
  assert.equal(list.view.items[0].image.mask, "circle");
  run("form");
  assert.deepEqual((await page()).view.fields.map(({ kind }: { kind: string }) => kind), ["text", "check", "choice"]);
  run("data");
  assert.deepEqual(JSON.parse((await done()).message), ["1", { a: "1" }, "FAILURE", "destructive", "Lasse", "string", "function"]);
});
