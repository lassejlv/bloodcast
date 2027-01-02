import * as Effect from "effect/Effect";

// The line to the host keeps a worker running. Once its page is gone, a command should end by itself when it has nothing
// left to do, so from then on the line only counts while the command waits for an answer on it.

let waiting = 0;
let leaving = false;

function settle() {
  if (leaving && !waiting) process.channel?.unref();
  else process.channel?.ref();
}

/** Waits for an answer from the host. */
export const answered = <A, E, R>(answer: Effect.Effect<A, E, R>) => Effect.acquireUseRelease(
  Effect.sync(() => { waiting++; settle(); }),
  () => answer,
  () => Effect.sync(() => { waiting--; settle(); }),
);

/** Lets the process end as soon as the command is done. */
export function endWhenIdle() {
  leaving = true;
  settle();
}
