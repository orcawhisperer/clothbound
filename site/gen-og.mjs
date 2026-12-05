#!/usr/bin/env node
/**
 * Generate site/og-card.png (1200x630) deterministically from CMakeLists.txt
 * version and bundled Literata + Inter typefaces in src/fonts/.
 *
 * Usage: node site/gen-og.mjs
 */
import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const siteDir = path.dirname(fileURLToPath(import.meta.url));
const repoDir = path.resolve(siteDir, "..");
const cmakePath = path.join(repoDir, "CMakeLists.txt");
const fontsDir = path.join(repoDir, "src", "fonts");
const outPngPath = path.join(siteDir, "og-card.png");

function readProjectVersion() {
  const cmake = fs.readFileSync(cmakePath, "utf8");
  const match = cmake.match(/project\s*\(\s*clothbound\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)\b/i);
  if (!match) {
    throw new Error(`Could not extract project version from ${cmakePath}`);
  }
  return match[1];
}

function escapeXml(str) {
  return String(str)
    .replaceAll("&", "&amp;")
    .replaceAll("<", "&lt;")
    .replaceAll(">", "&gt;")
    .replaceAll('"', "&quot;")
    .replaceAll("'", "&apos;");
}

function buildOgSvg(version) {
  const badgeText = `v${version} · Native Qt6 · Linux`;
  // Symmetric horizontal breathing room around dot + version label
  const badgeWidth = Math.max(236, Math.round(56 + badgeText.length * 7.8));

  const pills = [
    { label: "EPUB & PDF", x: 88, w: 138 },
    { label: "PDF Snip & Peek", x: 240, w: 168 },
    { label: "Offline Voices", x: 422, w: 152 },
    { label: "Local MCP", x: 588, w: 136 },
  ];

  const pillsSvg = pills
    .map(
      (p) => `
    <g>
      <rect x="${p.x}" y="492" width="${p.w}" height="40" rx="20" fill="#FFFFFF" stroke="#E2DBD0" stroke-width="1.25"/>
      <text x="${p.x + p.w / 2}" y="517" text-anchor="middle" font-family="Inter, Adwaita Sans, Noto Sans, sans-serif" font-size="16" font-weight="500" fill="#2A2520">${escapeXml(p.label)}</text>
    </g>`
    )
    .join("");

  return `<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" width="1200" height="630" viewBox="0 0 1200 630">
  <defs>
    <linearGradient id="bgGrad" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#FAF8F4"/>
      <stop offset="100%" stop-color="#F4EFE6"/>
    </linearGradient>
    <pattern id="linen" width="8" height="8" patternUnits="userSpaceOnUse">
      <path d="M0 4 H8 M4 0 V8" stroke="#ffffff" stroke-width="0.7" opacity="0.06"/>
    </pattern>
    <filter id="bookShadow" x="-15%" y="-12%" width="135%" height="135%">
      <feDropShadow dx="0" dy="14" stdDeviation="16" flood-color="#1A2233" flood-opacity="0.16"/>
    </filter>
  </defs>

  <!-- Warm paper background + outer frame -->
  <rect width="1200" height="630" fill="url(#bgGrad)"/>
  <rect x="28" y="28" width="1144" height="574" rx="26" fill="#FBF9F5" fill-opacity="0.6" stroke="#E2DBD0" stroke-width="1.5"/>

  <!-- Top version pill -->
  <g>
    <rect x="88" y="106" width="${badgeWidth}" height="38" rx="19" fill="#EAECEF" stroke="#D5DAE2" stroke-width="1.25"/>
    <circle cx="109" cy="125" r="5" fill="#2FA36B"/>
    <text x="125" y="131" font-family="Inter, Adwaita Sans, Noto Sans, sans-serif" font-size="16" font-weight="600" fill="#263759">${escapeXml(badgeText)}</text>
  </g>

  <!-- Site wordmark -->
  <text x="88" y="212" font-family="Inter, Adwaita Sans, Noto Sans, sans-serif" font-size="25" font-weight="600" letter-spacing="-0.3" fill="#443E36">clothbound.app</text>

  <!-- Editorial serif display headline -->
  <text x="88" y="290" font-family="Literata, Liberation Serif, Noto Serif, Georgia, serif" font-size="68" font-weight="700" letter-spacing="-1.6" fill="#1F1C18">Read deeply.</text>
  <text x="88" y="364" font-family="Literata, Liberation Serif, Noto Serif, Georgia, serif" font-size="68" font-weight="700" letter-spacing="-1.6" fill="#2C3E63">Think clearly.</text>

  <!-- Subtitle -->
  <text x="88" y="422" font-family="Inter, Adwaita Sans, Noto Sans, sans-serif" font-size="23" font-weight="400" fill="#4D463D">A calm EPUB &amp; PDF reader for Linux and Omarchy.</text>
  <text x="88" y="456" font-family="Inter, Adwaita Sans, Noto Sans, sans-serif" font-size="22" font-weight="400" fill="#6E665A">Zero-flash spreads, OPDS catalogs, Study Companion, and MCP.</text>

  <!-- Capability pills -->
  ${pillsSvg}

  <!-- Clothbound hardcover book emblem (matching site/favicon.svg) -->
  <g transform="translate(794 94) scale(0.68)" filter="url(#bookShadow)">
    <g transform="translate(8 -10)">
      <rect x="104" y="64" width="316" height="392" rx="26" fill="#202e4a" stroke="#18233a" stroke-width="3"/>
      <path d="M126 420 H392 Q408 420 408 404 V90 Q408 76 394 76 H380 V410 Q380 426 364 426 H126 Z"
            fill="#f4ede0" stroke="#d8ceb6" stroke-width="3"/>
      <path d="M126 436 H386 Q396 436 396 426 V416 H126 Z" fill="#efe6d5" stroke="#d8ceb6" stroke-width="2.5"/>
      <line x1="138" y1="426" x2="386" y2="426" stroke="#c8bda5" stroke-width="2" opacity="0.75"/>
      <path d="M294 420 V494 L322 472 L350 494 V420 Z" fill="#14151c" opacity="0.24" transform="translate(-4 6)"/>
      <path d="M294 416 V490 L322 468 L350 490 V416 Z" fill="#E8B339" stroke="#c49122" stroke-width="3" stroke-linejoin="round"/>
      <line x1="322" y1="418" x2="322" y2="466" stroke="#fae08c" stroke-width="3" opacity="0.55"/>
      <rect x="92" y="56" width="298" height="364" rx="22" fill="#2c3e63" stroke="#1f2d49" stroke-width="3"/>
      <rect x="92" y="56" width="298" height="364" rx="22" fill="url(#linen)"/>
      <path d="M114 56 H148 V420 H114 Q92 420 92 398 V78 Q92 56 114 56 Z" fill="#202e4a"/>
      <line x1="148" y1="58" x2="148" y2="418" stroke="#18233a" stroke-width="3"/>
      <line x1="152" y1="58" x2="152" y2="418" stroke="#455d8c" stroke-width="2" opacity="0.55"/>
      <rect x="96" y="114" width="48" height="8" rx="4" fill="#3a4f7a" opacity="0.8"/>
      <rect x="96" y="234" width="48" height="8" rx="4" fill="#3a4f7a" opacity="0.8"/>
      <rect x="96" y="354" width="48" height="8" rx="4" fill="#3a4f7a" opacity="0.8"/>
      <rect x="176" y="88" width="184" height="300" rx="10" fill="none" stroke="#E8B339" stroke-width="3.5" opacity="0.52"/>
      <rect x="206" y="148" width="124" height="16" rx="8" fill="#f4ede0"/>
      <rect x="226" y="182" width="84" height="12" rx="6" fill="#E8B339" opacity="0.92"/>
      <line x1="234" y1="224" x2="302" y2="224" stroke="#f4ede0" stroke-width="3" stroke-linecap="round" opacity="0.45"/>
      <path d="M268 256 L284 272 L268 288 L252 272 Z" fill="#E8B339" opacity="0.88"/>
    </g>
  </g>
</svg>
`;
}

function renderSvgToPng(svgPath, pngPath, fontConfigPath) {
  const env = { ...process.env, FONTCONFIG_FILE: fontConfigPath };
  const attempts = [
    ["rsvg-convert", ["-w", "1200", "-h", "630", "-f", "png", "-o", pngPath, svgPath]],
    ["magick", ["-background", "none", "-density", "144", svgPath, "-resize", "1200x630!", pngPath]],
    ["convert", ["-background", "none", "-density", "144", svgPath, "-resize", "1200x630!", pngPath]],
  ];

  let lastErr = null;
  for (const [bin, args] of attempts) {
    try {
      execFileSync(bin, args, { env, stdio: "pipe" });
      return bin;
    } catch (err) {
      if (err && err.code === "ENOENT") {
        lastErr = err;
        continue;
      }
      throw err;
    }
  }
  throw new Error(
    `Could not rasterize OG card SVG (install librsvg's rsvg-convert or ImageMagick): ${lastErr?.message || "no renderer found"}`
  );
}

const version = readProjectVersion();
const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "clothbound-og-"));
try {
  const svgPath = path.join(tmpDir, "og-card.svg");
  const fontConfigPath = path.join(tmpDir, "fonts.conf");
  const fontConfig = `<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
  <include ignore_missing="yes">/etc/fonts/fonts.conf</include>
  <dir>${escapeXml(fontsDir)}</dir>
  <cachedir>${escapeXml(path.join(tmpDir, "fc-cache"))}</cachedir>
</fontconfig>
`;
  fs.writeFileSync(fontConfigPath, fontConfig, "utf8");
  fs.writeFileSync(svgPath, buildOgSvg(version), "utf8");

  const renderer = renderSvgToPng(svgPath, outPngPath, fontConfigPath);
  const bytes = fs.statSync(outPngPath).size;
  console.log(`Generated ${path.relative(repoDir, outPngPath)} (v${version}, 1200x630, ${bytes} bytes via ${renderer})`);
} finally {
  fs.rmSync(tmpDir, { recursive: true, force: true });
}
