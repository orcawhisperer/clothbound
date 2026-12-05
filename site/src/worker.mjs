/**
 * clothbound.app first-party privacy-preserving visitor counter Worker.
 *
 * - Static site files are served directly from Cloudflare Workers Static Assets.
 * - Only unmatched routes (such as /api/visits) invoke this Worker.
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
  if (!ua || ua.length < 12 || BOT_UA_PATTERN.test(ua)) {
    return true;
  }

  const purpose = (
    request.headers.get("Sec-Purpose") ||
    request.headers.get("Purpose") ||
    ""
  ).toLowerCase();
  if (
    purpose.includes("prefetch") ||
    purpose.includes("prerender") ||
    purpose.includes("preview")
  ) {
    return true;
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
  return Number(row?.unique_visitors ?? 0);
}

// Stream-bounded body reader enforcing MAX_BODY_BYTES without unbounded request.text() buffering.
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

  const [siteInsert, pageInsert] = await env.DB.batch([
    env.DB.prepare(
      "INSERT OR IGNORE INTO daily_visitors (day, path, visitor_hash, last_seen_at) VALUES (?, '__site__', ?, ?)"
    ).bind(day, visitorHash, nowSec),
    env.DB.prepare(
      "INSERT OR IGNORE INTO daily_visitors (day, path, visitor_hash, last_seen_at) VALUES (?, ?, ?, ?)"
    ).bind(day, trackedPath, visitorHash, nowSec),
  ]);

  const newSiteVisitor = (siteInsert.meta?.changes ?? 0) > 0 ? 1 : 0;
  const newPageVisitor = (pageInsert.meta?.changes ?? 0) > 0 ? 1 : 0;

  let countPageView = newPageVisitor;
  if (!newPageVisitor) {
    const cooldownUpdate = await env.DB.prepare(
      "UPDATE daily_visitors SET last_seen_at = ? WHERE day = ? AND path = ? AND visitor_hash = ? AND last_seen_at <= ?"
    )
      .bind(nowSec, day, trackedPath, visitorHash, nowSec - VIEW_COOLDOWN_SECONDS)
      .run();
    countPageView = (cooldownUpdate.meta?.changes ?? 0) > 0 ? 1 : 0;
  }

  if (!newSiteVisitor && !newPageVisitor && !countPageView) {
    const uniqueVisitors = await readUniqueVisitors(env.DB);
    return jsonResponse({ uniqueVisitors, counted: false });
  }

  const results = await env.DB.batch([
    env.DB.prepare(
      "UPDATE site_totals SET unique_visitors = unique_visitors + ?, page_views = page_views + ?, updated_at = strftime('%Y-%m-%dT%H:%M:%SZ', 'now') WHERE id = 1"
    ).bind(newSiteVisitor, countPageView),
    env.DB.prepare(
      `INSERT INTO daily_site_stats (day, unique_visitors, page_views)
       VALUES (?, ?, ?)
       ON CONFLICT(day) DO UPDATE SET
         unique_visitors = unique_visitors + excluded.unique_visitors,
         page_views = page_views + excluded.page_views`
    ).bind(day, newSiteVisitor, countPageView),
    env.DB.prepare(
      `INSERT INTO daily_page_stats (day, path, unique_visitors, page_views)
       VALUES (?, ?, ?, ?)
       ON CONFLICT(day, path) DO UPDATE SET
         unique_visitors = unique_visitors + excluded.unique_visitors,
         page_views = page_views + excluded.page_views`
    ).bind(day, trackedPath, newPageVisitor, countPageView),
    env.DB.prepare("SELECT unique_visitors FROM site_totals WHERE id = 1"),
  ]);

  const totalRow = results[3]?.results?.[0];
  const uniqueVisitors = Number(totalRow?.unique_visitors ?? 0);

  // Refresh the cached GET /api/visits response in the background when unique count increases.
  const cache = typeof caches !== "undefined" ? caches.default : null;
  if (newSiteVisitor === 1 && cache && ctx) {
    const cacheKey = new Request(VISITS_CACHE_KEY_URL, { method: "GET" });
    ctx.waitUntil(
      cache.put(cacheKey, buildVisitsGetResponse(uniqueVisitors)).catch(() => {})
    );
  }

  return jsonResponse({ uniqueVisitors, counted: newSiteVisitor === 1 });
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
