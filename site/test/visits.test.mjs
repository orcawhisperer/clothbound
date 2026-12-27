import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import { runtime, salt } from "./runtime.mjs";
import worker from "../src/worker.mjs";

const migration = readFileSync(new URL("../migrations/0001_visitor_stats.sql", import.meta.url), "utf8");
const origin = "https://clothbound.app";

function visit(path = "/", overrides = {}) {
  return new Request(origin + "/api/visits", {
    method: "POST",
    headers: {
      Origin: origin,
      "Content-Type": "application/json",
      "User-Agent": "Mozilla/5.0 (X11; Linux) Chrome/133.0",
      "CF-Connecting-IP": "192.0.2.12",
      ...overrides,
    },
    body: JSON.stringify({ path }),
  });
}

// Use the same workerd/D1 runtime as site/dev.mjs with fresh, temporary storage.
async function fixture(t) {
  const mf = runtime(t);
  const db = await mf.getD1Database("DB");
  const statements = migration.replace(/^--.*$/gm, "").split(";").map(s => s.trim()).filter(Boolean);
  await db.batch(statements.map(s => db.prepare(s)));

  const env = { DB: db, VISITOR_HASH_SALT: salt };
  const post = (path, headers) => worker.fetch(visit(path, headers), env);
  const rows = async sql => (await db.prepare(sql).all()).results;
  const totals = () => rows("SELECT unique_visitors, page_views FROM site_totals");
  return { db, env, post, rows, totals, mf };
}

test("a failed total update rolls back all markers and the retry counts once", async t => {
  const { db, post, rows, totals } = await fixture(t);
  await db.prepare("UPDATE site_totals SET unique_visitors=87, page_views=142").run();
  await db.prepare("CREATE TRIGGER fail_total BEFORE UPDATE ON site_totals BEGIN SELECT RAISE(ABORT,'test failure'); END").run();
  t.mock.method(console, "error", () => {});
  assert.equal((await post()).status, 503);
  assert.deepEqual(await rows("SELECT * FROM daily_visitors"), []);
  assert.deepEqual(await rows("SELECT * FROM daily_site_stats"), []);
  assert.deepEqual(await rows("SELECT * FROM daily_page_stats"), []);
  assert.deepEqual(await totals(), [{ unique_visitors: 87, page_views: 142 }]);
  await db.prepare("DROP TRIGGER fail_total").run();
  assert.deepEqual(await (await post()).json(), { uniqueVisitors: 88, counted: true });
  assert.deepEqual(await (await post()).json(), { uniqueVisitors: 88, counted: false });
  assert.deepEqual(await totals(), [{ unique_visitors: 88, page_views: 143 }]);
});

test("a failed final page marker rolls back the earlier site marker and all totals", async t => {
  const { db, post, rows, totals } = await fixture(t);
  t.mock.method(console, "error", () => {});
  await db.prepare(`CREATE TRIGGER fail_marker BEFORE INSERT ON daily_visitors
                    WHEN NEW.path = '/' BEGIN SELECT RAISE(ABORT,'test failure'); END`).run();
  assert.equal((await post()).status, 503);
  for (const table of ["daily_visitors", "daily_site_stats", "daily_page_stats"]) {
    assert.deepEqual(await rows("SELECT * FROM " + table), []);
  }
  assert.deepEqual(await totals(), [{ unique_visitors: 0, page_views: 0 }]);
  await db.prepare("DROP TRIGGER fail_marker").run();
  assert.deepEqual(await (await post()).json(), { uniqueVisitors: 1, counted: true });
  assert.deepEqual(await totals(), [{ unique_visitors: 1, page_views: 1 }]);
});

test("a missing site total cannot be reported as zero or consume the next visit", async t => {
  const { db, env, post, rows } = await fixture(t);
  t.mock.method(console, "error", () => {});
  await db.prepare("DELETE FROM site_totals").run();
  assert.equal((await post()).status, 503);
  assert.equal((await worker.fetch(new Request(origin + "/api/visits"), env)).status, 503);
  for (const table of ["daily_visitors", "daily_site_stats", "daily_page_stats"]) {
    assert.deepEqual(await rows("SELECT * FROM " + table), []);
  }
  await db.prepare("INSERT INTO site_totals (id, unique_visitors) VALUES (1, 87)").run();
  assert.deepEqual(await (await post()).json(), { uniqueVisitors: 88, counted: true });
});

test("cooldown starts at a committed view, including after a late batch failure", async t => {
  const { db, post, rows, totals } = await fixture(t);
  let now = Date.parse("2026-04-10T12:00:00Z");
  t.mock.method(Date, "now", () => now);
  t.mock.method(console, "error", () => {});
  await post();
  now += 59000;
  await post("/index.html");
  assert.deepEqual(await totals(), [{ unique_visitors: 1, page_views: 1 }]);
  now += 1000;
  await db.prepare("CREATE TRIGGER fail_page BEFORE UPDATE ON daily_page_stats BEGIN SELECT RAISE(ABORT,'test failure'); END").run();
  assert.equal((await post()).status, 503);
  assert.deepEqual(await totals(), [{ unique_visitors: 1, page_views: 1 }]);
  assert.deepEqual(await rows("SELECT page_views FROM daily_site_stats"), [{ page_views: 1 }]);
  await db.prepare("DROP TRIGGER fail_page").run();
  assert.deepEqual(await (await post()).json(), { uniqueVisitors: 1, counted: false });
  assert.deepEqual(await totals(), [{ unique_visitors: 1, page_views: 2 }]);
  assert.deepEqual(await rows("SELECT page_views FROM daily_page_stats"), [{ page_views: 2 }]);
});

test("concurrent first arrivals and eligible repeats share one site count and one view per page", async t => {
  const { post, rows, totals } = await fixture(t);
  let now = Date.parse("2026-04-10T13:00:00Z");
  t.mock.method(Date, "now", () => now);
  const burst = async () => {
    const replies = await Promise.all(Array.from({ length: 16 }, async (_, i) => {
      const response = await post(i % 2 ? "/" : "/prototype/?theme=dusk");
      assert.equal(response.status, 200);
      return response.json();
    }));
    return replies.filter(reply => reply.counted).length;
  };
  assert.equal(await burst(), 1);
  assert.deepEqual(await totals(), [{ unique_visitors: 1, page_views: 2 }]);
  now += 60000;
  assert.equal(await burst(), 0);
  assert.deepEqual(await totals(), [{ unique_visitors: 1, page_views: 4 }]);
  assert.deepEqual(await rows("SELECT * FROM daily_site_stats"), [
    { day: "2026-04-10", unique_visitors: 1, page_views: 4 },
  ]);
  assert.deepEqual(await rows("SELECT path, unique_visitors, page_views FROM daily_page_stats ORDER BY path"), [
    { path: "/", unique_visitors: 1, page_views: 2 },
    { path: "/prototype", unique_visitors: 1, page_views: 2 },
  ]);
  assert.equal((await rows("SELECT * FROM daily_visitors")).length, 3);
});

test("coarse browser families, site-wide deduplication, UTC rollover and retention", async t => {
  const { post, env, rows, totals } = await fixture(t);
  let now = Date.parse("2020-01-01T23:59:59Z");
  t.mock.method(Date, "now", () => now);
  await post("/");
  await post("/prototype.html", { "User-Agent": "Mozilla/5.0 Chrome/999.0" });
  await post("/", { "User-Agent": "Mozilla/5.0 Firefox/128.0" });
  now += 1000;
  await post("/");
  assert.deepEqual(await totals(), [{ unique_visitors: 3, page_views: 4 }]);
  assert.deepEqual(await rows("SELECT * FROM daily_site_stats ORDER BY day"), [
    { day: "2020-01-01", unique_visitors: 2, page_views: 3 },
    { day: "2020-01-02", unique_visitors: 1, page_views: 1 },
  ]);
  const hashes = await rows("SELECT DISTINCT visitor_hash FROM daily_visitors");
  assert.equal(hashes.length, 3);
  for (const row of hashes) assert.match(row.visitor_hash, /^[a-f0-9]{32}$/);
  const pending = [];
  await worker.scheduled({}, env, { waitUntil: p => pending.push(p) });
  await Promise.all(pending);
  assert.deepEqual(await rows("SELECT * FROM daily_visitors"), []);
  assert.deepEqual(await totals(), [{ unique_visitors: 3, page_views: 4 }]);
});

test("workerd serves the legacy API and enforces the same transaction under simultaneous arrivals", async t => {
  const { mf, totals } = await fixture(t);
  const replies = await Promise.all(Array.from({ length: 8 }, async () => {
    const request = visit();
    const response = await mf.dispatchFetch(request.url, {
      method: request.method, headers: Object.fromEntries(request.headers), body: await request.text(),
    });
    assert.equal(response.status, 200);
    return response.json();
  }));
  assert.equal(replies.filter(r => r.counted).length, 1);
  assert.deepEqual(await totals(), [{ unique_visitors: 1, page_views: 1 }]);
  const get = await mf.dispatchFetch(origin + "/api/visits");
  assert.deepEqual(await get.json(), { uniqueVisitors: 1 });
  assert.deepEqual(await totals(), [{ unique_visitors: 1, page_views: 1 }]);
});

test("bot, preview, speculative and cross-origin requests never reach the database", async () => {
  const env = { VISITOR_HASH_SALT: salt, get DB() { assert.fail("unexpected D1 access"); } };
  for (const headers of [
    { "User-Agent": "Mozilla/5.0 (compatible; Googlebot/2.1)" },
    { "User-Agent": "Mozilla/5.0 (compatible; bingbot/2.0)" },
    { "User-Agent": "Mozilla/5.0 Chrome/122.0 HeadlessChrome/122.0" },
    { "User-Agent": "Mozilla/5.0 (compatible; MySpecialCrawler/2.1)" },
    { "Sec-Purpose": "prefetch;prerender" },
    { "Purpose": "preview", "Sec-Purpose": "other" },
    { "X-Moz": "prefetch" },
    { Origin: "" },
  ]) {
    const response = await worker.fetch(visit("/", headers), env);
    assert.equal(response.status, 200, JSON.stringify(headers));
    assert.deepEqual(await response.json(), { counted: false });
  }
  const bot = visit();
  Object.defineProperty(bot, "cf", { value: { botManagement: { verifiedBot: true } } });
  assert.deepEqual(await (await worker.fetch(bot, env)).json(), { counted: false });
  assert.equal((await worker.fetch(visit("/", { Origin: "https://example.org" }), env)).status, 403);
  assert.equal((await worker.fetch(visit("/", { "Sec-Fetch-Site": "cross-site" }), env)).status, 403);
  assert.equal((await worker.fetch(visit("/unknown"), env)).status, 400);
  assert.equal((await worker.fetch(visit("/" + "a".repeat(550)), env)).status, 400);
});
