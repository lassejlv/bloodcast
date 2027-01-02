import * as Effect from "effect/Effect";
import type { Credential } from "./keyring.ts";

/**
 * Cuebar was called Bloodcast up to version 0.5. What that kept in the system keyring moves to the new name the first
 * time it's read. The old copy goes only once the new one is saved.
 */
export function renamed<A>(entry: Credential<A>, earlier: ReadonlyArray<Credential<A>>): Credential<A> {
  return {
    get: Effect.gen(function* () {
      const value = yield* entry.get;
      if (value !== undefined) return value;
      for (const old of earlier) {
        const kept = yield* old.get;
        if (kept === undefined) continue;
        yield* entry.set(kept).pipe(Effect.andThen(old.remove), Effect.ignore);
        return kept;
      }
      return undefined;
    }),
    set: entry.set,
    remove: Effect.forEach(earlier, (old) => old.remove, { discard: true }).pipe(Effect.andThen(entry.remove)),
  };
}
