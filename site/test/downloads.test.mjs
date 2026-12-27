import assert from "node:assert/strict";
import test from "node:test";
import worker from "../src/worker.mjs";
import { runtime } from "./runtime.mjs";

const url = "https://clothbound.app/api/downloads";
const api = "https://api.github.com/repos/orcawhisperer/clothbound/releases";
const asset = (id, name, download_count) => ({ id, name, download_count, state: "uploaded" });
const stable = assets => ({ draft: false, prerelease: false, published_at: "2026-01-01T00:00:00Z", assets });
const next = { Link: '<' + api + '?per_page=100&page=2>; rel="next"' };

function fixture(t, github) {
  const store = new Map();
  const cache = {
    match: async key => store.get(key.url)?.clone(),
    put: async (key, response) => {
      assert.match(response.headers.get("cache-control"), /max-age=/);
      store.set(key.url, response.clone());
    },
  };
  const prior = globalThis.caches;
  globalThis.caches = { default: cache };
  t.after(() => {
    if (prior) globalThis.caches = prior;
    else delete globalThis.caches;
  });
  const mock = t.mock.method(globalThis, "fetch", github);
  const request = async (method = "GET") => {
    const queue = [];
    const response = await worker.fetch(new Request(url, { method }), {}, {
      waitUntil: p => queue.push(p),
    });
    await Promise.all(queue);
    return response;
  };
  return { request, calls: () => mock.mock.callCount(), cache };
}

test("stable release packages across pages, old names, no duplicate assets or credentials", async t => {
  const original = asset(1, "clothbound-0.7.1-1-x86_64.pkg.tar.zst", 12);
  const { request, calls } = fixture(t, async (input, init) => {
    const req = new Request(input, init);
    const endpoint = new URL(req.url);
    assert.equal(endpoint.origin + endpoint.pathname, api);
    assert.equal(endpoint.searchParams.get("per_page"), "100");
    assert.equal(req.headers.has("authorization"), false);
    assert.equal(req.headers.has("cookie"), false);
    assert.equal(req.headers.has("cf-connecting-ip"), false);
    assert.equal(req.redirect, "manual");
    assert.ok(req.headers.get("user-agent"));
    if (endpoint.searchParams.get("page") === "1") {
      return Response.json([
        stable([
          original, asset(2, "clothbound-0.7.1-x86_64.flatpak", 8),
          asset(3, "SHA256SUMS", 99), asset(4, "clothbound.flatpak.sig", 100),
          asset(5, "clothbound.tar.gz", 100), asset(6, "clothbound-debug-1.pkg.tar.zst", 100),
          asset(7, "clothbound.Debug.flatpak", 100), asset(8, "source.src.rpm", 100),
          { ...asset(9, "test.flatpak", 100), state: "starter" },
        ]),
        { ...stable([asset(10, "nightly.flatpak", 100)]), prerelease: true },
        { ...stable([asset(11, "draft.flatpak", 100)]), draft: true },
        { ...stable([asset(12, "pending.flatpak", 100)]), published_at: null },
      ], { headers: next });
    }
    assert.equal(endpoint.searchParams.get("page"), "2");
    return Response.json([stable([original, asset(13, "clothbound.flatpak", 3),
      asset(14, "clothbound-0.4.0-1-x86_64.pkg.tar.xz", 5)])]);
  });
  assert.equal((await request("POST")).status, 405);
  const response = await request();
  assert.equal(response.status, 200);
  const data = await response.json();
  assert.equal(data.downloads, 28);
  assert.equal(data.stale, false);
  assert.ok(Number.isFinite(Date.parse(data.asOf)));
  assert.deepEqual(await (await request()).json(), data);
  assert.equal(calls(), 2);
});

test("a failed later page keeps the last full result, backs off and recovers", async t => {
  let now = Date.parse("2026-02-01T00:00:00Z");
  const hour = 3_600_000;
  t.mock.method(Date, "now", () => now);
  let state = "fresh";
  const { request, calls } = fixture(t, async input => {
    if (state === "error" && String(input).includes("page=2")) return new Response(null, { status: 429 });
    return Response.json([stable([asset(1, "reader.flatpak", state === "fresh" ? 70 : 74)])],
      state === "error" ? { headers: next } : {});
  });
  const first = await (await request()).json();
  assert.equal(first.downloads, 70);
  now += 7 * hour;
  state = "error";
  const stale = await (await request()).json();
  assert.deepEqual(stale, { ...first, stale: true });
  assert.deepEqual(await (await request()).json(), stale);
  assert.equal(calls(), 3);
  state = "ok";
  now += 2 * hour;
  const recovered = await (await request()).json();
  assert.equal(recovered.downloads, 74);
  assert.equal(recovered.stale, false);
  assert.equal(calls(), 4);
  now += 8 * 24 * hour;
  state = "error";
  assert.equal((await request()).status, 503);
});

test("a cold outage, malformed counts and empty listings never manufacture a zero", async t => {
  let now = Date.now();
  t.mock.method(Date, "now", () => now);
  const responses = [
    () => new Response("unavailable", { status: 403 }),
    () => { throw new Error("timeout"); },
    () => Response.json([stable([asset(2, "reader.flatpak", null)])]),
    () => Response.json([]),
    () => Response.json([stable([asset(2, "reader.flatpak", 21)]), {}]),
    () => new Response(null, { status: 302, headers: { Location: "https://example.org/" } }),
    () => new Response("[]", { headers: { "Content-Length": "5000000" } }),
    () => Response.json([stable([asset(2, "reader.flatpak", 0)])]),
  ];
  const { request, calls } = fixture(t, async () => responses.shift()());
  const failureCount = responses.length - 1;
  for (let i = 1; i <= failureCount; i++) {
    const r = await request();
    assert.equal(r.status, 503);
    assert.equal((await r.json()).downloads, undefined);
    assert.equal((await request()).status, 503);
    assert.equal(calls(), i);
    now += 2 * 3_600_000;
  }
  assert.equal((await (await request()).json()).downloads, 0);
});

test("a cache outage cannot discard a valid release response", async t => {
  const { request, cache } = fixture(t, async () => Response.json([stable([asset(1, "reader.flatpak", 7)])]));
  cache.match = cache.put = async () => { throw new Error("cache unavailable"); };
  assert.equal((await (await request()).json()).downloads, 7);
});

test("workerd fetches the public list and reuses the Cache API entry across hosts", async t => {
  const seen = [];
  const mf = runtime(t, async request => {
    seen.push(request.url);
    return Response.json([stable([asset(11, "clothbound.flatpak", 23)])]);
  });
  const first = await mf.dispatchFetch(url);
  assert.equal(first.status, 200);
  const data = await first.json();
  assert.equal(data.downloads, 23);
  const cache = (await mf.getCaches()).default;
  // cache.put is scheduled via waitUntil, so allow it to finish before the next request.
  for (let attempt = 0; attempt < 50; attempt++) {
    if (await cache.match("https://clothbound.app/_stats/github-downloads-v1")) break;
    await new Promise(resolve => setTimeout(resolve, 10));
  }
  const again = await mf.dispatchFetch("https://www.clothbound.app/api/downloads");
  assert.deepEqual(await again.json(), data);
  assert.deepEqual(seen, [api + "?per_page=100&page=1"]);
});
