import { createHash } from "node:crypto";
import path from "node:path";
import * as Effect from "effect/Effect";
import * as Schema from "effect/Schema";
import reviewed from "../store/checksums.json";
import { type FileError, Files } from "./files.ts";

const checksums: Readonly<Record<string, Readonly<Record<string, string>>>> = reviewed;
const revision = "5a64524918e1af26a582bb33d608cf535dd84329";
const receipt = ".bloodcast-install";
const maxFile = 1024 * 1024;
const ids = Object.keys(checksums);

const BundledManifest = Schema.fromJsonString(Schema.Struct({
  title: Schema.String, description: Schema.String, author: Schema.String, icon: Schema.String,
  commands: Schema.Array(Schema.Struct({ title: Schema.String })),
}));

/** A bundled extension as the Store shows it. */
export interface BundledItem {
  readonly id: string;
  readonly title: string;
  readonly subtitle: string;
  readonly author: string;
  readonly icon: string;
  readonly source: string;
  readonly commands: ReadonlyArray<string>;
  readonly installed: boolean;
  /** Installed from here and unchanged since. Only these can be removed. */
  readonly managed: boolean;
}

export interface StoreReply {
  readonly items: ReadonlyArray<BundledItem>;
  readonly message?: string;
  readonly error?: string;
}

/** A file or folder isn't what the reviewed catalog says it should be. */
class Unsafe extends Schema.TaggedError<Unsafe>()("Unsafe", { reason: Schema.String }) {}

const unsafe = (reason: string) => new Unsafe({ reason });

const validateRoot = Effect.fnUntraced(function* (root: string) {
  const files = yield* Files;
  let dir = path.parse(root).root;
  for (const name of root.slice(dir.length).split(path.sep)) {
    dir = path.join(dir, name);
    const info = yield* files.lstat(dir);
    if (!info) break;
    if (process.platform === "darwin" && ["/tmp", "/var"].includes(dir) && (yield* files.realpath(dir)) === `/private${dir}`) continue;
    if (!info.isDirectory()) return yield* unsafe("Unsafe extension directory");
  }
});

const marker = Effect.fnUntraced(function* (dir: string, id: string) {
  const files = yield* Files;
  const { dev, ino } = yield* files.identity(dir);
  return `${id}:${revision}:${dev}:${ino}\n`;
});

/** Reads an extension's files, and refuses a folder that holds anything else than what was reviewed. */
const snapshot = Effect.fn("Store.snapshot")(function* (dir: string, id: string, installed: boolean) {
  const files = yield* Files;
  const expected = checksums[id] ?? {};
  const names = Object.keys(expected);
  const found = new Map<string, Buffer>();
  const visit: (relative: string) => Effect.Effect<void, Unsafe | FileError, Files> = Effect.fnUntraced(function* (relative) {
    const folder = path.join(dir, relative);
    if (!(yield* files.lstat(folder))?.isDirectory()) return yield* unsafe("Not a directory");
    if (!relative && installed) {
      const written = yield* files.readOwned(path.join(folder, receipt), maxFile);
      if (written.toString() !== (yield* marker(dir, id))) return yield* unsafe("Not managed");
    }
    for (const name of yield* files.names(folder)) {
      const file = relative + name;
      if (installed && file === receipt) continue;
      if (names.some((key) => key.startsWith(`${file}/`))) {
        yield* visit(`${file}/`);
        continue;
      }
      if (!Object.hasOwn(expected, file)) return yield* unsafe("Unexpected file");
      const data = yield* files.readOwned(path.join(dir, file), maxFile);
      if (createHash("sha256").update(data).digest("hex") !== expected[file]) return yield* unsafe("File changed");
      found.set(file, data);
    }
  });
  yield* visit("");
  if (found.size !== names.length) return yield* unsafe("Missing files");
  return found;
});

const managed = (dir: string, id: string) => snapshot(dir, id, true).pipe(Effect.as(true), Effect.orElseSucceed(() => false));

const list = Effect.fn("Store.list")(function* (root: string, bundled: string) {
  const files = yield* Files;
  if (!(yield* files.lstat(bundled))?.isDirectory()) return yield* unsafe("Missing extension catalog");
  return yield* Effect.forEach(ids, Effect.fnUntraced(function* (id) {
    const source = path.join(bundled, id);
    const reviewedFiles = yield* snapshot(source, id, false);
    const manifest = yield* Schema.decodeUnknownEffect(BundledManifest)(reviewedFiles.get("package.json")?.toString());
    const dir = path.join(root, id);
    const installed = Boolean(yield* files.lstat(dir));
    const item: BundledItem = {
      id, title: manifest.title, subtitle: manifest.description,
      author: manifest.author, icon: path.join(source, "assets", manifest.icon),
      source: `https://github.com/raycast/extensions/tree/${revision}/extensions/${id}`,
      commands: manifest.commands.map((command) => command.title),
      installed, managed: installed && (yield* managed(dir, id)),
    };
    return item;
  }));
});

const install = Effect.fn("Store.install")(function* (root: string, id: string, bundled: string) {
  const files = yield* Files;
  const contents = yield* snapshot(path.join(bundled, id), id, false);
  const target = path.join(root, id);
  yield* files.makeFolder(root);
  yield* Effect.acquireUseRelease(
    files.makeStaging(path.join(root, ".install-")),
    (staging) => Effect.gen(function* () {
      for (const [name, data] of contents) {
        const file = path.join(staging, name);
        yield* files.makeFolder(path.dirname(file));
        yield* files.write(file, data, { fresh: true });
      }
      yield* files.write(path.join(staging, receipt), yield* marker(staging, id), { fresh: true });
      if (yield* files.lstat(target)) return yield* unsafe("Destination occupied");
      yield* files.rename(staging, target);
    }),
    // Nothing is left here once the folder has its final name.
    (staging) => Effect.ignore(files.removeFolder(staging)),
  );
});

const uninstall = Effect.fn("Store.uninstall")(function* (root: string, id: string) {
  const files = yield* Files;
  const target = path.join(root, id);
  yield* Effect.acquireUseRelease(
    files.makeStaging(path.join(root, ".remove-")),
    (staging) => Effect.gen(function* () {
      const moved = path.join(staging, id);
      yield* files.moveFolder(target, moved);
      if (!(yield* managed(moved, id))) {
        if (!(yield* files.lstat(target))) yield* files.rename(moved, target);
        return yield* unsafe("Extension changed");
      }
      yield* files.removeFolder(moved);
    }),
    (staging) => files.removeEmptyFolder(staging),
  ).pipe(Effect.uninterruptible);
});

const bundledStore = path.join(import.meta.dir, "../store");

/** Lists, installs and removes the extensions that ship with the app. Nothing here uses the network. */
export const store = Effect.fn("Store.request")(function* (
  folder: string, request: { readonly op: string; readonly id?: unknown }, bundled: string = bundledStore,
) {
  let items: ReadonlyArray<BundledItem> = [];
  const answer: Effect.Effect<StoreReply, Unsafe | FileError | Schema.SchemaError, Files> = Effect.gen(function* () {
    const root = path.resolve(folder);
    yield* validateRoot(root);
    items = yield* list(root, bundled);
    if (request.op === "store") return { items };
    const item = items.find(({ id }) => id === request.id);
    if (!item) return { items, error: "Unknown store extension." };
    if (request.op === "install") {
      if (item.installed) return { items, error: "An extension or file already occupies this folder." };
      yield* install(root, item.id, bundled);
      return { items: yield* list(root, bundled), message: `Installed ${item.title}.` };
    }
    if (request.op === "uninstall") {
      if (!item.managed) return { items, error: "Only unmodified store installations can be removed." };
      yield* uninstall(root, item.id);
      return { items: yield* list(root, bundled), message: `Uninstalled ${item.title}.` };
    }
    return { items, error: "Unknown store operation." };
  });
  return yield* answer.pipe(Effect.catch(() => Effect.succeed<StoreReply>({ items, error: "Check the extension directory and bundled store files." })));
});
