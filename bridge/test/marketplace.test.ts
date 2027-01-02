import test, { type TestContext } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import * as Effect from "effect/Effect";
import * as Exit from "effect/Exit";
import * as Scope from "effect/Scope";
import { type SearchRequest, type ChangeRequest, listing, marketplace } from "../src/marketplace.ts";
import { Network } from "../src/network.ts";
import { ReleaseError, Releases } from "../src/releases.ts";
import type { Reply } from "./bridge.ts";
import { boundary } from "./effects.ts";

type Send = (url: string | URL, options: RequestInit) => Response | Promise<Response>;

const entry = {
  name: "test-extension", title: "Test Extension", author: { name: "Some Author", handle: "example" },
  categories: ["Productivity"], platforms: ["macOS"], status: "active", access: "public",
  download_url: "https://extensions.raycast-releases.com/test?verify=private",
  download_count: 152300, commit_sha: "a".repeat(40),
  commands: [{ mode: "view", title: "View" }, { mode: "no-view", title: "Run" }, { mode: "menu-bar", title: "Widget" }],
};

function fixture(t: TestContext, send: Send) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "market-"));
  t.after(() => fs.rmSync(root, { recursive: true, force: true }));
  const events: Reply[] = [], changes: (string | undefined)[] = [];
  const releases = Releases.of({
    installed: () => Effect.succeed([]),
    install: (_root, e) => Effect.sync(() => { changes.push(e.name); return { message: "Installed" }; }),
    uninstall: () => Effect.fail(new ReleaseError({ message: "Not managed" })),
  });
  const scope = Scope.makeUnsafe();
  const made = boundary.sync(marketplace(root, root, value => Effect.sync(() => { events.push(value); })).pipe(
    Scope.provide(scope), Effect.provideService(Releases, releases), Effect.provideService(Network, Network.from(send)),
  ));
  const market = {
    search: (request: SearchRequest) => boundary.promise(made.search(request)),
    change: (request: ChangeRequest) => boundary.promise(made.change(request)),
  };
  t.after(() => boundary.promise(Scope.close(scope, Exit.void)));
  return { market, events, changes, root };
}

test("public metadata includes real categories and counts, never the signed archive URL", () => {
  const item = listing(entry);
  assert.ok(item);
  assert.equal(item.storeUrl, "https://www.raycast.com/example/test-extension");
  assert.equal(item.downloads, "152.3K");
  assert.deepEqual(item.commands, ["View", "Run"]);
  assert.deepEqual(item.categories, ["Productivity"]);
  assert.ok(!JSON.stringify(item).includes("verify="));
  for (const invalid of [{ access: "private" }, { status: "disabled" }, { kill_listed_at: 1 }, { name: "../test" }]) {
    assert.equal(listing({ ...entry, ...invalid }), undefined);
  }
});

test("search is debounced, percent encoded, and preserves Raycast's relevance order", async (t) => {
  const calls: [URL, RequestInit["redirect"]][] = [];
  const { market, events } = fixture(t, async (url, opts) => {
    calls.push([new URL(url), opts.redirect]);
    return Response.json({ data: [entry, { ...entry, name: "second", title: "A second result" }] });
  });
  await Promise.all([
    market.search({ query: "ab", seq: 1 }),
    market.search({ query: "æøå & GitHub", seq: 2 }),
  ]);
  assert.equal(calls.length, 1);
  assert.equal(calls[0]?.[0].origin, "https://backend.raycast.com");
  assert.equal(calls[0]?.[0].pathname, "/api/v1/store_listings/search");
  assert.equal(calls[0]?.[0].searchParams.get("q"), "æøå & GitHub");
  assert.equal(calls[0]?.[1], "error");
  assert.deepEqual(events[0]?.items.map((item: Reply) => item.id), ["test-extension", "second"]);
  assert.equal(events[0]?.seq, 2);
});

test("loading another page starts immediately and ignores a superseded response", async t => {
  const pages: (string | null)[] = [];
  let resolvePage = (_: Response) => {};
  const { market, events } = fixture(t, url => {
    pages.push(new URL(url).searchParams.get("page"));
    if (pages.length === 1) return new Promise<Response>(resolve => { resolvePage = resolve; });
    return Response.json({ data: [] });
  });
  const pending = market.search({ query: "git", seq: 2, page: 2 });
  assert.deepEqual(pages, ["2"]);
  await market.search({ query: "", seq: 3 });
  resolvePage(Response.json({ data: [entry] }));
  await pending;
  assert.deepEqual(events.map(event => event.seq), [3]);
});

test("only a current listing and the same publisher can be installed", async t => {
  const { market, events, changes } = fixture(t, async () => Response.json({ data: [entry] }));
  await market.search({ seq: 10, query: "" });
  assert.deepEqual(changes, []);
  const request = { op: "remote-install" as const, id: entry.name, owner: events[0]?.items[0].storeUrl };
  await market.change({ ...request, owner: "https://www.raycast.com/other/test-extension" });
  assert.ok(events.at(-1)?.error);
  assert.deepEqual(changes, []);
  await market.change(request);
  assert.deepEqual(changes, [entry.name]);
  assert.equal(events.at(-1)?.installed, true);
});

test("only allowlisted artwork is fetched and the cache works without a second download", async t => {
  let fetched = 0;
  const { market, events } = fixture(t, async url => {
    if (url instanceof URL) return Response.json({ data: [{
      ...entry, icons: { light: "https://files.raycast.com/example" },
      author: { ...entry.author, avatar: "https://untrusted.example/image.png" },
    }] });
    assert.equal(url, "https://files.raycast.com/example");
    fetched++;
    return new Response(Buffer.from("fixture"), { headers: { "content-type": "image/png" } });
  });
  await market.search({ seq: 1, query: "" });
  const image = events.at(-1)?.items[0];
  assert.equal(image.avatar, "");
  assert.ok(fs.existsSync(image.icon));
  await market.search({ seq: 2, query: "" });
  assert.equal(fetched, 1);
  assert.equal(events.at(-1)?.items[0].icon, image.icon);
});

test("an upstream outage offers local extensions without returning raw errors", async t => {
  const { market, events } = fixture(t, async () => { throw Error("hidden"); });
  await market.search({ query: "", seq: 3 });
  assert.match(events[0]?.error, /local extensions/);
  assert.doesNotMatch(events[0]?.error, /hidden/);
});
