import * as Config from "effect/Config";
import * as Effect from "effect/Effect";
import * as Redacted from "effect/Redacted";
import * as Schema from "effect/Schema";
import { Network } from "./network.ts";
import { Processes } from "./processes.ts";

/** Why there's no answer, in words that are safe to show. */
export class AssistantError extends Schema.TaggedError<AssistantError>()("AssistantError", { message: Schema.String }) {}

const fail = (message: string) => new AssistantError({ message });

export interface ProviderCommand {
  readonly argv: ReadonlyArray<string>;
  readonly cwd?: string | undefined;
  readonly prompt: string;
  /** Seconds until the provider is stopped. */
  readonly seconds: number;
}

/** Runs a command line provider the way the app does for Ask AI. */
export const runProvider = Effect.fn("Assistant.runProvider")(function* ({ argv: [program = "", ...args], cwd, prompt, seconds }: ProviderCommand) {
  const processes = yield* Processes;
  const silent = "The AI provider didn’t answer. Check it in Settings.";
  const { code, output } = yield* processes.run(program, args, {
    ...(cwd === undefined ? {} : { cwd }), input: prompt, output: true, limit: 1048576, timeout: seconds * 1000, signal: "SIGKILL",
  }).pipe(Effect.mapError(({ reason }) =>
    fail(reason === "too-much-output" ? silent : "Couldn’t start the AI provider. Check it in Settings.")));
  const text = output.trim();
  return code === 0 && text ? text : yield* fail(silent);
});

const maybe = <S extends Schema.Constraint>(schema: S) => Schema.optionalKey(Schema.NullishOr(schema));
const Part = Schema.Struct({ text: maybe(Schema.String) });

/** What Ollama, Anthropic and OpenAI answer with. Each one fills in its own field. */
const Answer = Schema.fromJsonString(Schema.Struct({
  response: maybe(Schema.String),
  content: maybe(Schema.Array(Part)),
  output: maybe(Schema.Array(Schema.Struct({ content: maybe(Schema.Array(Part)) }))),
}));

const setting = (name: string, fallback = "") => Config.String(name).pipe(
  Config.withDefault(fallback), Config.map((value) => value || fallback), Effect.orElseSucceed(() => fallback),
);

const key = Effect.fnUntraced(function* (name: string) {
  const found = yield* Config.Redacted(name).pipe(Config.withDefault(Redacted.make("")), Effect.orElseSucceed(() => Redacted.make("")));
  return Redacted.value(found) ? found : yield* fail(`Set ${name} and relaunch Cuebar.`);
});

interface ProviderRequest {
  readonly url: string;
  readonly headers: Readonly<Record<string, string>>;
  readonly body: object;
}

const requestTo = Effect.fnUntraced(function* (provider: unknown, prompt: string, tokens: number | undefined): Effect.fn.Return<ProviderRequest, AssistantError> {
  switch (provider) {
    case "ollama": {
      const model = yield* setting("CUEBAR_OLLAMA_MODEL", "llama3.2");
      if (/cloud/i.test(model)) return yield* fail("Choose a local Ollama model.");
      return {
        url: "http://127.0.0.1:11434/api/generate", headers: {},
        body: { model, prompt, stream: false, options: { num_predict: tokens ?? 768 } },
      };
    }
    case "openai": return {
      url: "https://api.openai.com/v1/responses",
      headers: { Authorization: `Bearer ${Redacted.value(yield* key("CUEBAR_OPENAI_KEY"))}` },
      body: { model: yield* setting("CUEBAR_OPENAI_MODEL", "gpt-4.1-mini"), input: prompt, store: false, max_output_tokens: tokens ?? 1024 },
    };
    case "anthropic": return {
      url: "https://api.anthropic.com/v1/messages",
      headers: { "x-api-key": Redacted.value(yield* key("CUEBAR_ANTHROPIC_KEY")), "anthropic-version": "2023-06-01" },
      body: {
        model: yield* setting("CUEBAR_ANTHROPIC_MODEL", "claude-sonnet-4-6"),
        messages: [{ role: "user", content: prompt }], max_tokens: tokens ?? 1024,
      },
    };
    default: return yield* fail("Unknown AI provider.");
  }
});

export interface Question {
  readonly provider?: unknown;
  readonly prompt?: unknown;
  /** The most characters a question can have. */
  readonly limit?: number;
  readonly tokens?: number;
  /** Seconds until the request is given up. */
  readonly seconds: number;
}

/** Asks Ollama, OpenAI or Anthropic. Errors never hold what the provider said, because that can include the question. */
export const ask = Effect.fn("Assistant.ask")(function* ({ provider, prompt, limit = 16000, tokens, seconds }: Question) {
  if (typeof prompt !== "string" || !prompt.trim() || prompt.length > limit) {
    return yield* fail(`Enter a question of up to ${limit.toLocaleString("en")} characters.`);
  }
  const { url, headers, body } = yield* requestTo(provider, prompt, tokens);
  const network = yield* Network;
  const unavailable = () => fail(provider === "ollama" ? "Start Ollama on port 11434 and install your local model."
    : "The request timed out or the service is unavailable.");
  const { status, answer } = yield* Effect.gen(function* () {
    const response = yield* network.request(url, {
      method: "POST", redirect: "error", headers: { "Content-Type": "application/json", ...headers }, body: JSON.stringify(body),
    });
    if (!response.ok) return { status: response.status, answer: undefined };
    const text = yield* Effect.tryPromise({ try: () => response.text(), catch: unavailable });
    return { status: response.status, answer: yield* Schema.decodeUnknownEffect(Answer)(text) };
  }).pipe(Effect.scoped, Effect.timeout(seconds * 1000), Effect.mapError(unavailable));
  if (!answer) return yield* fail(`Request failed (${status}). Check the selected model and credentials.`);
  const text = answer.response ?? answer.content?.map((part) => part.text).join("\n") ??
    answer.output?.flatMap((part) => part.content ?? []).map((part) => part.text).join("\n");
  return text ? text.slice(0, 48000) : yield* fail("No answer returned.");
});
