import { createElement as h, type ComponentType, type ReactNode, useEffect, useState } from "react";
import { Form, type Navigation, SubmitForm, accessoryAction, changeField, formRows, formView, options } from "./forms.ts";
import { iconPath } from "./icons.ts";
import { endWhenIdle } from "./line.ts";
import { type Markup, type Theme, createMarkup, text } from "./markup.ts";
import type { Native } from "./native.ts";
import type { Container, Node, Props, Value } from "./nodes.ts";
import type { WorkerMessage, WorkerRequest } from "./protocol.ts";
import { reason } from "./reason.ts";
import { flush, mount } from "./renderer.ts";
import type { Storage } from "./state.ts";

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

const ActionPanel = Object.assign(({ children }: Props) => h("panel", null, children), {
  Section: "group", Submenu: "group", Item: "action",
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

function rows(screen: Screen, assets: string, markup: Markup, navigation: Navigation & { readonly notify: (text: string) => void }): Page {
  const root = screen.children[0];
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
    if (item.detail && !(props.isShowingDetail && process.platform !== "linux")) {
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

/** How long the page of a command that closed its own window stays alive after its last action. */
const goodbye = 3000;

/** Draws the pages of a command, and runs what people do on them. `explain` puts an error in words for the person. */
export function createViews(
  api: ViewsApi, send: (message: WorkerMessage) => void, fail: (error?: string) => void,
  explain: (error: unknown) => string | undefined = reason,
) {
  const assets = api.environment.assetsPath;
  const markup = createMarkup(assets, api.environment.appearance);
  const stack: Screen[] = [];
  const current = () => stack.at(-1);
  let message = "";
  let style: string | undefined;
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
    const { rows: actions, view, details, ...snapshot } = rows(screen, assets, markup, {
      push, pop, notify: (text) => notify(text, "failure"),
    });
    const props = screen.children[0]?.props ?? {};
    const ids = snapshot.items.map(({ id }) => id);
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
      message, style, error, done, ...(reset && { reset }),
    };
    reset = false;
    send(page);
    const count = view?.items?.length ?? 0;
    if (details) announce(screen, props, count ? screen.selected ?? null : null);
    if (details && count < 12) loadMore();
    message = "";
    style = undefined;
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
      send({ done, hide, message, style, working });
      endWhenIdle();
      sayGoodbye();
    } else if (message || style) {
      send({ topic: "toast", message, style });
    }
    message = "";
    style = undefined;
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
    update();
  }
  function notify(value: string, kind?: string) {
    message = value;
    style = kind;
    update();
  }
  function push(element: ReactNode, input: unknown = "") {
    const screen: Screen = {
      number: ++opened, text: typeof input === "string" ? input : "", children: [], revisions: {}, update, unmount() {},
    };
    stack.push(screen);
    screen.unmount = mount(screen, element, (error) => {
      if (!left) fail(signInCancelled(error) ? "Sign-in was cancelled." : explain(error) ?? "Could not render this extension view.");
    });
  }
  function pop() {
    if (stack.length <= 1) return close();
    stack.pop()?.unmount();
    update();
  }
  const navigation: Navigation = { push, pop };
  const remembered = new api.Cache({ namespace: "$dropdowns" });
  function Dropdown(props: Props) {
    const key = `${api.environment.commandName}:${props.id ?? props.tooltip}`;
    const [stored] = useState<Value>(() => props.storeValue && props.value === undefined ? remembered.get(key) : undefined);
    const [value, setValue] = useState<Value>(stored ?? props.defaultValue);
    useEffect(() => {
      if (stored !== undefined && stored !== props.defaultValue) props.onChange?.(stored);
    }, []);
    const onChange = (next: Value) => {
      setValue(next);
      if (props.storeValue) remembered.set(key, next);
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
    Push: ({ target, onPush, ...props }: Props) => h(BaseAction, {
      ...props, onAction: () => { push(target); onPush?.(); },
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
      case "auth": return;
      case "select": return select(request.index);
      case "more": return loadMore();
      case "back":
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
        await flush(() => action.onAction());
        break;
      }
      case "search":
        screen.text = text(request.text);
        screen.selected = undefined;
        await flush(() => root?.props.onSearchTextChange?.(screen.text));
        break;
      case "action": {
        const action = screen.actions?.[request.index]?.[request.action ?? 0];
        if (!action?.onAction) return publish("Action not available.");
        await flush(() => action.onAction());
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
    start(Command: ComponentType<Value>, props: object) { push(h(Command, props)); },
  };
}
export type Views = ReturnType<typeof createViews>;
