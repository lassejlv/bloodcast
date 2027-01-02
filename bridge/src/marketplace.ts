import { createHash, randomUUID } from "node:crypto";
import path from "node:path";
import * as Effect from "effect/Effect";
import * as Exit from "effect/Exit";
import * as Fiber from "effect/Fiber";
import * as Schema from "effect/Schema";
import * as Scope from "effect/Scope";
import { Files } from "./files.ts";
import { runsHere } from "./manifest.ts";
import { Network, NetworkError, readBody } from "./network.ts";
import { type InstalledRelease, Listing, ReleaseError, Releases, publisher, revision } from "./releases.ts";

const endpoint = "https://backend.raycast.com/api/v1";
const pageSize = 40;
const text = (value: unknown, max = 250) =>
  typeof value === "string" ? value.replace(/[\p{Cc}\p{Cf}]/gu, " ").trim().slice(0, max).toWellFormed() : "";
const slug = (value: unknown): value is string => typeof value === "string" && /^[\w-][\w.-]{0,119}$/.test(value);
const asset = (value: unknown) => typeof value === "string" && /^https:\/\/files\.raycast\.com\/[\w.-]+$/.test(value) ? value : "";

const Results = Schema.fromJsonString(Schema.Struct({ data: Schema.Array(Schema.Unknown) }));
const Found = Schema.fromJsonString(Listing);
const ListedCommand = Schema.Struct({ mode: Schema.Unknown, title: Schema.Unknown });
const readListing = Schema.decodeUnknownOption(Listing);

/** An extension as the Store page shows it. Nothing for one that can't be shown. */
export function listing(entry: Listing) {
  if (!slug(entry.name) || entry.access !== "public" || entry.status !== "active" || entry.kill_listed_at) return undefined;
  const handle = entry.owner?.handle || entry.author?.handle;
  if (!slug(handle) || !entry.title || !entry.commands) return undefined;
  const commands = entry.commands.filter(Schema.is(ListedCommand)).filter(({ mode }) => runsHere(mode))
    .map((command) => text(command.title, 120)).filter(Boolean).slice(0, 150);
  const source = /^[0-9a-f]{40}$/.test(entry.commit_sha ?? "")
    ? `https://github.com/raycast/extensions/tree/${entry.commit_sha}/extensions/${entry.name}` : "";
  const total = Math.max(0, Math.floor(Number(entry.download_count) || 0));
  return {
    id: entry.name, title: text(entry.title, 120), subtitle: text(entry.description, 800),
    author: text(entry.author?.name || handle, 90), source, commands,
    storeUrl: `https://www.raycast.com/${handle}/${entry.name}`,
    categories: (entry.categories ?? []).slice(0, 20).map((category) => text(category, 60)),
    platforms: (entry.platforms ?? []).map((platform) => text(platform, 30)),
    downloads: new Intl.NumberFormat("en-US", { notation: "compact", maximumFractionDigits: 1 }).format(total),
    remote: true, available: commands.length > 0 && Boolean(entry.download_url),
  };
}

const formats: ReadonlyMap<string, string> = new Map([["image/png", "png"], ["image/jpeg", "jpg"], ["image/webp", "webp"]]);

/** Icons and avatars of the Store, kept on disk. */
const artwork = Effect.fnUntraced(function* (state: string) {
  const files = yield* Files;
  const network = yield* Network;
  const cache = path.join(state, "store-images");
  const fileOf = (url: string, format: string) => path.join(cache, `${createHash("sha256").update(url).digest("hex")}.${format}`);

  const cached = Effect.fnUntraced(function* (url: string) {
    if (!url) return "";
    for (const format of formats.values()) {
      const file = fileOf(url, format);
      if (yield* files.stat(file).pipe(Effect.orElseSucceed(() => undefined))) return file;
    }
    return "";
  });
  /** The file of a picture, after downloading it if needed. Empty when there is none. */
  const load = Effect.fn("Artwork.load")(function* (url: string) {
    const previous = yield* cached(url);
    if (!url || previous) return previous;
    const { format, bytes } = yield* Effect.gen(function* () {
      const response = yield* network.request(url, { redirect: "error" });
      const format = formats.get(response.headers.get("content-type")?.split(";")[0] ?? "");
      if (!response.ok || !format) return yield* new NetworkError({ reason: "status" });
      return { format, bytes: yield* readBody(response, 4 * 1024 * 1024) };
    }).pipe(Effect.scoped, Effect.timeout("5 seconds"));
    const file = fileOf(url, format);
    const tmp = `${file}.${randomUUID()}.tmp`;
    yield* files.makeFolder(cache);
    yield* files.write(tmp, bytes, { fresh: true }).pipe(
      Effect.andThen(files.rename(tmp, file)),
      Effect.ensuring(Effect.ignore(files.remove(tmp))),
    );
    return file;
  }, (effect) => effect.pipe(Effect.orElseSucceed(() => "")));
  /** Keeps the newest 64 MiB. */
  const prune = Effect.gen(function* () {
    const kept: { file: string; size: number; time: number }[] = [];
    for (const name of yield* files.names(cache)) {
      const file = path.join(cache, name);
      if (!/^[a-f0-9]{64}\.(?:jpg|png|webp)$/.test(name)) continue;
      const info = yield* files.lstat(file);
      if (info) kept.push({ file, size: info.size, time: info.mtimeMs });
    }
    let size = 0;
    for (const entry of kept.sort((a, b) => b.time - a.time)) {
      size += entry.size;
      if (size > 64 * 1024 * 1024) yield* files.remove(entry.file);
    }
  }).pipe(Effect.ignore);
  return { cached, load, prune };
});

export interface SearchRequest {
  readonly query?: unknown;
  readonly seq?: unknown;
  readonly light?: boolean | undefined;
  readonly page?: number | undefined;
}

export interface ChangeRequest {
  readonly op: "remote-install" | "remote-update" | "remote-uninstall";
  readonly id: string;
  readonly owner?: string | undefined;
}

/** Raycast's online Store. Only the newest search can answer, and starting or stopping one drops what it still loads. */
export const marketplace = Effect.fn("Marketplace.make")(function* (
  root: string, state: string, reply: (response: object) => Effect.Effect<void>,
  /** Ends the running commands of an extension. */
  quit: (id: string) => Effect.Effect<void>,
) {
  const files = yield* Files;
  const network = yield* Network;
  const releases = yield* Releases;
  const images = yield* artwork(state);
  const listings = new Map<string, Listing>();
  let current: { readonly seq: unknown; readonly scope: Scope.Closeable } | undefined;
  let changing = false;
  let local: ReadonlyMap<string, InstalledRelease> | undefined;
  const remember = (items: ReadonlyArray<InstalledRelease>) => { local = new Map(items.map((item) => [item.id, item])); };

  const stop = Effect.suspend(() => {
    const old = current;
    current = undefined;
    return old ? Scope.close(old.scope, Exit.void) : Effect.void;
  });
  yield* Effect.addFinalizer(() => stop);

  /** Runs work that ends early when its search is over, and waits until it's done or dropped. */
  const during = <R>(scope: Scope.Scope, work: Effect.Effect<void, never, R>) =>
    Effect.forkIn(work, scope, { startImmediately: true }).pipe(Effect.flatMap(Fiber.await), Effect.asVoid);

  const urls = ({ icons, author }: Listing, light: boolean | undefined) =>
    [asset(light ? icons?.light : icons?.dark) || asset(icons?.light) || asset(icons?.dark), asset(author?.avatar)] as const;

  /** Downloads missing pictures, and sends them in batches so the page doesn't redraw for each one. */
  const hydrate = Effect.fn("Marketplace.hydrate")(function* (entries: ReadonlyArray<Listing>, seq: unknown, light: boolean | undefined) {
    const batch: object[] = [];
    const flush = Effect.suspend(() => batch.length ? reply({ topic: "artwork", seq, items: batch.splice(0) }) : Effect.void);
    const scope = yield* Effect.scope;
    yield* Effect.forEach(entries, Effect.fnUntraced(function* (entry) {
      const links = urls(entry, light);
      const known = yield* Effect.forEach(links, images.cached);
      if (links.every((url, i) => !url || known[i])) return;
      const [icon, avatar] = yield* Effect.all([images.load(links[0]), images.load(links[1])], { concurrency: 2 });
      if (!icon && !avatar) return;
      batch.push({ id: entry.name, icon, avatar });
      if (batch.length === 1) yield* flush.pipe(Effect.delay("120 millis"), Effect.forkIn(scope));
    }), { concurrency: 3, discard: true });
    yield* flush;
    yield* images.prune;
  }, Effect.scoped);

  const find = Effect.fn("Marketplace.find")(function* ({ query, seq, light, page = 1 }: SearchRequest) {
    const words = text(query, 150);
    // Typing starts a search for every letter, so this waits for a pause.
    if (words && page === 1) yield* Effect.sleep("100 millis");
    const url = new URL(`${endpoint}/store_listings${words ? "/search" : ""}`);
    if (words) url.searchParams.set("q", words);
    url.searchParams.set("page", String(page));
    url.searchParams.set("per_page", String(pageSize));
    const body = yield* Effect.gen(function* () {
      const response = yield* network.request(url, { redirect: "error" });
      if (!response.ok) return yield* new NetworkError({ reason: "status" });
      return yield* readBody(response, 6 * 1024 * 1024);
    }).pipe(Effect.scoped, Effect.timeout("7500 millis"));
    const { data } = yield* Schema.decodeUnknownEffect(Results)(body.toString());
    if (page === 1) listings.clear();
    if (!local) remember(yield* releases.installed(root));
    const entries: Listing[] = [];
    const items: object[] = [];
    for (const found of data.slice(0, pageSize)) {
      const read = readListing(found);
      const entry = read._tag === "Some" ? read.value : undefined;
      const item = entry && listing(entry);
      if (!entry || !item || listings.has(item.id)) continue;
      const [icon, avatar] = urls(entry, light);
      const own = local?.get(item.id);
      entries.push(entry);
      listings.set(item.id, entry);
      const occupied = yield* files.stat(path.join(root, item.id)).pipe(Effect.orElseSucceed(() => undefined));
      items.push({
        ...item, icon: yield* images.cached(icon), avatar: yield* images.cached(avatar),
        installed: Boolean(own ?? occupied), managed: own?.managed ?? false,
      });
    }
    yield* reply({ topic: "market", seq, items, more: data.length >= pageSize && items.length > 0 && page < 20 });
    return entries;
  });

  const search = Effect.fn("Marketplace.search")(function* (request: SearchRequest) {
    yield* stop;
    const scope = yield* Scope.make();
    current = { seq: request.seq, scope };
    const unavailable = () => reply({ topic: "market", seq: request.seq, error: "Raycast unavailable · Showing local extensions" });
    yield* during(scope, find(request).pipe(
      Effect.flatMap((entries) => hydrate(entries, request.seq, request.light)),
      Effect.catch(unavailable), Effect.catchDefect(unavailable),
    ));
  });

  /** What Raycast lists now for an installed extension. Nothing when its publisher no longer offers it. */
  const offered = Effect.fn("Marketplace.offered")(function* ({ id, storeUrl }: InstalledRelease) {
    const owner = publisher(storeUrl);
    if (!owner?.endsWith(`/${id}`)) return undefined;
    const response = yield* network.request(`${endpoint}/extensions/${owner}`, { redirect: "error" });
    if (response.status === 404) return undefined;
    if (!response.ok) return yield* new NetworkError({ reason: "status" });
    const entry = yield* Schema.decodeUnknownEffect(Found)((yield* readBody(response, 6 * 1024 * 1024)).toString());
    return entry.name === id && publisher(entry.store_url) === owner && listing(entry)?.available ? entry : undefined;
  }, Effect.scoped, Effect.timeout("7500 millis"));

  /** Names the installed extensions that Raycast has another release of, and the ones whose code has changed. */
  const updates = Effect.gen(function* () {
    let error: string | undefined;
    const found = yield* Effect.forEach(yield* releases.installed(root), Effect.fnUntraced(function* (item) {
      const entry = yield* offered(item).pipe(Effect.catch(() => Effect.sync(() => {
        error = "Couldn’t check for updates.";
        return undefined;
      })));
      const release = revision(entry?.source_url);
      return entry && (item.changed || (release && release !== revision(item.source))) ? [{ id: item.id, changed: item.changed }] : [];
    }), { concurrency: 4 });
    yield* reply({ topic: "updates", items: found.flat(), error });
  });

  const change = Effect.fn("Marketplace.change")(function* ({ op, id, owner }: ChangeRequest) {
    if (changing) return;
    changing = true;
    const work = Effect.gen(function* () {
      if (op === "remote-uninstall") return yield* releases.uninstall(root, id);
      if (op === "remote-install") {
        const entry = listings.get(id);
        if (!entry || listing(entry)?.storeUrl !== owner) {
          return yield* new ReleaseError({ message: "Listing expired. Reopen Store and search again." });
        }
        return yield* releases.install(root, entry);
      }
      const item = (yield* releases.installed(root)).find((installed) => installed.id === id);
      const entry = item && (yield* offered(item).pipe(
        Effect.mapError(() => new ReleaseError({ message: "Couldn’t reach Raycast. Check your connection and try again." })),
      ));
      if (!entry) return yield* new ReleaseError({ message: "Raycast no longer offers this extension." });
      return yield* releases.update(root, entry, quit(id));
    });
    yield* work.pipe(
      Effect.catchTag("ReleaseError", ({ message }) => Effect.succeed({ error: message })),
      Effect.flatMap((result) => {
        local = undefined;
        return reply({ ...result, topic: "release", id, installed: op === "remote-update" || (op === "remote-install" && !("error" in result)) });
      }),
      Effect.catchDefect(() => reply({ topic: "release", id, error: "Couldn’t change this extension. Check your connection and retry." })),
      Effect.ensuring(Effect.sync(() => { changing = false; })),
    );
  });

  return {
    stop, search, change, updates,
    /** Takes over what is installed now, so the next search doesn't have to read it again. */
    sync: (items: ReadonlyArray<InstalledRelease>) => Effect.sync(() => remember(items)),
    /** Loads the pictures of rows that scrolled into view. */
    images: Effect.fn("Marketplace.images")(function* ({ ids, light, seq }: {
      readonly ids?: ReadonlyArray<unknown> | undefined; readonly light?: boolean | undefined; readonly seq?: unknown;
    }) {
      if (!current || seq !== current.seq || !ids) return;
      const entries = ids.slice(0, 12).flatMap((id) => listings.get(String(id)) ?? []);
      yield* during(current.scope, hydrate(entries, seq, light));
    }),
  };
});
export type Marketplace = Effect.Success<ReturnType<typeof marketplace>>;
