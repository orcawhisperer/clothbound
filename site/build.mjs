import { execFileSync } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import {
  cleanBuildOutputDir,
  getWorkerBundleDir,
  writeAssets,
  writeRootConfig,
  writeWorkerConfig,
} from "@cloudflare/build-output-utils";
import { loadAndParseConfig } from "@cloudflare/config";

const siteDir = path.dirname(fileURLToPath(import.meta.url));
const repoDir = path.resolve(siteDir, "..");
const distDir = path.join(siteDir, "dist");
const workerSrcPath = path.join(siteDir, "src", "worker.mjs");
const configPath = path.join(siteDir, "cloudflare.config.ts");

fs.rmSync(distDir, { recursive: true, force: true });
fs.mkdirSync(distDir, { recursive: true });

// 1. Copy and adapt index.html so /prototype resolves cleanly on clothbound.app
const indexSrc = fs.readFileSync(path.join(siteDir, "index.html"), "utf8");
const indexOut = indexSrc.replaceAll(
  'href="../docs/clothbound-prototype.html"',
  'href="/prototype"'
);
fs.writeFileSync(path.join(distDir, "index.html"), indexOut);

// 2. Copy favicon, apple-touch-icon, social preview card, and interactive prototype
fs.copyFileSync(
  path.join(siteDir, "favicon.svg"),
  path.join(distDir, "favicon.svg")
);

const appleIconPath = path.join(siteDir, "apple-touch-icon.png");
if (!fs.existsSync(appleIconPath)) {
  throw new Error(`Missing apple-touch-icon image: ${appleIconPath}`);
}
fs.copyFileSync(appleIconPath, path.join(distDir, "apple-touch-icon.png"));

const ogCardPath = path.join(siteDir, "og-card.png");
if (!fs.existsSync(ogCardPath)) {
  throw new Error(`Missing social preview image: ${ogCardPath}`);
}
fs.copyFileSync(ogCardPath, path.join(distDir, "og-card.png"));

const protoPath = path.join(repoDir, "docs", "clothbound-prototype.html");
if (!fs.existsSync(protoPath)) {
  throw new Error(`Missing prototype file: ${protoPath}`);
}
const protoSeoTags = `<meta name="description" content="Explore Clothbound's interactive 18-board UI design prototype: library, zero-flash EPUB &amp; PDF reading, Study Companion, PDF Snip &amp; Peek, Narrator, Settings, and Local MCP.">
<meta name="robots" content="index,follow,max-image-preview:large">
<meta property="og:type" content="website">
<meta property="og:site_name" content="Clothbound">
<meta property="og:title" content="Clothbound — Interactive 18-Board Design Prototype">
<meta property="og:description" content="Explore all 18 interactive screens of Clothbound — a native Qt6 EPUB &amp; PDF reader for Linux and Omarchy.">
<meta property="og:url" content="https://clothbound.app/prototype">
<meta property="og:image" content="https://clothbound.app/og-card.png">
<meta property="og:image:alt" content="Clothbound v0.7.1 — Native Qt6 EPUB and PDF reader for Linux and Omarchy">
<meta name="twitter:card" content="summary_large_image">
<meta name="twitter:title" content="Clothbound — Interactive 18-Board Design Prototype">
<meta name="twitter:description" content="Explore all 18 interactive screens of Clothbound — a native Qt6 EPUB &amp; PDF reader for Linux and Omarchy.">
<meta name="twitter:image" content="https://clothbound.app/og-card.png">
<link rel="canonical" href="https://clothbound.app/prototype">
<link rel="icon" type="image/svg+xml" href="/favicon.svg">
<link rel="apple-touch-icon" sizes="180x180" href="/apple-touch-icon.png">
<title>`;
const protoVisitBeacon = `<script>
(function () {
  "use strict";
  if (location.protocol !== "https:" && location.protocol !== "http:") return;
  if (document.visibilityState === "prerender") return;
  var dayKey = "cb_visited_prototype_" + new Date().toISOString().slice(0, 10);
  try { if (sessionStorage.getItem(dayKey)) return; } catch (e) {}
  fetch("/api/visits", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify({ path: "/prototype" }),
    keepalive: true
  }).then(function (r) {
    if (r.ok) { try { sessionStorage.setItem(dayKey, "1"); } catch (e) {} }
  }).catch(function () {});
})();
</script>
</body>`;
const protoSrc = fs.readFileSync(protoPath, "utf8");
const protoOut = protoSrc
  .replace("<title>", protoSeoTags)
  .replace("</body>", protoVisitBeacon);
fs.writeFileSync(path.join(distDir, "prototype.html"), protoOut);

// 2a. One-line installer, served at /install and /install.sh
const installSrc = fs.readFileSync(path.join(siteDir, "install.sh"));
fs.writeFileSync(path.join(distDir, "install"), installSrc);
fs.writeFileSync(path.join(distDir, "install.sh"), installSrc);

// 2a-bis. Optional Flathub domain verification token (.well-known/org.flathub.VerifiedApps.txt)
const flathubVerifySrc = path.join(siteDir, ".well-known", "org.flathub.VerifiedApps.txt");
if (fs.existsSync(flathubVerifySrc)) {
  const wellKnownDist = path.join(distDir, ".well-known");
  fs.mkdirSync(wellKnownDist, { recursive: true });
  fs.copyFileSync(flathubVerifySrc, path.join(wellKnownDist, "org.flathub.VerifiedApps.txt"));
}

// 2b. robots.txt, sitemap.xml, and llms.txt for search engines and AI discovery
const lastmod = "2026-12-27";
fs.writeFileSync(
  path.join(distDir, "robots.txt"),
  "User-agent: *\nAllow: /\nSitemap: https://clothbound.app/sitemap.xml\n"
);
fs.writeFileSync(
  path.join(distDir, "sitemap.xml"),
  `<?xml version="1.0" encoding="UTF-8"?>
<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">
  <url>
    <loc>https://clothbound.app/</loc>
    <lastmod>${lastmod}</lastmod>
    <changefreq>weekly</changefreq>
    <priority>1.0</priority>
  </url>
  <url>
    <loc>https://clothbound.app/prototype</loc>
    <lastmod>${lastmod}</lastmod>
    <changefreq>monthly</changefreq>
    <priority>0.8</priority>
  </url>
</urlset>
`
);
fs.writeFileSync(
  path.join(distDir, "llms.txt"),
  `# Clothbound

> A calm, local-first native Qt 6 EPUB and PDF reader for Linux, Wayland, Flatpak, and Omarchy (v0.7.1, GPL-3.0-or-later licensed).

- Website: https://clothbound.app
- Interactive 18-board UI Prototype: https://clothbound.app/prototype
- Source: https://github.com/orcawhisperer/clothbound
- Release notes and downloads: https://github.com/orcawhisperer/clothbound/releases/tag/v0.7.1
- Flatpak App ID: \`app.clothbound.Reader\` (x86_64 release bundle with signed checksums, manifest & AppStream metainfo in \`flatpak/\`)
- Arch Linux / Omarchy: Prebuilt \`x86_64\` \`.pkg.tar.zst\` packages with Ed25519-signed checksums & \`pkgbuild/PKGBUILD\`
- Quick Linux Installer: \`curl -fsSL https://clothbound.app/install | bash\` (inspect at https://clothbound.app/install.sh; verifies Ed25519-signed \`SHA256SUMS\` via \`minisign\` or pure OpenSSL fallback)

## Core Capabilities
- **Library & Craft (\`Ctrl+K\`)**: Local watched folders (files never modified), non-destructive inline metadata & custom cover editing (schema v7), dark-styled PDF cover cards, edition grouping, collections, local SQLite FTS5 full-text search with automatic indexing of new imports, \`int8\` IVF-Q8 SIMD semantic search (\`1.25 ms\` across 18k passages), off-UI-thread Command Palette, W3C text-quote anchored highlights/notes, and Flatpak SaveFile export to Obsidian \`.md\` and Readwise \`.csv\`.
- **Portable Sync & Backup**: Syncthing / Nextcloud / Git folder-based portable JSON & mirrored Markdown sync with protection for open drafts and damaged backups, LWW reading progress, per-device reading-time G-Counters, and UUID tombstone merges, plus an opt-in **KOReader \`.sdr\`** sidecar bridge (\`clothbound sync\`).
- **Online-to-Offline (\`Ctrl+Shift+U\` / \`Ctrl+Shift+O\`)**: Save web articles offline as EPUBs via O(N) streaming \`ArticleExtractor\`, clip from your browser via \`clothbound://add?url=...\` with an explicit confirmation dialog (hardened by IP-pinned SSRF \`UrlGuard\`), fetch arXiv / alphaXiv / Hugging Face Papers, and browse cached OPDS 1.2 & 2.0 catalogs (Standard Ebooks, Unglue.it, Open Library, plus self-hosted Calibre-Web, Kavita, and Komga).
- **Academic PDF Craft**: Hue-preserving theme-recolored pages with white-margin cropping, tiled viewport rendering, cursor-focal zoom and a stable view on direct page turns, preset view modes (\`0\` Fit page, \`W\` Fit width, \`1\` Actual), Visual Snip & Explain (\`X\`) via OpenAI, Anthropic, Gemini, OpenRouter, or local Ollama VLMs, Zero-Jump Quick-Look citation/figure peek cards, and automatic arXiv/DOI BibTeX & APA copy.
- **Read-Aloud (\`P\`), Cloud Streaming Voices, 4-Family Full Cast & M4B Export**: Pending cloud requests count toward the monthly narration budget. Built-in offline neural voices (Kokoro, Pocket TTS, Piper across 42 languages) alongside decoupled cloud voices — **ElevenLabs** (\`eleven_multilingual_v2\`, \`eleven_flash_v2_5\`, \`eleven_v3\`, real-time \`pcm_24000\` streaming with Free-tier \`pcm_16000\` fallback, \`GET /v2/voices\`, and native 3-preview Voice Designer), **OpenAI TTS** (\`gpt-4o-mini-tts\`, all 13 official voices including \`marin\` & \`cedar\`, chunked 24 kHz PCM streaming + \`instructions\` Voice Designer), and **Gemini** styles — plus 4-family Full-Cast narration (Kokoro, OpenAI, ElevenLabs, Gemini), 44px/86px floating player with continuous Library mini-player, sleep timer, and offline narration pre-download & M4B audiobook export (\`V\` drawer + \`clothbound export-m4b\`).
- **Companion and illustrations**: “Up to here” excludes whole-book and later chats from view and from model requests. Returning to an earlier page retains the later conversation. Choose OpenAI or Gemini illustrations independently of your voice and text providers (OpenAI, Anthropic, Gemini, OpenRouter or a local model).
- **Standalone Local MCP Server (\`clothbound-mcp\`)**: WebEngine-free read-only stdio JSON-RPC 2.0 server (~31 ms startup) exposing \`list_books\`, \`search_library\`, \`search_passages\`, \`get_book_outline\`, \`read_passage\`, and \`list_marks\`.
- **Performance, Security & Linux Portals**: Real C++ AOT-compiled QML (\`ClothboundCore\`), Flatpak isolated XDG Secret Portal + SaveFile/Folder portals, WebChannel surface isolation, Ed25519-signed releases, live Omarchy & XDG light/dark desktop matching, and 50 translated languages with RTL polish.
`
);

// 3. Compute exact SHA-256 CSP hashes for executable inline <script> blocks (zero 'unsafe-inline' for scripts)
function collectInlineScriptHashes(html) {
  const hashes = [];
  for (const m of html.matchAll(/<script\b([^>]*)>([\s\S]*?)<\/script>/gi)) {
    const attrs = m[1] || "";
    const body = m[2] || "";
    if (/\bsrc=/i.test(attrs) && body.trim() === "") continue;
    if (/\btype=["']application\/ld\+json["']/i.test(attrs)) continue;
    const digest = crypto.createHash("sha256").update(body, "utf8").digest("base64");
    hashes.push(`'sha256-${digest}'`);
  }
  return hashes;
}

const scriptHashes = [
  ...new Set([
    ...collectInlineScriptHashes(indexOut),
    ...collectInlineScriptHashes(protoOut),
  ]),
];
const cspDirectives = [
  "default-src 'none'",
  `script-src 'self' ${scriptHashes.join(" ")}`.trim(),
  "style-src 'self' 'unsafe-inline'",
  "img-src 'self' data:",
  "font-src 'self'",
  "connect-src 'self'",
  "base-uri 'none'",
  "form-action 'none'",
  "frame-ancestors 'self'",
  "object-src 'none'",
  "upgrade-insecure-requests",
].join("; ");

// Static security & caching headers for Cloudflare Workers Static Assets
const headers = `/*
  Strict-Transport-Security: max-age=31536000; includeSubDomains
  Content-Security-Policy: ${cspDirectives}
  X-Content-Type-Options: nosniff
  X-Frame-Options: SAMEORIGIN
  Referrer-Policy: strict-origin-when-cross-origin
  Permissions-Policy: camera=(), microphone=(), geolocation=()

/favicon.svg
  Cache-Control: public, max-age=86400

/apple-touch-icon.png
  Cache-Control: public, max-age=86400

/og-card.png
  Cache-Control: public, max-age=86400

/install
  Content-Type: text/plain; charset=utf-8
  Cache-Control: public, max-age=300

/install.sh
  Content-Type: text/plain; charset=utf-8
  Cache-Control: public, max-age=300

/llms.txt
  Content-Type: text/plain; charset=utf-8
  Cache-Control: public, max-age=3600
`;
fs.writeFileSync(path.join(distDir, "_headers"), headers);

// 4. Validate built HTML assets and Worker script (zero stale brand refs, zero external CDNs, valid JS & JSON-LD)
if (!fs.existsSync(workerSrcPath)) {
  throw new Error(`Missing Worker entrypoint: ${workerSrcPath}`);
}
execFileSync(process.execPath, ["--check", workerSrcPath], { stdio: "inherit" });

const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "clothbound-site-check-"));
try {
  for (const name of ["index.html", "prototype.html"]) {
    const html = fs.readFileSync(path.join(distDir, name), "utf8");
    if (/\bdog[-]?ear\b/i.test(html)) {
      throw new Error(`Stale brand string detected in ${name}`);
    }
    if (
      /<(?:script|img)[^>]+src=["']https?:\/\//i.test(html) ||
      /<link(?![^>]*rel=["']canonical["'])[^>]+href=["']https?:\/\//i.test(html)
    ) {
      throw new Error(`External CDN resource detected in ${name}`);
    }
    const scripts = [
      ...html.matchAll(/<script\b([^>]*)>([\s\S]*?)<\/script>/gi),
    ];
    scripts.forEach((m, idx) => {
      const attrs = m[1] || "";
      const body = m[2] || "";
      if (/\bsrc=/i.test(attrs) && body.trim() === "") return;
      if (/\btype=["']application\/ld\+json["']/i.test(attrs)) {
        JSON.parse(body);
        return;
      }
      const ext = /\btype=["']module["']/i.test(attrs) ? "mjs" : "js";
      const jsFile = path.join(tmpDir, `${name}.${idx}.${ext}`);
      fs.writeFileSync(jsFile, body);
      execFileSync(process.execPath, ["--check", jsFile], { stdio: "inherit" });
    });
  }
} finally {
  fs.rmSync(tmpDir, { recursive: true, force: true });
}

// 5. Emit Cloudflare Build Output Specification (.cloudflare/output/v1) for `cf deploy --prebuilt`
const buildContext = {
  isPreview: process.env.CLOUDFLARE_PREVIEW_BUILD === "true",
  mode: undefined,
};
const { result: parsed } = await loadAndParseConfig(configPath, buildContext);
if (!parsed.success || !parsed.data.worker) {
  const details = !parsed.success
    ? JSON.stringify(parsed.error, null, 2)
    : "Missing worker config in cloudflare.config.ts";
  throw new Error(`Failed to load cloudflare.config.ts: ${details}`);
}

const { worker: workerConfig, settings } = parsed.data;

await cleanBuildOutputDir(siteDir);
await writeRootConfig({
  root: siteDir,
  settings,
  buildContext,
  producer: { name: "clothbound-site-build", version: "1.0.0" },
});
await writeAssets({
  root: siteDir,
  sourceDirectory: distDir,
});

const bundleDir = getWorkerBundleDir(siteDir);
fs.mkdirSync(bundleDir, { recursive: true });
fs.copyFileSync(workerSrcPath, path.join(bundleDir, "worker.mjs"));

await writeWorkerConfig({
  root: siteDir,
  config: workerConfig,
  manifest: {
    type: "complete",
    mainModule: "worker.mjs",
    modules: {
      "worker.mjs": { type: "esm" },
    },
  },
});

console.log(
  `Built clothbound.app static assets (${distDir}) and Cloudflare Worker output (.cloudflare/output/v1)`
);
