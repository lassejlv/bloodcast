const fs = require("node:fs");
const path = require("node:path");

const palette = {
  blue: "#3b9cff", green: "#30c26a", magenta: "#e5488f", orange: "#ff8a3d", purple: "#a56bff",
  red: "#ff5d5d", yellow: "#f0b429", "primary-text": "#8a8a8a", "secondary-text": "#8a8a8a",
};

function text(value) {
  return String(value?.value ?? value ?? "");
}

function isFile(file) {
  return fs.statSync(file, { throwIfNoEntry: false })?.isFile();
}

function age(date) {
  const elapsed = Date.now() - date.getTime();
  const seconds = Math.abs(elapsed) / 1000;
  const units = [["y", 31557600], ["mo", 2629800], ["w", 604800], ["d", 86400], ["h", 3600], ["m", 60]];
  const [unit, size] = units.find(([, size]) => seconds >= size) ?? [];
  if (!unit) return "now";
  const count = Math.floor(seconds / size) + unit;
  return elapsed < 0 ? "in " + count : count;
}

function words(value) {
  const plain = value?.value ?? value;
  return plain instanceof Date ? (Number.isNaN(plain.getTime()) ? "" : age(plain)) : String(plain ?? "");
}

function hint(value) {
  const plain = value?.value ?? value;
  return plain instanceof Date && !Number.isNaN(plain.getTime()) ? plain.toLocaleString() : undefined;
}

const attribute = (tag, name) => tag.match(new RegExp("\\b" + name + "\\s*=\\s*[\"']?([^\"'\\s>]+)", "i"))?.[1];
const markup = /<!--[\s\S]*?-->|<\/?(?:a|b|br|center|code|details|div|em|font|h[1-6]|hr|i|img|kbd|li|ol|p|picture|s|small|source|span|strong|sub|summary|sup|table|tbody|td|th|thead|tr|u|ul|video)\b[^>]*>/gi;

function createMarkup(assets, theme) {
  function color(value) {
    if (value && typeof value === "object") value = value[theme] ?? value.light ?? value.dark;
    if (typeof value !== "string" || !value) return undefined;
    if (value.startsWith("raycast-")) return value.slice(8);
    return Bun.color(value, "[rgba]") ?? undefined;
  }

  function source(value) {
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
      svg = svg.replace(/raycast-([a-z-]+)/g, (name, key) => palette[key] ?? name);
      return { url: "data:image/svg+xml;base64," + Buffer.from(svg).toString("base64") };
    }
    if (value.includes("://")) return undefined;
    const { dir, name, ext } = path.parse(value);
    for (const file of theme === "dark" ? [path.join(dir, name + "@dark" + ext), value] : [value]) {
      const resolved = path.resolve(assets, file);
      try { if (isFile(resolved)) return { file: resolved }; } catch {}
    }
    return value.length <= 16 && !/[\w./\\]/.test(value.replace(/^[0-9#*](?=\ufe0f?\u20e3)/, "")) ? { text: value } : undefined;
  }

  function image(value) {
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

  function accessory(entry) {
    const [value, tag] = entry.tag !== undefined && entry.tag !== null ? [entry.tag, true] : [entry.text ?? entry.date, undefined];
    const label = words(value);
    const picture = image(entry.icon);
    if (!label && !picture) return undefined;
    return { text: label, color: color(value?.color), tag, image: picture, tooltip: entry.tooltip ?? hint(value) };
  }

  function accessories({ accessories, accessoryTitle, accessoryIcon }) {
    const list = accessories ?? (accessoryTitle || accessoryIcon ? [{ text: accessoryTitle, icon: accessoryIcon }] : []);
    return list.filter(Boolean).map(accessory).filter(Boolean);
  }

  function metadata(node) {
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

  function picture(address, alt) {
    const [, file, query] = address.startsWith("data:") ? /^(.*)\?(raycast-[^?]*)$/s.exec(address) ?? [, address] : [, ...address.split("?")];
    const options = new URLSearchParams(query);
    const own = [...options.keys()].some((key) => key.startsWith("raycast-"));
    let local = file;
    if (local.startsWith("file://")) { try { local = require("node:url").fileURLToPath(local); } catch {} }
    else if (!local.includes(":")) { try { local = decodeURI(local); } catch {} }
    const found = source(local === file && !own ? address : local);
    if (!found || found.text) return alt ? [alt] : [];
    return [["img", {
      ...found, width: Number(options.get("raycast-width")) || undefined, height: Number(options.get("raycast-height")) || undefined,
      tint: color(options.get("raycast-tint-color")),
    }]];
  }

  function inline(value) {
    const parts = [];
    let from = 0;
    for (const { 0: tag, index } of value.matchAll(markup)) {
      if (index > from) parts.push(value.slice(from, index));
      from = index + tag.length;
      if (/^<br/i.test(tag)) parts.push(["br", {}]);
      if (/^<img/i.test(tag) && attribute(tag, "src")) {
        const [node] = picture(attribute(tag, "src"));
        if (node) {
          node[1].width ??= Number.parseInt(attribute(tag, "width")) || undefined;
          node[1].height ??= Number.parseInt(attribute(tag, "height")) || undefined;
          parts.push(node);
        }
      }
    }
    if (from < value.length) parts.push(value.slice(from));
    return parts;
  }

  function tree(node, literal = false) {
    if (node === null || node === undefined || typeof node === "boolean") return [];
    if (Array.isArray(node)) return node.flatMap((child) => tree(child, literal));
    if (typeof node !== "object") return literal ? [String(node)] : node === "\n" ? [" "] : inline(String(node));
    const { type, props } = node;
    if (typeof type !== "string") return tree(props.children, literal);
    if (type === "img") return picture(String(props.src ?? ""), props.alt);
    const { children, ...rest } = props;
    return [[type, rest, ...tree(children, literal || type === "pre" || type === "code")]];
  }

  const parsed = new Map();
  function markdown(value) {
    const content = text(value);
    if (!content) return [];
    if (!parsed.has(content)) {
      if (parsed.size >= 40) parsed.delete(parsed.keys().next().value);
      parsed.set(content, tree(Bun.markdown.react(content, undefined, { autolinks: true })));
    }
    return parsed.get(content);
  }

  function shortcut(value) {
    const own = value?.[process.platform === "win32" ? "Windows" : "macOS"] ?? value;
    if (!own?.key) return undefined;
    return { key: String(own.key), modifiers: own.modifiers ?? [] };
  }

  function actions(list) {
    return list.map(({ props, section }) => ({
      title: text(props.title), section, image: image(props.icon),
      shortcut: shortcut(props.shortcut), destructive: props.style === "destructive" || undefined,
    }));
  }

  return { accessories, actions, color, image, markdown, metadata, shortcut };
}

module.exports = { createMarkup, text };
