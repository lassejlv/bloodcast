import { EventEmitter } from "node:events";
import * as Deferred from "effect/Deferred";
import * as Effect from "effect/Effect";
import * as Schema from "effect/Schema";
import { type Boundary, Thrown } from "./boundary.ts";
import { answered } from "./line.ts";
import { Launcher } from "./protocol.ts";

class AIError extends Schema.TaggedError<AIError>()("AIError", { message: Schema.String }) {}

interface Answer {
  readonly seq: number;
  readonly text?: string | undefined;
  readonly error?: string | undefined;
}

type Listener = (...args: unknown[]) => void;
type Listening = Readonly<Record<"on" | "once" | "off" | "addListener" | "removeListener", (event: string, listener: Listener) => unknown>>;

/** Questions an extension asks through Raycast AI, answered by the provider chosen in Ask AI. */
export function createAI(boundary: Boundary<Launcher>, allowed: boolean) {
  const waiting = new Map<number, (answer: Answer) => void>();

  const question = (prompt: string, listeners: EventEmitter, signal: AbortSignal | undefined) => Effect.gen(function* () {
    if (!allowed) return yield* new AIError({ message: "AI isn’t available in the background." });
    if (signal?.aborted) return yield* new Thrown({ cause: signal.reason });
    const launcher = yield* Launcher;
    const seq = Math.max(0, ...waiting.keys()) + 1;
    const answer = yield* Deferred.make<string, AIError | Thrown>();
    waiting.set(seq, ({ text = "", error }) => {
      waiting.delete(seq);
      if (!error) listeners.emit("data", text);
      boundary.start(error ? Deferred.fail(answer, new AIError({ message: error })) : Deferred.succeed(answer, text));
    });
    signal?.addEventListener("abort", () => {
      if (!waiting.delete(seq)) return;
      boundary.start(launcher.send({ topic: "ai-stop", seq }).pipe(
        Effect.andThen(Deferred.fail(answer, new Thrown({ cause: signal.reason }))),
      ));
    }, { once: true });
    yield* launcher.send({ topic: "ai", seq, text: prompt });
    return yield* answered(Deferred.await(answer));
  });

  /** Answers with a promise that can also be listened to, the way Raycast's does. */
  function ask(prompt: unknown, { signal }: { readonly signal?: AbortSignal } = {}): Promise<string> & Listening {
    const listeners = new EventEmitter();
    const answer = boundary.promise(question(String(prompt), listeners, signal));
    const listening = (name: keyof Listening) => (event: string, listener: Listener) => {
      listeners[name](event, listener);
      return answer;
    };
    return Object.assign(answer, {
      on: listening("on"), once: listening("once"), off: listening("off"),
      addListener: listening("addListener"), removeListener: listening("removeListener"),
    });
  }
  // Extensions name models and creativity that this app leaves to its own settings.
  const named = new Proxy({}, { get: (_, key) => String(key) });
  return { api: { ask, Model: named, Creativity: named }, receive: (answer: Answer) => waiting.get(answer.seq)?.(answer) };
}
