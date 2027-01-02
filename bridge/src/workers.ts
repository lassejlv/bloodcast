import { fork } from "node:child_process";
import * as Cause from "effect/Cause";
import * as Context from "effect/Context";
import * as Effect from "effect/Effect";
import * as Layer from "effect/Layer";
import * as Queue from "effect/Queue";
import * as Schema from "effect/Schema";
import type * as Scope from "effect/Scope";
import { type Job, Snapshot, type WorkerRequest, WorkerTopic } from "./protocol.ts";

const Message = Schema.Union([WorkerTopic, Snapshot]);

/** A message from a worker, and the same message as it came, for passing on. */
export interface Received {
  readonly message: typeof Message.Type;
  readonly sent: object;
}

export interface Worker {
  /** The next message. Nothing once the process has ended. */
  readonly next: Effect.Effect<Received | undefined>;
  readonly send: (request: WorkerRequest) => Effect.Effect<void>;
}

/** The processes that run commands, one for each. */
export class Workers extends Context.Service<Workers, {
  /** Starts a command. Closing the scope kills its process right away. */
  readonly start: (dir: string, job: Job) => Effect.Effect<Worker, never, Scope.Scope>;
}>()("@cuebar/Workers") {
  static readonly layer = Layer.effect(Workers, Effect.gen(function* () {
    const running = new Set<() => void>();
    // Workers stop by themselves when the host is gone, and this doesn't leave them the time to notice.
    const killAll = () => { for (const kill of running) kill(); };
    yield* Effect.acquireRelease(
      Effect.sync(() => { process.on("exit", killAll); }),
      () => Effect.sync(() => { process.off("exit", killAll); }),
    );

    // Extensions can read their environment, and these keys belong to the app.
    const { CUEBAR_OPENAI_KEY: _openai, CUEBAR_ANTHROPIC_KEY: _anthropic, ...env } = process.env;

    return Workers.of({
      start: Effect.fn("Workers.start")(function* (dir, job) {
        const messages = yield* Queue.unbounded<Received, Cause.Done>();
        const child = yield* Effect.acquireRelease(
          Effect.sync(() => {
            const child = fork(process.argv[1] ?? "", ["worker"], {
              cwd: dir, stdio: ["ignore", "ignore", "ignore", "ipc"], windowsHide: true, env: { ...env, NODE_ENV: "production" },
            });
            const kill = () => { child.kill("SIGKILL"); };
            running.add(kill);
            const ended = () => {
              running.delete(kill);
              Queue.endUnsafe(messages);
            };
            child.on("message", (sent) => {
              const message = Schema.decodeUnknownOption(Message)(sent);
              if (message._tag === "Some" && typeof sent === "object") Queue.offerUnsafe(messages, { message: message.value, sent });
            });
            child.on("error", ended);
            child.on("exit", ended);
            return { process: child, kill };
          }),
          ({ kill }) => Effect.sync(kill),
        );
        // A process that just ended can't take messages, and its end is on the way.
        const post = (message: Job | WorkerRequest) => { if (child.process.connected) child.process.send(message, () => {}); };
        post(job);
        return {
          next: Queue.take(messages).pipe(Effect.orElseSucceed(() => undefined)),
          send: (request) => Effect.sync(() => post(request)),
        };
      }),
    });
  }));
}
