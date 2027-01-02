import * as Context from "effect/Context";
import type * as Effect from "effect/Effect";
import * as Schema from "effect/Schema";
import { Command, Manifest } from "./manifest.ts";
import { Dictionary, anything, loose } from "./schemas.ts";

// The messages between the app, the host and the workers. The app sends one JSON object per line.

const op = <const Name extends string, const Fields extends Schema.Struct.Fields>(name: Name, fields: Fields) =>
  Schema.Struct({ op: Schema.tag(name), ...fields });
const topic = <const Name extends string, const Fields extends Schema.Struct.Fields>(name: Name, fields: Fields) =>
  Schema.Struct({ topic: Schema.tag(name), ...fields });

const flag = loose(Schema.Boolean);

/** The app behind the launcher. `handle` is its window on Windows. */
const FrontApp = Schema.Struct({
  name: Schema.String, localizedName: Schema.String, path: Schema.String, bundleId: Schema.String, handle: Schema.String,
});
export type FrontApp = typeof FrontApp.Type;

// Steps in a running command. `id` names a command without a page, and is empty for the one on screen.
const steps = [
  op("search", { text: anything }),
  op("select", { index: Schema.Number }),
  op("more", {}),
  op("back", {}),
  op("choose", { index: Schema.Number }),
  op("field", { id: Schema.String, event: loose(Schema.String), value: anything, revision: anything }),
  op("submit", { action: Schema.Number }),
  op("action", { index: Schema.Number, action: loose(Schema.Number) }),
  op("confirm", { id: loose(Schema.String), accepted: flag, remember: flag }),
  // A button of the toast was chosen, or without `action` the toast is gone.
  op("toast", { id: loose(Schema.String), action: loose(Schema.Number) }),
  op("auth", { id: loose(Schema.String), url: loose(Schema.String) }),
  op("selection", { id: loose(Schema.String), text: loose(Schema.String) }),
  op("frontmost", { id: loose(Schema.String), app: loose(FrontApp) }),
] as const;

const Step = Schema.Union(steps);
export type Step = typeof Step.Type;

const Run = op("run", { id: Schema.String, args: loose(Dictionary), configure: flag, light: flag });
const command = { id: Schema.String, light: flag };

/** What the app can ask for. */
export const Request = Schema.Union([
  op("list", {}),
  op("store", {}),
  op("install", { id: Schema.String }),
  op("uninstall", { id: Schema.String }),
  op("remove", { id: Schema.String }),
  op("market", { query: anything, seq: anything, light: flag, page: loose(Schema.Number) }),
  op("market-images", { ids: loose(Schema.Array(Schema.Unknown)), seq: anything, light: flag }),
  op("market-stop", {}),
  op("remote-install", { id: Schema.String, owner: loose(Schema.String) }),
  op("remote-update", { id: Schema.String }),
  op("remote-uninstall", { id: Schema.String }),
  op("updates", {}),
  op("vault-load", {}),
  op("vault-save", { payload: anything }),
  op("vault-clear", {}),
  op("ocr", { png: anything }),
  op("ask", { seq: anything, provider: anything, prompt: anything }),
  op("cancel-ask", {}),
  op("ai", {
    seq: Schema.Number, provider: loose(Schema.String), argv: loose(Schema.Array(Schema.String)),
    cwd: loose(Schema.String), seconds: loose(Schema.Number), error: loose(Schema.String),
  }),
  Run,
  op("restore", command),
  op("forget", command),
  op("refresh", { ...command, user: flag }),
  op("pick", { ...command, key: loose(Schema.String), right: flag }),
  op("live", command),
  op("close", {}),
  ...steps,
]);
export type Request = typeof Request.Type;
export type RunRequest = typeof Run.Type;

/** Every `op`, to tell an unknown one from one that is filled in wrong. */
export const operations: ReadonlySet<unknown> = new Set(Request.members.map((member) => member.fields.op.schema.literal));

/** Everything a worker needs to run one command. */
export const Job = Schema.Struct({
  command: Command, manifest: Manifest,
  args: loose(Dictionary),
  entry: Schema.String, assets: Schema.String, state: Schema.String,
  folder: Schema.String, dir: loose(Schema.String),
  /** A release downloaded from Raycast, which is checked again before it runs. */
  release: flag,
  /** Opens the settings of the command instead of the command. */
  configure: flag,
  /** The command starts once its settings are saved. */
  resume: flag,
  light: flag,
  /** Keeps sign-ins and passwords in the system keyring. */
  remember: flag,
  /** Runs without a page. */
  aside: flag,
  live: flag, right: flag,
  pick: loose(Schema.String),
  launchType: loose(Schema.String), launchContext: anything, fallbackText: anything,
});
export interface Job extends Schema.Schema.Type<typeof Job> {}

/** What the host sends to a running worker. */
export const WorkerRequest = Schema.Union([
  ...steps,
  op("launched", { error: loose(Schema.String), foreign: loose(Schema.String) }),
  op("ai", { seq: Schema.Number, text: loose(Schema.String), error: loose(Schema.String) }),
]);
export type WorkerRequest = typeof WorkerRequest.Type;

/** A command that wants to start another one. An extension fills in most of this. */
export const Launch = topic("launch", {
  name: anything, extensionName: anything, owner: anything, type: anything,
  args: loose(Dictionary), launchContext: anything, fallbackText: anything, allowed: flag,
});
export type Launch = typeof Launch.Type;

/** A toast. `buttons` has the titles of its buttons, which work as long as the command runs. */
const notice = { message: anything, style: anything, buttons: loose(Schema.Array(Schema.String)) };

/** What a worker sends that the host acts on or passes along. */
export const WorkerTopic = Schema.Union([
  Launch,
  topic("subtitle", { subtitle: Schema.String }),
  topic("ai", { seq: Schema.Number, text: Schema.String }),
  topic("ai-stop", { seq: Schema.Number }),
  topic("setup", {}),
  topic("resume", {}),
  topic("configure", {}),
  topic("bar", { view: Schema.String }),
  topic("toast", notice),
  topic("detail", { selected: Schema.Number, view: Schema.String }),
  // `text` and `cancel` are the buttons, `icon` is a picture as JSON, and `remember` offers not to ask again.
  topic("confirm", {
    title: Schema.String, message: Schema.String, text: anything, style: anything,
    cancel: loose(Schema.String), icon: loose(Schema.String), remember: flag,
  }),
  topic("auth", { text: Schema.String, style: Schema.String }),
  topic("auth-open", {}),
  topic("auth-close", {}),
  // Text that no clipboard history may keep. Other text goes straight to the clipboard.
  topic("copy", { text: Schema.String }),
  topic("copy-file", { text: Schema.String, concealed: flag }),
  topic("paste-file", { text: Schema.String }),
  topic("paste", { text: Schema.String }),
  topic("selection", {}),
  topic("frontmost", {}),
  // Closes the launcher, and keeps the page for when it opens again.
  topic("hide", {}),
]);
export type WorkerTopic = typeof WorkerTopic.Type;

/** What a command shows now, or how it ended. The host passes the rest of it on as it is. */
export const Snapshot = Schema.Struct({
  topic: Schema.optionalKey(Schema.Undefined), done: flag, hide: flag, error: loose(Schema.String), ...notice,
  /** The page is gone, and the command finishes what it was doing. */
  working: flag,
});
export interface Snapshot extends Schema.Schema.Type<typeof Snapshot> {}

export type WorkerMessage = WorkerTopic | Snapshot;

/** The worker's line to the host. */
export class Launcher extends Context.Service<Launcher, {
  readonly send: (message: WorkerMessage) => Effect.Effect<void>;
}>()("@cuebar/Launcher") {}
