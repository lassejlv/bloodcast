import { spawn, type ChildProcess } from "node:child_process";
import * as Context from "effect/Context";
import * as Effect from "effect/Effect";
import * as Layer from "effect/Layer";
import * as Schema from "effect/Schema";

export class ProcessError extends Schema.TaggedError<ProcessError>()("ProcessError", {
  program: Schema.String,
  /** "refused" is a program the system wouldn't even try to start, and "broken" one that stopped working on the way. */
  reason: Schema.Literals(["missing", "refused", "broken", "too-much-output", "timeout"]),
  cause: Schema.optionalKey(Schema.Defect()),
}) {}

export interface RunOptions {
  /** Milliseconds until the program is stopped. */
  readonly timeout: number;
  readonly cwd?: string;
  /** Goes through stdin, which keeps it out of the process list. */
  readonly input?: string | Uint8Array;
  /** Collects what the program prints. */
  readonly output?: boolean;
  readonly errors?: boolean;
  /** The most characters to collect. */
  readonly limit?: number;
  /** How to stop the program early. */
  readonly signal?: NodeJS.Signals;
}

export interface Finished {
  readonly code: number | null;
  readonly output: string;
  readonly errors: string;
  /** The program stopped reading before it had all of the input. */
  readonly cutShort: boolean;
}

/** Programs of the system, such as the clipboard tools, Tesseract and command line AI providers. */
export class Processes extends Context.Service<Processes, {
  /** Runs a program to its end. Interrupting this stops the program. */
  readonly run: (program: string, args: ReadonlyArray<string>, options: RunOptions) => Effect.Effect<Finished, ProcessError>;
}>()("@cuebar/Processes") {
  static readonly layer = Layer.sync(Processes, () => Processes.of({
    run: (program, args, options) => {
      const fail = (reason: ProcessError["reason"], cause?: unknown) => new ProcessError({ program, reason, cause });
      const { input, limit = Infinity, signal = "SIGTERM" } = options;
      return Effect.callback<Finished, ProcessError>((resume) => {
        let child: ChildProcess;
        // Windows reports a file it can't run right away instead of through the error event.
        try {
          child = spawn(program, args, {
            cwd: options.cwd, windowsHide: true,
            stdio: [input === undefined ? "ignore" : "pipe", options.output ? "pipe" : "ignore", options.errors ? "pipe" : "ignore"],
          });
        } catch (error) {
          return resume(Effect.fail(fail("refused", error)));
        }
        const text = { output: "", errors: "" };
        let cutShort = false;
        for (const [name, stream] of [["output", child.stdout], ["errors", child.stderr]] as const) {
          stream?.setEncoding("utf8").on("data", (data: string) => {
            text[name] += data;
            if (text[name].length <= limit) return;
            child.kill(signal);
            resume(Effect.fail(fail("too-much-output")));
          });
        }
        child.on("error", (error) => resume(Effect.fail(fail("code" in error && error.code === "ENOENT" ? "missing" : "broken", error))));
        child.on("close", (code) => resume(Effect.succeed({ code, ...text, cutShort })));
        child.stdin?.on("error", () => { cutShort = true; }).end(input);
        return Effect.sync(() => { child.kill(signal); });
      }).pipe(Effect.timeoutOrElse({ duration: options.timeout, orElse: () => Effect.fail(fail("timeout")) }));
    },
  }));
}
