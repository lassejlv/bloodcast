import path from "node:path";
import * as Effect from "effect/Effect";
import * as Schema from "effect/Schema";
import { Files } from "./files.ts";
import { iconPath, isFile } from "./icons.ts";
import { Command, Manifest } from "./manifest.ts";
import { receipt, releaseIcon } from "./releases.ts";
import { Dictionary, anything } from "./schemas.ts";

/** A command as the app lists it. */
export interface CommandItem {
  readonly id: string;
  readonly title: string;
  /** The name of the extension. */
  readonly subtitle: string;
  readonly icon: string;
  readonly mode: string;
  /** Seconds between background runs. */
  readonly interval?: number;
  readonly fields?: ReadonlyArray<object>;
}

export interface FoundCommand {
  readonly item: CommandItem;
  readonly folder: string;
  readonly assets: string;
  readonly dir: string;
  readonly entry: string;
  readonly manifest: Manifest;
  readonly command: Command;
  readonly release: boolean;
}

const isNamed = Schema.is(Schema.Struct({ name: Schema.String, mode: anything }));
const ManifestText = Schema.fromJsonString(Manifest);
const units: Readonly<Record<string, number>> = { s: 1, m: 60, h: 3600, d: 86400 };

function seconds(interval: string | undefined): number {
  const [, count, unit = ""] = /^(\d+)([smhd])$/.exec(interval ?? "") ?? [];
  return count ? Math.max(10, Number(count) * (units[unit] ?? 0)) : 0;
}

/** The inputs a command asks for before it runs. */
function inputs({ arguments: declared }: Command) {
  return (declared ?? []).flatMap(({ name, placeholder, required, type, data }) =>
    typeof name !== "string" || (type !== "text" && type !== "password" && type !== "dropdown") ? [] : [{
      name, placeholder: String(placeholder || name), required: Boolean(required), type,
      data: type === "dropdown" ? (data ?? []).map(({ title, value }) => ({ title: String(title), value: String(value) })) : undefined,
    }]);
}

const suffixes = [".tsx", ".ts", ".jsx", ".js", "/index.tsx", "/index.ts", "/index.jsx", "/index.js"];

/** Every command that can run, by id. This reads manifests and looks for files, and never runs an extension. */
export const catalog = Effect.fn("Catalog.read")(function* (root: string) {
  const files = yield* Files;
  const commands = new Map<string, FoundCommand>();
  if (!(yield* files.stat(root))) return commands;

  const readExtension = Effect.fnUntraced(function* (folder: string) {
    const dir = path.join(root, folder);
    const assets = path.join(dir, "assets");
    const release = Boolean(yield* files.lstat(path.join(dir, receipt)));
    const iconOf = (icon: unknown) => release ? releaseIcon(assets, icon) : Effect.sync(() => iconPath(assets, icon));
    if (release && !(yield* files.lstat(path.join(dir, "package.json")))?.isFile()) return;
    const manifest = yield* Schema.decodeUnknownEffect(ManifestText)(yield* files.readText(path.join(dir, "package.json")));
    for (const found of manifest.commands ?? []) {
      if (!isNamed(found) || !/^[\w-][\w.-]*$/.test(found.name)) continue;
      const { name, mode } = found;
      const id = `${folder}/${name}`;
      if (mode !== "view" && mode !== "no-view" && !(mode === "menu-bar" && process.platform !== "linux")) continue;
      if (commands.has(id)) continue;
      const command = yield* Schema.decodeUnknownEffect(Command)(found);
      const entry = release ? path.join(dir, `${name}.js`) : suffixes.map((suffix) => path.join(dir, "src", name + suffix)).find(isFile);
      if (!entry || (release && !(yield* files.lstat(entry))?.isFile())) continue;
      const interval = mode === "view" ? 0 : seconds(command.interval);
      const fields = inputs(command);
      const item: CommandItem = {
        id, title: command.title ?? name, subtitle: manifest.title ?? folder,
        icon: (yield* iconOf(command.icon)) || (yield* iconOf(manifest.icon)),
        mode, ...(interval ? { interval } : {}), ...(fields.length ? { fields } : {}),
      };
      commands.set(id, { item, folder, assets, dir, entry, manifest, command, release });
    }
  });
  for (const folder of yield* files.entries(root)) {
    if (folder.isDirectory() && !folder.name.startsWith(".")) yield* readExtension(folder.name).pipe(Effect.ignore);
  }
  return commands;
});

/** What a command asked to show instead of its extension's name, by command name. */
export const notesFile = (state: string, folder: string) => path.join(state, folder, "metadata.json");

export const notes = Effect.fnUntraced(function* (state: string, folder: string) {
  const files = yield* Files;
  return yield* files.readText(notesFile(state, folder)).pipe(
    Effect.flatMap(Schema.decodeUnknownEffect(Schema.fromJsonString(Dictionary))),
    Effect.orElseSucceed((): Dictionary => ({})),
  );
});
