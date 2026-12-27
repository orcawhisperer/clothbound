import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import { setImmediate } from "node:timers/promises";
import { runInNewContext } from "node:vm";

const script = readFileSync(new URL("../src/counters.js", import.meta.url), "utf8");
const downloads = { downloads: 9, stale: false, asOf: "2026-01-01T00:00:00Z" };

function page({ path = "/", visible = true, prerender = false, automated = false, reply } = {}) {
  const requests = [];
  const elements = {};
  const window = new EventTarget();
  const document = Object.assign(new EventTarget(), {
    currentScript: { dataset: { page: path } },
    visibilityState: visible ? "visible" : "hidden",
    prerendering: prerender,
    getElementById(id) {
      if (path === "/prototype") return null;
      return elements[id] ??= { hidden: true };
    },
  });
  const fetch = async (url, options) => {
    requests.push({ url, ...options });
    if (reply) return reply(url, options);
    return Response.json(url === "/api/visits" ? { uniqueVisitors: 1 } : downloads);
  };
  runInNewContext(script, {
    document, window, navigator: { webdriver: automated }, location: { protocol: "https:" }, fetch,
  });
  const visibility = state => {
    document.visibilityState = state;
    document.dispatchEvent(new Event("visibilitychange"));
  };
  const pageshow = persisted => window.dispatchEvent(Object.assign(new Event("pageshow"), { persisted }));
  return { document, requests, elements, visibility, pageshow };
}

for (const path of ["/", "/prototype"]) {
  test(path + " reports visible navigations and back/forward restores, never a tab switch", async () => {
    const { document, requests, visibility, pageshow } = page({ path, visible: false, prerender: true });
    pageshow(false);
    visibility("visible");
    assert.equal(requests.length, 0);
    visibility("hidden");
    document.prerendering = false;
    document.dispatchEvent(new Event("prerenderingchange"));
    assert.equal(requests.length, 0);
    visibility("visible");
    pageshow(false);
    visibility("hidden");
    visibility("visible");
    await setImmediate();
    assert.equal(requests.filter(r => r.method === "POST").length, 1);
    pageshow(true);
    await setImmediate();
    const visits = requests.filter(r => r.url === "/api/visits");
    assert.equal(visits.length, 2);
    for (const request of visits) {
      assert.equal(request.method, "POST");
      assert.deepEqual(JSON.parse(request.body), { path });
      assert.equal(request.keepalive, true);
    }
    assert.equal(requests.length, path === "/" ? 4 : 2);
    assert.ok(requests.every(r => r.credentials === "omit"));
  });
}

test("automation reads the homepage without writing and skips the prototype beacon", async () => {
  const home = page({ automated: true });
  const prototype = page({ path: "/prototype", automated: true });
  await setImmediate();
  assert.ok(home.requests.every(r => !r.method || r.method === "GET"));
  assert.equal(prototype.requests.length, 0);
  assert.equal(home.elements.visitorLabel.textContent, "visit");
  assert.equal(home.elements.downloadLabel.textContent, "GitHub downloads");
  assert.equal(home.elements.downloadStale.hidden, true);
});

test("when downloads fail, the visit badge still works, including after a blocked beacon", async () => {
  const { elements, requests } = page({ reply(url, options) {
    if (options.method === "POST") throw new Error("blocked");
    if (url === "/api/downloads") return new Response(null, { status: 503 });
    return Response.json({ uniqueVisitors: 19 });
  } });
  await setImmediate();
  assert.equal(requests.length, 3);
  assert.equal(elements.siteStats.hidden, false);
  assert.equal(elements.visitorCount.textContent, "19");
  assert.equal(elements.visitorLabel.textContent, "visits");
  assert.equal(elements.downloadCount, undefined);
});

test("a stale but verified download count can stand alone, with its age visible", async () => {
  const { elements } = page({ reply(url) {
    if (url === "/api/visits") return new Response(null, { status: 503 });
    return Response.json({ ...downloads, downloads: 1, stale: true });
  } });
  await setImmediate();
  assert.equal(elements.visitorCount, undefined);
  assert.equal(elements.downloadCount.textContent, "1");
  assert.equal(elements.downloadLabel.textContent, "GitHub download");
  assert.equal(elements.downloadStale.hidden, false);
  assert.match(elements.downloadDate.textContent, /Last checked/);
});

test("unavailable or invalid totals leave the footer quiet", async () => {
  const { elements } = page({ reply: () => Response.json({ uniqueVisitors: null, downloads: -1 }) });
  await setImmediate();
  assert.equal(elements.siteStats.hidden, true);
});

test("a restored page identifies its last good download count if refresh fails", async () => {
  let offline = false;
  const { elements, pageshow } = page({ reply(url) {
    if (url === "/api/visits") return Response.json({ uniqueVisitors: 3 });
    return offline ? new Response(null, { status: 503 }) : Response.json(downloads);
  } });
  await setImmediate();
  assert.equal(elements.downloadStale.hidden, true);
  const date = elements.downloadDate.textContent;
  offline = true;
  pageshow(true);
  await setImmediate();
  assert.equal(elements.downloadStale.hidden, false);
  assert.equal(elements.downloadDate.textContent, date);
  assert.equal(elements.downloadCount.textContent, "9");
});
