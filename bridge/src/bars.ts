import { createElement as h, type ReactNode } from "react";
import { type Picture, type Theme, createMarkup, text } from "./markup.ts";
import type { Container, Node, Props, Value } from "./nodes.ts";
import type { WorkerMessage } from "./protocol.ts";
import { reason } from "./reason.ts";
import { flush, mount } from "./renderer.ts";

export const MenuBarExtra = Object.assign((props: Props) => h("bar", props), {
  Item: (props: Props) => h("bar-item", props), Submenu: (props: Props) => h("bar-menu", props),
  Section: (props: Props) => h("bar-section", props), Separator: "separator",
  ActionEvent: {},
});

/** A line of a menu as the app draws it. */
interface MenuEntry {
  readonly kind: "item" | "menu" | "separator" | "header";
  readonly title?: string;
  readonly subtitle?: string;
  readonly tooltip?: Value;
  readonly image?: Picture | undefined;
  readonly shortcut?: object | undefined;
  /** Comes back when the line is chosen. */
  readonly key?: string | undefined;
  readonly alternate?: MenuEntry;
  readonly items?: ReadonlyArray<MenuEntry>;
}

export interface BarOptions {
  readonly assets: string;
  readonly theme: Theme;
  readonly fallbackIcon?: unknown;
  /** Keeps the menu up to date until the worker is stopped. */
  readonly live?: boolean | undefined;
  /** The line was chosen with the right mouse button. */
  readonly right?: boolean | undefined;
  /** Puts an error in words for the person. */
  readonly explain?: (error: unknown) => string | undefined;
}

type Handler = (event: { readonly type: "left-click" | "right-click" }) => unknown;

/** Draws a menu bar command, runs the chosen line and ends once the menu has settled. */
export function createBar(
  send: (message: WorkerMessage) => void, fail: (error?: string) => void, { assets, theme, fallbackIcon, live, right, explain = reason }: BarOptions,
) {
  const markup = createMarkup(assets, theme);
  const screen: Container = { children: [], update };
  let handlers = new Map<string, Handler>();
  let picked: string | undefined;
  let scheduled: NodeJS.Immediate | undefined;
  let settled: NodeJS.Timeout | undefined;
  let busy = false;

  function row(props: Props, trail: ReadonlyArray<string>): MenuEntry {
    const title = text(props.title);
    const key = JSON.stringify([...trail, title, text(props.subtitle)]);
    if (props.onAction && !handlers.has(key)) handlers.set(key, props.onAction);
    return {
      kind: "item", title, subtitle: text(props.subtitle), tooltip: props.tooltip, image: markup.image(props.icon),
      shortcut: markup.shortcut(props.shortcut), key: props.onAction ? key : undefined,
    };
  }
  function list(children: ReadonlyArray<Node>, trail: ReadonlyArray<string>): MenuEntry[] {
    const items: MenuEntry[] = [];
    for (const { type, props, children: inner } of children) {
      if (type === "bar-item") {
        const item = row(props, trail);
        const other = props.alternate?.props;
        items.push(other ? { ...item, alternate: row(other, [...trail, "alternate"]) } : item);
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
    return items.filter(({ kind }, i) => kind !== "separator" || (i && i < items.length - 1 && items[i - 1]?.kind !== "separator"));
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
    Promise.resolve(flush(() => run({ type: right ? "right-click" : "left-click" }))).then(() => { busy = false; update(); }, (error) => fail(explain(error) ?? "The menu bar action failed."));
  }
  function finish() { send({ done: true }); }
  function update() { scheduled ??= setImmediate(publish); }
  return {
    start(element: ReactNode, pick: string | undefined) {
      picked = pick;
      mount(screen, element, (error) => fail(explain(error) ?? "Could not render this menu bar command."));
    },
  };
}
