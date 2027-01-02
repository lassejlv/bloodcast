import { createRequire } from "node:module";
import path from "node:path";
import * as Effect from "effect/Effect";
import * as Schema from "effect/Schema";
import { Files } from "./files.ts";
import type { Value } from "./nodes.ts";

/** An extension's code can't be read, bundled or started. */
export class LoadError extends Schema.TaggedError<LoadError>()("LoadError", { cause: Schema.Defect() }) {}

const attempt = <A>(run: () => A) => Effect.try({ try: run, catch: (cause) => new LoadError({ cause }) });

// Extensions get the same React that draws their pages. These have to be the packages' own exports, not module copies.
const shared = {
  react: require("react"),
  "react/jsx-runtime": require("react/jsx-runtime"),
  "react/jsx-dev-runtime": require("react/jsx-dev-runtime"),
  "react/compiler-runtime": require("react/compiler-runtime"),
};

const bundle = Effect.fn("Load.bundle")(function* (entry: string) {
  return yield* Effect.tryPromise({
    try: async () => {
      const { success, outputs: [output] } = await Bun.build({
        entrypoints: [entry],
        target: "node",
        format: "cjs",
        external: ["@raycast/api", "react", "react/*"],
        throw: false,
      });
      if (!success || !output) throw new Error("Bundle failed.");
      return output.text();
    },
    catch: (cause) => new LoadError({ cause }),
  });
});

const wrap = (text: string) => attempt(() => new Function("require", "module", "exports", "__filename", "__dirname", text));

/** The code of a command as a function. A release comes bundled, unless it uses syntax that only works in a module. */
const compile = Effect.fnUntraced(function* (entry: string, built: boolean) {
  if (!built) return yield* wrap(yield* bundle(entry));
  const files = yield* Files;
  const text = yield* files.readText(entry).pipe(Effect.mapError(({ cause }) => new LoadError({ cause })));
  return yield* wrap(text).pipe(Effect.catchIf(
    ({ cause }) => cause instanceof SyntaxError, () => bundle(entry).pipe(Effect.flatMap(wrap)),
  ));
});

/** Runs the file of a command and returns what it exports: a component, or a function for one without a page. */
export const load = Effect.fn("Load.command")(function* (entry: string, api: object, built: boolean) {
  const local = createRequire(entry);
  const provided: Readonly<Record<string, Value>> = { "@raycast/api": api, ...shared };
  // Packages an extension ships in node_modules ask for these too.
  Bun.plugin({
    name: "raycast",
    setup(build) {
      for (const [id, value] of Object.entries(provided)) {
        build.module(id, () => ({ loader: "object", exports: { ...value, default: value } }));
      }
    },
  });
  const resolve = Object.assign((id: string) => Object.hasOwn(provided, id) ? provided[id] : local(id), { resolve: local.resolve });
  const source = yield* compile(entry, built);
  return yield* attempt((): Value => {
    const mod: { exports: Value } = { exports: {} };
    source(resolve, mod, mod.exports, entry, path.dirname(entry));
    return mod.exports.default ?? mod.exports;
  });
});
