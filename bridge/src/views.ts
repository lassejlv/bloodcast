import { createElement as h, type ComponentType, type ReactNode, useEffect, useState } from "react";
import {
  type Navigation, type Submission, SubmitForm, accessoryAction, changeField, createForm, fieldValues, formRows, formView, options, pack, unpack,
} from "./forms.ts";
import { iconPath } from "./icons.ts";
import { endWhenIdle } from "./line.ts";
import { type Markup, type Theme, createMarkup, text } from "./markup.ts";
import type { Native } from "./native.ts";
import type { Container, Node, Props, Value } from "./nodes.ts";
import type { WorkerMessage, WorkerRequest } from "./protocol.ts";
import { flush, mount } from "./renderer.ts";
import type { Storage } from "./state.ts";
import type { Choice, Offers } from "./toasts.ts";

const Section = "section";
const EmptyView = (props: Props) => h("empty", props, props.actions);
const Detail = Object.assign((props: Props) => h("detail", props, props.metadata, props.actions), {
  Metadata: Object.assign(({ children }: Props) => h("metadata", null, children), {
    Label: "label", Link: "link", Separator: "separator",
    TagList: Object.assign((props: Props) => h("tags", props), { Item: "tag" }),
  }),
});
const Item = Object.assign((props: Props) => h("item", props, props.actions, props.detail), { Detail });
const List = Object.assign((props: Props) => h("list", props, props.children, props.actions, props.searchBarAccessory), {
  Section, EmptyView, Item,
});
const Grid = Object.assign((props: Props) => h("grid", props, props.children, props.actions, props.searchBarAccessory), {
  Item, Section, EmptyView,
  ItemSize: { Small: "small", Medium: "medium", Large: "large" },
  Fit: { Contain: "contain", Fill: "fill" },
  Inset: { Zero: "zero", Small: "sm", Medium: "md", Large: "lg" },
  AspectRatio: {
    One: "1", ThreeToTwo: "3/2", TwoToThree: "2/3", FourToThree: "4/3",
    ThreeToFour: "3/4", SixteenToNine: "16/9", NineToSixteen: "9/16",
  },
});

// A submenu is shown where it is, as a section. One that loads when it's opened gets a page of its own.
const Submenu = (props: Props) => h(props.onOpen ? "submenu" : "group", props);
const ActionPanel = Object.assign(({ children }: Props) => h("panel", null, children), {
  Section: "group", Submenu, Item: "action",
});

/** A page on the stack. */
interface Screen extends Container {
  readonly number: number;
  /** What's in the search field. */
  text: string;
  /** The last change of each form field that the app knows of. */
  readonly revisions: Record<string, unknown>;
  unmount: () => void;
  /** The id of the selected row. */
  selected?: string | undefined;
  /** The row that the extension last asked to select. */
  requested?: unknown;
  /** The row that the extension last heard of. */
  announced?: string | null;
  /** The actions of every row in the last snapshot. */
  actions?: ReadonlyArray<ReadonlyArray<Props>>;
  ids?: ReadonlyArray<string>;
  details?: ReadonlyArray<Node | undefined> | undefined;
  readonly onPop?: (() => unknown) | undefined;
  /** The submenu this page shows, which the page below it keeps up to date. */
  readonly menu?: Menu;
  /** The text that the extension last wanted in the search field. */
  wanted?: unknown;
  /** What the person typed lately, and when. */
  typed?: ReadonlyArray<{ readonly text: string; readonly at: number }>;
  /** How often each form field has asked for the keyboard. */
  focused?: Readonly<Record<string, number>>;
  /** What's saved of a form that isn't submitted yet, as JSON. */
  draft?: string;
}

/** Where to find a submenu, because every drawing of the page below makes a new one. */
interface Menu {
  readonly from: Screen;
  readonly row: string;
  readonly title: string;
  /** Its place among the submenus with the same title. */
  readonly nth: number;
  loading: boolean;
}

interface FoundAction {
  readonly props: Props;
  readonly section?: string | undefined;
}

function nodes(root: Node | undefined, type: string): Node[] {
  if (!root) return [];
  if (root.type === type) return [root];
  if (root.type === "item" || root.type === "detail") return [];
  return root.children.flatMap((child) => nodes(child, type));
}

function detailText(node: Node): string {
  const metadata = node.children.find((child) => child.type === "metadata");
  const fields = metadata?.children.map(({ props, children }) => {
    const value = props.text ?? props.target ?? children.map((child) => text(child.props.text)).join(", ");
    return [props.title, text(value)].filter(Boolean).join(": ");
  }) ?? [];
  return [node.props.markdown, ...fields].filter(Boolean).join("\n\n");
}

function actionsFor(node: Node): FoundAction[] {
  const found: FoundAction[] = [];
  function collect({ type, props, children }: Node, section?: string) {
    if (type === "action") found.push({ props, section });
    if (type === "submenu") found.push({ props: { title: props.title, icon: props.icon, shortcut: props.shortcut, submenu: { type, props, children } }, section });
    if (type === "panel" || type === "group") {
      for (const child of children) collect(child, type === "group" ? props.title || section : section);
    }
  }
  for (const child of node.children) collect(child);
  return found;
}

function listed(root: Node) {
  const found: { readonly node: Node; readonly section: Props | undefined }[] = [];
  function collect(node: Node, section?: Props) {
    for (const child of node.children) {
      if (child.type === "item") found.push({ node: child, section });
      if (child.type === "section") collect(child, child.props);
    }
  }
  collect(root);
  return found;
}

function tileStyle({ columns, aspectRatio, fit, inset }: Props) {
  const [width = 0, height = 1] = aspectRatio ? String(aspectRatio).split("/").map(Number) : [];
  return { columns: columns && Math.max(1, Math.min(8, Math.floor(columns))), fit, inset, aspect: width / height || undefined };
}

function detailView(node: Node | undefined, markup: Markup, page: string) {
  if (!node) return undefined;
  return {
    page,
    markdown: markup.markdown(node.props.markdown), loading: Boolean(node.props.isLoading),
    metadata: markup.metadata(node.children.find((child) => child.type === "metadata")),
  };
}

// Tells an update of the page on screen from a different page.
function pageKey({ number, selected }: Pick<Screen, "number" | "selected">): string {
  return [process.pid, number, selected].join(":");
}

/** What the native page draws. It's sent as JSON in `view`. */
interface View {
  readonly kind: string;
  readonly loading: boolean;
  actions: ReadonlyArray<object>;
  fields?: ReadonlyArray<object>;
  /** Tells an update of a form from another form. */
  page?: string;
  detail?: object | undefined;
  items?: object[];
  sections?: object[];
  empty?: object;
  split?: boolean;
  more?: boolean;
  choices?: ReadonlyArray<object>;
  tile?: object;
}

interface Row {
  readonly id: string;
  readonly title: string;
  readonly subtitle: string;
  readonly icon: string;
  readonly actions: ReadonlyArray<string>;
}

/** A page as plain rows, which every system understands, next to its full description in `view`. */
interface Page {
  readonly items: ReadonlyArray<Row>;
  readonly rows: ReadonlyArray<ReadonlyArray<Props>>;
  detail?: string;
  readonly view?: View;
  readonly title?: string;
  readonly form?: true;
  readonly placeholder?: string;
  readonly groups?: ReadonlyArray<string>;
  /** The detail beside each row. Only lists and grids have these. */
  readonly details?: ReadonlyArray<Node | undefined>;
  readonly secret?: unknown;
  choices?: ReadonlyArray<string>;
  choice?: number;
  loading?: true;
  grid?: true;
  columns?: number;
}

type Handlers = Navigation & Submission & { readonly notify: (text: string) => void };

const sameMenu = (title: string) => ({ title: other, submenu }: Props) => Boolean(submenu) && text(other) === title;

/** A submenu as a list, with a row for each of its actions. */
function menuPage({ from, row, title, nth, loading }: Menu, assets: string, markup: Markup, navigation: Handlers): Node {
  const { items, rows: actions } = rows(from, assets, markup, navigation);
  const found: Node | undefined = actions[items.findIndex(({ id }) => id === row)]?.filter(sameMenu(title))[nth]?.submenu;
  const sections: Node[] = [];
  for (const [index, { props, section }] of (found ? actionsFor({ ...found, type: "panel", children: [{ ...found, type: "panel" }] }) : []).entries()) {
    if (!sections.length || sections.at(-1)?.props.title !== section) sections.push({ type: "section", props: { title: section }, children: [] });
    const action: Node = { type: "action", props, children: [] };
    sections.at(-1)?.children.push({
      type: "item", props: { id: String(index), title: props.title, icon: props.icon }, children: [{ type: "panel", props: {}, children: [action] }],
    });
  }
  return {
    type: "list", children: sections,
    props: { navigationTitle: title, searchBarPlaceholder: title, isLoading: loading || found?.props.isLoading },
  };
}

function rows(screen: Screen, assets: string, markup: Markup, navigation: Handlers): Page {
  const root = screen.menu ? menuPage(screen.menu, assets, markup, navigation) : screen.children[0];
  if (!root) return { items: [], rows: [] };
  const { props } = root;
  const items: Row[] = [];
  const rows: Props[][] = [];
  const groups: string[] = [];
  const globalActions = actionsFor(root);
  const view: View = { kind: root.type, loading: Boolean(props.isLoading), actions: markup.actions(globalActions) };
  const title = text(props.navigationTitle);
  function add(id: string, title: string, subtitle: string, icon: string, actions: ReadonlyArray<FoundAction>, group = "") {
    items.push({ id, title, subtitle, icon, actions: actions.map(({ props }) => text(props.title)) });
    rows.push(actions.map(({ props }) => props));
    groups.push(group);
  }
  if (root.type === "form") {
    const detail = formRows(root, globalActions.map(({ props }) => props),
      (id, title, subtitle, icon, actions) => add(id, title, subtitle, icon, actions.map((props) => ({ props }))), navigation);
    view.fields = formView(root, markup, screen.revisions);
    view.page = pageKey({ number: screen.number });
    return { items, rows, detail, view, title, form: true, placeholder: text(props.navigationTitle) || "Select a field to edit" };
  }
  if (root.type === "detail") {
    if (globalActions.length) add("detail", props.navigationTitle || "Actions", "", "", globalActions);
    view.detail = detailView(root, markup, pageKey({ number: screen.number }));
    return { items, rows, detail: detailText(root), view, title };
  }
  const grid = root.type === "grid";
  const accessory = nodes(root, "dropdown")[0];
  if (accessory) globalActions.push({ props: accessoryAction(accessory, navigation) });
  const filter = props.filtering ?? props.enableFiltering ?? !props.onSearchTextChange;
  const terms = screen.text.trim().toLowerCase().split(/\s+/);
  const shown: object[] = [];
  const sections: object[] = [];
  Object.assign(view, { items: shown, sections });
  const details: (Node | undefined)[] = [];
  let current: Props | undefined;
  for (const [index, { node, section }] of listed(root).entries()) {
    const item = node.props;
    const content = item.content?.value ?? item.content;
    const color = content?.color;
    const title = text(item.title ?? item.content?.tooltip ?? color?.dark ?? color?.light ?? color ?? item.id);
    const accessories = markup.accessories(item);
    const subtitle = [text(item.subtitle ?? item.accessory?.text), ...accessories.map(({ text }) => text)].filter(Boolean).join(" · ");
    const search = [title, subtitle, ...(item.keywords ?? [])].join(" ").toLowerCase();
    if (filter && !terms.every((term) => search.includes(term))) continue;
    const actions = actionsFor(node).concat(globalActions);
    if (item.detail && !props.isShowingDetail) {
      actions.push({ props: { title: "Show Details", onAction: () => navigation.push(item.detail) } });
    }
    if (section !== current || !sections.length) {
      current = section;
      sections.push({ title: text(section?.title), subtitle: text(section?.subtitle), ...(grid && tileStyle(section ?? {})) });
    }
    add(String(item.id ?? index), title, subtitle, iconPath(assets, grid ? content : item.icon), actions, text(section?.title));
    details.push(node.children.find((child) => child.type === "detail"));
    shown.push({
      section: sections.length - 1, title: grid ? text(item.title) : title, subtitle: text(item.subtitle),
      image: markup.image(grid ? content : item.icon), tooltip: item.title?.tooltip ?? item.content?.tooltip,
      accessories: grid ? markup.accessories({ accessories: [item.accessory] }) : accessories, actions: markup.actions(actions),
    });
  }
  const emptyNode = nodes(root, "empty")[0];
  const empty = emptyNode?.props;
  const detail = !items.length && empty ? [empty.title, empty.description].filter(Boolean).join("\n") : "";
  if (!items.length) {
    const actions = (emptyNode ? actionsFor(emptyNode) : []).concat(globalActions);
    if (!props.isLoading && actions.length) add("empty", empty?.title || "Actions", "", "", actions);
    view.actions = markup.actions(actions);
    view.empty = { title: text(empty?.title) || "No Results", text: text(empty?.description), image: markup.image(empty?.icon) };
  }
  if (!grid && props.isShowingDetail) view.split = true;
  if (props.pagination?.hasMore) view.more = true;
  const snapshot: Page = { secret: props.secret, items, rows, groups, detail, view, title, details, placeholder: text(props.searchBarPlaceholder) };
  if (accessory) {
    const choices = options(accessory);
    const value = accessory.props.value ?? choices[0]?.value;
    snapshot.choices = choices.map(({ title }) => text(title));
    snapshot.choice = Math.max(0, choices.findIndex((choice) => choice.value === value));
    view.choices = choices.map(({ icon }) => ({ image: markup.image(icon) }));
  }
  if (props.isLoading) {
    snapshot.loading = true;
    snapshot.detail = "";
  }
  if (grid) {
    const sizes: Readonly<Record<string, number>> = { small: 8, medium: 5, large: 3 };
    const columns = props.columns ?? sizes[props.itemSize] ?? 5;
    snapshot.grid = true;
    snapshot.columns = Math.max(1, Math.min(12, Math.floor(columns) || 5));
    view.tile = tileStyle({ ...props, columns: snapshot.columns });
  }
  return snapshot;
}

/** Whether an extension stopped because the person didn't sign in. */
export const signInCancelled = (error: unknown) =>
  error instanceof Error && /^Authorization (cancelled|declined)/.test(error.message);

/** What pages use of the API, next to what they add to it. */
export interface ViewsApi extends Pick<Native, "Clipboard" | "open" | "showInFinder" | "trash">, Pick<Storage, "Cache"> {
  readonly environment: { readonly assetsPath: string; readonly appearance: Theme; readonly commandName: string };
}

export interface ViewsOptions {
  /** Puts an error in words for the person. */
  readonly explain: (error: unknown) => string | undefined;
  readonly offers: Offers;
}

/** How long the page of a command that closed its own window stays alive after its last action. */
const goodbye = 3000;

/** How long after typing a text an extension that asks for it is only catching up. */
const echo = 1000;

/** Draws the pages of a command, and runs what people do on them. */
export function createViews(
  api: ViewsApi, send: (message: WorkerMessage) => void, fail: (error?: string) => void, { explain, offers }: ViewsOptions,
) {
  const assets = api.environment.assetsPath;
  const markup = createMarkup(assets, api.environment.appearance);
  const stack: Screen[] = [];
  const current = () => stack.at(-1);
  let message = "";
  let style: string | undefined;
  let buttons: ReadonlyArray<string> | undefined;
  let scheduled: NodeJS.Immediate | undefined;
  let hide: boolean | undefined;
  let done = false;
  let opened = 0;
  /** Puts this text in the search field with the next snapshot. */
  let reset = false;
  /** The command closed its page itself and goes on without it. */
  let working = false;
  let left = false;
  /** Actions that haven't finished. */
  let running = 0;
  let farewell: NodeJS.Timeout | undefined;

  function publish(error?: string) {
    clearImmediate(scheduled);
    scheduled = undefined;
    if (done) return conclude(error);
    const screen = current();
    if (!screen) return;
    const root = screen.children[0];
    const props = root?.props ?? {};
    followSearch(screen, props.searchText);
    const { rows: actions, view, details, ...snapshot } = rows(screen, assets, markup, {
      push, pop, notify: (text) => notify(text, "failure"),
      submitting(form) {
        remembered.keep(fieldValues(form, (props) => props.storeValue));
        saveDraft(screen, undefined);
      },
      refused: (form) => saveDraft(screen, form),
    });
    if (root?.type === "form" && screen === stack[0] && props.enableDrafts) {
      // What's there at first isn't the person's work yet.
      if (screen.draft === undefined) screen.draft = draftOf(root);
      else if (screen.draft !== draftOf(root)) saveDraft(screen, root);
    }
    const ids = snapshot.items.map(({ id }) => id);
    const jump = root?.type === "form" ? followFocus(screen, root) : undefined;
    if (jump !== undefined) screen.selected = jump;
    if (props.selectedItemId !== screen.requested) {
      screen.requested = props.selectedItemId;
      if (ids.includes(props.selectedItemId)) screen.selected = props.selectedItemId;
    }
    const selected = Math.max(0, ids.findIndex((id) => id === screen.selected));
    screen.selected = ids[selected];
    Object.assign(screen, { actions, ids, details });
    if (view && details) view.detail = view.split ? detailView(details[selected], markup, pageKey(screen)) : undefined;
    const page = {
      ...snapshot, view: view && JSON.stringify(view), selected, depth: stack.length - 1, input: snapshot.secret ? "" : screen.text,
      message, style, buttons, error, done, ...(reset && { reset }), ...(jump !== undefined && { jump: true }),
    };
    reset = false;
    send(page);
    const count = view?.items?.length ?? 0;
    if (details) announce(screen, props, count ? screen.selected ?? null : null);
    if (details && count < 12) loadMore();
    message = "";
    style = undefined;
    buttons = undefined;
  }
  /** Takes over the text an extension wants in the search field, unless it's behind on what was typed since. */
  function followSearch(screen: Screen, wanted: unknown) {
    if (wanted === screen.wanted) return;
    screen.wanted = wanted;
    if (typeof wanted !== "string" || wanted === screen.text) return;
    if (screen.typed?.some(({ text, at }) => text === wanted && Date.now() - at < echo)) return;
    screen.text = wanted;
    screen.typed = [];
    reset = true;
  }
  /** The field that asked for the keyboard since the last snapshot. */
  function followFocus(screen: Screen, form: Node): string | undefined {
    const fields = form.children.filter(({ type }) => type === "field");
    const before = screen.focused ?? {};
    screen.focused = Object.fromEntries(fields.map(({ props }) => [props.id, props.focused]));
    return fields.find(({ props }) => props.focused > (before[props.id] ?? 0))?.props.id;
  }
  const draftOf = (form: Node) => JSON.stringify(pack(fieldValues(form)));
  /** Keeps what's in a form for the next time, or forgets it once it's submitted. */
  function saveDraft(screen: Screen, form: Node | undefined) {
    if (screen !== stack[0] || !screen.children[0]?.props.enableDrafts) return;
    screen.draft = draftOf(form ?? screen.children[0]);
    const values = form && Object.values(fieldValues(form)).some((value) => value !== "" && value !== null && value !== false && value?.length !== 0);
    if (values) drafts.set(api.environment.commandName, screen.draft);
    else drafts.remove(api.environment.commandName);
  }
  /** Reports that the page is gone, and after that only what the command still has to say. */
  function conclude(error?: string) {
    if (error) {
      message = error;
      style = "failure";
    }
    if (!working) return send({ done, hide, message, style: style === "animated" ? undefined : style });
    if (!left) {
      left = true;
      send({ done, hide, message, style, buttons, working });
      endWhenIdle();
      sayGoodbye();
    } else if (message || style) {
      send({ topic: "toast", message, style, buttons });
    }
    message = "";
    style = undefined;
    buttons = undefined;
  }
  /** Takes the pages away once the actions are done, so their timers don't keep the process busy. */
  function sayGoodbye() {
    clearTimeout(farewell);
    if (!left || running) return;
    farewell = setTimeout(() => { for (const screen of stack.splice(0)) screen.unmount(); }, goodbye);
    farewell.unref();
  }
  function leave() {
    working = true;
    close();
  }
  function announce(screen: Screen, props: Props, id: string | null) {
    if (screen.announced === id) return;
    screen.announced = id;
    props.onSelectionChange?.(id);
  }
  function loadMore() {
    const { props } = current()?.children[0] ?? {};
    if (props?.pagination?.hasMore && !props.isLoading) props.pagination.onLoadMore();
  }
  function select(index: number) {
    const screen = current();
    const root = screen?.children[0];
    const id = screen?.ids?.[index];
    if (!screen?.details || !screen.ids || !root || id === undefined) return;
    screen.selected = id;
    announce(screen, root.props, id);
    if (index >= screen.ids.length - 5) loadMore();
    if (!root.props.isShowingDetail) return;
    send({ topic: "detail", selected: index, view: JSON.stringify(detailView(screen.details[index], markup, pageKey(screen)) ?? {}) });
  }
  function update() {
    scheduled ??= setImmediate(() => publish());
  }
  function close() {
    done = true;
    // The buttons of a toast still need this process.
    if (offers.open()) working = true;
    update();
  }
  function notify(value: string, kind?: string, choices: ReadonlyArray<Choice> = []) {
    message = value;
    style = kind;
    buttons = offers.offer(choices);
    update();
  }
  function openMenu({ title, submenu }: Props) {
    const from = current();
    const row = from?.ids?.[from.actions?.findIndex((actions) => actions.some((action) => action.submenu === submenu)) ?? -1];
    if (!from || row === undefined) return;
    const alike = from.actions?.[from.ids?.indexOf(row) ?? -1]?.filter(sameMenu(text(title))) ?? [];
    const menu: Menu = { from, row, title: text(title), nth: alike.findIndex((action) => action.submenu === submenu), loading: true };
    stack.push({ number: ++opened, text: "", children: [], revisions: {}, update, unmount() {}, menu });
    const loaded = () => { menu.loading = false; update(); };
    void (async () => submenu.props.onOpen())().catch((error) => notify(explain(error) ?? "Extension action failed.", "failure")).finally(loaded);
  }
  /** Runs an action. One that was chosen in a submenu leaves the submenu first. */
  function perform(action: Props): unknown {
    if (action.submenu) return openMenu(action);
    while (current()?.menu) stack.pop();
    return action.onAction?.();
  }
  function push(element: ReactNode, input: unknown = "", onPop?: () => unknown) {
    const screen: Screen = {
      number: ++opened, text: typeof input === "string" ? input : "", children: [], revisions: {}, update, unmount() {}, onPop,
    };
    stack.push(screen);
    screen.unmount = mount(screen, element, (error) => {
      if (!left) fail(signInCancelled(error) ? "Sign-in was cancelled." : explain(error) ?? "Could not render this extension view.");
    });
  }
  function pop() {
    if (stack.length <= 1) return close();
    const screen = stack.pop();
    screen?.unmount();
    update();
    screen?.onPop?.();
  }
  const navigation = { push: (page: ReactNode, onPop?: () => unknown) => push(page, "", onPop), pop };
  const choices = new api.Cache({ namespace: "$dropdowns" });
  const fields = new api.Cache({ namespace: "$fields" });
  const drafts = new api.Cache({ namespace: "$drafts" });
  const fieldKey = (id: string) => `${api.environment.commandName}:${id}`;
  const remembered = {
    recall: (id: string) => unpack(fields.get(fieldKey(id))),
    keep: (values: Props) => { for (const [id, value] of Object.entries(pack(values))) fields.set(fieldKey(id), value); },
  };
  const Form = createForm(remembered);
  function Dropdown(props: Props) {
    const key = `${api.environment.commandName}:${props.id ?? props.tooltip}`;
    const [stored] = useState<Value>(() => props.storeValue && props.value === undefined ? choices.get(key) : undefined);
    const [value, setValue] = useState<Value>(stored ?? props.defaultValue);
    useEffect(() => {
      if (stored !== undefined && stored !== props.defaultValue) props.onChange?.(stored);
    }, []);
    const onChange = (next: Value) => {
      setValue(next);
      if (props.storeValue) choices.set(key, next);
      props.onChange?.(next);
    };
    return h("dropdown", { ...props, value: props.value ?? value, onChange });
  }
  const SearchDropdown = Object.assign(Dropdown, { Item: "option", Section: "group" });
  const BaseAction = (props: Props) => h("action", props);
  function nativeAction(title: string, icon: string, run: (props: Props) => Promise<unknown>) {
    return (props: Props) => h(BaseAction, {
      title: props.title ?? title, icon: props.icon ?? `raycast://icons/${icon}`,
      shortcut: props.shortcut, style: props.style,
      async onAction() {
        await run(props);
        await props.onAction?.();
        close();
      },
    });
  }
  const open = async ({ url, target, path, application, onOpen }: Props) => {
    const destination = url ?? target ?? path;
    await api.open(destination, application);
    await onOpen?.(destination);
  };
  function unavailable(title: string, icon: string) {
    return (props: Props) => h(BaseAction, {
      title: props.title ?? title, icon: props.icon ?? `raycast://icons/${icon}`, shortcut: props.shortcut,
      onAction: () => notify(`${props.title ?? title} isn’t available in Cuebar.`, "failure"),
    });
  }
  const windows = process.platform === "win32";
  const Action = Object.assign(BaseAction, {
    SubmitForm,
    Style: { Regular: "regular", Destructive: "destructive" },
    Push: ({ target, onPush, onPop, ...props }: Props) => h(BaseAction, {
      ...props, onAction: () => { push(target, "", onPop); onPush?.(); },
    }),
    CopyToClipboard: nativeAction("Copy to Clipboard", "CopyClipboard", async ({ content, onCopy, concealed, transient }) => {
      await api.Clipboard.copy(content, { concealed, transient });
      await onCopy?.(content);
      message = "Copied to Clipboard";
      style = "quiet";
    }),
    Paste: nativeAction("Paste", "Clipboard", async ({ content, onPaste }) => {
      await api.Clipboard.paste(content);
      await onPaste?.(content);
    }),
    OpenInBrowser: nativeAction("Open in Browser", "Globe", open),
    Open: nativeAction("Open", "Finder", open),
    OpenWith: nativeAction("Open With", "AppWindow", open),
    ShowInFinder: nativeAction(windows ? "Show in File Explorer" : "Show in Finder", "Finder", ({ path }) => api.showInFinder(path)),
    Trash: nativeAction(windows ? "Move to Recycle Bin" : "Move to Trash", "Trash", async ({ paths, onTrash }) => {
      await api.trash(paths);
      await onTrash?.(paths);
    }),
    CreateQuicklink: unavailable("Create Quicklink", "Link"),
    CreateSnippet: unavailable("Create Snippet", "Snippets"),
    ToggleQuickLook: unavailable("Quick Look", "Eye"),
    PickDate: Object.assign(unavailable("Pick Date", "Calendar"), {
      Type: { Date: "date", DateTime: "datetime" }, isFullDay: () => false,
    }),
  });
  /** What pages add to the API. */
  const components = {
    Action, ActionPanel, Detail, Form, SubmitFormAction: SubmitForm,
    List: Object.assign(List, { Dropdown: SearchDropdown }),
    Grid: Object.assign(Grid, { Dropdown: SearchDropdown }),
    useNavigation: () => navigation,
  };

  async function dispatch(request: WorkerRequest) {
    const screen = current();
    if (!screen || left) return;
    const root = screen.children[0];
    switch (request.op) {
      case "confirm":
      case "toast":
      case "auth": return;
      case "select": return select(request.index);
      case "more": return loadMore();
      case "back":
        // Leaving by hand ends the command, and the buttons of its toast with it.
        if (stack.length <= 1) offers.offer([]);
        pop();
        break;
      case "choose": {
        const dropdown = nodes(root, "dropdown")[0];
        const choice = dropdown && options(dropdown)[request.index];
        if (choice) await flush(() => dropdown.props.onChange(choice.value));
        break;
      }
      case "field":
        screen.revisions[request.id] = request.revision;
        await flush(() => changeField(root, request));
        break;
      case "submit": {
        // A change right before this one may not have been drawn yet, and its value belongs in the form.
        if (scheduled) publish();
        const row = screen.ids?.indexOf(`form-action-${request.action}`) ?? -1;
        const action = screen.actions?.[row]?.[0];
        if (!action) return publish("Action not available.");
        await flush(() => perform(action));
        break;
      }
      case "search":
        screen.text = text(request.text);
        screen.typed = [...screen.typed?.slice(-20) ?? [], { text: screen.text, at: Date.now() }];
        screen.selected = undefined;
        await flush(() => root?.props.onSearchTextChange?.(screen.text));
        break;
      case "action": {
        const action = screen.actions?.[request.index]?.[request.action ?? 0];
        if (!action?.onAction && !action?.submenu) return publish("Action not available.");
        await flush(() => perform(action));
      }
    }
    update();
  }
  return {
    notify, push, components,
    /** Closes the launcher. The page is gone with it, unless the extension asks to keep it. */
    async closeMainWindow({ popToRootType }: { readonly popToRootType?: unknown } = {}) {
      if (popToRootType === "suspended") return send({ topic: "hide" });
      hide = true;
      leave();
    },
    popToRoot: async () => leave(),
    async clearSearchBar() {
      const screen = current();
      if (!screen || done) return;
      const typed = screen.text;
      screen.text = "";
      screen.selected = undefined;
      reset = true;
      if (typed) flush(() => screen.children[0]?.props.onSearchTextChange?.(""));
      update();
    },
    /** Handles what the host sends. Nothing happens before the first page is open. */
    receive(request: WorkerRequest) {
      running++;
      dispatch(request)
        .catch((error) => publish(signInCancelled(error) ? "Sign-in was cancelled." : explain(error) ?? "Extension action failed."))
        .finally(() => { running--; sayGoodbye(); });
    },
    start(Command: ComponentType<Value>, props: object) {
      const draft = drafts.get(api.environment.commandName);
      const draftValues = typeof draft === "string" ? Object.fromEntries(Object.entries(JSON.parse(draft)).map(([id, value]) => [id, unpack(value)])) : undefined;
      push(h(Command, { ...props, ...(draftValues && { draftValues }) }));
    },
  };
}
export type Views = ReturnType<typeof createViews>;
