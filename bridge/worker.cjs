const path = require("node:path");
const { EventEmitter } = require("node:events");
const { createRequire } = require("node:module");
const fs = require("node:fs");
const setup = require("./state.cjs");
const native = require("./native.cjs");

async function bundle(entry) {
  const { success, outputs } = await Bun.build({
    entrypoints: [entry],
    target: "node",
    format: "cjs",
    external: ["@raycast/api", "react", "react/*"],
    throw: false,
  });
  if (!success) throw new Error("Bundle failed.");
  return outputs[0].text();
}

const wrap = (text) => new Function("require", "module", "exports", "__filename", "__dirname", text);

async function compile(entry, built) {
  if (built) {
    try {
      return wrap(fs.readFileSync(entry, "utf8"));
    } catch (error) {
      if (!(error instanceof SyntaxError)) throw error;
    }
  }
  return wrap(await bundle(entry));
}

async function load(entry, api, built) {
  const local = createRequire(entry);
  const provided = {
    "@raycast/api": api, react: require("react"), "react/jsx-runtime": require("react/jsx-runtime"),
    "react/jsx-dev-runtime": require("react/jsx-dev-runtime"), "react/compiler-runtime": require("react/compiler-runtime"),
  };
  // Packages an extension ships in node_modules ask for these too.
  Bun.plugin({
    name: "raycast",
    setup(build) {
      for (const [id, value] of Object.entries(provided)) {
        build.module(id, () => ({ loader: "object", exports: { ...value, default: value } }));
      }
    },
  });
  const resolve = (id) => Object.hasOwn(provided, id) ? provided[id] : local(id);
  resolve.resolve = local.resolve;
  const source = await compile(entry, built);
  const mod = { exports: {} };
  source(resolve, mod, mod.exports, entry, path.dirname(entry));
  return mod.exports.default ?? mod.exports;
}

const shortcuts = Object.fromEntries(Object.entries({
  Copy: "cmd shift c", CopyDeeplink: "cmd shift c", CopyName: "cmd shift .", CopyPath: "cmd shift ,", Save: "cmd s",
  Duplicate: "cmd d", Edit: "cmd e", MoveDown: "cmd shift arrowDown", MoveUp: "cmd shift arrowUp", New: "cmd n",
  Open: "cmd o", OpenWith: "cmd shift o", Pin: "cmd shift p", Refresh: "cmd r", Remove: "ctrl x",
  RemoveAll: "ctrl shift x", ToggleQuickLook: "cmd y",
}).map(([name, keys]) => {
  const modifiers = keys.split(" ");
  return [name, { key: modifiers.pop(), modifiers }];
}));

// Questions an extension asks through Raycast AI, answered by the provider chosen in Ask AI.
function createAI(allowed) {
  const waiting = new Map();
  function ask(prompt, { signal } = {}) {
    const listeners = new EventEmitter();
    const answer = new Promise((resolve, reject) => {
      if (!allowed) return reject(new Error("AI isn’t available in the background."));
      if (signal?.aborted) return reject(signal.reason);
      const seq = waiting.size ? Math.max(...waiting.keys()) + 1 : 1;
      waiting.set(seq, ({ text, error }) => {
        waiting.delete(seq);
        if (error) return reject(new Error(error));
        listeners.emit("data", text);
        resolve(text);
      });
      signal?.addEventListener("abort", () => {
        if (!waiting.delete(seq)) return;
        process.send({ topic: "ai-stop", seq });
        reject(signal.reason);
      }, { once: true });
      process.send({ topic: "ai", seq, text: String(prompt) });
    });
    for (const name of ["on", "once", "off", "addListener", "removeListener"]) {
      answer[name] = (...args) => { listeners[name](...args); return answer; };
    }
    return answer;
  }
  const named = new Proxy({}, { get: (_, key) => String(key) });
  return { api: { ask, Model: named, Creativity: named }, receive: (message) => waiting.get(message.seq)?.(message) };
}

const missing = (message) => async () => { throw new Error(message); };
const unsupported = {
  getSelectedFinderItems: missing("Unable to get selected Finder items."),
  getFrontmostApplication: missing("Unable to get the frontmost application."),
  getDefaultApplication: missing("Unable to get the default application."),
  getApplications: async () => [],
  captureException() {},
};

function fail(error = "Extension command failed.") {
  process.send({ error, done: true });
}

async function start(context) {
  const { args, command, manifest, assets, state, entry } = context;
  if (context.release && !require("./releases.cjs").inspect(context.dir, context.folder).managed) {
    return fail("This release has changed. Review it before running.");
  }
  const storage = setup(context);
  if (!storage) return process.send({ topic: "setup" });
  if (!context.configure && command.arguments?.some(({ name, required }) => required && [undefined, null, ""].includes(args[name]))) {
    return fail("This command requires arguments.");
  }
  const launchType = context.launchType ?? "userInitiated";
  const ai = createAI(launchType !== "background");
  const environment = {
    assetsPath: assets, supportPath: state, commandName: command.name,
    extensionName: manifest.name ?? context.folder, commandMode: command.mode,
    isDevelopment: false, theme: context.light ? "light" : "dark", appearance: context.light ? "light" : "dark", launchType,
    ownerOrAuthorName: manifest.owner ?? manifest.author, textSize: "medium",
    canAccess: (value) => value === ai.api && launchType !== "background", raycastVersion: "0.0.0",
  };
  const props = {
    arguments: args, launchType: environment.launchType, launchContext: context.launchContext, fallbackText: context.fallbackText,
  };
  let answer;
  let returned;
  let launched;
  let selected;
  process.on("message", (message) => {
    const { op, accepted, url } = message;
    if (op === "confirm") answer?.(accepted === true);
    if (op === "auth") returned?.(url);
    if (op === "launched") launched?.(message);
    if (op === "ai") ai.receive(message);
    if (op === "selection") selected?.(message.text);
  });
  async function getSelectedText() {
    let text;
    if (process.platform !== "linux") {
      process.send({ topic: "selection" });
      text = await new Promise((resolve) => { selected = resolve; });
    } else text = await native.selection();
    if (!text) throw new Error("Unable to get selected text.");
    return text;
  }
  async function launchCommand({ name, type, extensionName, ownerOrAuthorName, arguments: args, context: launchContext, fallbackText }) {
    const ask = (allowed) => {
      process.send({
        topic: "launch", name, extensionName, owner: ownerOrAuthorName, type, args, launchContext, fallbackText, allowed,
      });
      return new Promise((resolve) => { launched = resolve; });
    };
    let reply = await ask();
    if (reply.foreign) {
      const allowed = await api.confirmAlert({
        title: `Open ${reply.foreign}?`, message: `${manifest.title ?? context.folder} wants to open a command from another extension.`,
        primaryAction: { title: "Open" },
      });
      if (!allowed) throw new Error("The command wasn’t opened.");
      reply = await ask(true);
    }
    if (reply.error) throw new Error(reply.error);
  }
  function signIn(url, scheme) {
    if (context.aside) return Promise.resolve("");
    returned?.("");
    return new Promise((resolve) => {
      returned = resolve;
      process.send({ topic: "auth", text: url, style: scheme });
    });
  }
  let message = "";
  let style;
  let live;
  const notify = (text, kind) => {
    if (environment.launchType === "background") return;
    if (views) return views.notify(text, kind);
    message = text;
    style = kind;
    clearTimeout(live);
    live = setTimeout(() => process.send({ topic: "toast", message, style }), 100);
  };
  class Toast {
    static Style = { Success: "SUCCESS", Failure: "FAILURE", Animated: "ANIMATED" };
    constructor(options) { Object.assign(this, options); }
    async show() {
      this.visible = true;
      notify([this.title, this.message].filter(Boolean).join(": "), String(this.style ?? "success").toLowerCase());
    }
    async hide() {
      this.visible = false;
      notify("", "hidden");
    }
    set style(value) { this._style = value; if (this.visible) this.show(); }
    get style() { return this._style; }
    set title(value) { this._title = value; if (this.visible) this.show(); }
    get title() { return this._title; }
    set message(value) { this._message = value; if (this.visible) this.show(); }
    get message() { return this._message; }
  }
  const api = {
    ...unsupported,
    ...storage,
    ...native,
    OAuth: require("./oauth.cjs")(native.open, (active) => process.send({ topic: active ? "auth-open" : "auth-close" }), {
      account: context.remember ? context.folder : undefined,
      signIn: process.platform !== "linux" && context.remember ? signIn : undefined,
    }),
    copyTextToClipboard: native.Clipboard.copy,
    pasteText: native.Clipboard.paste,
    readTextFromClipboard: native.Clipboard.readText,
    clearClipboard: native.Clipboard.clear,
    environment,
    Icon: new Proxy({}, { get: (_, key) => `raycast://icons/${String(key)}` }),
    Color: Object.fromEntries(["Blue", "Green", "Magenta", "Orange", "Purple", "Red", "Yellow", "PrimaryText", "SecondaryText"]
      .map((name) => [name, `raycast-${name.replace(/(?<=.)[A-Z]/g, "-$&").toLowerCase()}`])),
    Image: { Mask: { Circle: "circle", RoundedRectangle: "roundedRectangle" } },
    Keyboard: { Shortcut: { Common: shortcuts } },
    Alert: { ActionStyle: { Default: "default", Cancel: "cancel", Destructive: "destructive" } },
    LaunchType: { UserInitiated: "userInitiated", Background: "background" },
    MenuBarExtra: require("./bars.cjs").MenuBarExtra,
    launchCommand,
    getSelectedText,
    AI: ai.api,
    updateCommandMetadata: async ({ subtitle } = {}) => { process.send({ topic: "subtitle", subtitle: subtitle == null ? "" : String(subtitle) }); },
    showHUD: async (title) => notify(String(title)),
    Toast,
    async showToast(style, title, description) {
      const toast = new Toast(typeof style === "object" ? style : { style, title, message: description });
      await toast.show();
      return toast;
    },
    closeMainWindow: async () => {},
    popToRoot: async () => {},
    async confirmAlert({ title, message = "", primaryAction, dismissAction }) {
      if (environment.launchType === "background") return false;
      process.send({
        topic: "confirm", title: String(title), message: String(message),
        text: primaryAction?.title ?? "Confirm", style: primaryAction?.style,
      });
      const accepted = await new Promise((resolve) => { answer = resolve; });
      (accepted ? primaryAction : dismissAction)?.onAction?.();
      return accepted;
    },
  };
  const createViews = () => require("./views.cjs")(api, process.send.bind(process), fail);
  const bar = command.mode === "menu-bar" && !context.configure;
  if (bar) {
    // Shared code can name these components even though only the menu bar is drawn.
    const { closeMainWindow, popToRoot } = api;
    createViews();
    Object.assign(api, { closeMainWindow, popToRoot });
  }
  let views = command.mode === "view" || context.configure ? createViews() : null;
  function preferences() {
    return require("./preferences.cjs").configure(context, api);
  }
  if (context.configure) return views.start(preferences(), {});
  api.openExtensionPreferences = api.openCommandPreferences = async () => {
    if (context.aside) return process.send({ topic: "configure" });
    if (views) views.push(require("react").createElement(preferences()));
    else {
      views = createViews();
      views.start(preferences(), {});
    }
  };
  let Command;
  try {
    Command = await load(entry, api, context.release);
  } catch {
    return fail("Could not load command. Check its source, dependencies and supported APIs.");
  }
  if (views) return views.start(Command, props);
  if (bar) {
    return require("./bars.cjs").createBar(api, process.send.bind(process), fail,
      { fallbackIcon: command.icon ?? manifest.icon, live: context.live, right: context.right })
      .start(require("react").createElement(Command, props), context.pick);
  }
  await Command(props);
  clearTimeout(live);
  if (!views) process.send({ message, style: style === "animated" ? undefined : style, done: true });
}

process.once("message", (context) => start(context).catch((error) =>
  fail(/^Authorization (cancelled|declined)/.test(error?.message) ? "Sign-in was cancelled." : undefined)));
process.on("disconnect", () => process.exit());
