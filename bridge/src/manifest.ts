import * as Schema from "effect/Schema";
import { anything, loose } from "./schemas.ts";

/** Whether commands of a mode can run here. The Linux launcher has no menu bar. */
export const runsHere = (mode: unknown): mode is "view" | "no-view" | "menu-bar" =>
  mode === "view" || mode === "no-view" || (mode === "menu-bar" && process.platform !== "linux");

// Manifests come from extension authors, so a field with the wrong type is ignored instead of hiding the extension.

const Choice = Schema.Struct({ title: anything, value: anything });

export const Preference = Schema.Struct({
  name: anything,
  title: loose(Schema.String), type: loose(Schema.String), label: loose(Schema.String),
  placeholder: loose(Schema.String), description: loose(Schema.String),
  required: anything, default: anything,
  data: loose(Schema.Array(Choice)),
});
export interface Preference extends Schema.Schema.Type<typeof Preference> {}

export const Argument = Schema.Struct({
  name: anything, type: anything, placeholder: anything, required: anything,
  data: Schema.optionalKey(Schema.NullishOr(Schema.Array(Choice))),
});

export const Command = Schema.Struct({
  name: Schema.String,
  title: loose(Schema.String),
  mode: loose(Schema.String),
  icon: anything,
  interval: loose(Schema.String),
  arguments: Schema.optionalKey(Schema.NullishOr(Schema.Array(Argument))),
  preferences: loose(Schema.Array(Preference)),
});
export interface Command extends Schema.Schema.Type<typeof Command> {}

/** An extension's `package.json`. Commands are read one by one, so a broken one doesn't hide the others. */
export const Manifest = Schema.Struct({
  name: loose(Schema.String), title: loose(Schema.String), owner: loose(Schema.String),
  author: anything, icon: anything,
  commands: loose(Schema.Array(Schema.Unknown)),
  preferences: loose(Schema.Array(Preference)),
});
export interface Manifest extends Schema.Schema.Type<typeof Manifest> {}
