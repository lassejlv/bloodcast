import * as Effect from "effect/Effect";
import * as Option from "effect/Option";
import * as Schema from "effect/Schema";

// Modules come from `effect/<Module>` instead of the `effect` barrel. Linux and Windows run the bridge from source,
// where the barrel adds about 15 ms to the start of every command.

/** A key in a file or message other people write. A value of another type counts as missing. */
export const loose = <S extends Schema.Constraint>(schema: S) =>
  Schema.optionalKey(Schema.UndefinedOr(schema).pipe(Schema.catchDecoding(() => Effect.succeed(Option.some(undefined)))));

/** A key that can hold anything, or be missing. */
export const anything = Schema.optionalKey(Schema.Unknown);

/** A JSON object with keys nobody can know up front. */
export const Dictionary = Schema.Record(Schema.String, Schema.Unknown);
export type Dictionary = typeof Dictionary.Type;
