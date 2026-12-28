const { createElement: h, useEffect, useState } = require("react");
const { iconPath } = require("./catalog.cjs");
const { createMarkup, text } = require("./markup.cjs");
const { mount, flush } = require("./renderer.cjs");
const { Form, SubmitForm, accessoryAction, changeField, formRows, formView, options } = require("./forms.cjs");

function List(props) {
  return h("list", props, props.children, props.actions, props.searchBarAccessory);
}
function Detail(props) {
  return h("detail", props, props.metadata, props.actions);
}
Detail.Metadata = Object.assign(({ children }) => h("metadata", null, children), {
  Label: "label", Link: "link", Separator: "separator",
  TagList: Object.assign((props) => h("tags", props), { Item: "tag" }),
});
List.Section = "section";
List.EmptyView = (props) => h("empty", props, props.actions);
List.Item = Object.assign((props) => h("item", props, props.actions, props.detail), { Detail });

function Grid(props) {
  return h("grid", props, props.children, props.actions, props.searchBarAccessory);
}
Object.assign(Grid, {
  Item: List.Item, Section: List.Section, EmptyView: List.EmptyView,
  ItemSize: { Small: "small", Medium: "medium", Large: "large" },
  Fit: { Contain: "contain", Fill: "fill" },
  Inset: { Zero: "zero", Small: "sm", Medium: "md", Large: "lg" },
  AspectRatio: {
    One: "1", ThreeToTwo: "3/2", TwoToThree: "2/3", FourToThree: "4/3",
    ThreeToFour: "3/4", SixteenToNine: "16/9", NineToSixteen: "9/16",
  },
});

const ActionPanel = Object.assign(({ children }) => h("panel", null, children), {
  Section: "group", Submenu: "group", Item: "action",
});

function nodes(root, type) {
  if (root.type === type) return [root];
  if (root.type === "item" || root.type === "detail") return [];
  return root.children.flatMap((child) => nodes(child, type));
}

function detailText(node) {
  const metadata = node.children.find((child) => child.type === "metadata");
  const fields = metadata?.children.map(({ props, children }) => {
    const value = props.text ?? props.target ?? children.map((child) => text(child.props.text)).join(", ");
    return [props.title, text(value)].filter(Boolean).join(": ");
  }) ?? [];
  return [node.props.markdown, ...fields].filter(Boolean).join("\n\n");
}

function actionsFor(node) {
  const found = [];
  function collect({ type, props, children }, section) {
    if (type === "action") found.push({ props, section });
    if (type === "panel" || type === "group") {
      for (const child of children) collect(child, type === "group" ? props.title || section : section);
    }
  }
  for (const child of node.children) collect(child);
  return found;
}

function listed(root) {
  const found = [];
  function collect(node, section) {
    for (const child of node.children) {
      if (child.type === "item") found.push({ node: child, section });
      if (child.type === "section") collect(child, child.props);
    }
  }
  collect(root);
  return found;
}

function tileStyle({ columns, aspectRatio, fit, inset }) {
  const style = { columns: columns && Math.max(1, Math.min(8, Math.floor(columns))), fit, inset };
  if (aspectRatio) {
    const [width, height = 1] = String(aspectRatio).split("/").map(Number);
    style.aspect = width / height || undefined;
  }
  return style;
}

function detailView(node, markup, page) {
  if (!node) return undefined;
  return {
    page,
    markdown: markup.markdown(node.props.markdown), loading: Boolean(node.props.isLoading),
    metadata: markup.metadata(node.children.find((child) => child.type === "metadata")),
  };
}

// Tells an update of the page on screen from a different page.
function pageKey({ number, selected }) {
  return [process.pid, number, selected].join(":");
}

function rows(screen, assets, markup, navigation) {
  const root = screen.children[0];
  if (!root) return { items: [], rows: [] };
  const { props } = root;
  const items = [];
  const rows = [];
  const groups = [];
  const globalActions = actionsFor(root);
  const view = { kind: root.type, loading: Boolean(props.isLoading), actions: markup.actions(globalActions) };
  const title = text(props.navigationTitle);
  function add(id, title, subtitle, icon, actions, group = "") {
    items.push({ id, title, subtitle, icon, actions: actions.map(({ props }) => text(props.title)) });
    rows.push(actions.map(({ props }) => props));
    groups.push(group);
  }
  if (root.type === "form") {
    const detail = formRows(root, globalActions.map(({ props }) => props),
      (id, title, subtitle, icon, actions) => add(id, title, subtitle, icon, actions.map((props) => ({ props }))), navigation);
    view.fields = formView(root, markup, screen.revisions);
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
  view.items = [];
  view.sections = [];
  const details = [];
  let current;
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
    if (section !== current || !view.sections.length) {
      current = section;
      view.sections.push({ title: text(section?.title), subtitle: text(section?.subtitle), ...(grid && tileStyle(section ?? {})) });
    }
    add(String(item.id ?? index), title, subtitle, iconPath(assets, grid ? content : item.icon), actions, text(section?.title));
    details.push(node.children.find((child) => child.type === "detail"));
    view.items.push({
      section: view.sections.length - 1, title: grid ? text(item.title) : title, subtitle: text(item.subtitle),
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
  const snapshot = { secret: props.secret, items, rows, groups, detail, view, title, details, placeholder: text(props.searchBarPlaceholder) };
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
    const columns = props.columns ?? ({ small: 8, medium: 5, large: 3 })[props.itemSize] ?? 5;
    snapshot.grid = true;
    snapshot.columns = Math.max(1, Math.min(12, Math.floor(columns) || 5));
    view.tile = tileStyle({ ...props, columns: snapshot.columns });
  }
  return snapshot;
}

function createViews(api, send, fail) {
  const assets = api.environment.assetsPath;
  const markup = createMarkup(assets, api.environment.appearance);
  const stack = [];
  const current = () => stack.at(-1);
  let message = "";
  let style;
  let scheduled;
  let hide;
  let done = false;
  let opened = 0;

  function publish(error) {
    clearImmediate(scheduled);
    scheduled = undefined;
    if (done) return send({ done, hide, message, style: style === "animated" ? undefined : style });
    const screen = current();
    const { rows: actions, view, details, ...snapshot } = rows(screen, assets, markup, {
      push, pop, notify: (text) => notify(text, "failure"),
    });
    const props = screen.children[0]?.props ?? {};
    const ids = snapshot.items.map(({ id }) => id);
    if (props.selectedItemId !== screen.requested) {
      screen.requested = props.selectedItemId;
      if (ids.includes(props.selectedItemId)) screen.selected = props.selectedItemId;
    }
    const selected = Math.max(0, ids.indexOf(screen.selected));
    screen.selected = ids[selected];
    Object.assign(screen, { actions, ids, details });
    if (view && details) view.detail = view.split ? detailView(details[selected], markup, pageKey(screen)) : undefined;
    send({
      ...snapshot, view: view && JSON.stringify(view), selected, depth: stack.length - 1, input: snapshot.secret ? "" : screen.text,
      message, style, error, done,
    });
    if (details) announce(screen, props, view.items.length ? screen.selected : null);
    if (details && view.items.length < 12) loadMore();
    message = "";
    style = undefined;
  }
  function announce(screen, props, id) {
    if (screen.announced === id) return;
    screen.announced = id;
    props.onSelectionChange?.(id);
  }
  function loadMore() {
    const { props } = current().children[0] ?? {};
    if (props?.pagination?.hasMore && !props.isLoading) props.pagination.onLoadMore();
  }
  function select(index) {
    const screen = current();
    const root = screen.children[0];
    if (!screen.details || !(index < screen.ids.length)) return;
    screen.selected = screen.ids[index];
    announce(screen, root.props, screen.selected);
    if (index >= screen.ids.length - 5) loadMore();
    if (!root.props.isShowingDetail) return;
    send({ topic: "detail", selected: index, view: JSON.stringify(detailView(screen.details[index], markup, pageKey(screen)) ?? {}) });
  }
  function update() {
    scheduled ??= setImmediate(publish);
  }
  function close() {
    done = true;
    update();
  }
  function notify(value, kind) {
    message = value;
    style = kind;
    update();
  }
  function push(element, input = "") {
    const screen = { number: ++opened, text: typeof input === "string" ? input : "", children: [], revisions: {}, update };
    stack.push(screen);
    screen.unmount = mount(screen, element, (error) => fail(/^Authorization (cancelled|declined)/.test(error?.message) ? "Sign-in was cancelled." : "Could not render this extension view."));
  }
  function pop() {
    if (stack.length <= 1) return close();
    stack.pop().unmount();
    update();
  }
  const navigation = { push, pop };
  const remembered = new api.Cache({ namespace: "$dropdowns" });
  function Dropdown(props) {
    const key = `${api.environment.commandName}:${props.id ?? props.tooltip}`;
    const [stored] = useState(() => props.storeValue && props.value === undefined ? remembered.get(key) : undefined);
    const [value, setValue] = useState(stored ?? props.defaultValue);
    useEffect(() => {
      if (stored !== undefined && stored !== props.defaultValue) props.onChange?.(stored);
    }, []);
    const onChange = (next) => {
      setValue(next);
      if (props.storeValue) remembered.set(key, next);
      props.onChange?.(next);
    };
    return h("dropdown", { ...props, value: props.value ?? value, onChange });
  }
  List.Dropdown = Grid.Dropdown = Object.assign(Dropdown, { Item: "option", Section: "group" });
  function Action(props) { return h("action", props); }
  Action.SubmitForm = SubmitForm;
  Action.Style = { Regular: "regular", Destructive: "destructive" };
  Action.Push = ({ target, onPush, ...props }) => h(Action, {
    ...props, onAction: () => { push(target); onPush?.(); },
  });
  function nativeAction(title, icon, run) {
    return (props) => h(Action, {
      title: props.title ?? title, icon: props.icon ?? `raycast://icons/${icon}`,
      shortcut: props.shortcut, style: props.style,
      async onAction() {
        await run(props);
        await props.onAction?.();
        close();
      },
    });
  }
  Action.CopyToClipboard = nativeAction("Copy to Clipboard", "CopyClipboard", async ({ content, onCopy, concealed, transient }) => {
    await api.Clipboard.copy(content, { concealed, transient });
    await onCopy?.(content);
    message = "Copied to Clipboard";
    style = "quiet";
  });
  Action.Paste = nativeAction("Paste", "Clipboard", async ({ content, onPaste }) => {
    await api.Clipboard.paste(content);
    await onPaste?.(content);
  });
  async function open({ url, target, path, application, onOpen }) {
    const destination = url ?? target ?? path;
    await api.open(destination, application);
    await onOpen?.(destination);
  }
  Action.OpenInBrowser = nativeAction("Open in Browser", "Globe", open);
  Action.Open = nativeAction("Open", "Finder", open);
  Action.OpenWith = nativeAction("Open With", "AppWindow", open);
  Action.ShowInFinder = nativeAction(process.platform === "win32" ? "Show in File Explorer" : "Show in Finder", "Finder", ({ path }) => api.showInFinder(path));
  Action.Trash = nativeAction(process.platform === "win32" ? "Move to Recycle Bin" : "Move to Trash", "Trash", async ({ paths, onTrash }) => {
    await api.trash(paths);
    await onTrash?.(paths);
  });
  function unavailable(title, icon) {
    return (props) => h(Action, {
      title: props.title ?? title, icon: props.icon ?? `raycast://icons/${icon}`, shortcut: props.shortcut,
      onAction: () => notify(`${props.title ?? title} isn’t available in Bloodcast.`, "failure"),
    });
  }
  Action.CreateQuicklink = unavailable("Create Quicklink", "Link");
  Action.CreateSnippet = unavailable("Create Snippet", "Snippets");
  Action.ToggleQuickLook = unavailable("Quick Look", "Eye");
  Action.PickDate = unavailable("Pick Date", "Calendar");
  Object.assign(Action.PickDate, { Type: { Date: "date", DateTime: "datetime" }, isFullDay: () => false });
  Object.assign(api, {
    Action, ActionPanel, List, Grid, Detail, Form, SubmitFormAction: SubmitForm,
    useNavigation: () => navigation,
    closeMainWindow: async () => { hide = true; close(); },
    popToRoot: async () => { while (stack.length > 1) pop(); },
  });

  async function dispatch(request) {
    const screen = current();
    if (request.op === "confirm" || request.op === "auth") return;
    if (request.op === "select") return select(request.index);
    if (request.op === "more") return loadMore();
    if (request.op === "back") {
      pop();
    } else if (request.op === "choose") {
      const dropdown = nodes(screen.children[0], "dropdown")[0];
      const choice = dropdown && options(dropdown)[request.index];
      if (choice) await flush(() => dropdown.props.onChange(choice.value));
    } else if (request.op === "field") {
      screen.revisions[request.id] = request.revision;
      await flush(() => changeField(screen.children[0], request));
    } else if (request.op === "submit") {
      // A change right before this one may not have been drawn yet, and its value belongs in the form.
      if (scheduled) publish();
      const row = screen.ids?.indexOf(`form-action-${request.action}`) ?? -1;
      if (row < 0) return publish("Action not available.");
      await flush(() => screen.actions[row][0].onAction());
    } else if (request.op === "search") {
      screen.text = text(request.text);
      screen.selected = undefined;
      const props = screen.children[0]?.props;
      await flush(() => props?.onSearchTextChange?.(screen.text));
    } else if (request.op === "action") {
      const action = screen.actions?.[request.index]?.[request.action ?? 0];
      if (!action?.onAction) return publish("Action not available.");
      await flush(() => action.onAction());
    }
    update();
  }
  return {
    notify, push,
    start(Command, props) {
      push(h(Command, props));
      process.on("message", (request) => dispatch(request).catch(() => publish("Extension action failed.")));
    },
  };
}

module.exports = createViews;
