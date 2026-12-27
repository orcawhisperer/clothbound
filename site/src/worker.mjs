/**
 * clothbound.app first-party visit and GitHub download counters.
 *
 * - Static site files are served directly from Cloudflare Workers Static Assets.
 * - Only unmatched routes (such as /api/visits and /api/downloads) invoke this Worker.
 * - Zero cookies, zero raw IP storage: daily visitor deduplication uses an
 *   ephemeral HMAC-SHA256(VISITOR_HASH_SALT, "v2|YYYY-MM-DD|ip|browserFamily")
 *   truncated to 128 bits, and rows older than 3 days are deterministically
 *   pruned by the daily Cron Trigger (`scheduled()`).
 */

const PRODUCTION_HOSTS = new Set(["clothbound.app", "www.clothbound.app"]);
const PRODUCTION_ORIGINS = new Set([
  "https://clothbound.app",
  "https://www.clothbound.app",
]);
const ALLOWED_PATHS = new Map([
  ["", "/"],
  ["/", "/"],
  ["/index.html", "/"],
  ["/prototype", "/prototype"],
  ["/prototype/", "/prototype"],
  ["/prototype.html", "/prototype"],
]);

const VIEW_COOLDOWN_SECONDS = 60;
const MAX_BODY_BYTES = 512;
const VISITS_CACHE_TTL_SECONDS = 30;
const VISITS_CACHE_KEY_URL = "https://clothbound.app/api/visits";

const BOT_UA_PATTERN =
  /\b(bot|crawl|crawler|spider|slurp|mediapartners|bingpreview|duckduck|yandex|baiduspider|sogou|exabot|facebot|facebookexternalhit|ia_archiver|archive\.org_bot|applebot|semrush|ahrefs|mj12bot|dotbot|petalbot|bytespider|gptbot|claudebot|anthropic-ai|oai-searchbot|perplexitybot|ccbot|meta-externalagent|twitterbot|linkedinbot|slackbot|discordbot|telegrambot|whatsapp|pinterest|skypeuripreview|embedly|quora link preview|vkshare|redditbot|curl|wget|httpie|python-requests|python-urllib|aiohttp|httpx|go-http-client|java\/|okhttp|axios|node-fetch|undici|postmanruntime|insomnia|headlesschrome|phantomjs|puppeteer|playwright|selenium|webdriver|lighthouse|pagespeed|gtmetrix|pingdom|uptimerobot|statuscake|datadog|newrelic|checkly|monitoring)\b/i;

const textEncoder = new TextEncoder();
const textDecoder = new TextDecoder("utf-8", { fatal: false });

// Isolate-level immutable HMAC CryptoKey memoization (keyed by salt so secret rotation works cleanly).
let cachedHmacSalt = null;
let cachedHmacKeyPromise = null;

function getHmacKey(salt) {
  if (cachedHmacKeyPromise && cachedHmacSalt === salt) {
    return cachedHmacKeyPromise;
  }
  cachedHmacSalt = salt;
  cachedHmacKeyPromise = crypto.subtle
    .importKey(
      "raw",
      textEncoder.encode(salt),
      { name: "HMAC", hash: "SHA-256" },
      false,
      ["sign"]
    )
    .catch((err) => {
      if (cachedHmacSalt === salt) {
        cachedHmacSalt = null;
        cachedHmacKeyPromise = null;
      }
      throw err;
    });
  return cachedHmacKeyPromise;
}

function jsonResponse(payload, status = 200, cacheControl = "no-store") {
  return new Response(JSON.stringify(payload), {
    status,
    headers: {
      "Content-Type": "application/json; charset=utf-8",
      "Cache-Control": cacheControl,
      "X-Content-Type-Options": "nosniff",
      "Referrer-Policy": "strict-origin-when-cross-origin",
    },
  });
}

function normalizePath(rawPath) {
  if (typeof rawPath !== "string") return null;
  const trimmed = rawPath.trim().split(/[?#]/, 1)[0];
  return ALLOWED_PATHS.get(trimmed) ?? null;
}

// Collapse User-Agent into a coarse browser family bucket so a single IP cannot
// inflate visitor counts or trigger D1 write storms by mutating arbitrary UA strings.
function classifyBrowserFamily(ua) {
  const lower = ua.toLowerCase();
  if (lower.includes("edg/") || lower.includes("edga/") || lower.includes("edgios/")) {
    return "edge";
  }
  if (lower.includes("opr/") || lower.includes("opera")) {
    return "opera";
  }
  if (lower.includes("firefox/") || lower.includes("fxios/")) {
    return "firefox";
  }
  if (lower.includes("chrome/") || lower.includes("crios/") || lower.includes("chromium/")) {
    return "chromium";
  }
  if (lower.includes("safari/")) {
    return "safari";
  }
  return "other";
}

function isAutomatedOrPrefetchRequest(request) {
  const ua = (request.headers.get("User-Agent") || "").trim();
  if (ua.length < 12 || /(?:bot|crawler|spider)\b/i.test(ua) || BOT_UA_PATTERN.test(ua)) {
    return true;
  }

  for (const name of ["Sec-Purpose", "Purpose", "X-Purpose", "X-Moz"]) {
    if (/prefetch|prerender|preview/i.test(request.headers.get(name) || "")) return true;
  }

  if (request.cf && request.cf.botManagement && request.cf.botManagement.verifiedBot) {
    return true;
  }

  return false;
}

function isLocalDevAllowed(url, env) {
  return (
    env.ALLOW_LOCAL_TRACKING === "true" &&
    (url.hostname === "localhost" || url.hostname === "127.0.0.1")
  );
}

function checkWriteOrigin(request, url, env) {
  const localAllowed = isLocalDevAllowed(url, env);
  const prodHost = PRODUCTION_HOSTS.has(url.hostname);

  if (!prodHost && !localAllowed) {
    return { allowed: false, status: 200, reason: "non_production_host" };
  }

  const fetchSite = (request.headers.get("Sec-Fetch-Site") || "").toLowerCase();
  if (fetchSite && fetchSite !== "same-origin" && fetchSite !== "same-site") {
    return { allowed: false, status: 403, reason: "cross_site_fetch" };
  }

  const origin = request.headers.get("Origin");
  if (!origin) {
    return { allowed: false, status: 200, reason: "missing_origin" };
  }

  if (localAllowed) {
    if (origin !== url.origin) {
      return { allowed: false, status: 403, reason: "origin_mismatch" };
    }
    return { allowed: true, status: 200, reason: "ok" };
  }

  if (!PRODUCTION_ORIGINS.has(origin)) {
    return { allowed: false, status: 403, reason: "origin_mismatch" };
  }

  return { allowed: true, status: 200, reason: "ok" };
}

function getClientIp(request, isLocal) {
  const cfIp = request.headers.get("CF-Connecting-IP");
  if (cfIp && cfIp.trim()) return cfIp.trim();

  if (isLocal) {
    const xff = request.headers.get("X-Forwarded-For");
    if (xff && xff.trim()) return xff.split(",")[0].trim();
    return "127.0.0.1";
  }

  return null;
}

async function computeDailyVisitorHash(salt, day, ip, ua) {
  const key = await getHmacKey(salt);
  const browserFamily = classifyBrowserFamily(ua);
  const signature = await crypto.subtle.sign(
    "HMAC",
    key,
    textEncoder.encode(`v2|${day}|${ip}|${browserFamily}`)
  );
  const bytes = new Uint8Array(signature, 0, 16);
  let hex = "";
  for (let i = 0; i < bytes.length; i++) {
    hex += bytes[i].toString(16).padStart(2, "0");
  }
  return hex;
}

async function readUniqueVisitors(db) {
  const row = await db
    .prepare("SELECT unique_visitors FROM site_totals WHERE id = 1")
    .first();
  if (!row) throw new Error("Missing site totals");
  return row.unique_visitors;
}

// Bound both beacon and GitHub response bodies, even when Content-Length is absent.
async function readBoundedText(request, maxBytes) {
  const contentLengthHeader = request.headers.get("Content-Length");
  if (contentLengthHeader !== null) {
    const contentLength = Number(contentLengthHeader);
    if (!Number.isFinite(contentLength) || contentLength < 0 || contentLength > maxBytes) {
      return { ok: false, text: "" };
    }
  }

  if (!request.body) {
    return { ok: true, text: "" };
  }

  const reader = request.body.getReader();
  const chunks = [];
  let totalBytes = 0;

  try {
    while (true) {
      const { done, value } = await reader.read();
      if (done) break;
      if (!value || value.byteLength === 0) continue;
      totalBytes += value.byteLength;
      if (totalBytes > maxBytes) {
        await reader.cancel();
        return { ok: false, text: "" };
      }
      chunks.push(value);
    }
  } finally {
    reader.releaseLock();
  }

  if (totalBytes === 0) {
    return { ok: true, text: "" };
  }

  const combined = new Uint8Array(totalBytes);
  let offset = 0;
  for (const chunk of chunks) {
    combined.set(chunk, offset);
    offset += chunk.byteLength;
  }
  return { ok: true, text: textDecoder.decode(combined) };
}

async function readBoundedPath(request) {
  const contentType = (request.headers.get("Content-Type") || "").toLowerCase();
  if (!contentType.includes("application/json") && !contentType.includes("text/plain")) {
    return { ok: true, path: "/" };
  }

  const body = await readBoundedText(request, MAX_BODY_BYTES);
  if (!body.ok) {
    return { ok: false, path: null };
  }
  if (!body.text.trim()) {
    return { ok: true, path: "/" };
  }

  try {
    const parsed = JSON.parse(body.text);
    const normalized = normalizePath(parsed?.path ?? "/");
    return { ok: normalized !== null, path: normalized };
  } catch {
    return { ok: false, path: null };
  }
}

function buildVisitsGetResponse(uniqueVisitors) {
  return jsonResponse(
    { uniqueVisitors },
    200,
    `public, max-age=${VISITS_CACHE_TTL_SECONDS}, s-maxage=${VISITS_CACHE_TTL_SECONDS}, stale-while-revalidate=60`
  );
}

async function handleGetVisits(env, ctx) {
  const cache = typeof caches !== "undefined" ? caches.default : null;
  const cacheKey = new Request(VISITS_CACHE_KEY_URL, { method: "GET" });

  if (cache) {
    const cached = await cache.match(cacheKey);
    if (cached) {
      return cached;
    }
  }

  const uniqueVisitors = await readUniqueVisitors(env.DB);
  const response = buildVisitsGetResponse(uniqueVisitors);

  if (cache && ctx) {
    ctx.waitUntil(
      cache.put(cacheKey, response.clone()).catch((err) => {
        console.error(
          JSON.stringify({
            event: "visits_cache_put_failed",
            error: err instanceof Error ? err.message : String(err),
          })
        );
      })
    );
  }
  return response;
}

// These indexed lookups must all see the pre-visit records. D1 runs a batch
// in one transaction, so write the counters first and the dedup markers last.
// Select from the singleton site_totals row so a missing row cannot consume a visit.
// Bindings are day, visitor hash, canonical page and the inclusive cooldown cutoff.
const VISIT_DELTA = `
  SELECT
    NOT EXISTS (
      SELECT 1 FROM daily_visitors WHERE day = ?1 AND path = '__site__' AND visitor_hash = ?2
    ) AS new_site,
    NOT EXISTS (
      SELECT 1 FROM daily_visitors WHERE day = ?1 AND path = ?3 AND visitor_hash = ?2
    ) AS new_page,
    NOT EXISTS (
      SELECT 1 FROM daily_visitors
      WHERE day = ?1 AND path = ?3 AND visitor_hash = ?2 AND last_seen_at > ?4
    ) AS new_view
  FROM site_totals WHERE id = 1`;

async function recordVisit(db, day, visitorHash, path, now) {
  const cutoff = now - VIEW_COOLDOWN_SECONDS;
  const delta = sql => db.prepare(sql).bind(day, visitorHash, path, cutoff);
  const [, , , siteMarker, , total] = await db.batch([
    delta(`UPDATE site_totals
           SET unique_visitors = unique_visitors + new_site,
               page_views = page_views + new_view,
               updated_at = strftime('%Y-%m-%dT%H:%M:%SZ', 'now')
           FROM (${VISIT_DELTA})
           WHERE id = 1 AND (new_site OR new_view)`),
    delta(`INSERT INTO daily_site_stats (day, unique_visitors, page_views)
           SELECT ?1, new_site, new_view FROM (${VISIT_DELTA}) WHERE new_site OR new_view
           ON CONFLICT(day) DO UPDATE SET
             unique_visitors = unique_visitors + excluded.unique_visitors,
             page_views = page_views + excluded.page_views`),
    delta(`INSERT INTO daily_page_stats (day, path, unique_visitors, page_views)
           SELECT ?1, ?3, new_page, 1 FROM (${VISIT_DELTA}) WHERE new_view
           ON CONFLICT(day, path) DO UPDATE SET
             unique_visitors = unique_visitors + excluded.unique_visitors,
             page_views = page_views + excluded.page_views`),
    db.prepare(
      `INSERT INTO daily_visitors (day, path, visitor_hash, last_seen_at)
       SELECT ?, '__site__', ?, ? FROM site_totals WHERE id = 1
       ON CONFLICT(day, path, visitor_hash) DO NOTHING`
    ).bind(day, visitorHash, now),
    db.prepare(
      `INSERT INTO daily_visitors (day, path, visitor_hash, last_seen_at)
       SELECT ?, ?, ?, ? FROM site_totals WHERE id = 1
       ON CONFLICT(day, path, visitor_hash) DO UPDATE SET last_seen_at = excluded.last_seen_at
       WHERE last_seen_at <= ?`
    ).bind(day, path, visitorHash, now, cutoff),
    db.prepare("SELECT unique_visitors FROM site_totals WHERE id = 1"),
  ]);

  if (!total.results.length) throw new Error("Missing site totals");
  return {
    uniqueVisitors: total.results[0].unique_visitors,
    counted: siteMarker.meta.changes === 1,
  };
}

async function handlePostVisit(request, url, env, ctx) {
  const originCheck = checkWriteOrigin(request, url, env);
  if (!originCheck.allowed) {
    if (originCheck.status === 403) {
      return jsonResponse({ error: "Forbidden" }, 403);
    }
    return jsonResponse({ counted: false });
  }

  // Reject automated/bot/prefetch POSTs before reading request body or touching D1.
  if (isAutomatedOrPrefetchRequest(request)) {
    return jsonResponse({ counted: false });
  }

  const bodyResult = await readBoundedPath(request);
  if (!bodyResult.ok || !bodyResult.path) {
    return jsonResponse({ error: "Invalid request payload" }, 400);
  }
  const trackedPath = bodyResult.path;

  const salt = env.VISITOR_HASH_SALT;
  if (!salt || typeof salt !== "string" || salt.length < 16) {
    console.error(
      JSON.stringify({
        event: "visits_misconfigured",
        message: "VISITOR_HASH_SALT secret is missing or too short",
      })
    );
    return jsonResponse({ counted: false });
  }

  const localAllowed = isLocalDevAllowed(url, env);
  const ip = getClientIp(request, localAllowed);
  if (!ip) {
    return jsonResponse({ counted: false });
  }

  const nowMs = Date.now();
  const nowSec = Math.floor(nowMs / 1000);
  const day = new Date(nowMs).toISOString().slice(0, 10);
  const ua = (request.headers.get("User-Agent") || "").trim();
  const visitorHash = await computeDailyVisitorHash(salt, day, ip, ua);

  const { uniqueVisitors, counted } = await recordVisit(env.DB, day, visitorHash, trackedPath, nowSec);

  // Refresh the cached GET /api/visits response in the background when unique count increases.
  const cache = typeof caches !== "undefined" ? caches.default : null;
  if (counted && cache && ctx) {
    const cacheKey = new Request(VISITS_CACHE_KEY_URL, { method: "GET" });
    ctx.waitUntil(
      cache.put(cacheKey, buildVisitsGetResponse(uniqueVisitors)).catch(() => {})
    );
  }

  return jsonResponse({ uniqueVisitors, counted });
}

const RELEASES_API = "https://api.github.com/repos/orcawhisperer/clothbound/releases";
const DOWNLOADS_CACHE_KEY = "https://clothbound.app/_stats/github-downloads-v1";
const HOUR_MS = 3_600_000;
const REFRESH_MS = 6 * HOUR_MS;
const MAX_STALE_MS = 7 * 24 * HOUR_MS;

// Older packages do not all have a version and architecture in their names.
// Match the package extension, excluding sources, symbols and companion files.
function isPackage(name) {
  return /\.(?:flatpak|pkg\.tar\.(?:zst|xz|gz)|appimage|deb|rpm|dmg)$/i.test(name) &&
    !/(?:^|[._-])(?:debug(?:info|symbols|source)?|dbg|symbols?|sources?|src|devel)(?:[._-]|$)/i.test(name);
}

async function countDownloads() {
  const ids = new Set();
  let total = 0;
  const signal = AbortSignal.timeout(6000);
  // Follow GitHub's pagination signal, always requesting our own fixed endpoint.
  // Never publish a partial count if the list is incomplete or a page fails.
  for (let page = 1; page <= 10; page++) {
    const response = await fetch(`${RELEASES_API}?per_page=100&page=${page}`, {
      headers: { Accept: "application/vnd.github+json", "User-Agent": "clothbound.app" },
      redirect: "manual",
      signal,
    });
    if (!response.ok) throw new Error("GitHub releases unavailable");
    const body = await readBoundedText(response, 4 * 1024 * 1024);
    if (!body.ok) throw new Error("Release listing too large");
    const releases = JSON.parse(body.text);
    if (!Array.isArray(releases) || !releases.length) throw new Error("Missing releases");
    for (const release of releases) {
      if (release.draft || release.prerelease || release.published_at === null) continue;
      if (!release.published_at || !Array.isArray(release.assets)) throw new Error("Incomplete release");
      for (const asset of release.assets) {
        if (!asset.state || !asset.name) throw new Error("Incomplete release asset");
        if (asset.state !== "uploaded" || !isPackage(asset.name) || ids.has(asset.id)) continue;
        if (!Number.isSafeInteger(asset.id) || !Number.isSafeInteger(asset.download_count) || asset.download_count < 0) {
          throw new Error("Invalid release asset");
        }
        ids.add(asset.id);
        total += asset.download_count;
      }
    }
    if (!/\brel="next"/i.test(response.headers.get("Link") || "")) {
      if (!ids.size || !Number.isSafeInteger(total)) throw new Error("No reliable package total");
      return total;
    }
  }
  throw new Error("Incomplete release listing");
}

async function handleDownloads(ctx) {
  const cache = globalThis.caches?.default;
  const key = new Request(DOWNLOADS_CACHE_KEY);
  const now = Date.now();
  let entry;
  try {
    const hit = await cache?.match(key);
    if (hit) entry = await hit.json();
  } catch { /* A cache miss can still be served from GitHub. */ }

  // Cache API entries are local to an edge location. Keep a last good snapshot
  // beyond its refresh time and back off even if the first request failed.
  let snapshot = entry?.snapshot;
  if (!snapshot || now - snapshot.at >= MAX_STALE_MS) snapshot = null;
  if (!entry || now >= entry.retryAt) {
    let retryAt = now + REFRESH_MS;
    try {
      snapshot = { downloads: await countDownloads(), at: now };
    } catch {
      retryAt = now + HOUR_MS;
      console.warn(JSON.stringify({ event: "downloads_refresh_failed", hasSnapshot: !!snapshot }));
    }
    if (cache && ctx) {
      const stored = jsonResponse({ snapshot, retryAt }, 200, `public, max-age=${MAX_STALE_MS / 1000}`);
      ctx.waitUntil(cache.put(key, stored).catch(() => {}));
    }
  }
  if (!snapshot) return jsonResponse({ error: "Downloads unavailable" }, 503);
  return jsonResponse({
    downloads: snapshot.downloads,
    asOf: new Date(snapshot.at).toISOString(),
    stale: now - snapshot.at >= REFRESH_MS,
  }, 200, "public, max-age=900");
}

async function pruneExpiredDailyVisitors(db) {
  const result = await db
    .prepare("DELETE FROM daily_visitors WHERE day < date('now', '-3 days')")
    .run();
  console.log(
    JSON.stringify({
      event: "visits_pruned",
      deleted: result.meta?.changes ?? 0,
    })
  );
}

export default {
  async fetch(request, env, ctx) {
    const url = new URL(request.url);

    if (url.pathname === "/api/downloads" || url.pathname === "/api/downloads/") {
      if (request.method !== "GET") {
        return new Response("Method not allowed", { status: 405, headers: { Allow: "GET" } });
      }
      return handleDownloads(ctx);
    }

    if (url.pathname === "/api/visits" || url.pathname === "/api/visits/") {
      try {
        if (request.method === "GET") {
          return await handleGetVisits(env, ctx);
        }
        if (request.method === "POST") {
          return await handlePostVisit(request, url, env, ctx);
        }
        return new Response(JSON.stringify({ error: "Method not allowed" }), {
          status: 405,
          headers: {
            Allow: "GET, POST",
            "Content-Type": "application/json; charset=utf-8",
            "Cache-Control": "no-store",
            "X-Content-Type-Options": "nosniff",
          },
        });
      } catch (err) {
        console.error(
          JSON.stringify({
            event: "visits_handler_error",
            method: request.method,
            path: url.pathname,
            error: err instanceof Error ? err.message : String(err),
          })
        );
        return jsonResponse({ error: "Service unavailable" }, 503);
      }
    }

    return new Response("Not Found", {
      status: 404,
      headers: {
        "Content-Type": "text/plain; charset=utf-8",
        "X-Content-Type-Options": "nosniff",
      },
    });
  },

  // Deterministic daily retention enforcement: prune ephemeral daily_visitors hashes older than 3 days.
  async scheduled(controller, env, ctx) {
    ctx.waitUntil(
      pruneExpiredDailyVisitors(env.DB).catch((err) => {
        console.error(
          JSON.stringify({
            event: "visits_prune_failed",
            cron: controller?.cron ?? null,
            error: err instanceof Error ? err.message : String(err),
          })
        );
      })
    );
  },
};
