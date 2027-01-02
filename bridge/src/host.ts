import path from "node:path";
import { createInterface } from "node:readline";
import type * as Cause from "effect/Cause";
import * as Effect from "effect/Effect";
import * as Fiber from "effect/Fiber";
import * as FiberHandle from "effect/FiberHandle";
import * as FiberSet from "effect/FiberSet";
import * as Layer from "effect/Layer";
import * as Queue from "effect/Queue";
import * as Schema from "effect/Schema";
import * as Stream from "effect/Stream";
import { ask, runProvider } from "./assistant.ts";
import { type FoundCommand, catalog, notes, notesFile } from "./catalog.ts";
import { Files } from "./files.ts";
import { Keyring } from "./keyring.ts";
import { marketplace } from "./marketplace.ts";
import { trash } from "./native.ts";
import { Network } from "./network.ts";
import { ocr } from "./ocr.ts";
import { Processes } from "./processes.ts";
import { type Launch, Request, type RunRequest, type Step, type WorkerTopic, operations } from "./protocol.ts";
import { inspect } from "./receipts.ts";
import { Releases } from "./releases.ts";
import { store } from "./store.ts";
import { vault } from "./vault.ts";
import { type Worker, Workers } from "./workers.ts";

// The process the app talks to. It answers requests itself, and starts a worker for every command that runs.

const usage = "Usage: bun bridge/bridge.ts <extensions-root> <state-dir> [bundled-store]";

/** How to run a command. The app fills in some of this, and another command the rest. */
interface RunOptions {
  readonly args?: RunRequest["args"];
  readonly configure?: boolean | undefined;
  readonly light?: boolean | undefined;
  readonly launchType?: string | undefined;
  readonly launchContext?: unknown;
  readonly fallbackText?: unknown;
  /** The run that continues once the settings are saved. */
  readonly resume?: Target;
  readonly pick?: string | undefined;
  readonly right?: boolean | undefined;
  readonly live?: boolean | undefined;
}

interface Target extends RunOptions {
  readonly id: string;
}

/** A command that's running. */
interface Session {
  worker?: Worker;
  fiber?: Fiber.Fiber<void>;
  /** The app waits for an answer. */
  pending: boolean;
}

/** A question an extension asked. The app picks the provider, because it knows the settings. */
interface Question {
  readonly worker: Worker;
  readonly seq: number;
  readonly prompt: string;
  fiber?: Fiber.Fiber<unknown, unknown>;
}

const stopped = { error: "Extension process stopped unexpectedly.", done: true };

/** Tells the app something. Several replies go out together, so it never acts on the first without the next. */
const reply = (...responses: ReadonlyArray<object>) =>
  Effect.sync(() => { process.stdout.write(responses.map((response) => `${JSON.stringify(response)}\n`).join("")); });

/** Answers with something else when a step fails in any way, except when it's stopped. */
const orReply = (response: object) => <A, E, R>(step: Effect.Effect<A, E, R>) =>
  step.pipe(Effect.catch(() => reply(response)), Effect.catchDefect(() => reply(response)));

const interrupt = ({ fiber }: { readonly fiber?: Fiber.Fiber<unknown, unknown> }) => Effect.sync(() => { fiber?.interruptUnsafe(); });

const host = Effect.fn("Host.main")(function* (lines: Stream.Stream<string>, root: string, state: string, bundled: string | undefined) {
  const files = yield* Files;
  const releases = yield* Releases;
  const workers = yield* Workers;
  const scope = yield* Effect.scope;
  const market = yield* marketplace(root, state, reply, (id) => quit(id));
  /** Work that finishes even when the app closes the connection meanwhile, like an install. */
  const jobs = yield* FiberSet.make<unknown, unknown>();
  const assistant = yield* FiberHandle.make<unknown, unknown>();
  const inBackground = <E, R>(work: Effect.Effect<unknown, E, R>) => FiberSet.run(jobs, work, { startImmediately: true });

  /** The command on screen. */
  let page: Session | undefined;
  /** Commands without a page, by id. */
  const others = new Map<string, Session>();
  const questions = new Map<number, Question>();
  let asked = 0;
  /** Commands that went on without their page so far. */
  let gone = 0;
  let light = false;
  let closing = false;

  // What commands keep between runs.

  const barFile = ({ folder, command }: FoundCommand) => path.join(state, folder, "menu-bar", `${command.name}.json`);
  const readText = (file: string) => files.readText(file).pipe(Effect.orElseSucceed(() => undefined));
  const readBar = (command: FoundCommand) => readText(barFile(command));
  const write = (file: string, text: string) => files.makeFolder(path.dirname(file)).pipe(Effect.andThen(files.write(file, text)));
  const saveBar = Effect.fnUntraced(function* (command: FoundCommand, view: string) {
    if (view !== (yield* readBar(command))) yield* write(barFile(command), view);
  });
  const saveNote = Effect.fn("Host.saveNote")(function* ({ folder, command, item }: FoundCommand, subtitle: string) {
    const known = yield* notes(state, folder);
    if ((known[command.name] ?? "") !== subtitle) {
      yield* write(notesFile(state, folder), JSON.stringify({ ...known, [command.name]: subtitle || undefined }));
    }
    yield* reply({ topic: "subtitle", id: item.id, text: subtitle || item.subtitle });
  });

  // Running commands.

  const startWorker = Effect.fnUntraced(function* (found: FoundCommand, options: RunOptions, aside: boolean) {
    const { dir, entry, assets, folder, manifest, command, release } = found;
    const { resume, light: lit, args = {}, ...rest } = options;
    const worker = yield* workers.start(dir, {
      command, manifest, entry, assets, folder, dir, release, ...rest, args, state: path.join(state, folder),
      configure: options.configure === true, light: lit === true, resume: resume !== undefined, remember: true, aside,
    });
    yield* Effect.addFinalizer(() => dropQuestions((question) => question.worker === worker));
    return worker;
  });

  const dropQuestions = (matches: (question: Question) => boolean) => Effect.sync(() => {
    for (const [id, question] of questions) {
      if (!matches(question)) continue;
      questions.delete(id);
      question.fiber?.interruptUnsafe();
    }
  });

  /** Messages every command can send, whether it has a page or not. True when handled. */
  const common = Effect.fnUntraced(function* (command: FoundCommand, worker: Worker, message: WorkerTopic | { readonly topic?: undefined }) {
    switch (message.topic) {
      case "launch":
        yield* launch(command, worker, message);
        return true;
      case "subtitle":
        yield* saveNote(command, message.subtitle);
        return true;
      case "ai": {
        const id = ++asked;
        questions.set(id, { worker, seq: message.seq, prompt: message.text });
        yield* reply({ topic: "ai", seq: id });
        return true;
      }
      case "ai-stop":
        yield* dropQuestions((question) => question.worker === worker && question.seq === message.seq);
        return true;
      default: return false;
    }
  });

  const stop = Effect.suspend(() => {
    const old = page;
    page = undefined;
    return old ? interrupt(old) : Effect.void;
  });

  /** Opens the page of a command, which ends the one on screen. */
  const run: (target: Target) => Effect.Effect<void, unknown, HostServices> = Effect.fn("Host.run")(function* (target) {
    yield* stop;
    const command = (yield* catalog(root)).get(target.id);
    if (!command) return yield* reply({ error: "Command not found.", done: true });
    light = target.light === true;
    if (command.command.mode === "menu-bar" && !target.configure) {
      yield* saveBar(command, (yield* readBar(command)) ?? "");
      yield* aside(command, target);
      const message = process.platform === "win32" ? "Updating the notification area…" : "Updating the menu bar…";
      return yield* reply({ done: true, message, style: "quiet" });
    }
    const session: Session = { pending: true };
    page = session;
    const lost = Effect.suspend(() => {
      if (session !== page) return Effect.void;
      page = undefined;
      return reply(stopped);
    });
    session.fiber = yield* follow(session, command, target).pipe(
      Effect.catch(() => lost), Effect.catchDefect(() => lost), Effect.forkIn(scope, { startImmediately: true }),
    );
  });

  /** Passes on what a page shows until it's done, and then opens what comes after it. */
  const follow = Effect.fn("Host.follow")(function* (session: Session, command: FoundCommand, target: Target) {
    const next = yield* Effect.scoped(Effect.gen(function* () {
      const worker = yield* startWorker(command, target, false);
      session.worker = worker;
      for (;;) {
        const received = yield* worker.next;
        if (!received) return "stopped";
        const { message, sent } = received;
        // A command can open another one and still has a moment to finish what it was doing.
        if ((yield* Effect.uninterruptible(common(command, worker, message))) || session !== page) continue;
        switch (message.topic) {
          case "setup": return { ...target, configure: true, resume: target };
          case "resume": return target.resume;
          case "toast": case "detail": case "confirm": case "auth": case "auth-open": case "auth-close":
          case "copy": case "copy-file": case "paste-file": case "selection": case "frontmost": case "hide":
            yield* reply(sent);
            continue;
        }
        session.pending = false;
        if (message.topic === undefined && message.working && !closing) {
          const { working: _, ...last } = { working: true, ...sent };
          page = undefined;
          yield* goOn(session, command, worker, last, message.style === "animated");
          return undefined;
        }
        yield* reply(sent);
        if (closing || (message.topic === undefined && message.done)) return undefined;
      }
    }));
    if (session !== page) return;
    page = undefined;
    if (next === "stopped") yield* reply(stopped);
    else if (next) yield* run(next).pipe(orReply({ error: "Unable to process request.", done: true }));
  });

  /** Lets a command that closed its own page finish its work, which ends with its process or after a while. */
  const goOn = Effect.fn("Host.goOn")(function* (
    session: Session, command: FoundCommand, worker: Worker, last: object, spinning: boolean,
  ) {
    const id = `${command.item.id}#${++gone}`;
    others.set(id, session);
    yield* reply(last, { topic: "busy", id });
    yield* attend(id, command, worker, true, spinning).pipe(
      Effect.timeoutOption("5 minutes"), Effect.ensuring(Effect.suspend(() => { others.delete(id); return rest; })),
    );
  });

  /** Runs a command without a page: menu bar items, scheduled runs and commands launched by another. */
  const aside: (command: FoundCommand, options: RunOptions) => Effect.Effect<void, unknown, HostServices> =
    Effect.fn("Host.aside")(function* (command, options) {
      const { id } = command.item;
      const byUser = options.launchType !== "background";
      const previous = others.get(id);
      if (previous && !byUser) return;
      const session: Session = { pending: false };
      others.set(id, session);
      if (previous) yield* interrupt(previous);
      const lost = byUser ? reply({ topic: "notice", message: stopped.error, style: "failure" }) : Effect.void;
      const finish = Effect.suspend(() => {
        if (others.get(id) !== session) return Effect.void;
        others.delete(id);
        return rest;
      });
      session.fiber = yield* Effect.gen(function* () {
        const unset = yield* listen(session, command, { light, ...options }, byUser).pipe(
          Effect.scoped, Effect.timeoutOrElse({ duration: byUser ? "5 minutes" : "1 minute", orElse: () => Effect.succeed(false) }),
        );
        yield* finish;
        if (unset && byUser && !options.live) yield* open(command, { configure: true, resume: { light, ...options, id } });
      }).pipe(
        Effect.ensuring(finish),
        Effect.catch(() => lost), Effect.catchDefect(() => lost), Effect.forkIn(scope, { startImmediately: true }),
      );
    });

  const listen = Effect.fn("Host.listen")(function* (session: Session, command: FoundCommand, options: RunOptions, byUser: boolean) {
    const worker = yield* startWorker(command, options, true);
    session.worker = worker;
    return yield* attend(command.item.id, command, worker, byUser, false);
  });

  /**
   * Handles what a command without a page sends, until it's done. True when it can't run before its settings are filled in.
   * `spinning` says that it left a toast that shows it's busy.
   */
  const attend: (
    id: string, command: FoundCommand, worker: Worker, byUser: boolean, spinning: boolean,
  ) => Effect.Effect<boolean, unknown, HostServices> = Effect.fn("Host.attend")(function* (id, command, worker, byUser, spinning) {
    let busy = spinning;
    yield* Effect.addFinalizer(() => busy ? reply({ topic: "notice", message: "", style: "hidden" }) : Effect.void);
    for (;;) {
      const received = yield* worker.next;
      if (!received) return false;
      const { message, sent } = received;
      if (yield* Effect.uninterruptible(common(command, worker, message))) continue;
      switch (message.topic) {
        case "bar":
          yield* saveBar(command, message.view);
          yield* reply({ topic: "bar", id, view: message.view });
          continue;
        case "configure":
          yield* open(command, { configure: true });
          continue;
        case "setup": return true;
        case "confirm": case "paste": case "copy-file": case "paste-file": case "selection":
          if (byUser) yield* reply({ ...sent, id });
          continue;
        case "copy": case "frontmost":
          yield* reply({ ...sent, id });
          continue;
        // Signing in needs the page that's gone.
        case "auth":
          yield* worker.send({ op: "auth", url: "" });
          continue;
        case "toast": case undefined: {
          const error = message.topic === undefined ? message.error : undefined;
          const text = error || message.message;
          if (byUser && (text || message.style === "hidden")) {
            yield* reply({ topic: "notice", id, message: text, style: error ? "failure" : message.style, buttons: message.buttons });
            busy = message.style === "animated";
          }
          if (message.topic === undefined && message.done && !message.working) return false;
        }
      }
    }
  }, Effect.scoped);

  /** Tells the app when nothing runs in the background anymore. */
  const rest = Effect.suspend(() => others.size ? Effect.void : reply({ topic: "rest" }));

  /** Shows a command's page, replacing the one on screen. The old command gets a moment to finish its work. */
  const open = Effect.fn("Host.open")(function* (command: FoundCommand, options: RunOptions) {
    const old = page;
    page = undefined;
    if (old) yield* inBackground(Effect.sleep("3 seconds").pipe(Effect.andThen(interrupt(old))));
    yield* reply({ topic: "launch", id: command.item.id, title: command.item.title });
    yield* run({ light, ...options, id: command.item.id });
  });

  /** Starts a command for another one. Commands of other extensions need the person's permission once. */
  const launch = Effect.fn("Host.launch")(function* (from: FoundCommand, worker: Worker, request: Launch) {
    const answer = (result: { readonly error?: string; readonly foreign?: string }) => worker.send({ op: "launched", ...result });
    const foreign = Boolean(request.extensionName) && request.extensionName !== from.manifest.name;
    const command = [...(yield* catalog(root)).values()].find(({ folder, manifest, command }) => command.name === request.name && (foreign
      ? manifest.name === request.extensionName && [manifest.owner, manifest.author].includes(request.owner)
      : folder === from.folder));
    if (!command) return yield* answer({ error: "That command isn’t installed." });
    if (foreign) {
      const file = path.join(state, from.folder, "opens.json");
      const known = yield* Schema.decodeUnknownEffect(Opens)(yield* readText(file)).pipe(Effect.orElseSucceed((): ReadonlyArray<string> => []));
      if (!known.includes(command.item.id)) {
        if (!request.allowed) return yield* answer({ foreign: command.item.title });
        yield* write(file, JSON.stringify([...known, command.item.id]));
      }
    }
    const { mode } = command.command;
    const background = request.type === "background";
    if (background && mode === "view") return yield* answer({ error: "Commands with a page can’t run in the background." });
    const bar = mode === "menu-bar" ? yield* readBar(command) : undefined;
    if (background && mode === "menu-bar" && bar === undefined) return yield* answer({ error: "That command isn’t in the menu bar." });
    const next: RunOptions = {
      args: request.args, launchContext: request.launchContext, fallbackText: request.fallbackText,
      launchType: background ? "background" : "userInitiated",
    };
    yield* answer({});
    if (mode === "view") return yield* open(command, next);
    if (mode === "menu-bar") yield* saveBar(command, bar ?? "");
    yield* aside(command, next);
  });

  // Requests from the app.

  const sync = Effect.gen(function* () {
    const installed = yield* releases.installed(root);
    yield* market.sync(installed);
    return installed;
  });

  const list = Effect.gen(function* () {
    const items = [];
    for (const { item, folder, command } of (yield* catalog(root)).values()) {
      const note = (yield* notes(state, folder))[command.name];
      items.push(typeof note === "string" && note ? { ...item, note } : item);
    }
    yield* reply({ items });
  });

  const bundledStore = Effect.fnUntraced(function* (request: { readonly op: "store" | "install" | "uninstall"; readonly id?: string }) {
    const result = yield* store(root, request, bundled);
    const installed = yield* sync;
    const ids = new Set(installed.map((item) => item.id));
    yield* reply({ ...result, items: [...result.items.filter((item) => !ids.has(item.id)), ...installed], topic: "store" });
  });

  /** Ends the commands of an extension that run without a page. */
  const quit = (id: string) => Effect.forEach([...others], ([command, { fiber }]) =>
    fiber && command.startsWith(`${id}/`) ? Fiber.interrupt(fiber) : Effect.void, { discard: true });

  /** Removes any installed extension. Store copies are deleted, and everything else goes to the Trash. */
  const remove = Effect.fn("Host.remove")(function* (id: string) {
    const dir = path.join(root, id);
    if (!/^[\w-][\w.-]*$/.test(id) || !(yield* files.lstat(dir))?.isDirectory()) return { error: "This extension isn’t installed." };
    yield* quit(id);
    if ((yield* inspect(dir, id)).managed) {
      return yield* releases.uninstall(root, id).pipe(Effect.catchTag("ReleaseError", ({ message }) => Effect.succeed({ error: message })));
    }
    const { items } = yield* store(root, { op: "store" }, bundled);
    if (items.find((item) => item.id === id)?.managed) {
      const { message, error } = yield* store(root, { op: "uninstall", id }, bundled);
      return { message, error };
    }
    yield* trash(dir);
    return { message: "Moved the extension to the Trash." };
  }, (removal) => {
    const failed = () => Effect.succeed({ error: "Couldn’t remove this extension." });
    return removal.pipe(Effect.catch(failed), Effect.catchDefect(failed));
  });

  const answerQuestion = Effect.fn("Host.answer")(function* ({ seq: id, provider, argv, cwd, seconds, error }: Extract<Request, { op: "ai" }>) {
    const question = questions.get(id);
    if (!question) return;
    const { worker, seq, prompt } = question;
    const limit = seconds || 120;
    const plain = "Reply with only the answer. Do not use tools, inspect files or perform actions.\n\n";
    question.fiber = yield* inBackground(Effect.gen(function* () {
      if (error) return { error };
      const text = argv?.length
        ? yield* runProvider({ argv, cwd, prompt: provider === "apple" ? prompt : plain + prompt, seconds: limit })
        : yield* ask({ provider, prompt, limit: 200000, tokens: 4096, seconds: limit });
      return { text };
    }).pipe(
      Effect.catch(({ message }) => Effect.succeed({ error: message })),
      Effect.tap(() => Effect.sync(() => questions.delete(id))),
      Effect.flatMap((result) => worker.send({ op: "ai", seq, ...result })),
    ));
  });

  /** Menu bar items and scheduled runs, by command id. */
  const background = Effect.fn("Host.background")(function* (request: Extract<Request, { op: "restore" | "forget" | "refresh" | "pick" | "live" }>) {
    const command = (yield* catalog(root)).get(request.id);
    light = request.light === true;
    if (command) {
      switch (request.op) {
        case "restore": {
          const view = yield* readBar(command);
          if (view === undefined) yield* aside(command, {});
          else if (view) yield* reply({ topic: "bar", id: request.id, view });
          break;
        }
        case "forget": {
          yield* files.remove(barFile(command));
          const session = others.get(request.id);
          // Its end reports the rest.
          if (session) return yield* interrupt(session);
          break;
        }
        case "refresh":
          yield* aside(command, { launchType: request.user ? "userInitiated" : "background" });
          break;
        case "pick":
          yield* aside(command, { pick: request.key, right: request.right });
          break;
        // Keeps a menu up to date while it's open. The app gives each open menu a bridge of its own.
        case "live":
          yield* aside(command, { live: true });
      }
    }
    yield* rest;
  });

  /** Passes a step on to the command it's for. */
  const step = Effect.fnUntraced(function* (request: Step) {
    switch (request.op) {
      case "select": case "more": case "confirm": case "auth": case "selection": case "frontmost": case "toast": {
        const session = "id" in request && request.id ? others.get(request.id) : page;
        return yield* session?.worker?.send(request) ?? Effect.void;
      }
      default:
        if (!page) return yield* reply({ done: true });
        page.pending = true;
        yield* page.worker?.send(request) ?? Effect.void;
    }
  });

  const handle = Effect.fn("Host.handle")(function* (line: string) {
    const sent = yield* Schema.decodeUnknownEffect(Schema.fromJsonString(Schema.Unknown))(line);
    if (sent !== null && !(typeof sent === "object" && "op" in sent && operations.has(sent.op))) {
      return yield* reply({ error: "Unknown operation." });
    }
    const request = yield* Schema.decodeUnknownEffect(Request)(sent);
    switch (request.op) {
      case "vault-load": case "vault-clear": case "vault-save":
        return yield* reply({ topic: request.op, ...(yield* vault(state, request)) });
      case "ask": {
        const { seq, provider, prompt } = request;
        yield* FiberHandle.run(assistant, ask({ provider, prompt, seconds: 60 }).pipe(
          Effect.match({ onSuccess: (text) => ({ text }), onFailure: ({ message }) => ({ error: message }) }),
          Effect.flatMap((result) => reply({ ...result, topic: "answer", seq })),
          orReply({ topic: "answer", seq, error: "Assistant failed." }),
        ), { startImmediately: true });
        return;
      }
      case "cancel-ask": return yield* FiberHandle.clear(assistant);
      case "ai": return yield* answerQuestion(request);
      case "ocr":
        yield* inBackground(ocr(request.png).pipe(
          Effect.flatMap((result) => reply({ ...result, topic: "ocr" })),
          orReply({ topic: "ocr", error: "Text recognition failed." }),
        ));
        return;
      case "list": return yield* list;
      case "market":
        yield* inBackground(market.search(request));
        return;
      case "market-images":
        yield* inBackground(market.images(request));
        return;
      case "market-stop": return yield* market.stop;
      case "updates":
        yield* inBackground(market.updates);
        return;
      case "remote-install": case "remote-update": case "remote-uninstall":
        yield* inBackground(market.change(request));
        return;
      case "store": case "install": case "uninstall":
        return yield* bundledStore(request).pipe(orReply({ topic: "store", error: "Couldn’t read the extension store." }));
      case "remove":
        yield* inBackground(remove(request.id).pipe(Effect.flatMap(Effect.fnUntraced(function* (result) {
          yield* sync;
          yield* reply({ ...result, topic: "release", id: request.id, installed: "error" in result && Boolean(result.error) });
        }))));
        return;
      case "run": return yield* run(request);
      case "restore": case "forget": case "refresh": case "pick": case "live": return yield* background(request);
      case "close":
        yield* stop;
        return yield* reply({ done: true });
      default: return yield* step(request);
    }
  }, orReply({ error: "Unable to process request." }));

  yield* releases.recover(root);
  yield* Stream.runForEach(lines, handle);

  // The app is gone or done asking. What it already asked for still gets its answer.
  closing = true;
  yield* market.stop;
  yield* Effect.forEach([...others.values()], interrupt);
  if (page?.pending && page.fiber) yield* Fiber.await(page.fiber).pipe(Effect.timeoutOption("5 seconds"));
  yield* stop;
  yield* FiberHandle.awaitEmpty(assistant);
  yield* FiberSet.awaitEmpty(jobs);
});

type HostServices = Files | Keyring | Network | Processes | Releases | Workers;

const Opens = Schema.fromJsonString(Schema.Array(Schema.String));

/** The lines the app writes, until it closes the connection. Nothing waits for room here, so none are lost. */
const input = Stream.unwrap(Effect.gen(function* () {
  const queue = yield* Queue.unbounded<string, Cause.Done>();
  const lines = createInterface({ input: process.stdin, crlfDelay: Infinity });
  lines.on("line", (line) => { Queue.offerUnsafe(queue, line); });
  lines.on("close", () => { Queue.endUnsafe(queue); });
  return Stream.fromQueue(queue);
}));

const services = Layer.mergeAll(Releases.layer, Workers.layer).pipe(
  Layer.provideMerge(Layer.mergeAll(Files.layer, Keyring.layer, Network.layer, Processes.layer)),
);

const [root, state, bundled] = process.argv.slice(2).map((folder) => path.resolve(folder));
if (!root || !state) {
  console.error(usage);
  process.exit(1);
}
Effect.runFork(host(input, root, state, bundled).pipe(Effect.scoped, Effect.provide(services)));
