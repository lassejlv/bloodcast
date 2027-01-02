import * as Deferred from "effect/Deferred";
import * as Effect from "effect/Effect";
import type { Boundary } from "./boundary.ts";
import { answered } from "./line.ts";

/** A button on a toast. */
export interface Choice {
  readonly title: string;
  readonly run: () => unknown;
}

export interface Offers {
  /** Puts the buttons of a new toast in the place of the ones before, and returns their titles. */
  readonly offer: (choices: ReadonlyArray<Choice>) => ReadonlyArray<string> | undefined;
  /** A button was chosen, or the toast is gone. */
  readonly answer: (index: number | undefined) => void;
  /** Whether a toast still has buttons that need this process. */
  readonly open: () => boolean;
}

/** Keeps a command running for the buttons on its toast, also when it's done with everything else. */
export function createOffers<R>(boundary: Boundary<R>, failed: (error: unknown) => void): Offers {
  let current: { readonly choices: ReadonlyArray<Choice>; readonly closed: Deferred.Deferred<void> } | undefined;
  const close = (offer: typeof current) => {
    if (offer) boundary.start(Deferred.succeed(offer.closed, undefined));
    if (offer === current) current = undefined;
  };
  return {
    offer(choices) {
      close(current);
      if (!choices.length) return undefined;
      const closed = Effect.runSync(Deferred.make<void>());
      current = { choices, closed };
      boundary.start(answered(Deferred.await(closed)));
      return choices.map(({ title }) => title);
    },
    answer(index) {
      const offer = current;
      const choice = index === undefined ? undefined : offer?.choices[index];
      if (!choice) return close(offer);
      void (async () => choice.run())().catch(failed).finally(() => close(offer));
    },
    open: () => current !== undefined,
  };
}
