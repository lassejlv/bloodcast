import { createHash } from "node:crypto";
import path from "node:path";
import { crc32 } from "node:zlib";
import * as Context from "effect/Context";
import * as Effect from "effect/Effect";
import * as Layer from "effect/Layer";
import * as Schema from "effect/Schema";
import type { Entry, ZipFile } from "yauzl";
import { type FileError, Files } from "./files.ts";
import { Network, readBody } from "./network.ts";
import { anything, loose } from "./schemas.ts";

// Every installed extension has one, so it keeps the app's old name. So does the one in store.ts.
export const receipt = ".bloodcast-release";
const MiB = 1024 * 1024;
const maxDownload = 24 * MiB;
const maxExpanded = 64 * MiB;
const maxFile = 16 * MiB;
const maxEntries = 2048;

const Person = Schema.Struct({ name: anything, handle: anything, avatar: anything });

/** An extension as Raycast's catalog lists it. */
export const Listing = Schema.Struct({
  name: loose(Schema.String), title: loose(Schema.String), description: loose(Schema.String),
  access: anything, status: anything, kill_listed_at: anything,
  author: loose(Person), owner: loose(Person),
  commands: loose(Schema.Array(Schema.Unknown)),
  categories: loose(Schema.Array(Schema.Unknown)), platforms: loose(Schema.Array(Schema.Unknown)),
  icons: loose(Schema.Struct({ light: anything, dark: anything })),
  commit_sha: loose(Schema.String), download_count: anything, download_url: loose(Schema.String),
  store_url: loose(Schema.String), source_url: loose(Schema.String),
});
export interface Listing extends Schema.Schema.Type<typeof Listing> {}

/** What the Store shows for an installed release. The receipt holds the same fields. */
export interface Release {
  readonly id: string;
  readonly title: string;
  readonly subtitle: string;
  readonly author: string;
  readonly source: string;
  readonly storeUrl: string;
  readonly commands: ReadonlyArray<string>;
  readonly icon: string;
}

const Receipt = Schema.fromJsonString(Schema.Struct({
  item: Schema.Struct({
    id: Schema.String, title: loose(Schema.String), subtitle: loose(Schema.String), author: loose(Schema.String),
    source: loose(Schema.String), storeUrl: loose(Schema.String), commands: Schema.Array(Schema.String), icon: loose(Schema.String),
  }),
  digest: Schema.String,
}));

const ReleaseManifest = Schema.fromJsonString(Schema.Struct({
  name: Schema.String, author: anything, icon: anything, commands: Schema.Array(Schema.Unknown),
}));
const ReleaseCommand = Schema.Struct({ name: Schema.String, mode: Schema.Literals(["view", "no-view"]), title: anything });

/** Something about a release, its archive or its folder isn't as it should be. */
class InvalidRelease extends Schema.TaggedError<InvalidRelease>()("InvalidRelease", {}) {}

/** Why an install or uninstall didn't happen, in words that are safe to show. */
export class ReleaseError extends Schema.TaggedError<ReleaseError>()("ReleaseError", { message: Schema.String }) {}

const invalid = Effect.fail(new InvalidRelease());
const check = (condition: unknown) => condition ? Effect.void : invalid;
const orInvalid = <A>(run: () => A) => Effect.try({ try: run, catch: () => new InvalidRelease() });
const orInvalidPromise = <A>(run: () => Promise<A>) => Effect.tryPromise({ try: run, catch: () => new InvalidRelease() });

const validName = (name: unknown): name is string => typeof name === "string" && /^[\w-][\w.-]{0,127}$/.test(name) && !name.endsWith(".");

function validPart(name: string): boolean {
  return name !== "" && name !== "." && name !== ".." && name.length <= 255 &&
    !/[\x00-\x1f\x7f<>:"\\|?*]|[ .]$/.test(name) &&
    !/^(con|prn|aux|nul|com[0-9]|lpt[0-9])(\.|$)/i.test(name) &&
    !name.toLowerCase().startsWith(".bloodcast-");
}

/** The absolute path of the extensions folder, which can't be reached through links. */
const rootPath = Effect.fnUntraced(function* (input: string) {
  const files = yield* Files;
  yield* check(input.length);
  const root = path.resolve(input);
  let dir = path.parse(root).root;
  yield* check(dir !== root);
  for (const name of root.slice(dir.length).split(path.sep)) {
    dir = path.join(dir, name);
    const info = yield* files.lstat(dir);
    if (!info) break;
    if (process.platform === "darwin" && ["/var", "/tmp"].includes(dir) && (yield* files.realpath(dir)) === `/private${dir}`) continue;
    yield* check(info.isDirectory());
  }
  return root;
});

const download = Effect.fn("Releases.download")(function* (link: string | undefined) {
  const url = yield* orInvalid(() => new URL(link ?? ""));
  yield* check(url.protocol === "https:" && url.host === "extensions.raycast-releases.com" &&
    !url.username && !url.password && !url.hash);
  const network = yield* Network;
  const response = yield* network.request(url, { redirect: "error", credentials: "omit" });
  yield* check(response.status === 200 && !response.redirected);
  return yield* readBody(response, maxDownload);
}, Effect.scoped, Effect.timeout("30 seconds"));

const openZip = (data: Buffer) => Effect.acquireRelease(
  orInvalidPromise(async () => (await import("yauzl")).fromBufferPromise(data, { strictFileNames: true, validateEntrySizes: true })),
  (zip: ZipFile) => Effect.sync(() => zip.close()),
);

const readEntry = Effect.fnUntraced(function* (zip: ZipFile, entry: Entry) {
  const found = yield* orInvalidPromise(async () => {
    const chunks: Buffer[] = [];
    let size = 0;
    for await (const chunk of await zip.openReadStreamPromise(entry)) {
      size += chunk.length;
      if (size > entry.uncompressedSize) return undefined;
      chunks.push(chunk);
    }
    return Buffer.concat(chunks, size);
  });
  if (!found) return yield* invalid;
  yield* check(found.length === entry.uncompressedSize && crc32(found) === entry.crc32);
  return found;
});

interface Archive {
  readonly files: ReadonlyMap<string, Buffer>;
  readonly directories: ReadonlyArray<string>;
}

/** Reads a whole archive into memory, and refuses anything but plain files and folders inside the extension's own. */
const unpack = Effect.fn("Releases.unpack")(function* (data: Buffer, id: string) {
  const zip = yield* openZip(data);
  const files = new Map<string, Buffer>();
  const names = new Set<string>();
  const directories = new Set<string>();
  let total = 0;
  yield* check(zip.entryCount <= maxEntries);
  const entries = zip.eachEntry();
  for (;;) {
    const next = yield* orInvalidPromise(() => entries.next());
    if (next.done) break;
    const entry: Entry = next.value;
    const directory = entry.fileName.endsWith("/");
    const mode = (entry.externalFileAttributes >>> 16) & 0o170000;
    yield* check(!entry.isEncrypted() && (!mode || mode === (directory ? 0o040000 : 0o100000)));
    yield* check([0, 8].includes(entry.compressionMethod) && entry.fileName.length <= 1024);
    const parts = entry.fileName.normalize("NFC").split("/");
    if (directory) parts.pop();
    yield* check(parts.shift() === id && parts.length <= 24 && parts.every(validPart));
    const name = parts.join("/");
    const key = name.toLowerCase();
    yield* check(!names.has(key));
    names.add(key);
    for (let i = 1; i < parts.length; i++) directories.add(parts.slice(0, i).join("/"));
    if (directory) {
      yield* check(!entry.uncompressedSize);
      if (name) directories.add(name);
      continue;
    }
    total += entry.uncompressedSize;
    yield* check(name && total <= maxExpanded && entry.uncompressedSize <= maxFile);
    files.set(name, yield* readEntry(zip, entry));
  }
  yield* check(directories.size + files.size <= maxEntries);
  const paths = [...directories, ...files.keys()].map((name) => name.toLowerCase());
  yield* check(new Set(paths).size === paths.length);
  return { files, directories: [...directories].sort() } satisfies Archive;
}, Effect.scoped);

function publicURL(raw: string | undefined, hosts: ReadonlyArray<string>): string {
  const url = URL.parse(raw ?? "");
  return url && url.protocol === "https:" && hosts.includes(url.hostname) ? url.origin + url.pathname : "";
}

const text = (value: unknown, fallback = "") => typeof value === "string" && value ? value.slice(0, 512) : fallback;

const metadata = Effect.fnUntraced(function* (listing: Listing, id: string, files: Archive["files"]) {
  const data = files.get("package.json");
  if (!data || data.length > MiB) return yield* invalid;
  const manifest = yield* Schema.decodeUnknownEffect(ReleaseManifest)(data.toString());
  yield* check(manifest.name === id);
  const commands = manifest.commands.filter(Schema.is(ReleaseCommand))
    .filter(({ name }) => validName(name) && files.get(`${name}.js`)?.length);
  yield* check(commands.length && commands.length <= 256);
  // The receipt is compared as text, so this order is part of it.
  const item: Release = {
    id,
    title: text(listing.title, id),
    subtitle: text(listing.description),
    author: text(listing.author?.handle ?? listing.author?.name ?? manifest.author),
    source: publicURL(listing.source_url, ["github.com"]),
    storeUrl: publicURL(listing.store_url, ["www.raycast.com", "raycast.com"]),
    commands: commands.map((command) => text(command.title, command.name)),
    icon: text(manifest.icon),
  };
  return item;
});

/**
 * The receipt of an installed release: what it is, and a hash of everything in its folder and where that is on the disk.
 * `item` is hashed and written the way it's given, so a receipt being checked has to come in as it was parsed.
 */
const fingerprint = Effect.fn("Releases.fingerprint")(function* (dir: string, item: unknown) {
  const files = yield* Files;
  const info = yield* files.identity(dir);
  yield* check(info.folder);
  const digest = createHash("sha256").update(JSON.stringify([item, String(info.dev), String(info.ino)]));
  let remaining = maxExpanded;
  let count = 0;
  const visit: (folder: string, depth: number) => Effect.Effect<void, InvalidRelease | FileError> =
    Effect.fnUntraced(function* (folder, depth) {
      yield* check(depth <= 24);
      for (const name of [...(yield* files.names(folder))].sort()) {
        if (!depth && name === receipt) continue;
        yield* check(++count <= maxEntries && validPart(name));
        const file = path.join(folder, name);
        if ((yield* files.lstat(file))?.isDirectory()) {
          digest.update(JSON.stringify([depth, name, "directory"]));
          yield* visit(file, depth + 1);
        } else {
          const data = yield* files.readOwned(file, Math.min(remaining, maxFile));
          remaining -= data.length;
          digest.update(JSON.stringify([depth, name, data.length])).update(data);
        }
      }
    });
  yield* visit(dir, 0);
  return JSON.stringify({ item, digest: digest.digest("hex") });
});

/** What a folder's receipt says it is. It's only managed while nothing in it has changed. */
export const inspect = Effect.fn("Releases.inspect")(function* (dir: string, id: string) {
  const files = yield* Files;
  const modified: Release & { managed: boolean } = {
    id, title: id, subtitle: "Modified installation", icon: "", author: "", source: "", storeUrl: "", commands: [], managed: false,
  };
  return yield* Effect.gen(function* () {
    yield* check((yield* files.lstat(dir))?.isDirectory());
    const raw = (yield* files.readOwned(path.join(dir, receipt), MiB)).toString();
    const { item } = yield* Schema.decodeUnknownEffect(Receipt)(raw);
    yield* check(item.id === id);
    const written: { item: unknown } = yield* orInvalid(() => JSON.parse(raw));
    yield* check(raw === (yield* fingerprint(dir, written.item)));
    const { title = "", subtitle = "", author = "", source = "", storeUrl = "", icon = "" } = item;
    return { id, title, subtitle, author, source, storeUrl, commands: item.commands, icon, managed: true };
  }).pipe(Effect.orElseSucceed(() => modified));
});

/** The file of a release's icon. Its folder is checked step by step, so it can't point outside the extension. */
export const releaseIcon = Effect.fnUntraced(function* (assets: string, icon: unknown) {
  const files = yield* Files;
  if (typeof icon !== "string" || !icon || !(yield* files.lstat(assets))?.isDirectory()) return "";
  const parts = icon.split("/");
  if (parts.length > 24 || !parts.every(validPart)) return "";
  let file = assets;
  for (const [i, part] of parts.entries()) {
    file = path.join(file, part);
    const info = yield* files.lstat(file);
    if (i === parts.length - 1) return info?.isFile() ? file : "";
    if (!info?.isDirectory()) return "";
  }
  return "";
});

export interface InstalledRelease extends Release {
  readonly managed: boolean;
  readonly installed: true;
  readonly remote: true;
}

const installed = Effect.fn("Releases.installed")(function* (input: string) {
  const files = yield* Files;
  const items: InstalledRelease[] = [];
  yield* Effect.gen(function* () {
    const root = yield* rootPath(input);
    for (const folder of yield* files.entries(root)) {
      if (!folder.isDirectory() || !validName(folder.name)) continue;
      const dir = path.join(root, folder.name);
      if (!(yield* files.lstat(path.join(dir, receipt)))) continue;
      const item = yield* inspect(dir, folder.name);
      items.push({ ...item, icon: yield* releaseIcon(path.join(dir, "assets"), item.icon), installed: true, remote: true });
    }
  }).pipe(Effect.ignore);
  return items;
});

const install = Effect.fn("Releases.install")(function* (input: string, listing: Listing) {
  const files = yield* Files;
  const failing = (message: string) => Effect.mapError(() => new ReleaseError({ message }));

  const { id, root, target } = yield* Effect.gen(function* () {
    const id = listing.name;
    if (!validName(id) || !validPart(id)) return yield* invalid;
    yield* check(listing.access === "public" && listing.status === "active" && !listing.kill_listed_at);
    const root = yield* rootPath(input);
    return { id, root, target: path.join(root, id) };
  }).pipe(failing("This release is not available for installation."));
  const occupied = files.lstat(target).pipe(Effect.map(Boolean));
  if (yield* occupied.pipe(failing("This release is not available for installation."))) {
    return yield* new ReleaseError({ message: "This extension folder is already occupied." });
  }

  const archive = yield* download(listing.download_url).pipe(failing("Download failed. Refresh the store and try again."));
  const { item, contents } = yield* Effect.gen(function* () {
    const contents = yield* unpack(archive, id);
    return { contents, item: yield* metadata(listing, id, contents.files) };
  }).pipe(failing("This release is incompatible, unsafe or exceeds the size limit."));

  yield* Effect.gen(function* () {
    yield* rootPath(root);
    yield* files.makeFolder(root);
    yield* Effect.acquireUseRelease(
      files.makeStaging(path.join(root, ".release-")),
      (staging) => Effect.gen(function* () {
        for (const folder of contents.directories) yield* files.makeFreshFolder(path.join(staging, folder));
        for (const [name, data] of contents.files) yield* files.write(path.join(staging, name), data, { fresh: true });
        yield* files.write(path.join(staging, receipt), yield* fingerprint(staging, item), { fresh: true });
        yield* check(!(yield* occupied));
        yield* files.rename(staging, target);
      }),
      // Nothing is left here once the folder has its final name.
      (staging) => Effect.ignore(files.removeFolder(staging)),
    );
  }).pipe(failing("Could not safely install this extension."));
  return { message: `Installed ${item.title}.` };
});

const uninstall = Effect.fn("Releases.uninstall")(function* (input: string, id: string) {
  const files = yield* Files;
  const failed = () => new ReleaseError({ message: "Could not safely remove this extension." });
  const { root, target } = yield* Effect.gen(function* () {
    yield* check(validName(id) && validPart(id));
    const root = yield* rootPath(input);
    return { root, target: path.join(root, id) };
  }).pipe(Effect.mapError(failed));
  const item = yield* inspect(target, id);
  if (!item.managed) return yield* new ReleaseError({ message: "Only unchanged release installations can be removed." });
  yield* Effect.acquireUseRelease(
    files.makeStaging(path.join(root, ".remove-release-")),
    (staging) => Effect.gen(function* () {
      const moved = path.join(staging, id);
      yield* files.moveFolder(target, moved);
      if (!(yield* inspect(moved, id)).managed) {
        if (!(yield* files.lstat(target))) yield* files.rename(moved, target);
        return yield* invalid;
      }
      yield* files.removeFolder(moved);
    }),
    (staging) => files.removeEmptyFolder(staging),
  ).pipe(Effect.uninterruptible, Effect.mapError(failed));
  return { message: `Uninstalled ${item.title}.` };
});

/** Extensions downloaded from Raycast's catalog. */
export class Releases extends Context.Service<Releases, {
  readonly installed: (root: string) => Effect.Effect<ReadonlyArray<InstalledRelease>>;
  readonly install: (root: string, listing: Listing) => Effect.Effect<{ readonly message: string }, ReleaseError>;
  readonly uninstall: (root: string, id: string) => Effect.Effect<{ readonly message: string }, ReleaseError>;
}>()("@cuebar/Releases") {
  static readonly layer = Layer.effect(Releases, Effect.gen(function* () {
    const services = yield* Effect.context<Files | Network>();
    return Releases.of({
      installed: (root) => installed(root).pipe(Effect.provide(services)),
      install: (root, listing) => install(root, listing).pipe(Effect.provide(services)),
      uninstall: (root, id) => uninstall(root, id).pipe(Effect.provide(services)),
    });
  }));
}
