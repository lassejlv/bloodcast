import assert from "node:assert/strict";
import * as Context from "effect/Context";
import * as Effect from "effect/Effect";
import * as Layer from "effect/Layer";
import { makeBoundary } from "../src/boundary.ts";
import { Files } from "../src/files.ts";
import { Keyring, type RawEntry } from "../src/keyring.ts";
import { Network } from "../src/network.ts";
import { Processes } from "../src/processes.ts";
import { Releases, type Listing } from "../src/releases.ts";
import { store as requestStore } from "../src/store.ts";

// Runs what the host and the workers run, without their processes.

export type Services = Files | Keyring | Network | Processes;

/** Opens a credential by account and service. Tests give one that keeps them in memory. */
export type Connect = (account: string, service: string) => Partial<RawEntry>;

const unused = (): never => assert.fail("used a part of the keyring that this test doesn't have");
export const entryOf = (entry: Partial<RawEntry>): RawEntry => ({
  getPassword: unused, setPassword: unused, getSecret: unused, setSecret: unused, deleteCredential: unused, ...entry,
});
export const keyring = (connect: Connect) => Keyring.from((account, service) => entryOf(connect(account, service)));

const live = Effect.runSync(Effect.scoped(Layer.build(Layer.mergeAll(Files.layer, Network.layer, Processes.layer))));
/** The real services, but never the real keyring. */
export const services: Context.Context<Services> = Context.add(live, Keyring, keyring(() => { throw new Error("locked"); }));
export const boundary = makeBoundary(services);

/** Answers the way the host does: with what worked, or with why it didn't. */
export const outcome = <A extends object, E extends { readonly message: string }, R>(effect: Effect.Effect<A, E, R>) =>
  Effect.match(effect, { onSuccess: (result): A & { error?: string } => result, onFailure: ({ message }): { message?: string; error?: string } => ({ error: message }) });

const releasesLive = Effect.runSync(Effect.scoped(Layer.build(Releases.layer.pipe(Layer.provide(Layer.succeedContext(live))))));
const service = Context.get(releasesLive, Releases);
export const releases = {
  installed: (root: string) => Effect.runSync(service.installed(root)),
  install: (root: string, listing: Listing) => Effect.runPromise(outcome(service.install(root, listing))),
  update: (root: string, listing: Listing, quit: Effect.Effect<void> = Effect.void) => Effect.runPromise(outcome(service.update(root, listing, quit))),
  recover: (root: string) => Effect.runSync(service.recover(root)),
  uninstall: (root: string, id: string) => Effect.runSync(outcome(service.uninstall(root, id))),
};

export const store = (root: string, request: { readonly op: string; readonly id?: unknown }, bundled?: string) =>
  boundary.sync(requestStore(root, request, bundled));
