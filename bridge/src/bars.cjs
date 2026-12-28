const { createElement: h } = require("react");
const { createMarkup, text } = require("./markup.cjs");
const { mount, flush } = require("./renderer.cjs");

const MenuBarExtra = Object.assign((props) => h("bar", props), {
  Item: (props) => h("bar-item", props), Submenu: (props) => h("bar-menu", props),
  Section: (props) => h("bar-section", props), Separator: "separator",
  ActionEvent: {},
});

function createBar(api, send, fail, { fallbackIcon, live, right }) {
  const markup = createMarkup(api.environment.assetsPath, api.environment.appearance);
  const screen = { children: [], update };
  let handlers = new Map();
  let picked;
  let scheduled;
  let settled;
  let busy = false;

  function row(props, trail) {
    const title = text(props.title);
    const key = JSON.stringify([...trail, title, text(props.subtitle)]);
    if (props.onAction && !handlers.has(key)) handlers.set(key, props.onAction);
    return {
      kind: "item", title, subtitle: text(props.subtitle), tooltip: props.tooltip, image: markup.image(props.icon),
      shortcut: markup.shortcut(props.shortcut), key: props.onAction ? key : undefined,
    };
  }
  function list(children, trail) {
    const items = [];
    for (const { type, props, children: inner } of children) {
      if (type === "bar-item") {
        const item = row(props, trail);
        const other = props.alternate?.props;
        if (other) item.alternate = row(other, [...trail, "alternate"]);
        items.push(item);
      }
      if (type === "bar-menu") items.push({
        kind: "menu", title: text(props.title), image: markup.image(props.icon), items: list(inner, [...trail, text(props.title)]),
      });
      if (type === "separator") items.push({ kind: "separator" });
      if (type === "bar-section") {
        const found = list(inner, props.title ? [...trail, text(props.title)] : trail);
        if (!found.length) continue;
        if (items.length) items.push({ kind: "separator" });
        if (props.title) items.push({ kind: "header", title: text(props.title) });
        items.push(...found, { kind: "separator" });
      }
    }
    return items.filter(({ kind }, i) => kind !== "separator" || (i && i < items.length - 1 && items[i - 1].kind !== "separator"));
  }
  function publish() {
    scheduled = undefined;
    const bar = screen.children.find(({ type }) => type === "bar");
    handlers = new Map();
    if (!bar) send({ topic: "bar", view: "" });
    else {
      const { title, tooltip, icon } = bar.props;
      const items = list(bar.children, []);
      const image = markup.image(icon) ?? (title ? undefined : markup.image(fallbackIcon));
      send({ topic: "bar", view: JSON.stringify({ title: text(title), tooltip: text(tooltip), image, items }) });
    }
    clearTimeout(settled);
    if (busy || live) return;
    if (picked === undefined || !bar) {
      if (!bar?.props.isLoading) settled = setTimeout(finish, 100);
      return;
    }
    const run = handlers.get(picked);
    if (!run) {
      if (!bar.props.isLoading) settled = setTimeout(finish, 1000);
      return;
    }
    picked = undefined;
    busy = true;
    Promise.resolve(flush(() => run({ type: right ? "right-click" : "left-click" }))).then(() => { busy = false; update(); }, () => fail("The menu bar action failed."));
  }
  function finish() { send({ done: true }); }
  function update() { scheduled ??= setImmediate(publish); }
  return {
    start(element, pick) {
      picked = pick;
      mount(screen, element, () => fail("Could not render this menu bar command."));
    },
  };
}

module.exports = { MenuBarExtra, createBar };
