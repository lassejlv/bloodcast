const fs = require("node:fs");
const path = require("node:path");
const { secretStore } = require("./tokens.cjs");

function sensitive(name) {
  return /pass(word|phrase|wd)|secret|(api|private)[-_ ]?key|(access|refresh|auth)[-_ ]?token|^token$/i.test(name);
}

function read(file) {
  if (!fs.existsSync(file)) return {};
  const value = JSON.parse(fs.readFileSync(file, "utf8"));
  if (!value || Array.isArray(value) || typeof value !== "object") throw new Error("Invalid settings");
  return value;
}

function store(file) {
  let data = read(file);
  function save(next) {
    const tmp = `${file}.${process.pid}.tmp`;
    fs.writeFileSync(tmp, JSON.stringify(next), { mode: 0o600, flag: "wx" });
    fs.renameSync(tmp, file);
    data = next;
  }
  return {
    save,
    get: (key) => Object.hasOwn(data, key) ? data[key] : undefined,
    all: () => ({ ...data }),
    set: (key, value) => save({ ...data, [key]: value }),
    remove(key) {
      const next = { ...data };
      delete next[key];
      save(next);
    },
    clear: () => save({}),
  };
}

function preferenceData(context) {
  const { state, manifest, command } = context;
  const secrets = context.secrets ??= secretStore(context.remember ? context.folder : undefined);
  const file = path.join(state, "preferences.json");
  const settings = read(file);
  const overrides = settings.$commands?.[command.name] ?? {};
  const fields = [];
  for (const [scope, definitions] of [["extension", manifest.preferences], ["command", command.preferences]]) {
    for (const field of definitions ?? []) {
      const { name } = field;
      if (typeof name !== "string" || name === "$commands") continue;
      const fallback = field.default ?? (field.type === "checkbox" ? false : field.data?.[0]?.value);
      const base = Object.hasOwn(settings, name) ? settings[name] : fallback;
      const override = Object.hasOwn(overrides, name) ? overrides[name] : undefined;
      const plain = scope === "command" ? override ?? base : base;
      const secret = field.type === "password" || (["textfield", undefined].includes(field.type) && (sensitive(name) || sensitive(field.title)));
      const key = scope === "command" ? `command:${command.name}:${name}` : `extension:${name}`;
      const kept = secret ? secrets.load()[key] : undefined;
      fields.push({
        ...field, scope, id: `${scope}:${name}`, value: kept ?? plain, resolved: kept ?? override ?? base,
        secret: secret || undefined, key,
      });
    }
  }
  function save(values) {
    const current = store(file);
    const next = current.all();
    const changed = fields.filter(({ secret, id, value }) => secret && values[id] !== undefined && values[id] !== (value ?? ""));
    if (changed.length) {
      const kept = { ...secrets.load() };
      for (const { id, key, name, scope } of changed) {
        if (values[id]) kept[key] = values[id];
        else delete kept[key];
        if (scope === "extension") delete next[name];
        else if (next.$commands?.[command.name]) {
          const { [name]: _, ...rest } = next.$commands[command.name];
          next.$commands = { ...next.$commands, [command.name]: rest };
        }
      }
      secrets.save(kept);
    }
    for (const { id, name, scope, value, secret } of fields) {
      if (secret || !Object.hasOwn(values, id) || values[id] === value || (value == null && values[id] === "")) continue;
      if (scope === "extension") {
        next[name] = values[id];
      } else {
        const commandValues = next.$commands?.[command.name] ?? {};
        next.$commands = { ...next.$commands, [command.name]: { ...commandValues, [name]: values[id] } };
      }
    }
    current.save(next);
  }
  return { fields, save };
}

function setup(context) {
  const { state } = context;
  fs.mkdirSync(state, { recursive: true, mode: 0o700 });
  const getPreferenceValues = () => Object.fromEntries(
    preferenceData(context).fields.map(({ name, resolved }) => [name, resolved]),
  );
  const preferences = getPreferenceValues();
  if (!context.configure && preferenceData(context).fields.some(({ name, required }) =>
    required && [undefined, null, ""].includes(preferences[name]))) {
    return null;
  }
  const storage = store(path.join(state, "storage.json"));
  const cache = store(path.join(state, "cache.json"));
  const LocalStorage = {
    getItem: async (key) => storage.get(key),
    setItem: async (key, value) => storage.set(key, value),
    removeItem: async (key) => storage.remove(key),
    allItems: async () => storage.all(),
    clear: async () => storage.clear(),
  };
  const subscriptions = new Map();
  class Cache {
    constructor({ namespace = "default" } = {}) {
      this.namespace = namespace;
      if (!subscriptions.has(namespace)) subscriptions.set(namespace, new Set());
      this.listeners = subscriptions.get(namespace);
    }
    subscribe = (callback) => {
      this.listeners.add(callback);
      return () => this.listeners.delete(callback);
    };
    notify(key, data) {
      for (const listener of this.listeners) listener(key, data);
    }
    get values() { return cache.get(this.namespace) ?? {}; }
    get(key) { return Object.hasOwn(this.values, key) ? this.values[key] : undefined; }
    has(key) { return Object.hasOwn(this.values, key); }
    set(key, value) {
      cache.set(this.namespace, { ...this.values, [key]: value });
      this.notify(key, value);
    }
    remove(key) {
      if (!this.has(key)) return false;
      const next = { ...this.values };
      delete next[key];
      cache.set(this.namespace, next);
      this.notify(key);
      return true;
    }
    clear({ notifySubscribers = true } = {}) {
      cache.remove(this.namespace);
      if (notifySubscribers) this.notify();
    }
    get isEmpty() { return !Object.keys(this.values).length; }
  }
  return { LocalStorage, Cache, getPreferenceValues };
}

module.exports = setup;
module.exports.preferenceData = preferenceData;
