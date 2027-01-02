import { type ReactElement, createElement as h } from "react";
import * as Cause from "effect/Cause";
import * as Deferred from "effect/Deferred";
import * as Effect from "effect/Effect";
import * as Layer from "effect/Layer";
import * as Schema from "effect/Schema";
import { createAI } from "./ai.ts";
import { MenuBarExtra, createBar } from "./bars.ts";
import { Thrown, makeBoundary } from "./boundary.ts";
import { Files } from "./files.ts";
import { Keyring } from "./keyring.ts";
import { oldNames } from "./legacy.ts";
import { answered, endWhenIdle } from "./line.ts";
import { load } from "./load.ts";
import { type Theme, createMarkup } from "./markup.ts";
import { createNative, getSelectedFinderItems, open, selection } from "./native.ts";
import { Network } from "./network.ts";
import type { Value } from "./nodes.ts";
import { createOAuth } from "./oauth.ts";
import { configure } from "./preferences.ts";
import { Processes } from "./processes.ts";
import { type FrontApp, Job, Launcher, type Snapshot, type WorkerMessage, WorkerRequest } from "./protocol.ts";
import { reason } from "./reason.ts";
import { runnable } from "./receipts.ts";
import { isUnset, openStorage } from "./state.ts";
import { createOffers, type Choice } from "./toasts.ts";
import { secretStore } from "./tokens.ts";
import { type Views, createViews, signInCancelled } from "./views.ts";

// One process runs one command. It starts with a job from the host, and lives until the host stops it.

type Services = Files | Keyring | Launcher | Network | Processes;

/** Why a command can't run, in words that are safe to show. */
class CommandError extends Schema.TaggedError<CommandError>()("CommandError", { message: Schema.String }) {}

const fail = (message: string) => new CommandError({ message });
const post = (message: WorkerMessage) => { process.send?.(message); };
const end = (error = "Extension command failed.") => post({ error, done: true });

const shortcuts = Object.fromEntries(Object.entries({
  Copy: "cmd shift c", CopyDeeplink: "cmd shift c", CopyName: "cmd shift .", CopyPath: "cmd shift ,", Save: "cmd s",
  Duplicate: "cmd d", Edit: "cmd e", MoveDown: "cmd shift arrowDown", MoveUp: "cmd shift arrowUp", New: "cmd n",
  Open: "cmd o", OpenWith: "cmd shift o", Pin: "cmd shift p", Refresh: "cmd r", Remove: "ctrl x",
  RemoveAll: "ctrl shift x", ToggleQuickLook: "cmd y",
}).map(([name, keys]) => {
  const modifiers = keys.split(" ");
  return [name, { key: modifiers.pop(), modifiers }];
}));

const missing = (message: string) => async () => { throw new Error(message); };
const noTabs = missing("Cuebar can’t read browser tabs yet.");
const noWindows = missing("Cuebar can’t manage windows for extensions yet.");
const unsupported = {
  // Extensions ask `environment.canAccess` about these first, and it says no.
  BrowserExtension: { getTabs: noTabs, getContent: noTabs },
  WindowManagement: {
    DesktopType: { User: "User", FullScreen: "FullScreen" },
    getActiveWindow: noWindows, getWindowsOnActiveDesktop: noWindows, getDesktops: noWindows, setWindowBounds: noWindows,
  },
  captureException() {},
};

/**
 * A question for the app. Asking again leaves the one before without an answer, because a yes to one dialog isn't a yes to
 * another. With `alike` every question has the same answer, and everyone who waits gets it.
 */
function slot<A>(alike = false) {
  const waiting = new Set<Deferred.Deferred<A>>();
  return {
    ask: (message: WorkerMessage) => Effect.gen(function* () {
      const answer = yield* Deferred.make<A>();
      if (!alike) waiting.clear();
      waiting.add(answer);
      yield* (yield* Launcher).send(message);
      return yield* answered(Deferred.await(answer));
    }),
    answer: (value: A) => {
      for (const answer of waiting) Effect.runSync(Deferred.succeed(answer, value));
      waiting.clear();
    },
  };
}

interface LaunchOptions {
  readonly name: unknown;
  readonly type?: unknown;
  readonly extensionName?: unknown;
  readonly ownerOrAuthorName?: unknown;
  readonly arguments?: Readonly<Record<string, unknown>>;
  readonly context?: unknown;
  readonly fallbackText?: unknown;
}

interface AlertAction {
  readonly title?: string;
  readonly style?: unknown;
  readonly onAction?: () => unknown;
}

interface AlertOptions {
  readonly title: unknown;
  readonly message?: unknown;
  readonly primaryAction?: AlertAction;
  readonly dismissAction?: AlertAction;
  readonly icon?: unknown;
  readonly rememberUserChoice?: unknown;
}

interface ToastAction {
  readonly title?: unknown;
  readonly onAction?: (toast: unknown) => unknown;
}

interface ToastOptions {
  readonly style?: unknown;
  readonly title?: unknown;
  readonly message?: unknown;
  readonly primaryAction?: ToastAction | undefined;
  readonly secondaryAction?: ToastAction | undefined;
}

interface HUDOptions extends ToastOptions {
  readonly popToRootType?: unknown;
}

const choicesOf = ({ primaryAction, secondaryAction }: ToastOptions, toast?: unknown): Choice[] =>
  [primaryAction, secondaryAction].flatMap((action) => action?.title ? [{ title: String(action.title), run: () => action.onAction?.(toast) }] : []);

/** What handles the messages that come after the job. */
let receive: (request: WorkerRequest) => void = () => {};
/** Values that must never show up in an error, once they're known. */
let secrets: ReadonlyArray<string> = [];
const explain = (error: unknown) => signInCancelled(error) ? "Sign-in was cancelled." : reason(error, secrets);
/** What handles an error that nobody caught. `thrown` is one that broke off whatever was running. */
let stray: (error: unknown, thrown: boolean) => void = (error) => end(explain(error));

const start = Effect.fn("Worker.start")(function* (job: Job) {
  const { command, manifest, assets, state, entry, folder } = job;
  const args = job.args ?? {};
  const services = yield* Effect.context<Services>();
  const boundary = makeBoundary(services);
  const launcher = yield* Launcher;
  if (job.release && !(yield* runnable(job.dir ?? "", folder))) {
    return yield* fail("This extension’s code has changed. Reinstall it from the Store.");
  }
  const account = job.remember ? folder : undefined;
  const settings = { state, manifest, command, folder, remember: job.remember, configure: job.configure, secrets: secretStore(account) };
  const opened = yield* openStorage(settings, boundary);
  if (!opened) return yield* launcher.send({ topic: "setup" });
  const { secrets: known, ...storage } = opened;
  secrets = known;
  if (!job.configure && command.arguments?.some(({ name, required }) => required && isUnset(args[String(name)]))) {
    return yield* fail("This command requires arguments.");
  }

  const launchType = job.launchType ?? "userInitiated";
  const background = launchType === "background";
  const theme: Theme = job.light ? "light" : "dark";
  const ai = createAI(boundary, !background);
  const environment = {
    assetsPath: assets, supportPath: state, commandName: command.name,
    extensionName: manifest.name ?? folder, commandMode: command.mode,
    isDevelopment: false, theme, appearance: theme, launchType,
    ownerOrAuthorName: manifest.owner ?? manifest.author, textSize: "medium",
    canAccess: (value: unknown) => value === ai.api && !background, raycastVersion: "0.0.0",
  };
  const confirmation = slot<{ readonly accepted: boolean; readonly remember: boolean }>();
  const signedIn = slot<string>();
  const launched = slot<Extract<WorkerRequest, { op: "launched" }>>();
  const selected = slot<string>(true);
  const front = slot<FrontApp | undefined>(true);
  /** The pages, once one is open. */
  let shown: Views | undefined;
  receive = (request) => {
    switch (request.op) {
      case "confirm": confirmation.answer({ accepted: request.accepted === true, remember: request.remember === true }); break;
      case "toast": offers.answer(request.action); break;
      case "auth": signedIn.answer(request.url ?? ""); break;
      case "launched": launched.answer(request); break;
      case "ai": ai.receive(request); break;
      case "selection": selected.answer(request.text ?? ""); break;
      case "frontmost": front.answer(request.app); break;
    }
    shown?.receive(request);
  };

  const getSelectedText = Effect.fn("Api.getSelectedText")(function* () {
    const text = yield* process.platform === "linux" ? selection() : selected.ask({ topic: "selection" });
    return text || (yield* fail("Unable to get selected text."));
  });

  const getFrontmostApplication = Effect.fn("Api.getFrontmostApplication")(function* () {
    const found = yield* front.ask({ topic: "frontmost" });
    if (!found) return yield* fail("Unable to get the frontmost application.");
    const { handle: _, bundleId, ...app } = found;
    return { ...app, ...(bundleId && { bundleId }) };
  });

  /** Answers a person asked to keep, by command and question. */
  const answers = new storage.Cache({ namespace: "$alerts" });
  const markup = createMarkup(assets, theme);
  const confirm = Effect.fn("Api.confirm")(function* ({
    title, message = "", primaryAction, dismissAction, icon, rememberUserChoice,
  }: AlertOptions) {
    if (background) return false;
    const key = JSON.stringify([command.name, String(title), String(message)]);
    if (rememberUserChoice) {
      const kept = answers.get(key);
      if (typeof kept === "boolean") return kept;
    }
    const image = markup.image(icon);
    const { accepted, remember } = yield* confirmation.ask({
      topic: "confirm", title: String(title), message: String(message),
      text: primaryAction?.title ?? "Confirm", style: primaryAction?.style,
      ...(dismissAction?.title && { cancel: String(dismissAction.title) }),
      ...(image && { icon: JSON.stringify(image) }), ...(rememberUserChoice ? { remember: true } : {}),
    });
    if (rememberUserChoice && remember) answers.set(key, accepted);
    return accepted;
  });

  const launchCommand = Effect.fn("Api.launchCommand")(function* ({
    name, type, extensionName, ownerOrAuthorName, arguments: args, context, fallbackText,
  }: LaunchOptions) {
    const ask = (allowed?: boolean) => launched.ask({
      topic: "launch", name, extensionName, owner: ownerOrAuthorName, type, args, launchContext: context, fallbackText, allowed,
    });
    let reply = yield* ask();
    if (reply.foreign) {
      const allowed = yield* confirm({
        title: `Open ${reply.foreign}?`, message: `${manifest.title ?? folder} wants to open a command from another extension.`,
        primaryAction: { title: "Open" },
      });
      if (!allowed) return yield* fail("The command wasn’t opened.");
      reply = yield* ask(true);
    }
    if (reply.error) return yield* fail(reply.error);
  });

  const signIn = (url: string, scheme: string) => Effect.suspend(() => {
    if (job.aside) return Effect.succeed("");
    signedIn.answer("");
    return signedIn.ask({ topic: "auth", text: url, style: scheme });
  });

  let hide: boolean | undefined;
  let message = "";
  let style: string | undefined;
  let live: NodeJS.Timeout | undefined;
  let buttons: ReadonlyArray<string> | undefined;
  let views: Views | undefined;
  const offers = createOffers(boundary, (error) => notify(explain(error) ?? "Extension action failed.", "failure"));
  const notify = (text: string, kind?: string, choices: ReadonlyArray<Choice> = []) => {
    if (background) return;
    if (views) return views.notify(text, kind, choices);
    message = text;
    style = kind;
    buttons = offers.offer(choices);
    clearTimeout(live);
    live = setTimeout(() => post({ topic: "toast", message, style, buttons }), 100);
  };
  /** Ends a command without a page, which stays for as long as somebody can choose a button on its toast. */
  const finish = (last: Snapshot) => {
    const working = offers.open();
    post(working ? { ...last, working } : last);
    if (working) endWhenIdle();
  };
  class Toast {
    static readonly Style = { Success: "SUCCESS", Failure: "FAILURE", Animated: "ANIMATED" };
    visible = false;
    #style: unknown;
    #title: unknown;
    #message: unknown;
    #primaryAction: ToastAction | undefined;
    #secondaryAction: ToastAction | undefined;
    constructor({ style, title, message, primaryAction, secondaryAction, ...rest }: ToastOptions) {
      Object.assign(this, rest);
      this.#style = style;
      this.#title = title;
      this.#message = message;
      this.#primaryAction = primaryAction;
      this.#secondaryAction = secondaryAction;
    }
    async show() {
      this.visible = true;
      const text = [this.title, this.message].filter(Boolean).join(": ");
      notify(text, String(this.style ?? "success").toLowerCase(), choicesOf(this, this));
    }
    async hide() {
      this.visible = false;
      notify("", "hidden");
    }
    #changed() { if (this.visible) void this.show(); }
    set style(value: unknown) { this.#style = value; this.#changed(); }
    get style() { return this.#style; }
    set title(value: unknown) { this.#title = value; this.#changed(); }
    get title() { return this.#title; }
    set message(value: unknown) { this.#message = value; this.#changed(); }
    get message() { return this.#message; }
    set primaryAction(value: ToastAction | undefined) { this.#primaryAction = value; this.#changed(); }
    get primaryAction() { return this.#primaryAction; }
    set secondaryAction(value: ToastAction | undefined) { this.#secondaryAction = value; this.#changed(); }
    get secondaryAction() { return this.#secondaryAction; }
  }
  async function showToast(style: unknown, title?: unknown, description?: unknown) {
    const toast = new Toast(typeof style === "object" && style !== null ? style : { style, title, message: description });
    await toast.show();
    return toast;
  }

  const native = createNative(boundary);
  const api = {
    ...unsupported,
    ...storage,
    ...native,
    OAuth: yield* createOAuth(boundary, {
      open: (url) => open(url).pipe(Effect.provide(services)),
      onAuth: (active) => launcher.send({ topic: active ? "auth-open" : "auth-close" }),
      account,
      signIn: process.platform !== "linux" && job.remember ? (url, scheme) => signIn(url, scheme).pipe(Effect.provide(services)) : undefined,
    }),
    environment,
    Icon: new Proxy({}, { get: (_, key) => `raycast://icons/${String(key)}` }),
    Color: Object.fromEntries(["Blue", "Green", "Magenta", "Orange", "Purple", "Red", "Yellow", "PrimaryText", "SecondaryText"]
      .map((name) => [name, `raycast-${name.replace(/(?<=.)[A-Z]/g, "-$&").toLowerCase()}`])),
    Image: { Mask: { Circle: "circle", RoundedRectangle: "roundedRectangle" } },
    Keyboard: { Shortcut: { Common: shortcuts } },
    Alert: { ActionStyle: { Default: "default", Cancel: "cancel", Destructive: "destructive" } },
    LaunchType: { UserInitiated: "userInitiated", Background: "background" },
    MenuBarExtra,
    launchCommand: (options: LaunchOptions) => boundary.promise(launchCommand(options)),
    getSelectedText: () => boundary.promise(getSelectedText()),
    getFrontmostApplication: () => boundary.promise(getFrontmostApplication()),
    getSelectedFinderItems: () => boundary.promise(front.ask({ topic: "frontmost" }).pipe(Effect.flatMap(getSelectedFinderItems))),
    AI: ai.api,
    updateCommandMetadata: async ({ subtitle }: { readonly subtitle?: unknown } = {}) => {
      post({ topic: "subtitle", subtitle: subtitle == null ? "" : String(subtitle) });
    },
    async showHUD(title: unknown, options: HUDOptions = {}) {
      notify(String(title), undefined, choicesOf(options));
      await api.closeMainWindow(options);
    },
    Toast,
    showToast,
    PopToRootType: { Default: "default", Immediate: "immediate", Suspended: "suspended" },
    closeMainWindow: async (_options?: { readonly popToRootType?: unknown }) => { hide = true; },
    popToRoot: async () => {},
    clearSearchBar: async () => {},
    async confirmAlert(options: AlertOptions) {
      const accepted = await boundary.promise(confirm(options));
      if (!background) (accepted ? options.primaryAction : options.dismissAction)?.onAction?.();
      return accepted;
    },
    openExtensionPreferences: () => openPreferences(),
    openCommandPreferences: () => openPreferences(),
  };

  /** What the first versions of Raycast drew instead of an exported component. */
  let rendered: Value;
  const addOldNames = () => Object.defineProperties(api, Object.getOwnPropertyDescriptors(oldNames(api, (element) => { rendered = element; })));
  const addViews = () => {
    const made = createViews(api, post, end, { explain, offers });
    Object.assign(api, made.components, { closeMainWindow: made.closeMainWindow, popToRoot: made.popToRoot, clearSearchBar: made.clearSearchBar });
    return made;
  };
  const present = (page: Views, component: Value, props: object) => {
    page.start(component, props);
    shown = page;
  };
  const preferences = (page: Views) => configure(settings, {
    ...page.components, say: (text) => notify(text),
    showFailure: (title) => showToast({ style: Toast.Style.Failure, title }),
    forgetAnswers: answers.isEmpty ? undefined : () => answers.clear(),
    resume: job.resume ? () => post({ topic: "resume" }) : undefined,
  }, boundary);
  const openPreferences = async () => {
    if (job.aside) return post({ topic: "configure" });
    if (views) return views.push(h(await boundary.promise(preferences(views))));
    views = addViews();
    present(views, await boundary.promise(preferences(views)), {});
  };

  const bar = command.mode === "menu-bar" && !job.configure;
  // Shared code can name these components even though only the menu bar is drawn.
  if (bar) Object.assign(api, createViews(api, post, end, { explain, offers }).components);
  if (command.mode === "view" || job.configure) views = addViews();
  if (views && job.configure) return present(views, yield* preferences(views), {});
  addOldNames();
  let lastStray = "";
  stray = (error, thrown) => {
    const text = explain(error) ?? "Something went wrong in this extension.";
    // Whoever waits for a broken command waits forever, and a page is still there to use.
    if (thrown && !views && !bar) return end(text);
    if (text !== lastStray) notify(text, "failure");
    lastStray = text;
  };

  const loaded = yield* load(entry, api, job.release === true).pipe(
    Effect.mapError(() => fail("Could not load command. Check its source, dependencies and supported APIs.")),
  );
  const Command: Value = typeof loaded !== "function" && rendered ? () => rendered : loaded;
  const props = { arguments: args, launchType, launchContext: job.launchContext, fallbackText: job.fallbackText };
  if (views) return present(views, Command, props);
  if (bar) {
    const element: ReactElement = h(Command, props);
    return createBar((sent) => sent.topic === undefined ? finish(sent) : post(sent), end, {
      assets, theme, fallbackIcon: command.icon ?? manifest.icon, live: job.live, right: job.right, explain,
    }).start(element, job.pick);
  }
  yield* Effect.tryPromise({ try: async () => Command(props), catch: (cause) => new Thrown({ cause }) });
  clearTimeout(live);
  if (!views) finish({ hide, message, style: style === "animated" ? undefined : style, buttons, done: true });
});

/** Ends the command with an error. */
const report = (cause: Cause.Cause<unknown>) => Effect.sync(() => {
  const error = Cause.squash(cause);
  end(error instanceof CommandError ? error.message : explain(error instanceof Thrown ? error.cause : error));
});

const services = Layer.mergeAll(
  Files.layer, Keyring.layer, Network.layer, Processes.layer,
  Layer.succeed(Launcher, { send: (message) => Effect.sync(() => post(message)) }),
);

/** Runs the command in the first message, and hands the ones after it to that command. */
export function work(early: ReadonlyArray<unknown>) {
  let started = false;
  const take = (sent: unknown) => {
    if (started) {
      const request = Schema.decodeUnknownOption(WorkerRequest)(sent);
      if (request._tag === "Some") receive(request.value);
      return;
    }
    started = true;
    Effect.runFork(Schema.decodeUnknownEffect(Job)(sent).pipe(
      Effect.flatMap(start), Effect.catchCause(report), Effect.provide(services),
    ));
  };
  process.on("uncaughtException", (error) => stray(error, true));
  process.on("unhandledRejection", (error) => stray(error, false));
  early.forEach(take);
  process.on("message", take);
  process.on("disconnect", () => process.exit());
}
