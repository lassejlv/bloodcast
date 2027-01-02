import path from "node:path";
import * as Effect from "effect/Effect";
import * as Schema from "effect/Schema";
import type { Boundary } from "./boundary.ts";
import { Files } from "./files.ts";
import type { Keyring } from "./keyring.ts";
import type { Command, Manifest, Preference } from "./manifest.ts";
import { Dictionary } from "./schemas.ts";
import { type SecretStore, secretStore } from "./tokens.ts";

export class SettingsError extends Schema.TaggedError<SettingsError>()("SettingsError", { message: Schema.String }) {}

const isDictionary = (value: unknown): value is Dictionary => typeof value === "object" && value !== null && !Array.isArray(value);
const dictionary = (value: unknown): Dictionary => isDictionary(value) ? value : {};
const own = (values: Dictionary, name: string): unknown => Object.hasOwn(values, name) ? values[name] : undefined;
const without = (values: Dictionary, name: string): Dictionary =>
  Object.fromEntries(Object.entries(values).filter(([key]) => key !== name));
export const isUnset = (value: unknown) => value === undefined || value === null || value === "";

/** Names that hold a secret even when the extension doesn't declare them as a password. */
function sensitive(name: string | undefined): boolean {
  return /pass(word|phrase|wd)|secret|(api|private)[-_ ]?key|(access|refresh|auth)[-_ ]?token|^token$/i.test(name ?? "");
}

const read = Effect.fnUntraced(function* (file: string) {
  const files = yield* Files;
  if (!(yield* files.stat(file))) return {};
  return yield* Schema.decodeUnknownEffect(Schema.fromJsonString(Dictionary))(yield* files.readText(file)).pipe(
    Effect.mapError(() => new SettingsError({ message: "Invalid settings" })),
  );
});

/** A JSON object in a file, kept in memory after the first read. */
const openStore = Effect.fnUntraced(function* (file: string) {
  const files = yield* Files;
  let data: Dictionary = yield* read(file);
  const save = Effect.fnUntraced(function* (next: Dictionary) {
    const tmp = `${file}.${process.pid}.tmp`;
    yield* files.write(tmp, JSON.stringify(next), { fresh: true });
    yield* files.rename(tmp, file);
    data = next;
  });
  return {
    save,
    get: (key: string) => own(data, key),
    all: () => ({ ...data }),
    set: (key: string, value: unknown) => Effect.suspend(() => save({ ...data, [key]: value })),
    remove: (key: string) => Effect.suspend(() => save(without(data, key))),
    clear: Effect.suspend(() => save({})),
  };
});

export interface SettingsContext {
  readonly state: string;
  readonly manifest: Manifest;
  readonly command: Command;
  readonly folder?: string;
  readonly remember?: boolean | undefined;
  readonly configure?: boolean | undefined;
  readonly secrets?: SecretStore;
}

/** A preference with what it's set to. */
export interface Field extends Omit<Preference, "name" | "default"> {
  readonly name: string;
  readonly id: string;
  readonly scope: "extension" | "command";
  /** What the settings page shows, which leaves out that a command can override its extension. */
  readonly value: unknown;
  /** What the extension gets. */
  readonly resolved: unknown;
  /** Kept in the keyring under `key`, and never sent to the app. */
  readonly secret: boolean;
  readonly key: string;
}

/** The preferences of a command and its extension, and how to save them. */
export const preferenceData = Effect.fn("Settings.read")(function* (context: SettingsContext) {
  const { state, manifest, command } = context;
  const secrets = context.secrets ?? secretStore(context.remember ? context.folder : undefined);
  const file = path.join(state, "preferences.json");
  const settings = yield* read(file);
  const overrides = dictionary(own(dictionary(settings.$commands), command.name));
  const fields: Field[] = [];
  for (const [scope, definitions] of [["extension", manifest.preferences], ["command", command.preferences]] as const) {
    for (const { name, default: preset, ...field } of definitions ?? []) {
      if (typeof name !== "string" || name === "$commands") continue;
      const fallback = preset ?? (field.type === "checkbox" ? false : field.data?.[0]?.value);
      const base = Object.hasOwn(settings, name) ? settings[name] : fallback;
      const override = own(overrides, name);
      const plain = scope === "command" ? override ?? base : base;
      const secret = field.type === "password" || (["textfield", undefined].includes(field.type) && (sensitive(name) || sensitive(field.title)));
      const key = scope === "command" ? `command:${command.name}:${name}` : `extension:${name}`;
      const kept = secret ? own(yield* secrets.load, key) : undefined;
      fields.push({
        ...field, name, scope, id: `${scope}:${name}`, value: kept ?? plain, resolved: kept ?? override ?? base, secret, key,
      });
    }
  }

  const save = Effect.fn("Settings.save")(function* (values: Dictionary) {
    const current = yield* openStore(file);
    let next: Dictionary = current.all();
    const scoped = () => dictionary(own(dictionary(next.$commands), command.name));
    const setScoped = (changed: Dictionary) => {
      next = { ...next, $commands: { ...dictionary(next.$commands), [command.name]: changed } };
    };
    const changed = fields.filter(({ secret, id, value }) => secret && values[id] !== undefined && values[id] !== (value ?? ""));
    if (changed.length) {
      let kept = yield* secrets.load;
      for (const { id, key, name, scope } of changed) {
        kept = values[id] ? { ...kept, [key]: values[id] } : without(kept, key);
        if (scope === "extension") next = without(next, name);
        else if (own(dictionary(next.$commands), command.name)) setScoped(without(scoped(), name));
      }
      yield* secrets.save(kept);
    }
    for (const { id, name, scope, value, secret } of fields) {
      if (secret || !Object.hasOwn(values, id) || values[id] === value || (value == null && values[id] === "")) continue;
      if (scope === "extension") next = { ...next, [name]: values[id] };
      else setScoped({ ...scoped(), [name]: values[id] });
    }
    yield* current.save(next);
  });
  return { fields, save };
});

const preferenceValues = (context: SettingsContext) => preferenceData(context).pipe(
  Effect.map(({ fields }): Dictionary => Object.fromEntries(fields.map(({ name, resolved }) => [name, resolved]))),
);

/** What an extension keeps between runs, as Raycast's API has it. Nothing when a required preference isn't set yet. */
export const openStorage = Effect.fn("Settings.open")(function* (settings: SettingsContext, boundary: Boundary<Files | Keyring>) {
  const files = yield* Files;
  const { state } = settings;
  // One store for the whole run, so the keyring is asked once.
  const context = { ...settings, secrets: settings.secrets ?? secretStore(settings.remember ? settings.folder : undefined) };
  yield* files.makeFolder(state);
  const preferences = yield* preferenceValues(context);
  if (!context.configure && (yield* preferenceData(context)).fields.some(({ name, required }) => required && isUnset(preferences[name]))) {
    return undefined;
  }
  const storage = yield* openStore(path.join(state, "storage.json"));
  const cache = yield* openStore(path.join(state, "cache.json"));
  const LocalStorage = {
    getItem: async (key: string) => storage.get(key),
    setItem: (key: string, value: unknown) => boundary.promise(storage.set(key, value)),
    removeItem: (key: string) => boundary.promise(storage.remove(key)),
    allItems: async () => storage.all(),
    clear: () => boundary.promise(storage.clear),
  };
  type Listener = (key?: string, data?: unknown) => void;
  const subscriptions = new Map<string, Set<Listener>>();
  class Cache {
    readonly namespace: string;
    readonly listeners: Set<Listener>;
    constructor({ namespace = "default" }: { namespace?: string } = {}) {
      this.namespace = namespace;
      this.listeners = subscriptions.get(namespace) ?? new Set();
      subscriptions.set(namespace, this.listeners);
    }
    subscribe = (callback: Listener) => {
      this.listeners.add(callback);
      return () => this.listeners.delete(callback);
    };
    notify(key?: string, data?: unknown) {
      for (const listener of this.listeners) listener(key, data);
    }
    get values(): Dictionary { return dictionary(cache.get(this.namespace)); }
    get(key: string) { return own(this.values, key); }
    has(key: string) { return Object.hasOwn(this.values, key); }
    set(key: string, value: unknown) {
      boundary.sync(cache.set(this.namespace, { ...this.values, [key]: value }));
      this.notify(key, value);
    }
    remove(key: string) {
      if (!this.has(key)) return false;
      boundary.sync(cache.set(this.namespace, without(this.values, key)));
      this.notify(key);
      return true;
    }
    clear({ notifySubscribers = true } = {}) {
      boundary.sync(cache.remove(this.namespace));
      if (notifySubscribers) this.notify();
    }
    get isEmpty() { return !Object.keys(this.values).length; }
  }
  return { LocalStorage, Cache, getPreferenceValues: () => boundary.sync(preferenceValues(context)) };
});
export type Storage = NonNullable<Effect.Success<ReturnType<typeof openStorage>>>;
