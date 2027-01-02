import path from "node:path";
import { crc32 } from "node:zlib";
import * as Context from "effect/Context";
import * as Effect from "effect/Effect";
import * as Layer from "effect/Layer";
import * as Schema from "effect/Schema";
import type { Entry, ZipFile } from "yauzl";
import { type FileError, Files } from "./files.ts";
import { runsHere } from "./manifest.ts";
import { Network, readBody } from "./network.ts";
import {
  type Inspection, InvalidRelease, MiB, type Release, check, inspect, invalid, maxEntries, maxExpanded, maxFile, orInvalid, receipt, sign, validPart,
} from "./receipts.ts";
import { anything, loose } from "./schemas.ts";

const maxDownload = 24 * MiB;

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

const ReleaseManifest = Schema.fromJsonString(Schema.Struct({
  name: Schema.String, author: anything, icon: anything, commands: Schema.Array(Schema.Unknown),
}));
const ReleaseCommand = Schema.Struct({ name: Schema.String, mode: anything, title: anything });

/** Why an install, update or uninstall didn't happen, in words that are safe to show. */
export class ReleaseError extends Schema.TaggedError<ReleaseError>()("ReleaseError", { message: Schema.String }) {}

const orInvalidPromise = <A>(run: () => Promise<A>) => Effect.tryPromise({ try: run, catch: () => new InvalidRelease({ reason: "unsafe" }) });

const validName = (name: unknown): name is string => typeof name === "string" && /^[\w-][\w.-]{0,127}$/.test(name) && !name.endsWith(".");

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
  yield* check(zip.entryCount <= maxEntries, "too-many-files");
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
    yield* check(name);
    yield* check(total <= maxExpanded && entry.uncompressedSize <= maxFile, "too-large");
    files.set(name, yield* readEntry(zip, entry));
  }
  yield* check(directories.size + files.size <= maxEntries, "too-many-files");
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
    .filter(({ name, mode }) => runsHere(mode) && validName(name) && files.get(`${name}.js`)?.length);
  yield* check(commands.length && commands.length <= 256, "unsupported");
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

export interface InstalledRelease extends Inspection {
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

/** Who publishes an extension and its name there, from its page in the Store. */
export const publisher = (storeUrl: string | undefined) => /^https:\/\/(?:www\.)?raycast\.com\/([\w-][\w.-]*\/[\w-][\w.-]*)$/.exec(storeUrl ?? "")?.[1];

/** The commit a release was built from. Its source link names it, in receipts of every version. */
export const revision = (sourceUrl: string | undefined) => /\/tree\/([0-9a-f]{40})\//.exec(sourceUrl ?? "")?.[1];

const failing = (message: string) => Effect.mapError(() => new ReleaseError({ message }));
const unavailable = "This release is not available for installation.";
const refusals: Readonly<Record<InvalidRelease["reason"], string>> = {
  "too-large": "This extension is too large. The limit is 24 MB to download, 64 MB unpacked and 16 MB per file.",
  "too-many-files": "This extension has too many files. The limit is 2,048.",
  unsupported: "Cuebar can’t run any of this extension’s commands on this system.",
  unsafe: "This download is damaged or unsafe, so it wasn’t installed.",
};
const refused = ({ reason }: InvalidRelease) => new ReleaseError({ message: refusals[reason] });

const locate = Effect.fnUntraced(function* (input: string, { name: id, access, status, kill_listed_at }: Listing) {
  if (!validName(id) || !validPart(id)) return yield* invalid;
  yield* check(access === "public" && status === "active" && !kill_listed_at);
  const root = yield* rootPath(input);
  return { id, root, target: path.join(root, id) };
}, failing(unavailable));

/** Downloads and checks a release, and puts it in place once it's complete. Nothing is left behind when it can't. */
const deliver = Effect.fnUntraced(function* (
  listing: Listing, id: string, root: string, message: string, place: (staging: string) => Effect.Effect<void, InvalidRelease | FileError, Files>,
) {
  const files = yield* Files;
  const archive = yield* download(listing.download_url).pipe(Effect.mapError((error) => error._tag === "NetworkError" && error.reason === "too-large"
    ? refused(new InvalidRelease({ reason: "too-large" }))
    : new ReleaseError({ message: "Download failed. Refresh the store and try again." })));
  const contents = yield* unpack(archive, id).pipe(Effect.mapError(refused));
  const item = yield* metadata(listing, id, contents.files).pipe(Effect.mapError((error) => refused(error._tag === "InvalidRelease" ? error : new InvalidRelease({ reason: "unsafe" }))));
  yield* Effect.gen(function* () {
    yield* rootPath(root);
    yield* files.makeFolder(root);
    yield* Effect.acquireUseRelease(
      files.makeStaging(path.join(root, ".release-")),
      (staging) => Effect.gen(function* () {
        for (const folder of contents.directories) yield* files.makeFreshFolder(path.join(staging, folder));
        for (const [name, data] of contents.files) yield* files.write(path.join(staging, name), data, { fresh: true });
        yield* sign(staging, item);
        yield* place(staging);
      }),
      // An update leaves the earlier version here.
      (staging) => Effect.ignore(files.removeFolder(staging)),
    );
  }).pipe(failing(message));
  return item;
});

const install = Effect.fn("Releases.install")(function* (input: string, listing: Listing) {
  const files = yield* Files;
  const { id, root, target } = yield* locate(input, listing);
  const occupied = files.lstat(target).pipe(Effect.map(Boolean));
  if (yield* occupied.pipe(failing(unavailable))) {
    return yield* new ReleaseError({ message: "This extension folder is already occupied." });
  }
  const item = yield* deliver(listing, id, root, "Could not safely install this extension.", Effect.fnUntraced(function* (staging) {
    yield* check(!(yield* occupied));
    yield* files.rename(staging, target);
  }));
  return { message: `Installed ${item.title}.` };
});

const aside = ".update-";

/** Puts back a version that an update had moved aside when the app or the computer stopped. */
const recover = Effect.fn("Releases.recover")(function* (input: string) {
  const files = yield* Files;
  const root = yield* rootPath(input);
  for (const folder of yield* files.entries(root)) {
    const id = folder.name.slice(aside.length);
    if (!folder.isDirectory() || !folder.name.startsWith(aside) || !validName(id)) continue;
    const earlier = path.join(root, folder.name);
    const target = path.join(root, id);
    yield* files.lstat(target).pipe(
      Effect.flatMap((current) => current ? files.removeFolder(earlier) : files.rename(earlier, target)), Effect.ignore,
    );
  }
}, (effect) => Effect.ignore(effect));

/** Replaces an installed release with the one in the Store. The installed one stays until the new one is complete. */
const update = Effect.fn("Releases.update")(function* (input: string, listing: Listing, quit: Effect.Effect<void>) {
  const files = yield* Files;
  const { id, root, target } = yield* locate(input, listing);
  const owner = publisher((yield* inspect(target, id)).storeUrl);
  if (!owner || owner !== publisher(listing.store_url)) {
    return yield* new ReleaseError({ message: "This extension has another publisher now. Uninstall it to install theirs." });
  }
  const earlier = path.join(root, aside + id);
  const message = "Couldn’t replace this extension. The installed version hasn’t changed.";
  const item = yield* deliver(listing, id, root, message, (staging) => Effect.gen(function* () {
    yield* quit;
    yield* recover(root);
    yield* check((yield* files.lstat(target))?.isDirectory());
    yield* files.moveFolder(target, earlier);
    yield* files.moveFolder(staging, target).pipe(Effect.tapError(() => files.moveFolder(earlier, target)));
    yield* Effect.ignore(files.rename(earlier, staging));
  }).pipe(Effect.uninterruptible));
  return { message: `Updated ${item.title}.` };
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
  /** Replaces an installed release. `quit` ends its running commands, right before its folder is swapped. */
  readonly update: (root: string, listing: Listing, quit: Effect.Effect<void>) => Effect.Effect<{ readonly message: string }, ReleaseError>;
  /** Finishes or undoes updates that were cut off. */
  readonly recover: (root: string) => Effect.Effect<void>;
  readonly uninstall: (root: string, id: string) => Effect.Effect<{ readonly message: string }, ReleaseError>;
}>()("@cuebar/Releases") {
  static readonly layer = Layer.effect(Releases, Effect.gen(function* () {
    const services = yield* Effect.context<Files | Network>();
    return Releases.of({
      installed: (root) => installed(root).pipe(Effect.provide(services)),
      install: (root, listing) => install(root, listing).pipe(Effect.provide(services)),
      update: (root, listing, quit) => update(root, listing, quit).pipe(Effect.provide(services)),
      recover: (root) => recover(root).pipe(Effect.provide(services)),
      uninstall: (root, id) => uninstall(root, id).pipe(Effect.provide(services)),
    });
  }));
}
