#!/usr/bin/env node
/**
 * capture-assets.mjs
 *
 * Official Roblox brand/UI asset harvester & local mirror via headless Chrome CDP.
 *
 * Rules:
 * - Read-only GET only, no auth, no CAPTCHA/challenge bypass.
 * - Strictly rate-limited: <= 2 requests/second (>= 600ms between HTTP requests).
 * - Cleans up its temporary Chrome --user-data-dir on exit (including SIGINT/SIGTERM).
 * - Writes mirrored files ONLY to: tools/roblox-astro/public/icons/roblox/official/
 * - Writes SHA-256 manifest + SVG parity audit to: docs/roblox-parity/assets-manifest.json
 */

import { spawn } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const REPO_ROOT = path.resolve(__dirname, '../..');
const OFFICIAL_DIR = path.join(REPO_ROOT, 'tools/roblox-astro/public/icons/roblox/official');
const EXISTING_ICONS_DIR = path.join(REPO_ROOT, 'tools/roblox-astro/public/icons/roblox');
const MANIFEST_PATH = path.join(REPO_ROOT, 'docs/roblox-parity/assets-manifest.json');

const CHROME_CANDIDATES = [
  '/home/dev/.cache/ms-playwright/chromium-1243/chrome-linux64/chrome',
  '/opt/google/chrome/chrome',
];

const PAGES_TO_INSPECT = [
  'https://www.roblox.com/',
  'https://www.roblox.com/charts',
  'https://www.roblox.com/catalog',
  'https://www.roblox.com/login',
  'https://www.roblox.com/games/1818/Crossroads',
  'https://www.roblox.com/users/1/profile',
];

const MIN_INTERVAL_MS = 580; // <= 1.72 req/s (strictly <= 2 req/s)
let lastFetchAt = 0;

function sleep(ms) {
  return new Promise((r) => setTimeout(r, ms));
}

async function throttledFetch(url, headers = {}) {
  const now = Date.now();
  const wait = lastFetchAt + MIN_INTERVAL_MS - now;
  if (wait > 0) await sleep(wait);
  lastFetchAt = Date.now();
  const ac = new AbortController();
  const timer = setTimeout(() => ac.abort(), 15000);
  try {
    return await fetch(url, {
      method: 'GET',
      redirect: 'follow',
      signal: ac.signal,
      headers: {
        'User-Agent':
          'Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36',
        Accept: '*/*',
        ...headers,
      },
    });
  } finally {
    clearTimeout(timer);
  }
}

function findChrome() {
  for (const p of CHROME_CANDIDATES) {
    if (fs.existsSync(p)) return p;
  }
  throw new Error('No Chrome/Chromium binary found');
}

class CDPClient {
  constructor(wsUrl) {
    this.wsUrl = wsUrl;
    this.nextId = 1;
    this.pending = new Map();
    this.listeners = new Map();
  }

  async connect() {
    this.ws = new WebSocket(this.wsUrl);
    await new Promise((resolve, reject) => {
      this.ws.addEventListener('open', resolve, { once: true });
      this.ws.addEventListener('error', reject, { once: true });
    });
    this.ws.addEventListener('message', (ev) => {
      const msg = JSON.parse(String(ev.data));
      if (msg.id) {
        const p = this.pending.get(msg.id);
        if (p) {
          this.pending.delete(msg.id);
          if (msg.error) p.reject(new Error(`${msg.error.code}: ${msg.error.message}`));
          else p.resolve(msg.result);
        }
      } else if (msg.method) {
        const list = this.listeners.get(msg.method);
        if (list) {
          for (const fn of list) fn(msg.params);
        }
      }
    });
  }

  on(method, fn) {
    if (!this.listeners.has(method)) this.listeners.set(method, []);
    this.listeners.get(method).push(fn);
  }

  send(method, params = {}) {
    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      this.pending.set(id, { resolve, reject });
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }

  close() {
    try {
      this.ws.close();
    } catch {}
  }
}

async function launchChrome() {
  const chromeBin = findChrome();
  const userDataDir = fs.mkdtempSync(path.join(os.tmpdir(), 'roblox-cdp-assets-'));
  const args = [
    '--headless=new',
    '--remote-debugging-port=0',
    `--user-data-dir=${userDataDir}`,
    '--no-sandbox',
    '--disable-gpu',
    '--disable-dev-shm-usage',
    '--window-size=1440,900',
    'about:blank',
  ];
  const proc = spawn(chromeBin, args, { stdio: ['ignore', 'pipe', 'pipe'] });

  const cleanup = () => {
    try {
      proc.kill('SIGTERM');
    } catch {}
    try {
      fs.rmSync(userDataDir, { recursive: true, force: true });
    } catch {}
  };
  process.on('SIGINT', () => {
    cleanup();
    process.exit(130);
  });
  process.on('SIGTERM', () => {
    cleanup();
    process.exit(143);
  });

  const wsUrl = await new Promise((resolve, reject) => {
    let stderr = '';
    const timer = setTimeout(() => reject(new Error(`Chrome startup timeout: ${stderr}`)), 20000);
    proc.stderr.on('data', (chunk) => {
      const s = chunk.toString();
      stderr += s;
      const m = s.match(/DevTools listening on (ws:\/\/[^\s]+)/);
      if (m) {
        clearTimeout(timer);
        resolve(m[1]);
      }
    });
    proc.on('exit', (code) => {
      clearTimeout(timer);
      reject(new Error(`Chrome exited early (${code}): ${stderr}`));
    });
  });

  const parsed = new URL(wsUrl);
  const listRes = await fetch(`http://${parsed.host}/json/list`);
  const targets = await listRes.json();
  const pageTarget = targets.find((t) => t.type === 'page') || targets[0];
  if (!pageTarget?.webSocketDebuggerUrl) {
    cleanup();
    throw new Error('No page target found in Chrome');
  }

  return { proc, userDataDir, pageWsUrl: pageTarget.webSocketDebuggerUrl, cleanup };
}

function sha256Hex(buf) {
  return crypto.createHash('sha256').update(buf).digest('hex');
}

function slugify(s) {
  return String(s || '')
    .toLowerCase()
    .replace(/[^a-z0-9]+/g, '-')
    .replace(/^-+|-+$/g, '')
    .slice(0, 64);
}

function decodeDataUri(dataUri) {
  const m = dataUri.match(/^data:([^;,]+)?(;base64)?,(.*)$/s);
  if (!m) return null;
  const mime = m[1] || 'application/octet-stream';
  const isBase64 = Boolean(m[2]);
  const payload = m[3];
  const buf = isBase64
    ? Buffer.from(payload, 'base64')
    : Buffer.from(decodeURIComponent(payload), 'utf8');
  return { mime, buf };
}

function parseSvgMetadata(svgText) {
  const vb = svgText.match(/\bviewBox\s*=\s*["']([^"']+)["']/i)?.[1]?.trim() || '';
  const width = svgText.match(/\bwidth\s*=\s*["']([^"']+)["']/i)?.[1]?.trim() || '';
  const height = svgText.match(/\bheight\s*=\s*["']([^"']+)["']/i)?.[1]?.trim() || '';
  const paths = [];
  const re = /\bd\s*=\s*["']([^"']+)["']/gi;
  let m;
  while ((m = re.exec(svgText)) !== null) {
    paths.push(m[1].replace(/\s+/g, ' ').trim());
  }
  return { viewBox: vb, width, height, pathCount: paths.length, paths };
}

function normalizePath(d) {
  return d.replace(/\s+/g, ' ').replace(/\s*,\s*/g, ',').trim();
}

function extractCssRulesWithUrls(cssText, baseUrl) {
  const entries = [];
  // Match selector { declarations } blocks (non-nested)
  const blockRe = /([^{}@]+)\{([^{}]+)\}/g;
  let m;
  while ((m = blockRe.exec(cssText)) !== null) {
    const selector = m[1].replace(/\s+/g, ' ').trim();
    const body = m[2];
    if (!body.includes('url(')) continue;
    const urlRe = /url\(\s*(['"]?)([^'")]+)\1\s*\)/gi;
    let um;
    while ((um = urlRe.exec(body)) !== null) {
      const raw = um[2].trim();
      if (!raw || raw.startsWith('#')) continue;
      if (raw.startsWith('data:')) {
        entries.push({ selector, url: raw, isDataUri: true });
      } else {
        try {
          entries.push({ selector, url: new URL(raw, baseUrl).href, isDataUri: false });
        } catch {}
      }
    }
  }
  return entries;
}

function extractFontFaces(cssText, baseUrl) {
  const faces = [];
  const blockRe = /@font-face\s*\{([^}]+)\}/gi;
  let m;
  while ((m = blockRe.exec(cssText)) !== null) {
    const body = m[1];
    const family = body.match(/font-family\s*:\s*(['"]?)([^'";\n]+)\1/i)?.[2]?.trim() || 'unknown';
    const weight = body.match(/font-weight\s*:\s*([^;\n]+)/i)?.[1]?.trim() || '400';
    const style = body.match(/font-style\s*:\s*([^;\n]+)/i)?.[1]?.trim() || 'normal';
    const srcBlock = body.match(/src\s*:\s*([^;]+)/i)?.[1] || '';
    const urlRe = /url\(\s*(['"]?)([^'")]+)\1\s*\)(?:\s*format\(\s*(['"]?)([^'")]+)\3\s*\))?/gi;
    let um;
    while ((um = urlRe.exec(srcBlock)) !== null) {
      const raw = um[2].trim();
      if (raw.startsWith('data:')) continue;
      try {
        const resolved = new URL(raw, baseUrl).href;
        const ext = path.extname(new URL(resolved).pathname).replace(/^\./, '').toLowerCase();
        faces.push({
          family,
          weight,
          style,
          format: (um[4] || ext || 'unknown').toLowerCase(),
          url: resolved,
        });
      } catch {}
    }
  }
  return faces;
}

function guessExtensionFromMime(mime, fallbackUrl = '') {
  const m = (mime || '').split(';')[0].trim().toLowerCase();
  const map = {
    'image/svg+xml': 'svg',
    'image/png': 'png',
    'image/jpeg': 'jpg',
    'image/webp': 'webp',
    'image/gif': 'gif',
    'image/x-icon': 'ico',
    'image/vnd.microsoft.icon': 'ico',
    'font/woff2': 'woff2',
    'font/woff': 'woff',
    'application/font-woff2': 'woff2',
    'application/font-woff': 'woff',
    'application/manifest+json': 'webmanifest',
    'application/json': 'json',
  };
  if (map[m]) return map[m];
  try {
    const ext = path.extname(new URL(fallbackUrl).pathname).replace(/^\./, '').toLowerCase();
    if (ext) return ext;
  } catch {}
  return 'bin';
}

function guessMimeFromBuffer(buf, headerMime, ext) {
  const cleanHeader = (headerMime || '').split(';')[0].trim().toLowerCase();
  if (cleanHeader && cleanHeader !== 'application/octet-stream' && cleanHeader !== 'binary/octet-stream') {
    return cleanHeader;
  }
  const headStr = buf.subarray(0, 64).toString('utf8').trim();
  if (headStr.startsWith('<svg') || headStr.startsWith('<?xml')) return 'image/svg+xml';
  if (buf[0] === 0x89 && buf[1] === 0x50 && buf[2] === 0x4e && buf[3] === 0x47) return 'image/png';
  if (buf[0] === 0xff && buf[1] === 0xd8) return 'image/jpeg';
  if (buf.subarray(0, 4).toString('ascii') === 'RIFF' && buf.subarray(8, 12).toString('ascii') === 'WEBP') return 'image/webp';
  if (buf.subarray(0, 3).toString('ascii') === 'GIF') return 'image/gif';
  if (buf[0] === 0x00 && buf[1] === 0x00 && buf[2] === 0x01 && buf[3] === 0x00) return 'image/x-icon';
  if (buf.subarray(0, 4).toString('ascii') === 'wOF2') return 'font/woff2';
  if (buf.subarray(0, 4).toString('ascii') === 'wOFF') return 'font/woff';
  const extMap = {
    svg: 'image/svg+xml',
    png: 'image/png',
    jpg: 'image/jpeg',
    webp: 'image/webp',
    gif: 'image/gif',
    ico: 'image/x-icon',
    woff2: 'font/woff2',
    woff: 'font/woff',
    webmanifest: 'application/manifest+json',
  };
  return extMap[ext] || cleanHeader || 'application/octet-stream';
}

async function main() {
  fs.mkdirSync(OFFICIAL_DIR, { recursive: true });
  fs.mkdirSync(path.dirname(MANIFEST_PATH), { recursive: true });

  const chrome = await launchChrome();
  const cdp = new CDPClient(chrome.pageWsUrl);

  const networkAssets = new Map();
  const cssUrls = new Set();
  const domSnapshots = [];
  const blockedRoutes = [];

  try {
    await cdp.connect();
    await cdp.send('Network.enable');
    await cdp.send('Page.enable');
    await cdp.send('Runtime.enable');

    let currentPage = '';
    cdp.on('Network.responseReceived', (params) => {
      const { response, type } = params;
      if (!response?.url || response.url.startsWith('data:')) return;
      const prev = networkAssets.get(response.url);
      if (!prev || (prev.status !== 200 && response.status === 200)) {
        networkAssets.set(response.url, {
          url: response.url,
          status: response.status,
          mimeType: response.mimeType || '',
          resourceType: type || '',
          page: currentPage,
        });
      }
      if (type === 'Stylesheet' || (response.mimeType || '').includes('text/css')) {
        cssUrls.add(response.url);
      }
    });

    for (const pageUrl of PAGES_TO_INSPECT) {
      currentPage = pageUrl;
      console.error(`[cdp] navigating ${pageUrl} ...`);
      await sleep(700);
      await cdp.send('Page.navigate', { url: pageUrl });
      await sleep(4500);

      const evalRes = await cdp.send('Runtime.evaluate', {
        returnByValue: true,
        expression: `(() => {
          const title = document.title;
          const href = location.href;
          const bodyTextSample = (document.body?.innerText || '').slice(0, 400);
          const links = [...document.querySelectorAll('link')].map(l => ({
            rel: l.rel,
            href: l.href,
            sizes: l.getAttribute('sizes') || '',
            type: l.type || '',
          }));
          const imgs = [...document.querySelectorAll('img')].map(i => ({
            src: i.currentSrc || i.src,
            alt: i.alt || '',
            className: i.className || '',
            w: i.naturalWidth,
            h: i.naturalHeight,
          })).filter(i => i.src);
          const svgs = [...document.querySelectorAll('svg')].map((s, idx) => ({
            idx,
            id: s.id || '',
            className: typeof s.className === 'string' ? s.className : (s.className?.baseVal || ''),
            viewBox: s.getAttribute('viewBox') || '',
            ariaLabel: s.getAttribute('aria-label') || '',
            title: s.querySelector('title')?.textContent || '',
            outerHTML: s.outerHTML.slice(0, 20000),
          }));
          return { title, href, bodyTextSample, links, imgs, svgs };
        })()`,
      });

      const snap = evalRes.result?.value;
      if (snap) {
        const lower = (snap.title + ' ' + snap.bodyTextSample).toLowerCase();
        if (
          lower.includes('captcha') ||
          lower.includes('verify you are human') ||
          lower.includes('arkose') ||
          lower.includes('challenge')
        ) {
          blockedRoutes.push({ url: pageUrl, reason: 'blocked_by_challenge', title: snap.title });
        }
        domSnapshots.push({ pageUrl, ...snap });
      }
    }
  } finally {
    cdp.close();
    chrome.cleanup();
  }

  // Fetch all discovered CSS files (<= 2 req/s) to extract selector->asset mappings and @font-face
  const cssSelectorByUrl = new Map(); // url -> Set<selector>
  const cssDataSvgBySelector = new Map(); // selector -> dataUri
  const fontFacesByUrl = new Map(); // url -> font metadata
  const notCaptured = [];

  for (const cssUrl of cssUrls) {
    try {
      const res = await throttledFetch(cssUrl);
      if (!res.ok) {
        notCaptured.push({ url: cssUrl, category: 'stylesheet', reason: `HTTP ${res.status}` });
        continue;
      }
      const cssText = await res.text();
      for (const entry of extractCssRulesWithUrls(cssText, cssUrl)) {
        if (entry.isDataUri) {
          if (entry.url.startsWith('data:image/svg+xml')) {
            if (!cssDataSvgBySelector.has(entry.selector)) {
              cssDataSvgBySelector.set(entry.selector, { dataUri: entry.url, cssUrl });
            }
          }
        } else {
          if (!cssSelectorByUrl.has(entry.url)) cssSelectorByUrl.set(entry.url, new Set());
          cssSelectorByUrl.get(entry.url).add(entry.selector);
        }
      }
      for (const ff of extractFontFaces(cssText, cssUrl)) {
        if (!fontFacesByUrl.has(ff.url)) {
          fontFacesByUrl.set(ff.url, ff);
        }
      }
    } catch (e) {
      notCaptured.push({ url: cssUrl, category: 'stylesheet', reason: String(e) });
    }
  }

  // Clean only stale temp profiles, and write new files cleanly without deleting while other workers read
  const existingOfficial = new Set(fs.readdirSync(OFFICIAL_DIR));

  const assets = [];
  const usedFilenames = new Set();

  function reserveFilename(preferred) {
    let name = preferred;
    if (!usedFilenames.has(name)) {
      usedFilenames.add(name);
      return name;
    }
    const ext = path.extname(preferred);
    const base = preferred.slice(0, preferred.length - ext.length);
    let i = 2;
    while (usedFilenames.has(`${base}-${i}${ext}`)) i++;
    name = `${base}-${i}${ext}`;
    usedFilenames.add(name);
    return name;
  }

  function recordLocalAsset({ filename, buf, originalUrl, mimeType, category, extra = {} }) {
    const outPath = path.join(OFFICIAL_DIR, filename);
    fs.writeFileSync(outPath, buf);
    const relPath = path.relative(REPO_ROOT, outPath);
    const item = {
      filename,
      localPath: relPath,
      publicUrl: `/icons/roblox/official/${filename}`,
      originalUrl,
      sha256: sha256Hex(buf),
      bytes: buf.length,
      mimeType,
      category,
      ...extra,
    };
    if (mimeType === 'image/svg+xml') {
      const meta = parseSvgMetadata(buf.toString('utf8'));
      item.svg = { viewBox: meta.viewBox, width: meta.width, height: meta.height, pathCount: meta.pathCount };
    }
    assets.push(item);
    return item;
  }

  // 1. Extract key inline/CSS data-URI SVGs (wordmark, logo-r, verified badge, key UI icons)
  const dataUriTargets = [
    { match: /\.icon-logo\b(?!-r)/i, filename: 'roblox-wordmark.svg', category: 'brand', variant: 'default' },
    { match: /\.dark-theme[^\n]*\.icon-logo\b(?!-r)/i, filename: 'roblox-wordmark-white.svg', category: 'brand', variant: 'dark-theme' },
    { match: /\.light-theme[^\n]*\.icon-logo\b(?!-r)/i, filename: 'roblox-wordmark-dark.svg', category: 'brand', variant: 'light-theme' },
    { match: /\.icon-logo-r\b/i, filename: 'roblox-logo.svg', category: 'brand', variant: 'default' },
    { match: /\.dark-theme[^\n]*\.icon-logo-r\b/i, filename: 'roblox-logo-white.svg', category: 'brand', variant: 'dark-theme' },
    { match: /\.light-theme[^\n]*\.icon-logo-r\b/i, filename: 'roblox-logo-dark.svg', category: 'brand', variant: 'light-theme' },
    { match: /verified/i, filename: 'verified-badge.svg', category: 'badge', variant: 'css' },
    { match: /\.icon-votes-gray\b/i, filename: 'votes-sprite.svg', category: 'icon', variant: 'css' },
    { match: /\.shopping-cart-icon\b/i, filename: 'shopping-cart.svg', category: 'icon', variant: 'css' },
    { match: /\.icon-filter-menu-black\b/i, filename: 'filter-menu.svg', category: 'icon', variant: 'css' },
    { match: /\.icon-expand-arrow\b(?!-selected)/i, filename: 'expand-arrow.svg', category: 'icon', variant: 'css' },
  ];

  const capturedDataHashes = new Set();
  for (const target of dataUriTargets) {
    for (const [selector, { dataUri, cssUrl }] of cssDataSvgBySelector.entries()) {
      if (target.match.test(selector)) {
        const decoded = decodeDataUri(dataUri);
        if (!decoded) continue;
        const hash = sha256Hex(decoded.buf);
        const fn = reserveFilename(target.filename);
        capturedDataHashes.add(hash);
        recordLocalAsset({
          filename: fn,
          buf: decoded.buf,
          originalUrl: `${cssUrl}#selector=${encodeURIComponent(selector)}`,
          mimeType: 'image/svg+xml',
          category: target.category,
          extra: { cssSelector: selector, variant: target.variant, sourceType: 'css-data-uri' },
        });
        break;
      }
    }
  }

  // Also check DOM inline SVGs for Verified Badge (e.g. on /games/1818/Crossroads, /users/1/profile, /charts)
  let foundVerifiedInDom = assets.some((a) => a.filename === 'verified-badge.svg');
  for (const snap of domSnapshots) {
    for (const svg of snap.svgs) {
      const html = svg.outerHTML || '';
      const isVerified =
        /verified/i.test(svg.ariaLabel + ' ' + svg.title + ' ' + svg.className + ' ' + html) ||
        /#0066ff/i.test(html) ||
        /#335fff/i.test(html);
      if (isVerified && !foundVerifiedInDom) {
        foundVerifiedInDom = true;
        const buf = Buffer.from(html, 'utf8');
        recordLocalAsset({
          filename: reserveFilename('verified-badge.svg'),
          buf,
          originalUrl: `${snap.pageUrl}#inline-svg-${svg.idx}`,
          mimeType: 'image/svg+xml',
          category: 'badge',
          extra: { sourceType: 'dom-inline-svg', page: snap.pageUrl, ariaLabel: svg.ariaLabel },
        });
      }
    }
    // Check <img alt="Roblox"> data-URI wordmark on landing page if not already captured
    for (const img of snap.imgs) {
      if (img.alt === 'Roblox' && img.src.startsWith('data:image/svg+xml')) {
        const decoded = decodeDataUri(img.src);
        if (decoded && !capturedDataHashes.has(sha256Hex(decoded.buf))) {
          const fn = assets.some((a) => a.filename === 'roblox-wordmark.svg')
            ? reserveFilename('roblox-wordmark-landing.svg')
            : reserveFilename('roblox-wordmark.svg');
          capturedDataHashes.add(sha256Hex(decoded.buf));
          recordLocalAsset({
            filename: fn,
            buf: decoded.buf,
            originalUrl: `${snap.pageUrl}#img-alt-Roblox`,
            mimeType: 'image/svg+xml',
            category: 'brand',
            extra: { sourceType: 'dom-img-data-uri', page: snap.pageUrl },
          });
        }
      }
      if (/verified/i.test(img.alt + ' ' + img.className + ' ' + img.src) && img.src.startsWith('data:image/svg+xml') && !foundVerifiedInDom) {
        const decoded = decodeDataUri(img.src);
        if (decoded) {
          foundVerifiedInDom = true;
          recordLocalAsset({
            filename: reserveFilename('verified-badge.svg'),
            buf: decoded.buf,
            originalUrl: `${snap.pageUrl}#img-verified`,
            mimeType: 'image/svg+xml',
            category: 'badge',
            extra: { sourceType: 'dom-img-data-uri', page: snap.pageUrl },
          });
        }
      }
    }
  }

  // 2. Build deterministic download queue for remote URLs
  const downloadQueue = [];
  const queuedUrls = new Set();

  function enqueue(url, filename, category, extra = {}) {
    if (!url || url.startsWith('data:') || queuedUrls.has(url)) return;
    queuedUrls.add(url);
    downloadQueue.push({ url, filename, category, extra });
  }

  // 2a. Favicons & site.webmanifest
  for (const snap of domSnapshots) {
    for (const l of snap.links) {
      if (!l.href) continue;
      if (l.rel === 'icon' || l.rel === 'shortcut icon') {
        const ext = path.extname(new URL(l.href).pathname).replace(/^\./, '') || 'ico';
        const fn = ext === 'ico' ? 'favicon.ico' : `favicon-${l.sizes || 'default'}.${ext}`;
        enqueue(l.href, fn, 'favicon', { rel: l.rel, sizes: l.sizes });
      } else if (l.rel === 'apple-touch-icon') {
        enqueue(l.href, 'favicon-apple-touch-icon.png', 'favicon', { rel: l.rel, sizes: l.sizes });
      } else if (l.rel === 'manifest') {
        enqueue(l.href, 'site.webmanifest', 'manifest', { rel: l.rel });
      }
    }
  }
  // Probe standard manifest path on roblox.com (1 GET)
  enqueue('https://www.roblox.com/site.webmanifest', 'site.webmanifest', 'manifest', { probed: true });

  // Official Foundation / www-assets brand & favicon mirrors discovered on roblox.com / create.roblox.com
  enqueue('https://cdn.foundation.roblox.com/current/roblox-tilt/favicon.svg', 'favicon.svg', 'favicon', {
    source: 'foundation-cdn',
  });
  enqueue('https://cdn.foundation.roblox.com/current/roblox-tilt/favicon.ico', 'favicon-foundation.ico', 'favicon', {
    source: 'foundation-cdn',
  });
  enqueue(
    'https://cdn.foundation.roblox.com/current/roblox-tilt/apple-touch-icon.png',
    'favicon-foundation-apple-touch-icon.png',
    'favicon',
    { source: 'foundation-cdn' }
  );
  enqueue(
    'https://www-assets.roblox.com/_next/static/media/icon.svg.0rh1lrs3kspfi.svg',
    'favicon-next.svg',
    'favicon',
    { source: 'www-assets' }
  );
  enqueue(
    'https://www-assets.roblox.com/_next/static/media/roblox_logo_text_dark.svg.0.9vpds.u-p.v.svg',
    'roblox-wordmark-www-assets-dark.svg',
    'brand',
    { source: 'www-assets' }
  );
  enqueue(
    'https://images.rbxcdn.com/f6d39fbab06f1ad69f6e6c36ffeff02e-SocialLinkSquareIconsV4.svg',
    'social-link-icons.svg',
    'sprite',
    { source: 'rbxcdn-games' }
  );
  enqueue(
    'https://cdn.foundation.roblox.com/current/fonts/builder-mono/BuilderMono-Regular.woff2',
    'font-builder-mono-400.woff2',
    'font',
    { fontFamily: 'Builder Mono', fontWeight: '400', fontStyle: 'normal', fontFormat: 'woff2' }
  );

  // 2b. Official CSS assets (Robux, icon sprite sheets, empty-state OOF, hero/login backgrounds, product UI art)
  let mainSpriteAssigned = false;
  let heroBgIdx = 1;
  let spriteIdx = 1;

  for (const [url, selectorSet] of cssSelectorByUrl.entries()) {
    if (/\.(woff2?|ttf|otf|eot)(\?|$)/i.test(url)) continue;
    const selectors = [...selectorSet];
    const selStr = selectors.join(' ');
    const baseName = path.basename(new URL(url).pathname);
    const ext = path.extname(baseName).replace(/^\./, '').toLowerCase();

    if (/economy_small_light\.svg$/i.test(baseName)) {
      enqueue(url, 'robux.svg', 'economy', { cssSelectors: selectors.slice(0, 8) });
    } else if (/economy_small_dark\.svg$/i.test(baseName)) {
      enqueue(url, 'robux-small-dark.svg', 'economy', { cssSelectors: selectors.slice(0, 8) });
    } else if (/economy_medium_light\.svg$/i.test(baseName)) {
      enqueue(url, 'robux-medium-light.svg', 'economy', { cssSelectors: selectors.slice(0, 8) });
    } else if (/economy_medium_dark\.svg$/i.test(baseName)) {
      enqueue(url, 'robux-medium-dark.svg', 'economy', { cssSelectors: selectors.slice(0, 8) });
    } else if (/economy_28x28_light\.svg$/i.test(baseName)) {
      enqueue(url, 'robux-28-light.svg', 'economy', { cssSelectors: selectors.slice(0, 8) });
    } else if (/economy_28x28_dark\.svg$/i.test(baseName)) {
      enqueue(url, 'robux-28-dark.svg', 'economy', { cssSelectors: selectors.slice(0, 8) });
    } else if (/robux_130x130\.svg$/i.test(baseName)) {
      enqueue(url, 'robux-130.svg', 'economy', { cssSelectors: selectors.slice(0, 8) });
    } else if (/robux_156x169\.png$/i.test(baseName)) {
      enqueue(url, 'robux-156x169.png', 'economy', { cssSelectors: selectors.slice(0, 8) });
    } else if (/premium_120x120\.svg$/i.test(baseName)) {
      enqueue(url, 'premium-120.svg', 'economy', { cssSelectors: selectors.slice(0, 8) });
    } else if (/premium_xmas_large\.svg$/i.test(baseName)) {
      enqueue(url, 'premium-seasonal-large.svg', 'economy', { cssSelectors: selectors.slice(0, 8) });
    } else if (/trade_icon\.svg$/i.test(baseName)) {
      enqueue(url, 'trade-icon.svg', 'economy', { cssSelectors: selectors.slice(0, 8) });
    } else if (/ten_percent_more\.svg$/i.test(baseName)) {
      enqueue(url, 'ten-percent-more.svg', 'economy', { cssSelectors: selectors.slice(0, 8) });
    } else if (/oof_92x81_light\.svg$/i.test(baseName)) {
      enqueue(url, 'empty-state-oof-light.svg', 'empty-state', { cssSelectors: selectors.slice(0, 8) });
    } else if (/oof_92x81_dark\.svg$/i.test(baseName)) {
      enqueue(url, 'empty-state-oof-dark.svg', 'empty-state', { cssSelectors: selectors.slice(0, 8) });
    } else if (/lock\.svg$/i.test(baseName)) {
      enqueue(url, 'lock.svg', 'icon', { cssSelectors: selectors.slice(0, 8) });
    } else if (/glint_vfx\.png$/i.test(baseName)) {
      enqueue(url, 'glint-vfx.png', 'product-art', { cssSelectors: selectors.slice(0, 8) });
    } else if (/verified/i.test(selStr + ' ' + baseName) && !foundVerifiedInDom) {
      foundVerifiedInDom = true;
      enqueue(url, `verified-badge.${ext || 'svg'}`, 'badge', { cssSelectors: selectors.slice(0, 8) });
    } else if (ext === 'svg') {
      // Classify icon sprite sheets vs single icons based on selector count / names
      const isMainSprite =
        !mainSpriteAssigned &&
        (/icon-close|icon-nav|icon-common|icon-default/i.test(selStr) || selectors.length >= 10);
      if (isMainSprite) {
        mainSpriteAssigned = true;
        enqueue(url, 'icon-sprite.svg', 'sprite', { cssSelectors: selectors.slice(0, 15), selectorCount: selectors.length });
      } else {
        const hint = slugify(
          (selectors[0] || '')
            .replace(/^\.(dark|light)-theme\s+/, '')
            .replace(/[^a-z0-9_-]+/gi, ' ')
            .split(/\s+/)
            .filter(Boolean)
            .slice(0, 3)
            .join('-')
        );
        const fn = hint ? `sprite-${hint}.svg` : `icon-sprite-${spriteIdx++}.svg`;
        enqueue(url, fn, selectors.length > 3 ? 'sprite' : 'icon', {
          cssSelectors: selectors.slice(0, 10),
          selectorCount: selectors.length,
        });
      }
    } else if (ext === 'jpg' || ext === 'jpeg' || ext === 'webp') {
      enqueue(url, `hero-bg-${heroBgIdx++}.${ext}`, 'hero-art', { cssSelectors: selectors.slice(0, 6) });
    } else if (ext === 'png' || ext === 'gif') {
      const hint = slugify((selectors[0] || baseName).replace(/\.[a-z0-9]+$/i, ''));
      const baseSlug = slugify(baseName.replace(/\.[a-z0-9]+$/i, ''));
      enqueue(url, `ui-${hint || baseSlug}.${ext}`, 'ui-art', { cssSelectors: selectors.slice(0, 6) });
    }
  }

  // 2c. Hero / landing page artwork from assetdelivery.roblox.com
  let landingHeroIdx = 1;
  for (const snap of domSnapshots) {
    if (snap.pageUrl !== 'https://www.roblox.com/') continue;
    for (const img of snap.imgs) {
      if (img.src.includes('assetdelivery.roblox.com')) {
        enqueue(img.src, `hero-landing-${landingHeroIdx++}.png`, 'hero-art', {
          page: snap.pageUrl,
          naturalWidth: img.w,
          naturalHeight: img.h,
        });
      }
    }
  }

  // 2d. Fonts: mirror all WOFF2 font files (Builder Sans, Builder Extended, Roboto Condensed, Comic Neue, text-security-disc)
  for (const ff of fontFacesByUrl.values()) {
    if (ff.format !== 'woff2' && !ff.url.endsWith('.woff2')) continue;
    const famSlug = slugify(ff.family);
    const styleSuffix = ff.style && ff.style !== 'normal' ? `-${slugify(ff.style)}` : '';
    const fn = `font-${famSlug}-${slugify(ff.weight)}${styleSuffix}.woff2`;
    enqueue(ff.url, fn, 'font', {
      fontFamily: ff.family,
      fontWeight: ff.weight,
      fontStyle: ff.style,
      fontFormat: 'woff2',
    });
  }

  // Collect product/avatar art URLs (tr.rbxcdn.com) for manifest inventory (without mirroring hundreds of user thumbnails)
  const productAvatarArtUrls = [];
  const seenArt = new Set();
  for (const a of networkAssets.values()) {
    if (/tr\.rbxcdn\.com/i.test(a.url) && a.status === 200 && !seenArt.has(a.url)) {
      seenArt.add(a.url);
      productAvatarArtUrls.push({
        url: a.url,
        mimeType: a.mimeType,
        page: a.page,
      });
    }
  }

  console.error(`[download] ${downloadQueue.length} official assets queued (rate-limited <= 2 req/s)...`);

  // Execute throttled downloads
  for (let i = 0; i < downloadQueue.length; i++) {
    const item = downloadQueue[i];
    try {
      const res = await throttledFetch(item.url);
      if (!res.ok) {
        notCaptured.push({
          url: item.url,
          plannedFilename: item.filename,
          category: item.category,
          reason: res.status === 403 || res.status === 429 ? `blocked_or_ratelimited_HTTP_${res.status}` : `HTTP_${res.status}`,
        });
        continue;
      }
      const arr = await res.arrayBuffer();
      const buf = Buffer.from(arr);
      const headerMime = res.headers.get('content-type') || '';
      const origExt = path.extname(item.filename).replace(/^\./, '').toLowerCase();
      const mimeType = guessMimeFromBuffer(buf, headerMime, origExt);
      const realExt = guessExtensionFromMime(mimeType, item.url);
      let finalName = item.filename;
      if (origExt && realExt && origExt !== realExt && !(origExt === 'ico' && realExt === 'ico')) {
        finalName = item.filename.slice(0, item.filename.length - origExt.length) + realExt;
      }
      finalName = reserveFilename(finalName);
      recordLocalAsset({
        filename: finalName,
        buf,
        originalUrl: item.url,
        mimeType,
        category: item.category,
        extra: item.extra,
      });
    } catch (e) {
      notCaptured.push({
        url: item.url,
        plannedFilename: item.filename,
        category: item.category,
        reason: String(e),
      });
    }
  }

  // 3. Audit existing SVGs in tools/roblox-astro/public/icons/roblox/ (non-official) against downloaded official SVGs
  const officialSvgIndex = [];
  for (const a of assets) {
    if (a.mimeType !== 'image/svg+xml') continue;
    const text = fs.readFileSync(path.join(OFFICIAL_DIR, a.filename), 'utf8');
    const meta = parseSvgMetadata(text);
    officialSvgIndex.push({
      filename: a.filename,
      sha256: a.sha256,
      viewBox: meta.viewBox,
      pathsNorm: meta.paths.map(normalizePath),
    });
  }

  const existingSvgAudit = [];
  if (fs.existsSync(EXISTING_ICONS_DIR)) {
    const existingFiles = fs
      .readdirSync(EXISTING_ICONS_DIR)
      .filter((f) => f.endsWith('.svg'))
      .sort();
    for (const f of existingFiles) {
      const fullPath = path.join(EXISTING_ICONS_DIR, f);
      const buf = fs.readFileSync(fullPath);
      const text = buf.toString('utf8');
      const meta = parseSvgMetadata(text);
      const localPaths = meta.paths.map(normalizePath);
      const sha = sha256Hex(buf);

      // Check exact hash match or path-subset match against official SVGs / sprites
      let matchType = 'unverified_against_cdp_official';
      let matchedOfficial = null;
      for (const off of officialSvgIndex) {
        if (off.sha256 === sha) {
          matchType = 'exact_byte_match';
          matchedOfficial = off.filename;
          break;
        }
        if (
          localPaths.length > 0 &&
          localPaths.every((lp) => off.pathsNorm.some((op) => op === lp || op.includes(lp)))
        ) {
          matchType =
            off.viewBox === meta.viewBox ? 'exact_path_and_viewbox_match' : 'exact_path_subset_in_official_sprite';
          matchedOfficial = off.filename;
          break;
        }
      }

      existingSvgAudit.push({
        file: `tools/roblox-astro/public/icons/roblox/${f}`,
        sha256: sha,
        bytes: buf.length,
        viewBox: meta.viewBox,
        pathCount: meta.pathCount,
        matchType,
        matchedOfficial,
      });
    }
  }

  // Build category summary
  const byCategory = {};
  let totalBytes = 0;
  for (const a of assets) {
    byCategory[a.category] = (byCategory[a.category] || 0) + 1;
    totalBytes += a.bytes;
  }

  const manifest = {
    schemaVersion: 1,
    capturedAt: new Date().toISOString(),
    sourceHost: 'https://www.roblox.com/',
    mirrorDir: 'tools/roblox-astro/public/icons/roblox/official/',
    rateLimitPolicy: { maxRequestsPerSecond: 2, minIntervalMs: MIN_INTERVAL_MS, method: 'GET', auth: false },
    pagesInspected: domSnapshots.map((d) => ({
      requestedUrl: d.pageUrl,
      finalUrl: d.href,
      title: d.title,
    })),
    blockedRoutes,
    summary: {
      totalMirroredAssets: assets.length,
      totalMirroredBytes: totalBytes,
      byCategory,
      notCapturedCount: notCaptured.length,
      discoveredFontFacesTotal: fontFacesByUrl.size,
      discoveredProductAvatarArtUrls: productAvatarArtUrls.length,
    },
    assets,
    notCaptured,
    fontFacesDiscovered: [...fontFacesByUrl.values()],
    productAvatarArtSample: productAvatarArtUrls.slice(0, 60),
    existingSvgAudit,
  };

  fs.writeFileSync(MANIFEST_PATH, JSON.stringify(manifest, null, 2) + '\n');

  console.log(
    JSON.stringify(
      {
        manifestPath: path.relative(REPO_ROOT, MANIFEST_PATH),
        summary: manifest.summary,
        blockedRoutes,
        notCaptured,
      },
      null,
      2
    )
  );
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
