import * as Context from "effect/Context";
import * as Effect from "effect/Effect";
import * as Schema from "effect/Schema";
import { FileError } from "./files.ts";

/** An error that an extension should get exactly as it was thrown. */
export class Thrown extends Schema.TaggedError<Thrown>()("Thrown", { cause: Schema.Defect() }) {}

/** Extensions know nothing of Effect, so they get plain errors with the same message. */
function plain(error: unknown): unknown {
  if (error instanceof Thrown || error instanceof FileError) return error.cause;
  return error instanceof Error && "_tag" in error ? new Error(error.message) : error;
}

/** Where effects become the promises and plain values that extensions and React work with. */
export interface Boundary<R> {
  readonly promise: <A, E>(effect: Effect.Effect<A, E, R>) => Promise<A>;
  /** For calls that Raycast answers at once. The effect can't wait for anything. */
  readonly sync: <A, E>(effect: Effect.Effect<A, E, R>) => A;
  /** Starts work that nobody waits for. */
  readonly start: (effect: Effect.Effect<unknown, never, R>) => void;
}

export function makeBoundary<R>(services: Context.Context<R>): Boundary<R> {
  return {
    promise: (effect) => Effect.runPromiseWith(services)(Effect.mapError(effect, plain)),
    sync: (effect) => Effect.runSyncWith(services)(Effect.mapError(effect, plain)),
    start: (effect) => { Effect.runForkWith(services)(effect); },
  };
}
