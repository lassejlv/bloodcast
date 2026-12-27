const { fork } = require("node:child_process");
const fs = require("node:fs");
const path = require("node:path");
const readline = require("node:readline");
const { catalog, notes, notesFile } = require("./catalog.cjs");

if (process.argv.length < 4) {
  console.error("Usage: bun bridge/bridge.cjs <extensions-root> <state-dir> [bundled-store]");
  process.exit(1);
}
const [root, state, bundled] = process.argv.slice(2).map((arg) => path.resolve(arg));
const input = readline.createInterface({ input: process.stdin, crlfDelay: Infinity });
let active;
let light = false;
const others = new Map();
let assistant;
const { ask, run: runProvider } = require("./assistant.cjs");
const releases = require("./releases.cjs");
const market = require("./marketplace.cjs").marketplace(root, state, reply, releases);

function reply(response) {
  process.stdout.write(`${JSON.stringify(response)}\n`);
}

function stop() {
  const child = active;
  active = undefined;
  child?.kill("SIGKILL");
}

function start(command, request) {
  const env = { ...process.env, NODE_ENV: "production" };
  delete env.BLOODCAST_OPENAI_KEY;
  delete env.BLOODCAST_ANTHROPIC_KEY;
  const child = fork(process.argv[1], ["worker"], {
    cwd: command.dir,
    stdio: ["ignore", "ignore", "ignore", "ipc"],
    windowsHide: true,
    env,
  });
  child.send({
    ...command, state: path.join(state, command.folder), args: request.args ?? {}, configure: request.configure === true,
    light: request.light === true, remember: true, launchType: request.launchType, launchContext: request.launchContext,
    fallbackText: request.fallbackText, resume: Boolean(request.resume), pick: request.pick, right: request.right, live: request.live, aside: request.aside,
  });
  child.on("exit", () => { for (const question of questions.values()) if (question.child === child) question.stop.abort(); });
  return child;
}

// The app picks the provider, because it knows the settings. The question itself stays here.
const questions = new Map();
let asked = 0;

function question(child, { seq, text }) {
  const id = ++asked;
  questions.set(id, { child, seq, prompt: text, stop: new AbortController() });
  reply({ topic: "ai", seq: id });
}

async function answer({ seq: id, provider, argv, cwd, seconds, error }) {
  const entry = questions.get(id);
  if (!entry) return;
  const { child, seq, prompt, stop: { signal } } = entry;
  const limited = AbortSignal.any([signal, AbortSignal.timeout((seconds || 120) * 1000)]);
  const plain = "Reply with only the answer. Do not use tools, inspect files or perform actions.\n\n";
  const result = error ? { error } : argv?.length
    ? await runProvider({ argv, cwd, prompt: provider === "apple" ? prompt : plain + prompt }, limited)
    : await ask({ provider, prompt, limit: 200000, tokens: 4096 }, limited);
  questions.delete(id);
  if (child.connected && !signal.aborted) child.send({ op: "ai", seq, ...result });
}

// Messages every command can send, whether it has a page or not. True when handled.
function common(command, child, result) {
  switch (result.topic) {
    case "launch": launch(command, child, result); return true;
    case "subtitle": saveNote(command, result.subtitle); return true;
    case "ai": question(child, result); return true;
    case "ai-stop":
      for (const { child: from, seq, stop } of questions.values()) if (from === child && seq === result.seq) stop.abort();
      return true;
  }
  return false;
}

function run(request) {
  stop();
  const command = catalog(root).get(request.id);
  if (!command) return reply({ error: "Command not found.", done: true });
  light = request.light === true;
  if (command.command.mode === "menu-bar" && !request.configure) {
    saveBar(command, readBar(command) ?? "");
    aside(command, request);
    return reply({ done: true, message: process.platform === "win32" ? "Updating the notification area…" : "Updating the menu bar…", style: "quiet" });
  }
  const child = start(command, request);
  active = child;
  child.pending = true;
  child.on("message", (result) => {
    if (common(command, child, result)) return;
    if (child !== active) return;
    if (result.topic === "setup") return run({ ...request, configure: true, resume: request });
    if (result.topic === "resume") return run(request.resume);
    if (["toast", "detail", "confirm", "auth", "auth-open", "auth-close", "copy-file", "paste-file", "selection"].includes(result.topic)) return reply(result);
    child.pending = false;
    reply(result);
    if (result.done || input.closed) stop();
  });
  function failed() {
    if (child !== active) return;
    stop();
    reply({ error: "Extension process stopped unexpectedly.", done: true });
  }
  child.on("error", failed);
  child.on("exit", failed);
}

// Commands that run without a page: menu bar items, scheduled runs and commands launched by another.
function aside(command, request) {
  const { id } = command.item;
  const running = others.get(id);
  if (running) {
    if (request.launchType === "background") return;
    running.kill("SIGKILL");
  }
  const child = start(command, { light, ...request, aside: true });
  others.set(id, child);
  const byUser = request.launchType !== "background";
  const timer = setTimeout(() => child.kill("SIGKILL"), byUser ? 300_000 : 60_000);
  function finish() {
    clearTimeout(timer);
    if (others.get(id) !== child) return;
    others.delete(id);
    child.kill("SIGKILL");
    rest();
  }
  child.on("message", (result) => {
    if (others.get(id) !== child) return;
    if (common(command, child, result)) return;
    switch (result.topic) {
      case "bar":
        saveBar(command, result.view);
        return reply({ topic: "bar", id, view: result.view });
      case "configure":
        return open(command, { configure: true });
      case "setup":
        finish();
        return byUser && !request.live && open(command, { configure: true, resume: { ...request, id, light } });
      case "confirm":
      case "paste":
      case "copy-file":
      case "paste-file":
      case "selection":
        return byUser && reply({ ...result, id });
      case "auth-open":
      case "auth-close":
        return;
    }
    const text = result.error || result.message;
    if (byUser && text) reply({ topic: "notice", message: text, style: result.error ? "failure" : result.style });
    if (result.done) finish();
  });
  child.on("error", finish);
  child.on("exit", finish);
}

function rest() {
  if (!others.size) reply({ topic: "rest" });
}

// Shows a command's page, replacing the one on screen. The old command gets a moment to finish its work.
function open(command, request) {
  const old = active;
  active = undefined;
  if (old) setTimeout(() => old.kill("SIGKILL"), 3000);
  reply({ topic: "launch", id: command.item.id, title: command.item.title });
  run({ light, ...request, id: command.item.id });
}

function launch(from, child, request) {
  const answer = (result) => { if (child.connected) child.send({ op: "launched", ...result }); };
  const foreign = Boolean(request.extensionName) && request.extensionName !== from.manifest.name;
  const command = [...catalog(root).values()].find(({ folder, manifest, command }) => command.name === request.name && (foreign
    ? manifest.name === request.extensionName && [manifest.owner, manifest.author].includes(request.owner)
    : folder === from.folder));
  if (!command) return answer({ error: "That command isn’t installed." });
  if (foreign) {
    const file = path.join(state, from.folder, "opens.json");
    const known = saved(file) ?? [];
    if (!known.includes(command.item.id)) {
      if (!request.allowed) return answer({ foreign: command.item.title });
      write(file, JSON.stringify([...known, command.item.id]));
    }
  }
  const { mode } = command.command;
  const background = request.type === "background";
  if (background && mode === "view") return answer({ error: "Commands with a page can’t run in the background." });
  if (background && mode === "menu-bar" && readBar(command) === undefined) return answer({ error: "That command isn’t in the menu bar." });
  const next = {
    args: request.args, launchContext: request.launchContext, fallbackText: request.fallbackText,
    launchType: background ? "background" : "userInitiated",
  };
  answer({});
  if (mode === "view") return open(command, next);
  if (mode === "menu-bar") saveBar(command, readBar(command) ?? "");
  aside(command, next);
}

// Removes any installed extension. Store copies are deleted, and everything else goes to the Trash.
async function remove(id) {
  const dir = path.join(root, id);
  if (!/^[\w-][\w.-]*$/.test(id) || !fs.lstatSync(dir, { throwIfNoEntry: false })?.isDirectory()) return { error: "This extension isn’t installed." };
  for (const [command, child] of others) if (command.startsWith(`${id}/`)) child.kill("SIGKILL");
  if (releases.inspect(dir, id).managed) return releases.uninstall(root, id);
  const bundle = require("./store.cjs").store(root, { op: "store" }, bundled).items.find((item) => item.id === id);
  if (bundle?.managed) {
    const { message, error } = require("./store.cjs").store(root, { op: "uninstall", id }, bundled);
    return { message, error };
  }
  await require("./native.cjs").trash(dir);
  return { message: "Moved the extension to the Trash." };
}

const barFile = ({ folder, command }) => path.join(state, folder, "menu-bar", `${command.name}.json`);

function readBar(command) {
  try { return fs.readFileSync(barFile(command), "utf8"); } catch { return undefined; }
}

function saved(file) {
  try { return JSON.parse(fs.readFileSync(file, "utf8")); } catch { return undefined; }
}

function write(file, text) {
  fs.mkdirSync(path.dirname(file), { recursive: true, mode: 0o700 });
  fs.writeFileSync(file, text, { mode: 0o600 });
}

function saveBar(command, view) {
  if (view !== readBar(command)) write(barFile(command), view);
}

function saveNote({ folder, command, item }, subtitle) {
  const known = notes(state, folder);
  if ((known[command.name] ?? "") !== subtitle) write(notesFile(state, folder), JSON.stringify({ ...known, [command.name]: subtitle || undefined }));
  reply({ topic: "subtitle", id: item.id, text: subtitle || item.subtitle });
}

function listed() {
  return Array.from(catalog(root).values(), ({ item, folder, command }) => {
    const note = notes(state, folder)[command.name];
    return typeof note === "string" && note ? { ...item, note } : item;
  });
}

// Menu bar items and scheduled runs, by command id.
function background(request) {
  const command = catalog(root).get(request.id);
  light = request.light === true;
  switch (command && request.op) {
    case "restore": {
      const view = readBar(command);
      if (view === undefined) aside(command, {});
      else if (view) reply({ topic: "bar", id: request.id, view });
      break;
    }
    case "forget":
      others.get(request.id)?.kill("SIGKILL");
      fs.rmSync(barFile(command), { force: true });
      break;
    case "refresh":
      aside(command, { launchType: request.user ? "userInitiated" : "background" });
      break;
    case "pick":
      aside(command, { pick: request.key, right: request.right });
      break;
    // Keeps a menu up to date while it's open. The app gives each open menu a bridge of its own.
    case "live":
      aside(command, { live: true });
  }
  rest();
}

input.on("line", (line) => {
  try {
    const request = JSON.parse(line);
    switch (request.op) {
      case "vault-load":
      case "vault-clear":
      case "vault-save":
        return reply({ topic: request.op, ...require("./vault.cjs").vault(state, request) });
      case "ask": {
        assistant?.abort();
        const controller = new AbortController();
        assistant = controller;
        const signal = AbortSignal.any([controller.signal, AbortSignal.timeout(60000)]);
        ask(request, signal).then((result) => {
          if (!controller.signal.aborted) reply({ ...result, topic: "answer", seq: request.seq });
        }).catch(() => reply({ topic: "answer", seq: request.seq, error: "Assistant failed." }));
        return;
      }
      case "ai":
        return answer(request);
      case "cancel-ask":
        assistant?.abort();
        return;
      case "ocr":
        require("./ocr.cjs").ocr(request)
          .then((result) => reply({ ...result, topic: "ocr" }))
          .catch(() => reply({ topic: "ocr", error: "Text recognition failed." }));
        return;
      case "list":
        return reply({ items: listed() });
      case "market":
        return market.search(request);
      case "market-images":
        return market.images(request);
      case "market-stop":
        return market.stop();
      case "remote-install":
      case "remote-uninstall":
        return market.change(request);
      case "store":
      case "install":
      case "uninstall":
        return Promise.resolve().then(() => require("./store.cjs").store(root, request, bundled))
          .then((result) => {
            const installed = releases.installed(root);
            market.sync(installed);
            const ids = new Set(installed.map(item => item.id));
            const items = result.items.filter(item => !ids.has(item.id)).concat(installed);
            reply({ ...result, items, topic: "store" });
          })
          .catch(() => reply({ topic: "store", error: "Couldn’t read the extension store." }));
      case "remove":
        return remove(String(request.id)).catch(() => ({ error: "Couldn’t remove this extension." })).then((result) => {
          market.sync(releases.installed(root));
          reply({ ...result, topic: "release", id: request.id, installed: Boolean(result.error) });
        });
      case "run":
        return run(request);
      case "restore":
      case "forget":
      case "refresh":
      case "pick":
      case "live":
        return background(request);
      case "close":
        stop();
        return reply({ done: true });
      case "select":
      case "more":
      case "confirm":
      case "auth":
      case "selection":
        (request.id ? others.get(request.id) : active)?.send(request);
        return;
      case "search":
      case "action":
      case "field":
      case "submit":
      case "choose":
      case "back":
        if (!active) return reply({ done: true });
        active.pending = true;
        return active.send(request);
      default:
        reply({ error: "Unknown operation." });
    }
  } catch {
    reply({ error: "Unable to process request." });
  }
});

input.on("close", () => {
  market.stop();
  for (const child of others.values()) child.kill("SIGKILL");
  if (active?.pending) setTimeout(stop, 5000).unref();
  else stop();
});
process.on("exit", () => {
  stop();
  for (const child of others.values()) child.kill("SIGKILL");
});
