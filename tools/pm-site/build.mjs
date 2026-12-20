#!/usr/bin/env node
/**
 * Static site & registry builder for https://pm.eli.gift/ (Cloudflare Pages).
 *
 * Outputs into <outDir> (default: /tmp/pm-pages-dist):
 *   - Registry files: /-/v1/catalog, /<pkg>, /sha512/<aa>/<bb>/<hex>.tgz
 *   - Showcase pages: /index.html, /pkg/<slug>/index.html, /pkg/<slug>/files/<file>.html, /pkg/<slug>/raw/<file>
 *   - Crawl/meta:     /agents.txt, /robots.txt, /sitemap.xml, /ads.txt, /404.html, /_headers
 *   - Shared assets:  /assets/style.<hash>.css, /assets/app.<hash>.js, /assets/<slug>/poster.png, icons, screenshots
 */
import { execFileSync } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { renderPosterPng } from "./png.mjs";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ORIGIN = process.env.PM_ORIGIN_URL || "https://pm.int.eli.gift";
const PUBLIC = process.env.PM_PUBLIC_URL || "https://pm.eli.gift";
const GA4_ID = process.env.PM_GA4_ID || "G-CK53145SLH";
const REVIQ_ENABLED = process.env.PM_REVIQ_ENABLED === "1";
const OUT_DIR = process.argv[2] || "/tmp/pm-pages-dist";

// Verbatim AD_SETUP from Fracital/src/server/ad-tag.ts:34-71 (kills rewarded-gate hijack on tabs/links).
const AD_SETUP = `<script data-ad-setup>(function () {
window.__reviqRewardedGate = true;
window.addEventListener("error", function (e) {
var t = e && e.target;
if (t && t.tagName === "SCRIPT" && t.src && t.src.indexOf("rev.iq/") !== -1) window.__frRevFailed = true;
if (t && t.tagName === "SCRIPT" && t.src && t.src.indexOf("doubleclick.net/tag/js/gpt.js") !== -1) window.__frGptFailed = true;
}, true);
var add = EventTarget.prototype.addEventListener;
EventTarget.prototype.addEventListener = function (type, fn, opts) {
if (type === "click" && this instanceof Element && this.hasAttribute("data-google-rewarded") && this.getAttribute("data-av-rewarded") !== "true") return;
return add.call(this, type, fn, opts);
};
var hold = function (e) {
if (!e || e.__held || typeof e.makeRewardedVisible !== "function") return;
e.__held = true;
var show = e.makeRewardedVisible;
e.makeRewardedVisible = function () { return true; };
window.__heldRewarded = { slot: e.slot, show: function () { return show.call(e); } };
window.dispatchEvent(new Event("rewarded-held"));
};
var g = (window.googletag = window.googletag || {});
g.cmd = g.cmd || [];
g.cmd.push(function () {
var p = window.googletag.pubads(), on = p.addEventListener, ds = window.googletag.destroySlots;
if (typeof ds === "function") {
window.googletag.destroySlots = function (slots) {
var h = window.__heldRewarded;
if (h && (!slots || slots.indexOf(h.slot) !== -1)) { window.__heldRewarded = null; window.dispatchEvent(new Event("rewarded-held")); }
return ds.apply(this, arguments);
};
}
p.addEventListener = function (type, fn) {
if (type === "rewardedSlotReady" && typeof fn === "function") return on.call(this, type, function (e) { hold(e); return fn.apply(this, arguments); });
return on.apply(this, arguments);
};
on.call(p, "rewardedSlotReady", hold);
});
})();</script>`;

// Explicit local repo map (7 local checkouts; 2 absent fall back to registry tarball metadata).
const REPO_META = {
  holywisp: {
    dir: "/home/dev/src/holyWisp",
    repoUrl: "https://github.com/Fracital/holyWisp",
    npmUrl: "https://www.npmjs.com/package/holywisp",
    desc: "C11 Wisp v1/v2 relay, HTTP/3 edge server, native npm registry, and CLI",
    benchSummary: [
      ["powermouse install (272 pkgs)", "2.07 ms cold / 0.09 ms warm"],
      ["Fracital install (575 pkgs)", "4.34 ms cold / 0.20 ms warm"],
      ["SystemYA install (932 pkgs)", "7.48 ms cold / 0.32 ms warm"],
      ["12 MiB HTTPS PUT (edge TLS)", "0.10 s (zero hang)"],
    ],
  },
  "@sysce/stomp": {
    dir: "/home/dev/src/powermouse",
    repoUrl: "https://github.com/Fracital/powerMouse",
    npmUrl: "https://www.npmjs.com/package/@sysce/stomp",
    desc: "STomp service-worker web proxy rewriter and native edge module",
    benchSummary: [
      ["hnpm cold / warm (272 pkgs)", "2.07 ms / 0.09 ms"],
    ],
  },
  "@sysce/estrogen": {
    dir: "/home/dev/src/estrogen",
    repoUrl: "https://github.com/Fracital/estrogen",
    npmUrl: "https://www.npmjs.com/package/@sysce/estrogen",
    desc: "Rust/WASM JS/HTML/CSS AST toolchain and bundler",
    benchSummary: [],
  },
  krunknative: {
    dir: "/home/dev/src/KrunkNative",
    repoUrl: "https://github.com/Fracital/KrunkNative",
    npmUrl: "https://www.npmjs.com/package/krunknative",
    desc: "Native C/WASM Krunker engine, SDK, and edge bridge",
    benchSummary: [],
  },
  "@fracital/systemya": {
    dir: "/home/dev/src/SystemYA",
    repoUrl: "https://github.com/Fracital/SystemYA",
    npmUrl: "https://www.npmjs.com/package/@fracital/systemya",
    desc: "SystemYA web frontend built with Astro and TypeScript",
    benchSummary: [
      ["hnpm cold / warm (932 pkgs)", "7.48 ms / 0.32 ms"],
    ],
  },
  "@holyunblocker/sdk": {
    dir: null,
    repoUrl: "https://github.com/Fracital/SystemYA",
    npmUrl: "https://www.npmjs.com/package/@holyunblocker/sdk",
    desc: "Holy Unblocker games catalog SDK",
    benchSummary: [],
  },
  "@mercuryworkshop/epoxy-transport": {
    dir: "/home/dev/src/EpoxyTransport",
    repoUrl: "https://github.com/Fracital/EpoxyTransport",
    npmUrl: "https://www.npmjs.com/package/@mercuryworkshop/epoxy-transport",
    desc: "Fracital fork of Epoxy encrypted proxy transport",
    benchSummary: [],
  },
  "tor-js": {
    dir: "/home/dev/src/tor-js",
    repoUrl: "https://github.com/Fracital/tor-js",
    npmUrl: "https://www.npmjs.com/package/tor-js",
    desc: "Fracital fork of Tor-in-JS / WASM transport",
    benchSummary: [],
  },
  "@titaniumnetwork-dev/ultraviolet": {
    dir: null,
    repoUrl: "https://github.com/titaniumnetwork-dev/Ultraviolet",
    npmUrl: "https://www.npmjs.com/package/@titaniumnetwork-dev/ultraviolet",
    desc: "Ultraviolet proxy headers package (v3.2.10)",
    benchSummary: [],
  },
};

const SAFE_TEXT_EXT = new Set([".md", ".txt", ".c", ".h", ".js", ".mjs", ".ts", ".json", ".toml", ".sh", ".css", ".yml", ".yaml", ".rs"]);
const FORBIDDEN_PATH_RE = /(^|\/)(\.git|node_modules|target|build|dist|\.cache|\.env|acl\.conf|audit\.jsonl|secrets?|private)(\/|$)|\.(pem|key|crt|p12|pfx|sqlite3?|db)$/i;
const MAX_FILES_PER_PKG = 80;
const MAX_FILE_BYTES = 128 * 1024;
const MAX_TOTAL_FILES = 18000;
const MAX_SINGLE_FILE = 20 * 1024 * 1024;

function esc(s) {
  return String(s ?? "")
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/"/g, "&quot;");
}

function slugFor(pkgName) {
  return pkgName.replace(/^@/, "").replace(/\//g, "-").replace(/[^a-z0-9._-]/gi, "-").toLowerCase();
}

function sha256Short(buf) {
  return crypto.createHash("sha256").update(buf).digest("hex").slice(0, 10);
}

function formatBytes(n) {
  if (n < 1024) return `${n} B`;
  if (n < 1024 * 1024) return `${(n / 1024).toFixed(1)} KB`;
  return `${(n / (1024 * 1024)).toFixed(2)} MB`;
}

function headTags({ title, description, canonical, ogImage, isShowcase = true }) {
  const ga4 = `<script async src="https://www.googletagmanager.com/gtag/js?id=${GA4_ID}"></script>
<script>window.dataLayer=window.dataLayer||[];function gtag(){dataLayer.push(arguments);}gtag('js',new Date());gtag('config','${GA4_ID}');</script>`;
  const reviq = isShowcase && REVIQ_ENABLED
    ? `${AD_SETUP}<script src="//js.rev.iq/pm.eli.gift" defer></script>`
    : (isShowcase ? AD_SETUP : "");
  return [
    `<meta charset="utf-8">`,
    `<meta name="viewport" content="width=device-width,initial-scale=1">`,
    `<title>${esc(title)}</title>`,
    `<meta name="description" content="${esc(description)}">`,
    `<link rel="canonical" href="${esc(canonical)}">`,
    `<meta property="og:type" content="website">`,
    `<meta property="og:site_name" content="pm.eli.gift">`,
    `<meta property="og:title" content="${esc(title)}">`,
    `<meta property="og:description" content="${esc(description)}">`,
    `<meta property="og:url" content="${esc(canonical)}">`,
    `<meta property="og:image" content="${esc(ogImage)}">`,
    `<meta property="og:image:width" content="1200">`,
    `<meta property="og:image:height" content="630">`,
    `<meta name="twitter:card" content="summary_large_image">`,
    `<meta name="twitter:title" content="${esc(title)}">`,
    `<meta name="twitter:description" content="${esc(description)}">`,
    `<meta name="twitter:image" content="${esc(ogImage)}">`,
    ga4,
    reviq,
  ].filter(Boolean).join("\n");
}

function sideRailsHtml() {
  const body = (slot) =>
    `<div class="ad-fallback">Sponsor slot (${slot}).<br><a href="https://stomp.fracit.al/" rel="noopener">STomp proxy</a> / <a href="https://holywisp.fracit.al/" rel="noopener">holyWisp</a></div>`;
  return `
<aside class="ad-rail ad-rail-left" data-ad-rail aria-label="Advertisement">
  <div class="ad-rail-head"><span>ad</span><button class="ad-rail-close" type="button" data-ad-close title="Dismiss">x</button></div>
  <div data-reviq-slot="left">${body("left")}</div>
</aside>
<aside class="ad-rail ad-rail-right" data-ad-rail aria-label="Advertisement">
  <div class="ad-rail-head"><span>ad</span><button class="ad-rail-close" type="button" data-ad-close title="Dismiss">x</button></div>
  <div data-reviq-slot="right">${body("right")}</div>
</aside>`;
}

function readGitCommits(repoDir, limit = 40) {
  if (!repoDir || !fs.existsSync(path.join(repoDir, ".git"))) return [];
  try {
    const out = execFileSync(
      "git",
      ["-C", repoDir, "log", `-n`, String(limit), "--format=%h%x1f%ad%x1f%an%x1f%s", "--date=short"],
      { encoding: "utf8", timeout: 5000 },
    );
    return out
      .split(/\r?\n/)
      .filter(Boolean)
      .map((line) => {
        const [hash, date, author, subject] = line.split("\x1f");
        return { hash, date, author, subject };
      });
  } catch {
    return [];
  }
}

function listSafeFiles(repoDir) {
  if (!repoDir || !fs.existsSync(repoDir)) return [];
  const results = [];
  function walk(rel) {
    if (results.length >= MAX_FILES_PER_PKG) return;
    const full = rel ? path.join(repoDir, rel) : repoDir;
    let entries = [];
    try {
      entries = fs.readdirSync(full, { withFileTypes: true });
    } catch {
      return;
    }
    entries.sort((a, b) => a.name.localeCompare(b.name));
    for (const ent of entries) {
      if (results.length >= MAX_FILES_PER_PKG) return;
      const childRel = rel ? `${rel}/${ent.name}` : ent.name;
      if (FORBIDDEN_PATH_RE.test(childRel)) continue;
      if (ent.isDirectory()) {
        walk(childRel);
      } else if (ent.isFile()) {
        const ext = path.extname(ent.name).toLowerCase();
        if (!SAFE_TEXT_EXT.has(ext) && ent.name !== "README.md" && ent.name !== "AGENTS.md") continue;
        const childFull = path.join(repoDir, childRel);
        try {
          const st = fs.statSync(childFull);
          if (st.size > MAX_FILE_BYTES) continue;
          results.push({ rel: childRel, full: childFull, size: st.size });
        } catch {}
      }
    }
  }
  walk("");
  return results;
}

function detectMedia(repoDir) {
  if (!repoDir || !fs.existsSync(repoDir)) return { poster: null, icon: null, gallery: [] };
  const candidates = [];
  const scanDirs = ["", "docs/assets", "docs/assets/bench", "public", "dist/owned-pages", "dist/web"];
  for (const sub of scanDirs) {
    const dir = sub ? path.join(repoDir, sub) : repoDir;
    if (!fs.existsSync(dir)) continue;
    let ents = [];
    try {
      ents = fs.readdirSync(dir, { withFileTypes: true });
    } catch {
      continue;
    }
    for (const ent of ents) {
      if (!ent.isFile()) continue;
      const lower = ent.name.toLowerCase();
      if (!/\.(png|jpg|jpeg|webp)$/i.test(lower)) continue;
      const full = path.join(dir, ent.name);
      try {
        const st = fs.statSync(full);
        if (st.size > 4 * 1024 * 1024) continue;
        candidates.push({ name: lower, rel: sub ? `${sub}/${ent.name}` : ent.name, full, size: st.size });
      } catch {}
    }
  }
  const poster = candidates.find((c) => /poster|banner|og/.test(c.name) && c.name.endsWith(".png")) || null;
  const icon = candidates.find((c) => /favicon|icon|logo/.test(c.name) && c.name.endsWith(".png")) || null;
  const gallery = candidates.filter((c) => c !== icon).slice(0, 6);
  return { poster, icon, gallery };
}

async function main() {
  const deployedAt = new Date().toISOString();
  fs.rmSync(OUT_DIR, { recursive: true, force: true });
  fs.mkdirSync(path.join(OUT_DIR, "-/v1"), { recursive: true });
  fs.mkdirSync(path.join(OUT_DIR, "assets"), { recursive: true });
  fs.mkdirSync(path.join(OUT_DIR, "pkg"), { recursive: true });

  // Copy content-hashed style.css and app.js.
  const cssBuf = fs.readFileSync(path.join(__dirname, "style.css"));
  const jsBuf = fs.readFileSync(path.join(__dirname, "app.js"));
  const cssName = `style.${sha256Short(cssBuf)}.css`;
  const jsName = `app.${sha256Short(jsBuf)}.js`;
  fs.writeFileSync(path.join(OUT_DIR, "assets", cssName), cssBuf);
  fs.writeFileSync(path.join(OUT_DIR, "assets", jsName), jsBuf);

  // Pull live catalog from origin.
  const catResp = await fetch(`${ORIGIN}/-/v1/catalog`);
  if (!catResp.ok) throw new Error(`Failed to fetch catalog: HTTP ${catResp.status}`);
  const catalog = await catResp.json();
  const pubPkgs = (catalog.packages || [])
    .filter((p) => p.visibility === "public")
    .sort((a, b) => a.name.localeCompare(b.name));

  fs.writeFileSync(path.join(OUT_DIR, "-/v1/catalog"), JSON.stringify({ packages: pubPkgs }));

  const headerRules = [
    "/*",
    "  X-Content-Type-Options: nosniff",
    "  Referrer-Policy: no-referrer",
    "",
    "/-/v1/catalog",
    "  Content-Type: application/json; charset=utf-8",
    "  Cache-Control: public, max-age=30, stale-while-revalidate=300",
    "",
    "/sha512/*",
    "  Content-Type: application/gzip",
    "  Cache-Control: public, max-age=31536000, immutable",
    "  Accept-Ranges: bytes",
    "",
    "/assets/*.css",
    "  Cache-Control: public, max-age=31536000, immutable",
    "",
    "/assets/*.js",
    "  Cache-Control: public, max-age=31536000, immutable",
    "",
  ];

  // Landing page poster.
  const rootPosterBuf = renderPosterPng({
    title: "PM.ELI.GIFT",
    subtitle: "HOLYWISP PACKAGE REGISTRY",
    version: "",
  });
  fs.writeFileSync(path.join(OUT_DIR, "assets", "poster.png"), rootPosterBuf);

  const sitemapUrls = [`${PUBLIC}/`, `${PUBLIC}/agents.txt`];
  const indexRows = [];
  const agentsLines = [
    "# pm.eli.gift - holyWisp package registry",
    `# deployed: ${deployedAt}`,
    "",
    "install: curl -fsSL https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh",
    "usage: holywisp install",
    "catalog: https://pm.eli.gift/-/v1/catalog",
    "",
    "packages:",
  ];

  for (const p of pubPkgs) {
    const name = p.name;
    const latest = p.latest;
    const slug = slugFor(name);
    const metaInfo = REPO_META[name] || { dir: null, repoUrl: null, npmUrl: null, desc: "", benchSummary: [] };
    const enc = encodeURIComponent(name).replace(/%40/g, "@");
    const mResp = await fetch(`${ORIGIN}/${enc}`);
    if (!mResp.ok) throw new Error(`Failed to fetch packument for ${name}: HTTP ${mResp.status}`);
    const metaRaw = (await mResp.text()).replaceAll(`${ORIGIN}/sha512/`, `${PUBLIC}/sha512/`);
    const metaObj = JSON.parse(metaRaw);

    // Save packument at /<name> for holywisp install / pkg info.
    const metaOutPath = path.join(OUT_DIR, name);
    fs.mkdirSync(path.dirname(metaOutPath), { recursive: true });
    fs.writeFileSync(metaOutPath, metaRaw);
    headerRules.push(`/${name}`, "  Content-Type: application/json; charset=utf-8", "  Cache-Control: public, max-age=30, stale-while-revalidate=300", "");

    // Pull immutable tarball.
    const tUrl = metaObj.versions[latest].dist.tarball;
    const tKey = tUrl.split(`${PUBLIC}/`, 2)[1];
    const tResp = await fetch(`${ORIGIN}/${tKey}`);
    if (!tResp.ok) throw new Error(`Failed to fetch tarball ${tKey}: HTTP ${tResp.status}`);
    const tBuf = Buffer.from(await tResp.arrayBuffer());
    const tOutPath = path.join(OUT_DIR, tKey);
    fs.mkdirSync(path.dirname(tOutPath), { recursive: true });
    fs.writeFileSync(tOutPath, tBuf);

    // Media & poster detection.
    const assetDir = path.join(OUT_DIR, "assets", slug);
    fs.mkdirSync(assetDir, { recursive: true });
    const media = detectMedia(metaInfo.dir);
    let posterRel = `/assets/${slug}/poster.png`;
    if (media.poster) {
      fs.copyFileSync(media.poster.full, path.join(assetDir, "poster.png"));
    } else {
      const pngBuf = renderPosterPng({
        title: name,
        subtitle: metaInfo.desc || "HOLYWISP PACKAGE",
        version: latest,
      });
      fs.writeFileSync(path.join(assetDir, "poster.png"), pngBuf);
    }
    let iconRel = null;
    if (media.icon) {
      fs.copyFileSync(media.icon.full, path.join(assetDir, "icon.png"));
      iconRel = `/assets/${slug}/icon.png`;
    }
    const galleryImgs = [{ src: posterRel, alt: `${name} poster` }];
    media.gallery.forEach((g, idx) => {
      const gExt = path.extname(g.name) || ".png";
      const gFile = `shot-${idx}${gExt}`;
      fs.copyFileSync(g.full, path.join(assetDir, gFile));
      galleryImgs.push({ src: `/assets/${slug}/${gFile}`, alt: g.rel });
    });

    // Docs, commits, safe files.
    const repoDir = metaInfo.dir && fs.existsSync(metaInfo.dir) ? metaInfo.dir : null;
    const readmeText = repoDir && fs.existsSync(path.join(repoDir, "README.md"))
      ? fs.readFileSync(path.join(repoDir, "README.md"), "utf8").slice(0, 64 * 1024)
      : `# ${name}\n\nVersion: ${latest}\nSource: registry tarball (${tUrl})\n`;
    const agentsText = repoDir && fs.existsSync(path.join(repoDir, "AGENTS.md"))
      ? fs.readFileSync(path.join(repoDir, "AGENTS.md"), "utf8").slice(0, 64 * 1024)
      : `No AGENTS.md present in ${name}.\n`;
    const commits = readGitCommits(repoDir, 40);
    const safeFiles = listSafeFiles(repoDir);

    const pkgPageDir = path.join(OUT_DIR, "pkg", slug);
    const filesOutDir = path.join(pkgPageDir, "files");
    const rawOutDir = path.join(pkgPageDir, "raw");
    fs.mkdirSync(filesOutDir, { recursive: true });
    fs.mkdirSync(rawOutDir, { recursive: true });

    const fileListItems = [];
    for (const f of safeFiles) {
      const content = fs.readFileSync(f.full, "utf8");
      const safeRelFlat = f.rel.replace(/\//g, "__");
      fs.writeFileSync(path.join(rawOutDir, safeRelFlat), content);
      const viewerHtml = `<!doctype html><html lang="en"><head>
${headTags({ title: `${f.rel} - ${name} - pm.eli.gift`, description: `Source file ${f.rel} in ${name}`, canonical: `${PUBLIC}/pkg/${slug}/files/${safeRelFlat}.html`, ogImage: `${PUBLIC}${posterRel}` })}
<link rel="stylesheet" href="/assets/${cssName}">
</head><body>
${sideRailsHtml()}
<div class="page-wrap">
  <header class="site-head"><div class="head-row"><h1><a href="/">pm.eli.gift</a> / <a href="/pkg/${slug}/">${esc(name)}</a> / ${esc(f.rel)}</h1><a href="/pkg/${slug}/raw/${esc(safeRelFlat)}">raw</a></div></header>
  <pre class="code-view">${esc(content)}</pre>
  <footer class="site-foot"><span>${formatBytes(f.size)}</span><a href="/pkg/${slug}/#files">back to files</a></footer>
</div>
<script src="/assets/${jsName}" defer></script>
</body></html>`;
      fs.writeFileSync(path.join(filesOutDir, `${safeRelFlat}.html`), viewerHtml);
      fileListItems.push(`<li><a href="/pkg/${slug}/files/${esc(safeRelFlat)}.html">${esc(f.rel)}</a><span>${formatBytes(f.size)} <a href="/pkg/${slug}/raw/${esc(safeRelFlat)}">raw</a></span></li>`);
    }

    const carouselHtml = `<div class="carousel" data-carousel>
  <div class="carousel-stage">
    ${galleryImgs.map((img, i) => `<img src="${esc(img.src)}" alt="${esc(img.alt)}"${i === 0 ? ' class="active"' : ""}>`).join("\n    ")}
  </div>
  <div class="carousel-bar">
    <button type="button" data-carousel-prev>&lt; prev</button>
    <span data-carousel-cap>1/${galleryImgs.length}</span>
    <button type="button" data-carousel-next>next &gt;</button>
  </div>
</div>`;

    const commitsHtml = commits.length > 0
      ? `<table><tr><th>Commit</th><th>Date</th><th>Author</th><th>Message</th></tr>${commits.map((c) => `<tr><td class="commit-hash">${esc(c.hash)}</td><td>${esc(c.date)}</td><td>${esc(c.author)}</td><td>${esc(c.subject)}</td></tr>`).join("")}</table>`
      : `<p>Source: registry tarball (no local git history available).</p>`;

    const benchHtml = metaInfo.benchSummary.length > 0
      ? `<table><tr><th>Benchmark</th><th>Result</th></tr>${metaInfo.benchSummary.map(([k, v]) => `<tr><td>${esc(k)}</td><td>${esc(v)}</td></tr>`).join("")}</table>`
      : `<p>No recorded benchmark table yet for ${esc(name)}.</p>`;

    const links = [
      `<a href="/${esc(name)}">packument (JSON)</a>`,
      `<a href="${esc(tUrl)}">tarball (${formatBytes(tBuf.length)})</a>`,
    ];
    if (metaInfo.repoUrl) links.push(`<a href="${esc(metaInfo.repoUrl)}" rel="noopener">repo</a>`);
    if (metaInfo.npmUrl) links.push(`<a href="${esc(metaInfo.npmUrl)}" rel="noopener">npm</a>`);

    const pkgHtml = `<!doctype html><html lang="en"><head>
${headTags({ title: `${name}@${latest} - pm.eli.gift`, description: metaInfo.desc || `${name} on pm.eli.gift`, canonical: `${PUBLIC}/pkg/${slug}/`, ogImage: `${PUBLIC}${posterRel}` })}
<link rel="stylesheet" href="/assets/${cssName}">
</head><body>
${sideRailsHtml()}
<div class="page-wrap">
  <header class="site-head">
    <div class="head-row">
      <h1>${iconRel ? `<img class="pkg-icon-lg" src="${iconRel}" alt="">` : ""}<a href="/">pm.eli.gift</a> / ${esc(name)} <small>${esc(latest)}</small></h1>
      <span class="deploy-meta">deployed <time datetime="${deployedAt}" data-deployed="${deployedAt}">just now</time></span>
    </div>
    <p>${esc(metaInfo.desc || "")}</p>
    <div class="links-row">${links.join(" ")}</div>
  </header>
  <pre class="install-box">curl -fsSL https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh
holywisp add ${esc(name)}</pre>
  ${carouselHtml}
  <nav class="tabs" data-tabs aria-label="Package sections">
    <a href="#readme" data-tab="readme" class="active">README.md</a>
    <a href="#agents" data-tab="agents">AGENTS.md</a>
    <a href="#files" data-tab="files">Files (${safeFiles.length})</a>
    <a href="#commits" data-tab="commits">Commits (${commits.length})</a>
    <a href="#benchmarks" data-tab="benchmarks">Benchmarks</a>
  </nav>
  <section class="tab-panel" id="readme" data-tab-panel="readme">
    <div class="md-body">${esc(readmeText)}</div>
  </section>
  <section class="tab-panel" id="agents" data-tab-panel="agents">
    <div class="md-body">${esc(agentsText)}</div>
  </section>
  <section class="tab-panel" id="files" data-tab-panel="files">
    ${fileListItems.length > 0 ? `<ul class="file-list">${fileListItems.join("")}</ul>` : `<p>Source: registry tarball.</p>`}
  </section>
  <section class="tab-panel" id="commits" data-tab-panel="commits">
    ${commitsHtml}
  </section>
  <section class="tab-panel" id="benchmarks" data-tab-panel="benchmarks">
    ${benchHtml}
  </section>
  <footer class="site-foot">
    <span><a href="/">all packages</a> | <a href="/agents.txt">agents.txt</a> | <a href="/sitemap.xml">sitemap.xml</a></span>
    <span>pm.eli.gift</span>
  </footer>
</div>
<script src="/assets/${jsName}" defer></script>
</body></html>`;

    fs.writeFileSync(path.join(pkgPageDir, "index.html"), pkgHtml);
    sitemapUrls.push(`${PUBLIC}/pkg/${slug}/`);
    agentsLines.push(`- ${name}@${latest}: ${PUBLIC}/pkg/${slug}/ (${metaInfo.desc || "package"})`);
    indexRows.push(`<tr><td>${iconRel ? `<img class="pkg-icon" src="${iconRel}" alt="">` : ""}<a href="/pkg/${slug}/">${esc(name)}</a></td><td>${esc(latest)}</td><td>${formatBytes(tBuf.length)}</td><td>${esc(metaInfo.desc || "")}</td></tr>`);
  }

  // Landing page.
  const indexHtml = `<!doctype html><html lang="en"><head>
${headTags({ title: "pm.eli.gift - holyWisp package registry", description: "Static package registry and product showcase served from Cloudflare Pages.", canonical: `${PUBLIC}/`, ogImage: `${PUBLIC}/assets/poster.png` })}
<link rel="stylesheet" href="/assets/${cssName}">
</head><body>
${sideRailsHtml()}
<div class="page-wrap">
  <header class="site-head">
    <div class="head-row">
      <h1>pm.eli.gift</h1>
      <span class="deploy-meta">deployed <time datetime="${deployedAt}" data-deployed="${deployedAt}">just now</time></span>
    </div>
    <p>holyWisp package registry and project index (${pubPkgs.length} public packages).</p>
  </header>
  <pre class="install-box">curl -fsSL https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh
holywisp install</pre>
  <table>
    <tr><th>Package</th><th>Latest</th><th>Size</th><th>Summary</th></tr>
    ${indexRows.join("\n    ")}
  </table>
  <footer class="site-foot">
    <span><a href="/-/v1/catalog">catalog (JSON)</a> | <a href="/agents.txt">agents.txt</a> | <a href="/robots.txt">robots.txt</a> | <a href="/sitemap.xml">sitemap.xml</a></span>
    <span>Cloudflare Pages</span>
  </footer>
</div>
<script src="/assets/${jsName}" defer></script>
</body></html>`;

  fs.writeFileSync(path.join(OUT_DIR, "index.html"), indexHtml);
  fs.writeFileSync(path.join(OUT_DIR, "404.html"), `<!doctype html><html lang="en"><head><meta charset="utf-8"><title>404 - pm.eli.gift</title><link rel="stylesheet" href="/assets/${cssName}"></head><body><div class="page-wrap"><h1>404 Not Found</h1><p><a href="/">back to pm.eli.gift</a></p></div></body></html>\n`);
  fs.writeFileSync(path.join(OUT_DIR, "agents.txt"), agentsLines.join("\n") + "\n");
  fs.writeFileSync(path.join(OUT_DIR, "robots.txt"), `User-agent: *\nAllow: /\nSitemap: ${PUBLIC}/sitemap.xml\n`);
  fs.writeFileSync(
    path.join(OUT_DIR, "sitemap.xml"),
    `<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n${sitemapUrls.map((u) => `  <url><loc>${esc(u)}</loc><lastmod>${deployedAt}</lastmod></url>`).join("\n")}\n</urlset>\n`,
  );
  fs.writeFileSync(path.join(OUT_DIR, "ads.txt"), "# Add RevIQ seller lines for pm.eli.gift once approved.\n");
  fs.writeFileSync(path.join(OUT_DIR, "_headers"), headerRules.join("\n") + "\n");

  // Enforce Cloudflare Pages limits.
  let totalFiles = 0;
  let maxBytes = 0;
  function checkBudget(dir) {
    for (const ent of fs.readdirSync(dir, { withFileTypes: true })) {
      const full = path.join(dir, ent.name);
      if (ent.isDirectory()) checkBudget(full);
      else if (ent.isFile()) {
        totalFiles++;
        const sz = fs.statSync(full).size;
        if (sz > maxBytes) maxBytes = sz;
        if (sz > MAX_SINGLE_FILE) throw new Error(`File exceeds 20 MiB cap: ${full} (${sz} B)`);
      }
    }
  }
  checkBudget(OUT_DIR);
  if (totalFiles > MAX_TOTAL_FILES) throw new Error(`Total files exceed ${MAX_TOTAL_FILES}: ${totalFiles}`);

  console.log(`Built pm.eli.gift showcase: ${pubPkgs.length} packages, ${totalFiles} files, max=${formatBytes(maxBytes)}, out=${OUT_DIR}`);
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
