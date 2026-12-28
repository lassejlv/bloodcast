const fs = require("node:fs");
const path = require("node:path");
const { createHash, randomUUID } = require("node:crypto");
const { setTimeout: delay } = require("node:timers/promises");

const endpoint = "https://backend.raycast.com/api/v1";
const pageSize = 40;
const text = (s, max = 250) => typeof s === "string" ? s.replace(/[\p{Cc}\p{Cf}]/gu, " ").trim().slice(0, max).toWellFormed() : "";
const slug = (s) => typeof s === "string" && /^[\w-][\w.-]{0,119}$/.test(s);
const asset = (s) => typeof s === "string" && /^https:\/\/files\.raycast\.com\/[\w.-]+$/.test(s) ? s : "";

async function read(response, limit) {
  if (!response.ok || !response.body || Number(response.headers.get("content-length")) > limit) {
    await response.body?.cancel();
    throw Error("Invalid response");
  }
  const chunks = [];
  let size = 0;
  for await (const chunk of response.body) {
    size += chunk.length;
    if (size > limit) throw Error("Response too large");
    chunks.push(chunk);
  }
  return Buffer.concat(chunks);
}

function listing(entry) {
  if (!slug(entry?.name) || entry.access !== "public" || entry.status !== "active" || entry.kill_listed_at) return;
  const handle = entry.owner?.handle || entry.author?.handle;
  if (!slug(handle) || !entry.title || !Array.isArray(entry.commands)) return;
  const commands = entry.commands.filter(c => c?.mode === "view" || c?.mode === "no-view")
    .map(c => text(c.title, 120)).filter(Boolean).slice(0, 150);
  const source = /^[0-9a-f]{40}$/.test(entry.commit_sha)
    ? `https://github.com/raycast/extensions/tree/${entry.commit_sha}/extensions/${entry.name}` : "";
  const total = Math.max(0, Math.floor(Number(entry.download_count) || 0));
  return {
    id: entry.name, title: text(entry.title, 120), subtitle: text(entry.description, 800),
    author: text(entry.author?.name || handle, 90), source, commands,
    storeUrl: `https://www.raycast.com/${handle}/${entry.name}`,
    categories: Array.isArray(entry.categories) ? entry.categories.slice(0, 20).map(c => text(c, 60)) : [],
    platforms: Array.isArray(entry.platforms) ? entry.platforms.map(p => text(p, 30)) : [],
    downloads: new Intl.NumberFormat("en-US", { notation: "compact", maximumFractionDigits: 1 }).format(total),
    remote: true, available: !!commands.length && !!entry.download_url,
  };
}

function artwork(dir, send) {
  const cache = path.join(dir, "store-images");
  const types = new Map([["image/png", "png"], ["image/jpeg", "jpg"], ["image/webp", "webp"]]);
  const paths = (url) => {
    const stem = createHash("sha256").update(url).digest("hex");
    return [...types.values()].map(ext => path.join(cache, `${stem}.${ext}`));
  };
  const cached = (url) => url && paths(url).find(p => fs.existsSync(p)) || "";
  async function load(url, signal) {
    if (!url || signal.aborted) return "";
    try {
      const previous = cached(url);
      if (previous) return previous;
      const response = await send(url, { signal: AbortSignal.any([signal, AbortSignal.timeout(5000)]), redirect: "error" });
      const format = types.get(response.headers.get("content-type")?.split(";")[0]);
      if (!format) { await response.body?.cancel(); return ""; }
      const bytes = await read(response, 4 * 1024 * 1024);
      if (signal.aborted) return "";
      fs.mkdirSync(cache, { recursive: true, mode: 0o700 });
      const file = paths(url).find(p => p.endsWith(`.${format}`));
      const tmp = `${file}.${randomUUID()}.tmp`;
      try {
        fs.writeFileSync(tmp, bytes, { mode: 0o600, flag: "wx" });
        fs.renameSync(tmp, file);
      } finally { fs.rmSync(tmp, { force: true }); }
      return file;
    } catch { return ""; }
  }
  function prune() {
    try {
      const files = fs.readdirSync(cache).filter(name => /^[a-f0-9]{64}\.(?:jpg|png|webp)$/.test(name))
        .map(name => ({ name, stat: fs.lstatSync(path.join(cache, name)) }))
        .sort((a, b) => b.stat.mtimeMs - a.stat.mtimeMs);
      let size = 0;
      for (const { name, stat } of files) {
        size += stat.size;
        if (size > 64 * 1024 * 1024) fs.unlinkSync(path.join(cache, name));
      }
    } catch {}
  }
  return { cached, load, prune };
}

function marketplace(root, state, reply, releases, send = fetch) {
  const images = artwork(state, send);
  const listings = new Map();
  let controller;
  let revision;
  let changing = false;
  let localItems;

  function stop() {
    controller?.abort();
  }

  function urls(entry, light) {
    const icon = entry.icons;
    return [asset(light ? icon?.light : icon?.dark) || asset(icon?.light) || asset(icon?.dark), asset(entry.author?.avatar)];
  }

  async function hydrate(entries, seq, light, signal) {
    let timer;
    const batch = [];
    const flush = () => {
      if (!signal.aborted && batch.length) reply({ topic: "artwork", seq, items: batch.splice(0) });
    };
    const queue = [...entries];
    async function next() {
      while (queue.length && !signal.aborted) {
        const entry = queue.shift();
        const links = urls(entry, light);
        if (links.every(url => !url || images.cached(url))) continue;
        const [icon, avatar] = await Promise.all(links.map(link => images.load(link, signal)));
        if (!signal.aborted && (icon || avatar)) {
          batch.push({ id: entry.name, icon, avatar });
          if (batch.length === 1) timer = setTimeout(flush, 120);
        }
      }
    }
    await Promise.all([next(), next(), next()]);
    clearTimeout(timer);
    if (!signal.aborted) { flush(); images.prune(); }
  }

  async function search({ query, seq, light, page = 1 }) {
    stop();
    controller = new AbortController();
    const { signal } = controller;
    revision = seq;
    const q = text(query, 150);
    try {
      if (q && page === 1) await delay(100, undefined, { signal });
      const url = new URL(`${endpoint}/store_listings${q ? "/search" : ""}`);
      if (q) url.searchParams.set("q", q);
      url.searchParams.set("page", String(page));
      url.searchParams.set("per_page", String(pageSize));
      const response = await send(url, { signal: AbortSignal.any([signal, AbortSignal.timeout(7500)]), redirect: "error" });
      const { data } = JSON.parse(await read(response, 6 * 1024 * 1024));
      if (!Array.isArray(data)) throw Error("Missing results");
      if (signal.aborted) return;
      if (page === 1) listings.clear();
      localItems ??= new Map(releases.installed(root).map(item => [item.id, item]));
      const entries = [];
      const items = [];
      for (const entry of data.slice(0, pageSize)) {
        const item = listing(entry);
        if (!item || listings.has(item.id)) continue;
        const [icon, avatar] = urls(entry, light);
        const local = localItems.get(item.id);
        entries.push(entry);
        listings.set(item.id, entry);
        items.push({ ...item, icon: images.cached(icon), avatar: images.cached(avatar),
          installed: !!local || fs.existsSync(path.join(root, item.id)), managed: !!local?.managed });
      }
      reply({ topic: "market", seq, items, more: data.length >= pageSize && items.length > 0 && page < 20 });
      await hydrate(entries, seq, light, signal);
    } catch {
      if (!signal.aborted) reply({ topic: "market", seq, error: "Raycast unavailable · Showing local extensions" });
    }
  }

  async function change({ op, id, owner }) {
    if (changing) return;
    changing = true;
    try {
      let result;
      if (op === "remote-install") {
        const entry = listings.get(id);
        if (!entry || listing(entry)?.storeUrl !== owner) {
          result = { error: "Listing expired. Reopen Store and search again." };
        } else result = await releases.install(root, entry);
      } else result = await releases.uninstall(root, id);
      localItems = undefined;
      reply({ ...result, topic: "release", id, installed: op === "remote-install" && !result.error });
    } catch {
      reply({ topic: "release", id, error: "Couldn’t change this extension. Check your connection and retry." });
    } finally { changing = false; }
  }

  return {
    stop, search, change,
    sync(items) { localItems = new Map(items.map(item => [item.id, item])); },
    images({ ids, light, seq }) {
      if (controller && !controller.signal.aborted && seq === revision && Array.isArray(ids)) {
        return hydrate(ids.slice(0, 12).map(id => listings.get(id)).filter(Boolean), seq, light, controller.signal);
      }
    },
  };
}

module.exports = { marketplace, listing };
