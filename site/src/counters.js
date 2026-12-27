// Inlined by build.mjs on both pages. One beacon per visible navigation.
// D1 owns the one-minute view cooldown and the daily, site-wide visit count.
(function () {
  "use strict";
  if (location.protocol !== "https:" && location.protocol !== "http:") return;
  const path = document.currentScript.dataset.page;
  const stats = document.getElementById("siteStats");
  let reported = false;

  async function read(url, options) {
    try {
      const response = await fetch(url, { credentials: "omit", ...options });
      if (response.ok) return await response.json();
    } catch { /* Counters are optional. Keep the rest of the page working. */ }
    return null;
  }

  function show(id, value, singular) {
    if (!stats || !Number.isSafeInteger(value) || value < 0) return;
    document.getElementById(id + "Count").textContent = value.toLocaleString();
    document.getElementById(id + "Label").textContent = singular + (value === 1 ? "" : "s");
    document.getElementById(id + "Badge").hidden = false;
    document.getElementById(id + "Details").hidden = false;
    stats.hidden = false;
  }

  async function visit() {
    let data;
    if (!navigator.webdriver) {
      data = await read("/api/visits", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ path }),
        keepalive: true,
      });
    }
    if (!stats) return;
    // A blocked beacon should still leave the public total available.
    if (!Number.isSafeInteger(data?.uniqueVisitors)) data = await read("/api/visits");
    show("visitor", data?.uniqueVisitors, "visit");
  }

  async function downloads() {
    const data = await read("/api/downloads");
    // A restored tab may already contain a verified count from an earlier load.
    if (!Number.isSafeInteger(data?.downloads) || data.downloads < 0) {
      document.getElementById("downloadStale").hidden = false;
      return;
    }
    document.getElementById("downloadStale").hidden = !data.stale;
    const updated = new Date(data.asOf);
    if (Number.isFinite(updated.getTime())) {
      const date = updated.toLocaleString(undefined, { dateStyle: "medium", timeStyle: "short" });
      document.getElementById("downloadDate").textContent = "Last checked " + date + ".";
    }
    show("download", data.downloads, "GitHub download");
  }

  function report() {
    if (reported || document.prerendering || document.visibilityState !== "visible") return;
    reported = true;
    void visit();
    if (stats) void downloads();
  }

  document.addEventListener("visibilitychange", report);
  document.addEventListener("prerenderingchange", report);
  window.addEventListener("pageshow", event => {
    if (event.persisted) reported = false;
    report();
  });
  report();
})();
