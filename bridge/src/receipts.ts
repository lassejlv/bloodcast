import { createHash, randomUUID } from "node:crypto";
import path from "node:path";
import * as Effect from "effect/Effect";
import * as Schema from "effect/Schema";
import { type FileError, Files } from "./files.ts";
import { loose } from "./schemas.ts";

// Every extension installed from Raycast holds a receipt: what it is, and hashes of its files. Extensions may write into
// their own folder, so a command still runs when other files than the code of its release have changed.

// Every installed extension has one, so it keeps the app's old name. So does the one in store.ts.
export const receipt = ".bloodcast-release";
export const MiB = 1024 * 1024;
export const maxExpanded = 64 * MiB;
export const maxFile = 16 * MiB;
export const maxEntries = 2048;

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

export interface Inspection extends Release {
  /** Nothing in the folder has changed, so all of it can be deleted. */
  readonly managed: boolean;
  /** The code isn't what the release came with, so it doesn't run. */
  readonly changed?: true;
}

/** Something about a release, its archive or its folder isn't as it should be. */
export class InvalidRelease extends Schema.TaggedError<InvalidRelease>()("InvalidRelease", {
  reason: Schema.Literals(["unsafe", "too-large", "too-many-files", "unsupported"]),
}) {}

export const invalid = Effect.fail(new InvalidRelease({ reason: "unsafe" }));
export const check = (condition: unknown, reason: InvalidRelease["reason"] = "unsafe") =>
  condition ? Effect.void : Effect.fail(new InvalidRelease({ reason }));
export const orInvalid = <A>(run: () => A) => Effect.try({ try: run, catch: () => new InvalidRelease({ reason: "unsafe" }) });

export function validPart(name: string): boolean {
  return name !== "" && name !== "." && name !== ".." && name.length <= 255 &&
    !/[\x00-\x1f\x7f<>:"\\|?*]|[ .]$/.test(name) &&
    !/^(con|prn|aux|nul|com[0-9]|lpt[0-9])(\.|$)/i.test(name) &&
    !name.toLowerCase().startsWith(".bloodcast-");
}

const Receipt = Schema.fromJsonString(Schema.Struct({
  item: Schema.Struct({
    id: Schema.String, title: loose(Schema.String), subtitle: loose(Schema.String), author: loose(Schema.String),
    source: loose(Schema.String), storeUrl: loose(Schema.String), commands: Schema.Array(Schema.String), icon: loose(Schema.String),
  }),
  digest: Schema.String,
  /** The hash of every file that has to stay the same. Receipts written up to version 0.6 don't have it. */
  code: Schema.optionalKey(Schema.Array(Schema.Tuple([Schema.String, Schema.String]))),
}));

const sha256 = (data: Buffer) => createHash("sha256").update(data).digest("hex");

const library = /\.(?:dylib|so(?:\.\d+)*|node)$/i;
const script = /\.(?:[cm]?[jt]sx?|wasm|dll|exe|com|bat|cmd|ps1|vbs|sh|bash|zsh|fish|command|py|rb|pl|php|lua|swift|jar|applescript|scpt|jxa)$/i;
const headers: ReadonlySet<number> = new Set([
  0x7f454c46, // ELF
  0xcafebabe, 0xcafebabf, 0xcffaedfe, 0xcefaedfe, // Mach-O
  0x0061736d, // WebAssembly
]);
const header = (data: Buffer) => data.length < 4 ? 0 : data.readUInt32BE(0);
const starts = (data: Buffer, text: string) => data.subarray(0, text.length).toString("latin1") === text;

/** Whether a file has to stay as the release shipped it: all of them, except pictures and other data in `assets`. */
const isCode = (name: string, data: Buffer) =>
  !name.startsWith("assets/") || library.test(name) || script.test(name) || headers.has(header(data)) || starts(data, "#!") || starts(data, "MZ");

/** Whether a Mach-O file is a program, and not a library. A universal one says so in each of its parts. */
function isMachProgram(data: Buffer): boolean {
  const universal = header(data) === 0xcafebabe && data.length >= 20;
  const part = universal ? data.subarray(data.readUInt32BE(16)) : data;
  return header(part) === 0xcffaedfe && part.length >= 16 && part.readUInt32LE(12) === 2;
}

/** Whether an extension starts this file as a program of its own, which takes permission to run. Code that's loaded doesn't. */
function isProgram(name: string, data: Buffer): boolean {
  if (process.platform === "win32" || library.test(name)) return false;
  if (starts(data, "#!")) return name.startsWith("assets/");
  return process.platform === "darwin" ? isMachProgram(data) : header(data) === 0x7f454c46;
}

/** What Bun would load or follow when it turns up next to the code of a release. */
const loaded = /\.(?:[cm]?[jt]sx?|node|wasm)$|(?:^|\/)(?:(?:package|tsconfig|jsconfig)\.json|bunfig\.toml)$/i;

interface Contents {
  /** A hash of everything in the folder and where that is on the disk. */
  readonly digest: string;
  readonly code: ReadonlyArray<readonly [name: string, hash: string]>;
  readonly programs: ReadonlyArray<string>;
}

/** Reads a whole release. `item` is hashed the way it's given, so a receipt being checked has to come in as it was parsed. */
const fingerprint = Effect.fn("Receipts.fingerprint")(function* (dir: string, item: unknown) {
  const files = yield* Files;
  const info = yield* files.identity(dir);
  yield* check(info.folder);
  const digest = createHash("sha256").update(JSON.stringify([item, String(info.dev), String(info.ino)]));
  const code: [string, string][] = [];
  const programs: string[] = [];
  let remaining = maxExpanded;
  let count = 0;
  const visit: (folder: string, depth: number) => Effect.Effect<void, InvalidRelease | FileError> =
    Effect.fnUntraced(function* (folder, depth) {
      yield* check(depth <= 24);
      for (const name of [...(yield* files.names(path.join(dir, folder)))].sort()) {
        if (!depth && name === receipt) continue;
        yield* check(++count <= maxEntries && validPart(name));
        const relative = folder + name;
        const file = path.join(dir, relative);
        if ((yield* files.lstat(file))?.isDirectory()) {
          digest.update(JSON.stringify([depth, name, "directory"]));
          yield* visit(`${relative}/`, depth + 1);
        } else {
          const data = yield* files.readOwned(file, Math.min(remaining, maxFile));
          remaining -= data.length;
          digest.update(JSON.stringify([depth, name, data.length])).update(data);
          if (isCode(relative, data)) code.push([relative, sha256(data)]);
          if (isProgram(relative, data)) programs.push(relative);
        }
      }
    });
  yield* visit("", 0);
  return { digest: digest.digest("hex"), code, programs } satisfies Contents;
});

/** The text of a receipt. Installed copies are compared with it, so neither its order nor its form can change. */
const written = (item: unknown, { digest, code }: Contents, earlier: boolean) => JSON.stringify(earlier ? { item, digest } : { item, digest, code });

/** Lets the programs of a release start, and returns its receipt. */
const complete = Effect.fnUntraced(function* (dir: string, item: unknown, contents: Contents) {
  const files = yield* Files;
  for (const program of contents.programs) yield* files.allowRunning(path.join(dir, program));
  return written(item, contents, false);
});

/** Finishes a release that was just written to a folder. */
export const sign = Effect.fn("Receipts.sign")(function* (dir: string, item: Release) {
  const files = yield* Files;
  yield* files.write(path.join(dir, receipt), yield* complete(dir, item, yield* fingerprint(dir, item)), { fresh: true });
});

const read = Effect.fnUntraced(function* (dir: string, id: string) {
  const files = yield* Files;
  yield* check((yield* files.lstat(dir))?.isDirectory());
  const raw = (yield* files.readOwned(path.join(dir, receipt), 4 * MiB)).toString();
  const { item, code } = yield* Schema.decodeUnknownEffect(Receipt)(raw);
  yield* check(item.id === id);
  const parsed: { item: unknown } = yield* orInvalid(() => JSON.parse(raw));
  return { raw, item, code, parsed: parsed.item };
});

/** Fails unless the code of a release is what it came with, and nothing was added that could run in its place. */
const verifyCode = Effect.fn("Receipts.verifyCode")(function* (dir: string, code: Contents["code"]) {
  const files = yield* Files;
  const known = new Set(code.map(([name]) => name));
  const folders = new Set<string>();
  for (const [name, hash] of code) {
    for (let end = name.indexOf("/"); end > 0; end = name.indexOf("/", end + 1)) {
      const folder = name.slice(0, end);
      if (folders.has(folder)) continue;
      yield* check((yield* files.lstat(path.join(dir, folder)))?.isDirectory());
      folders.add(folder);
    }
    yield* check(sha256(yield* files.readOwned(path.join(dir, name), maxFile)) === hash);
  }
  // `require("./words")` takes a file with exactly that name before words.js.
  const stems = new Set([...known].map((name) => name.replace(/\.[^./]*$/, "")));
  const visit: (folder: string) => Effect.Effect<void, InvalidRelease | FileError> = Effect.fnUntraced(function* (folder) {
    for (const entry of yield* files.entries(path.join(dir, folder))) {
      const name = folder + entry.name;
      if (known.has(name) || name === receipt || name === "assets") continue;
      if (entry.isDirectory()) yield* visit(`${name}/`);
      else yield* check(entry.isFile() && !loaded.test(name) && !stems.has(name));
    }
  });
  yield* visit("");
});

/** What a folder's receipt says it is, and what has changed since. */
export const inspect = Effect.fn("Receipts.inspect")(function* (dir: string, id: string) {
  const unknown: Inspection = {
    id, title: id, subtitle: "Modified installation", icon: "", author: "", source: "", storeUrl: "", commands: [], managed: false, changed: true,
  };
  return yield* Effect.gen(function* () {
    const { raw, item, code, parsed } = yield* read(dir, id);
    const { title = "", subtitle = "", author = "", source = "", storeUrl = "", icon = "" } = item;
    const managed = yield* fingerprint(dir, parsed).pipe(
      Effect.map((contents) => raw === written(parsed, contents, !code)), Effect.orElseSucceed(() => false),
    );
    const runs = managed || (code !== undefined && (yield* verifyCode(dir, code).pipe(Effect.as(true), Effect.orElseSucceed(() => false))));
    // Where a changed copy came from is enough to replace it.
    if (!runs) return { ...unknown, source, storeUrl };
    const found: Inspection = { id, title, subtitle, author, source, storeUrl, commands: item.commands, icon, managed };
    return found;
  }).pipe(Effect.orElseSucceed(() => unknown));
});

/**
 * Whether the code of an installed release is unchanged, so it can run. A copy from version 0.6 or earlier that still
 * matches its receipt gets a new one here, before its own code can write anything.
 */
export const runnable = Effect.fn("Receipts.runnable")(function* (dir: string, id: string) {
  const files = yield* Files;
  return yield* Effect.gen(function* () {
    const { raw, code, parsed } = yield* read(dir, id);
    if (code) {
      yield* verifyCode(dir, code);
      return true;
    }
    const contents = yield* fingerprint(dir, parsed);
    yield* check(raw === written(parsed, contents, true));
    const draft = path.join(path.dirname(dir), `.receipt-${randomUUID()}`);
    yield* complete(dir, parsed, contents).pipe(
      Effect.flatMap((text) => files.write(draft, text, { fresh: true })),
      Effect.andThen(files.rename(draft, path.join(dir, receipt))),
      Effect.ensuring(Effect.ignore(files.remove(draft))),
      Effect.ignore,
    );
    return true;
  }).pipe(Effect.orElseSucceed(() => false));
});
