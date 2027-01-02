import path from "node:path";
import { fileURLToPath } from "node:url";
import { isFile } from "./icons.ts";
import type { Node, Props, Value } from "./nodes.ts";

export type Theme = "light" | "dark";
/** Red, green, blue and alpha, or the name of a Raycast colour. */
export type Color = string | readonly number[];

/** A picture as the app draws it. */
export interface Picture {
  readonly symbol?: string;
  readonly url?: string;
  readonly file?: string;
  readonly text?: string;
  readonly icon?: string;
  readonly fill?: Color | undefined;
  readonly fallback?: Picture | undefined;
  readonly tint?: Color | undefined;
  readonly mask?: Value;
}

/** Text, or a tag with its attributes and what's in it. */
export type Block = string | readonly [tag: string, attributes: Record<string, Value>, ...content: Block[]];

const palette: Readonly<Record<string, string>> = {
  blue: "#3b9cff", green: "#30c26a", magenta: "#e5488f", orange: "#ff8a3d", purple: "#a56bff",
  red: "#ff5d5d", yellow: "#f0b429", "primary-text": "#8a8a8a", "secondary-text": "#8a8a8a",
};

/** The text of a value that an extension can also wrap with a tooltip or colour. */
export function text(value: Value): string {
  return String(value?.value ?? value ?? "");
}

function age(date: Date): string {
  const elapsed = Date.now() - date.getTime();
  const seconds = Math.abs(elapsed) / 1000;
  const units: ReadonlyArray<readonly [string, number]> = [["y", 31557600], ["mo", 2629800], ["w", 604800], ["d", 86400], ["h", 3600], ["m", 60]];
  const found = units.find(([, size]) => seconds >= size);
  if (!found) return "now";
  const [unit, size] = found;
  const count = Math.floor(seconds / size) + unit;
  return elapsed < 0 ? "in " + count : count;
}

function words(value: Value): string {
  const plain = value?.value ?? value;
  return plain instanceof Date ? (Number.isNaN(plain.getTime()) ? "" : age(plain)) : String(plain ?? "");
}

function hint(value: Value): string | undefined {
  const plain = value?.value ?? value;
  return plain instanceof Date && !Number.isNaN(plain.getTime()) ? plain.toLocaleString() : undefined;
}

const attribute = (tag: string, name: string) => tag.match(new RegExp("\\b" + name + "\\s*=\\s*[\"']?([^\"'\\s>]+)", "i"))?.[1];
const tags = /<!--[\s\S]*?-->|<\/?(?:a|b|br|center|code|details|div|em|font|h[1-6]|hr|i|img|kbd|li|ol|p|picture|s|small|source|span|strong|sub|summary|sup|table|tbody|td|th|thead|tr|u|ul|video)\b[^>]*>/gi;

/** Turns what extensions pass for colours, icons and markdown into what the app draws. */
export function createMarkup(assets: string, theme: Theme) {
  function color(value: Value): Color | undefined {
    if (value && typeof value === "object") value = value[theme] ?? value.light ?? value.dark;
    if (typeof value !== "string" || !value) return undefined;
    if (value.startsWith("raycast-")) return value.slice(8);
    return Bun.color(value, "[rgba]") ?? undefined;
  }

  function source(value: Value): Picture | undefined {
    if (value && typeof value === "object") value = value[theme] ?? value.light ?? value.dark;
    if (value instanceof URL) value = value.href;
    if (typeof value !== "string" || !value || value.includes("\0")) return undefined;
    if (value.startsWith("raycast://icons/")) return { symbol: value.slice(16) };
    if (value.startsWith("https://")) return { url: value };
    if (value.startsWith("data:image/")) {
      const vector = /^data:image\/svg\+xml(;[^,]*)?,/.exec(value);
      if (!vector) return { url: value };
      const body = value.slice(vector[0].length);
      const encoded = vector[1]?.includes("base64");
      let svg = body;
      try { svg = encoded ? Buffer.from(body, "base64").toString() : decodeURIComponent(body); } catch {}
      svg = svg.replace(/raycast-([a-z-]+)/g, (name, key: string) => palette[key] ?? name);
      return { url: "data:image/svg+xml;base64," + Buffer.from(svg).toString("base64") };
    }
    if (value.includes("://")) return undefined;
    const { dir, name, ext } = path.parse(value);
    for (const file of theme === "dark" ? [path.join(dir, name + "@dark" + ext), value] : [value]) {
      const resolved = path.resolve(assets, file);
      if (isFile(resolved)) return { file: resolved };
    }
    return value.length <= 16 && !/[\w./\\]/.test(value.replace(/^[0-9#*](?=\ufe0f?\u20e3)/, "")) ? { text: value } : undefined;
  }

  function image(value: Value): Picture | undefined {
    if (!value) return undefined;
    if (typeof value === "object" && !(value instanceof URL)) {
      if (value.fileIcon) return { icon: String(value.fileIcon) };
      if (value.value !== undefined && value.source === undefined) return image(value.value);
      if (value.color !== undefined && value.source === undefined) return { fill: color(value.color) };
    }
    const fields = value.source === undefined ? { source: value } : value;
    const main = source(fields.source);
    const fallback = source(fields.fallback);
    if (!main && !fallback) return undefined;
    return {
      ...(main ?? fallback), fallback: main ? fallback : undefined,
      tint: color(fields.tintColor), mask: fields.mask,
    };
  }

  function accessory(entry: Value) {
    const tag = entry.tag !== undefined && entry.tag !== null ? true : undefined;
    const value = tag ? entry.tag : entry.text ?? entry.date;
    const label = words(value);
    const picture = image(entry.icon);
    if (!label && !picture) return undefined;
    return { text: label, color: color(value?.color), tag, image: picture, tooltip: entry.tooltip ?? hint(value) };
  }

  function accessories({ accessories, accessoryTitle, accessoryIcon }: Props) {
    const list: Value[] = accessories ?? (accessoryTitle || accessoryIcon ? [{ text: accessoryTitle, icon: accessoryIcon }] : []);
    return list.filter(Boolean).map(accessory).filter((found) => found !== undefined);
  }

  function metadata(node: Node | undefined): ReadonlyArray<object> {
    return node?.children.map(({ type, props, children }) => {
      switch (type) {
        case "separator": return { type };
        case "link": return { type, title: text(props.title), text: text(props.text), target: text(props.target) };
        case "tags": return {
          type, title: text(props.title),
          tags: children.map(({ props }) => ({ text: text(props.text), color: color(props.color), image: image(props.icon) })),
        };
        default: return {
          type: "label", title: text(props.title), text: words(props.text),
          color: color(props.text?.color), image: image(props.icon),
        };
      }
    }) ?? [];
  }

  function picture(address: string, alt?: Value): Block[] {
    const [file = "", query] = address.startsWith("data:") ? /^(.*)\?(raycast-[^?]*)$/s.exec(address)?.slice(1) ?? [address] : address.split("?");
    const options = new URLSearchParams(query);
    const own = [...options.keys()].some((key) => key.startsWith("raycast-"));
    let local = file;
    if (local.startsWith("file://")) { try { local = fileURLToPath(local); } catch {} }
    else if (!local.includes(":")) { try { local = decodeURI(local); } catch {} }
    const found = source(local === file && !own ? address : local);
    if (!found || found.text) return alt ? [alt] : [];
    return [["img", {
      ...found, width: Number(options.get("raycast-width")) || undefined, height: Number(options.get("raycast-height")) || undefined,
      tint: color(options.get("raycast-tint-color")),
    }]];
  }

  function inline(value: string): Block[] {
    const parts: Block[] = [];
    let from = 0;
    for (const { 0: tag, index } of value.matchAll(tags)) {
      if (index > from) parts.push(value.slice(from, index));
      from = index + tag.length;
      if (/^<br/i.test(tag)) parts.push(["br", {}]);
      const address = /^<img/i.test(tag) && attribute(tag, "src");
      const [node] = address ? picture(address) : [];
      if (node && typeof node !== "string") {
        node[1].width ??= Number.parseInt(attribute(tag, "width") ?? "") || undefined;
        node[1].height ??= Number.parseInt(attribute(tag, "height") ?? "") || undefined;
        parts.push(node);
      }
    }
    if (from < value.length) parts.push(value.slice(from));
    return parts;
  }

  function tree(node: Value, literal = false): Block[] {
    if (node === null || node === undefined || typeof node === "boolean") return [];
    if (Array.isArray(node)) return node.flatMap((child) => tree(child, literal));
    if (typeof node !== "object") return literal ? [String(node)] : node === "\n" ? [" "] : inline(String(node));
    const { type, props } = node;
    if (typeof type !== "string") return tree(props.children, literal);
    if (type === "img") return picture(String(props.src ?? ""), props.alt);
    const { children, ...rest } = props;
    return [[type, rest, ...tree(children, literal || type === "pre" || type === "code")]];
  }

  const parsed = new Map<string, Block[]>();
  function markdown(value: Value): ReadonlyArray<Block> {
    const content = text(value);
    if (!content) return [];
    const known = parsed.get(content);
    if (known) return known;
    for (const oldest of parsed.keys()) {
      if (parsed.size < 40) break;
      parsed.delete(oldest);
    }
    const blocks = tree(Bun.markdown.react(content, undefined, { autolinks: true }));
    parsed.set(content, blocks);
    return blocks;
  }

  function shortcut(value: Value) {
    const own = value?.[process.platform === "darwin" ? "macOS" : "Windows"] ?? value;
    if (!own?.key) return undefined;
    return { key: String(own.key), modifiers: own.modifiers ?? [] };
  }

  function actions(list: ReadonlyArray<{ readonly props: Props; readonly section?: string | undefined }>) {
    return list.map(({ props, section }) => ({
      title: text(props.title), section, image: image(props.icon),
      shortcut: shortcut(props.shortcut), destructive: props.style === "destructive" || undefined,
    }));
  }

  return { accessories, actions, color, image, markdown, metadata, shortcut };
}
export type Markup = ReturnType<typeof createMarkup>;
