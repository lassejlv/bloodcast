import * as Context from "effect/Context";
import * as Effect from "effect/Effect";
import * as Layer from "effect/Layer";
import * as Schema from "effect/Schema";
import type * as Scope from "effect/Scope";

export class NetworkError extends Schema.TaggedError<NetworkError>()("NetworkError", {
  reason: Schema.Literals(["unreachable", "status", "too-large", "unreadable"]),
  cause: Schema.optionalKey(Schema.Defect()),
}) {}

/**
 * Requests to the Store, AI providers and sign-in services. This is a thin layer over `fetch` and not Effect's
 * HttpClient, because every caller depends on `redirect: "error"`, and reads the body itself to stop at a size limit.
 */
export class Network extends Context.Service<Network, {
  /** Closing the scope stops the request, and the body when it isn't read to the end. */
  readonly request: (url: string | URL, init?: RequestInit) => Effect.Effect<Response, NetworkError, Scope.Scope>;
}>()("@cuebar/Network") {
  static readonly from = (send: (url: string | URL, init: RequestInit) => Response | Promise<Response>) => Network.of({
    request: Effect.fn("Network.request")(function* (url, init) {
      const signal = yield* Effect.abortSignal;
      return yield* Effect.tryPromise({
        try: async () => send(url, { ...init, signal }),
        catch: (cause) => new NetworkError({ reason: "unreachable", cause }),
      });
    }),
  });

  static readonly layer = Layer.sync(Network, () => Network.from((url, init) => fetch(url, init)));
}

/** Reads a body, and gives up once it is larger than the limit. */
export const readBody = Effect.fn("Network.readBody")(function* (response: Response, limit: number) {
  const { body } = response;
  if (!body) return yield* new NetworkError({ reason: "unreadable" });
  if (Number(response.headers.get("content-length")) > limit) return yield* new NetworkError({ reason: "too-large" });
  const found = yield* Effect.tryPromise({
    try: async () => {
      const chunks: Uint8Array[] = [];
      let size = 0;
      for await (const chunk of body) {
        size += chunk.length;
        if (size > limit) return undefined;
        chunks.push(chunk);
      }
      return Buffer.concat(chunks, size);
    },
    catch: (cause) => new NetworkError({ reason: "unreadable", cause }),
  });
  return found ?? (yield* new NetworkError({ reason: "too-large" }));
});
