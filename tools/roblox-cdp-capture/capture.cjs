#!/usr/bin/env node
'use strict';

const fs = require('node:fs');
const path = require('node:path');
const http = require('node:http');
const https = require('node:https');
const { createRequire } = require('node:module');

const reqFromRoblox = createRequire('/home/dev/src/roblox/node_modules/');
const WebSocket = reqFromRoblox('ws');

const CDP_BASE = (process.env.CDP_URL || 'http://127.0.0.1:9222').replace(/\/+$/, '');
const BASE_ORIGIN = 'https://www.roblox.com';
const OUT_ROOT = path.join(__dirname, 'out');
const READY_TIMEOUT_MS = Number(process.env.READY_TIMEOUT_MS || 45000);
const POLL_INTERVAL_MS = 500;
const SETTLE_MS = Number(process.env.SETTLE_MS || 3500);
const DEFAULT_ROUTES = [
  '/home',
  '/charts',
  '/catalog',
  '/my/avatar',
  '/users/friends',
  '/communities',
  '/transactions',
  '/inventory',
  '/trades',
  '/users/1/profile',
];

const ROUTES = process.env.ROUTES
  ? process.env.ROUTES.split(',').map((s) => s.trim()).filter(Boolean)
  : DEFAULT_ROUTES;

const SENSITIVE_QUERY_RE = /^(access_token|token|auth|auth_token|id_token|code|signature|sig|x-amz-signature|x-amz-security-token|roblosecurity|cookie|session|password|secret)$/i;

function sanitizeUrl(rawUrl) {
  if (!rawUrl || typeof rawUrl !== 'string') return '';
  if (rawUrl.startsWith('data:')) {
    const comma = rawUrl.indexOf(',');
    return comma >= 0 ? `${rawUrl.slice(0, Math.min(comma, 64))}...(${rawUrl.length} chars)` : rawUrl.slice(0, 64);
  }
  try {
    const u = new URL(rawUrl);
    for (const key of Array.from(u.searchParams.keys())) {
      if (SENSITIVE_QUERY_RE.test(key)) {
        u.searchParams.set(key, '[REDACTED]');
      }
    }
    return u.toString();
  } catch {
    return rawUrl;
  }
}

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

function httpRequest(method, urlStr) {
  return new Promise((resolve, reject) => {
    const u = new URL(urlStr);
    const mod = u.protocol === 'https:' ? https : http;
    const req = mod.request(
      {
        hostname: u.hostname,
        port: u.port || (u.protocol === 'https:' ? 443 : 80),
        path: u.pathname + u.search,
        method,
      },
      (res) => {
        const chunks = [];
        res.on('data', (c) => chunks.push(c));
        res.on('end', () => {
          resolve({
            status: res.statusCode || 0,
            body: Buffer.concat(chunks).toString('utf8'),
          });
        });
      }
    );
    req.on('error', reject);
    req.end();
  });
}

async function openTarget() {
  const targetUrl = `${CDP_BASE}/json/new?about:blank`;
  let res = await httpRequest('PUT', targetUrl);
  if (res.status === 405 || res.status === 400 || res.status === 404 || res.status >= 500) {
    res = await httpRequest('GET', targetUrl);
  }
  if (res.status < 200 || res.status >= 300) {
    throw new Error(`Failed to open CDP target: HTTP ${res.status} ${res.body.slice(0, 200)}`);
  }
  return JSON.parse(res.body);
}

async function closeTarget(id) {
  if (!id) return;
  try {
    await httpRequest('GET', `${CDP_BASE}/json/close/${encodeURIComponent(id)}`);
  } catch {
    // Best-effort cleanup.
  }
}

class CdpClient {
  constructor(wsUrl) {
    this.wsUrl = wsUrl;
    this.ws = null;
    this.nextId = 1;
    this.pending = new Map();
    this.listeners = new Map();
  }

  connect() {
    return new Promise((resolve, reject) => {
      const ws = new WebSocket(this.wsUrl, {
        perMessageDeflate: false,
        maxPayload: 128 * 1024 * 1024,
      });
      this.ws = ws;
      ws.once('open', () => resolve());
      ws.once('error', (err) => reject(err));
      ws.on('message', (data) => {
        let msg;
        try {
          msg = JSON.parse(data.toString('utf8'));
        } catch {
          return;
        }
        if (msg.id && this.pending.has(msg.id)) {
          const { resolve: res, reject: rej } = this.pending.get(msg.id);
          this.pending.delete(msg.id);
          if (msg.error) {
            rej(new Error(`CDP error ${msg.error.code}: ${msg.error.message}`));
          } else {
            res(msg.result || {});
          }
          return;
        }
        if (msg.method && this.listeners.has(msg.method)) {
          for (const fn of this.listeners.get(msg.method)) {
            fn(msg.params || {});
          }
        }
      });
      ws.on('close', () => {
        for (const { reject: rej } of this.pending.values()) {
          rej(new Error('CDP WebSocket closed'));
        }
        this.pending.clear();
      });
    });
  }

  on(method, fn) {
    if (!this.listeners.has(method)) {
      this.listeners.set(method, []);
    }
    this.listeners.get(method).push(fn);
  }

  send(method, params = {}) {
    return new Promise((resolve, reject) => {
      if (!this.ws || this.ws.readyState !== WebSocket.OPEN) {
        reject(new Error(`CDP socket not open for ${method}`));
        return;
      }
      const id = this.nextId++;
      this.pending.set(id, { resolve, reject });
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }

  close() {
    if (!this.ws) return;
    try {
      this.ws.close();
    } catch {
      // Ignore close errors.
    }
  }
}

const PROBE_EXPR = `(() => {
  const pickStyle = (cs) => ({
    display: cs.display,
    position: cs.position,
    top: cs.top,
    left: cs.left,
    width: cs.width,
    height: cs.height,
    minHeight: cs.minHeight,
    maxWidth: cs.maxWidth,
    margin: cs.margin,
    padding: cs.padding,
    boxSizing: cs.boxSizing,
    overflow: cs.overflow,
    overflowX: cs.overflowX,
    overflowY: cs.overflowY,
    flexDirection: cs.flexDirection,
    alignItems: cs.alignItems,
    justifyContent: cs.justifyContent,
    gap: cs.gap,
    gridTemplateColumns: cs.gridTemplateColumns,
    zIndex: cs.zIndex,
    backgroundColor: cs.backgroundColor,
    backgroundImage: cs.backgroundImage !== 'none' ? cs.backgroundImage.slice(0, 200) : 'none',
    color: cs.color,
    border: cs.border,
    borderRadius: cs.borderRadius,
    boxShadow: cs.boxShadow,
    fontFamily: cs.fontFamily,
    fontSize: cs.fontSize,
    fontWeight: cs.fontWeight,
    lineHeight: cs.lineHeight,
    letterSpacing: cs.letterSpacing,
    colorScheme: cs.colorScheme,
    visibility: cs.visibility,
    opacity: cs.opacity,
  });

  const rectOf = (el) => {
    const r = el.getBoundingClientRect();
    return {
      x: Math.round(r.x * 100) / 100,
      y: Math.round(r.y * 100) / 100,
      width: Math.round(r.width * 100) / 100,
      height: Math.round(r.height * 100) / 100,
      top: Math.round(r.top * 100) / 100,
      right: Math.round(r.right * 100) / 100,
      bottom: Math.round(r.bottom * 100) / 100,
      left: Math.round(r.left * 100) / 100,
    };
  };

  const clsOf = (el) => {
    if (!el || el.className == null) return '';
    if (typeof el.className === 'string') return el.className.trim().slice(0, 200);
    if (typeof el.className.baseVal === 'string') return el.className.baseVal.trim().slice(0, 200);
    return '';
  };

  const shortText = (el, max = 140) => {
    if (!el) return '';
    return (el.innerText || el.textContent || '').replace(/\\s+/g, ' ').trim().slice(0, max);
  };

  // Landmarks
  const landmarkSelectors = [
    ['header', 'header, [role="banner"], #header, .rbx-header, nav#navigation'],
    ['nav', 'nav, [role="navigation"], .rbx-left-col, #navigation-container'],
    ['sidebar', 'aside, [role="complementary"], #left-navigation, .rbx-left-col, #rbx-left-col'],
    ['main', 'main, [role="main"], #container-main, .content, #content'],
    ['footer', 'footer, [role="contentinfo"], #footer-container, .container-footer'],
    ['chat', '#chat-container, .chat-container, [data-testid*="chat" i], .dialog-container'],
    ['modal', '[role="dialog"], [aria-modal="true"], .modal.in, .modal.show, .modal-dialog'],
    ['navbar', '.navbar, .rbx-navbar, .navbar-header, [data-testid*="nav" i]'],
  ];
  const seenLandmarks = new Set();
  const landmarks = [];
  for (const [kind, selector] of landmarkSelectors) {
    let nodes = [];
    try {
      nodes = Array.from(document.querySelectorAll(selector));
    } catch {
      continue;
    }
    for (const el of nodes) {
      if (seenLandmarks.has(el)) continue;
      seenLandmarks.add(el);
      landmarks.push({
        kind,
        tag: el.tagName.toLowerCase(),
        id: el.id || '',
        class: clsOf(el),
        role: el.getAttribute('role') || '',
        ariaLabel: el.getAttribute('aria-label') || '',
        dataTestId: el.getAttribute('data-testid') || '',
        rect: rectOf(el),
        style: pickStyle(getComputedStyle(el)),
      });
      if (landmarks.length >= 60) break;
    }
    if (landmarks.length >= 60) break;
  }

  // Every :root CSS custom property (from computed style + accessible stylesheets)
  const rootPropsMap = new Map();
  const rootCS = getComputedStyle(document.documentElement);
  for (let i = 0; i < rootCS.length; i++) {
    const name = rootCS[i];
    if (name && name.startsWith('--')) {
      rootPropsMap.set(name, rootCS.getPropertyValue(name).trim());
    }
  }
  const bodyCS = document.body ? getComputedStyle(document.body) : null;
  if (bodyCS) {
    for (let i = 0; i < bodyCS.length; i++) {
      const name = bodyCS[i];
      if (name && name.startsWith('--') && !rootPropsMap.has(name)) {
        rootPropsMap.set(name, bodyCS.getPropertyValue(name).trim());
      }
    }
  }
  const stylesheets = [];
  const walkRules = (rules) => {
    let count = 0;
    for (const rule of rules) {
      count++;
      if (rule.style && rule.selectorText && /(?::root|\\bhtml\\b)/.test(rule.selectorText)) {
        for (let i = 0; i < rule.style.length; i++) {
          const prop = rule.style[i];
          if (prop && prop.startsWith('--')) {
            const val = rule.style.getPropertyValue(prop).trim();
            if (val && !rootPropsMap.has(prop)) {
              rootPropsMap.set(prop, val);
            }
          }
        }
      }
      if (rule.cssRules) {
        count += walkRules(rule.cssRules);
      }
    }
    return count;
  };
  for (const sheet of Array.from(document.styleSheets)) {
    const owner = sheet.ownerNode;
    const entry = {
      href: sheet.href || null,
      ownerTag: owner ? owner.tagName.toLowerCase() : null,
      disabled: Boolean(sheet.disabled),
      ruleCount: null,
      error: null,
    };
    try {
      const rules = sheet.cssRules;
      entry.ruleCount = rules ? walkRules(rules) : 0;
    } catch (err) {
      entry.error = String(err && err.name ? err.name : err);
    }
    stylesheets.push(entry);
  }
  const rootCustomProperties = Array.from(rootPropsMap.entries())
    .sort((a, b) => a[0].localeCompare(b[0]))
    .map(([name, value]) => ({ name, value }));

  // Headings, buttons, links, nav text
  const collectTexts = (selector, max) => {
    const out = [];
    const seen = new Set();
    for (const el of Array.from(document.querySelectorAll(selector))) {
      const t = shortText(el, 120);
      if (!t || seen.has(t)) continue;
      seen.add(t);
      out.push(t);
      if (out.length >= max) break;
    }
    return out;
  };
  const headings = Array.from(document.querySelectorAll('h1, h2, h3, h4, h5, h6'))
    .slice(0, 60)
    .map((el) => ({ tag: el.tagName.toLowerCase(), text: shortText(el, 140) }))
    .filter((h) => h.text);
  const buttons = collectTexts('button, [role="button"], input[type="submit"], input[type="button"]', 80);
  const links = collectTexts('a[href]', 120);
  const navTexts = collectTexts('nav a, [role="navigation"] a, #navigation a, .rbx-left-col a', 80);

  // Fonts
  const fonts = [];
  if (document.fonts) {
    for (const f of document.fonts) {
      fonts.push({
        family: f.family,
        weight: f.weight,
        style: f.style,
        status: f.status,
      });
    }
  }

  // First 25 <img>
  const images = Array.from(document.querySelectorAll('img'))
    .slice(0, 25)
    .map((img) => ({
      src: img.currentSrc || img.src || '',
      naturalWidth: img.naturalWidth,
      naturalHeight: img.naturalHeight,
      class: clsOf(img),
      alt: (img.getAttribute('alt') || '').slice(0, 120),
    }));

  // First 30 inline <svg>
  const svgs = Array.from(document.querySelectorAll('svg'))
    .slice(0, 30)
    .map((svg) => ({
      class: clsOf(svg),
      viewBox: svg.getAttribute('viewBox') || '',
      width: svg.getAttribute('width') || Math.round(svg.getBoundingClientRect().width),
      height: svg.getAttribute('height') || Math.round(svg.getBoundingClientRect().height),
      outerHTML: (svg.outerHTML || '').slice(0, 600),
    }));

  // Depth-4 DOM skeleton
  const SKIP_TAGS = new Set(['script', 'style', 'noscript', 'meta', 'link', 'template']);
  const buildSkeleton = (el, depth) => {
    if (!el || el.nodeType !== 1) return null;
    const tag = el.tagName.toLowerCase();
    if (SKIP_TAGS.has(tag)) return null;
    const r = el.getBoundingClientRect();
    const node = {
      tag,
      id: el.id || undefined,
      class: clsOf(el) || undefined,
      role: el.getAttribute('role') || undefined,
      ariaLabel: el.getAttribute('aria-label') || undefined,
      dataTestId: el.getAttribute('data-testid') || undefined,
      w: Math.round(r.width),
      h: Math.round(r.height),
    };
    const childEls = Array.from(el.children).filter((c) => !SKIP_TAGS.has(c.tagName.toLowerCase()));
    if (childEls.length === 0) {
      const txt = shortText(el, 80);
      if (txt) node.text = txt;
    } else if (depth < 4) {
      const children = [];
      for (const c of childEls.slice(0, 40)) {
        const s = buildSkeleton(c, depth + 1);
        if (s) children.push(s);
      }
      if (children.length > 0) node.children = children;
      if (childEls.length > 40) node.truncatedChildren = childEls.length - 40;
    } else {
      node.childCount = childEls.length;
    }
    return node;
  };

  return {
    url: location.href,
    title: document.title,
    readyState: document.readyState,
    viewport: {
      innerWidth: window.innerWidth,
      innerHeight: window.innerHeight,
      scrollWidth: document.documentElement.scrollWidth,
      scrollHeight: document.documentElement.scrollHeight,
      devicePixelRatio: window.devicePixelRatio,
    },
    htmlStyle: pickStyle(rootCS),
    bodyStyle: bodyCS ? pickStyle(bodyCS) : null,
    rootCustomProperties,
    landmarks,
    headings,
    buttons,
    links,
    navTexts,
    fonts,
    stylesheets,
    images,
    svgs,
    skeleton: document.body ? buildSkeleton(document.body, 0) : null,
  };
})()`;

async function captureRoute(route) {
  const startedAt = Date.now();
  const relDir = route.replace(/^\/+/, '') || 'root';
  const outDir = path.join(OUT_ROOT, relDir);
  fs.mkdirSync(outDir, { recursive: true });

  const targetUrl = `${BASE_ORIGIN}${route}`;
  let target = null;
  let client = null;
  const requests = new Map();
  let cookies = null;

  try {
    target = await openTarget();
    if (!target.webSocketDebuggerUrl) {
      throw new Error('Target missing webSocketDebuggerUrl');
    }

    client = new CdpClient(target.webSocketDebuggerUrl);
    await client.connect();

    client.on('Network.requestWillBeSent', (params) => {
      const id = params.requestId;
      const existing = requests.get(id) || {};
      requests.set(id, {
        ...existing,
        url: sanitizeUrl(params.request && params.request.url),
        resourceType: params.type || existing.resourceType || '',
        status: existing.status ?? null,
        mime: existing.mime || '',
        fromDiskCache: existing.fromDiskCache ?? false,
        encodedDataLength: existing.encodedDataLength ?? 0,
      });
    });

    client.on('Network.responseReceived', (params) => {
      const id = params.requestId;
      const r = params.response || {};
      const existing = requests.get(id) || {};
      requests.set(id, {
        ...existing,
        url: sanitizeUrl(r.url || existing.url),
        status: typeof r.status === 'number' ? r.status : existing.status ?? null,
        mime: r.mimeType || existing.mime || '',
        resourceType: params.type || existing.resourceType || '',
        fromDiskCache: Boolean(r.fromDiskCache),
        encodedDataLength:
          typeof r.encodedDataLength === 'number'
            ? r.encodedDataLength
            : existing.encodedDataLength ?? 0,
      });
    });

    client.on('Network.loadingFinished', (params) => {
      const id = params.requestId;
      const existing = requests.get(id);
      if (existing && typeof params.encodedDataLength === 'number') {
        existing.encodedDataLength = params.encodedDataLength;
      }
    });

    client.on('Network.loadingFailed', (params) => {
      const id = params.requestId;
      const existing = requests.get(id) || {
        url: '',
        status: null,
        mime: '',
        resourceType: params.type || '',
        fromDiskCache: false,
        encodedDataLength: 0,
      };
      existing.failed = true;
      existing.errorText = params.errorText || '';
      requests.set(id, existing);
    });

    await client.send('Page.enable');
    await client.send('Network.enable');
    await client.send('Runtime.enable');
    await client.send('Emulation.setDeviceMetricsOverride', {
      width: 1920,
      height: 1080,
      deviceScaleFactor: 1,
      mobile: false,
    });

    await client.send('Page.navigate', { url: targetUrl });

    const deadline = Date.now() + READY_TIMEOUT_MS;
    let readyState = '';
    while (Date.now() < deadline) {
      try {
        const evalRes = await client.send('Runtime.evaluate', {
          expression: 'document.readyState',
          returnByValue: true,
        });
        readyState = evalRes && evalRes.result ? String(evalRes.result.value || '') : '';
        if (readyState === 'complete') break;
      } catch {
        // Page may be mid-navigation; retry.
      }
      await sleep(POLL_INTERVAL_MS);
    }

    await sleep(SETTLE_MS);

    const htmlRes = await client.send('Runtime.evaluate', {
      expression: 'document.documentElement ? document.documentElement.outerHTML : ""',
      returnByValue: true,
    });
    const html = htmlRes && htmlRes.result ? String(htmlRes.result.value || '') : '';
    fs.writeFileSync(path.join(outDir, 'page.html'), html, 'utf8');

    const probeRes = await client.send('Runtime.evaluate', {
      expression: PROBE_EXPR,
      returnByValue: true,
    });
    if (probeRes.exceptionDetails) {
      throw new Error(`Probe evaluation error: ${JSON.stringify(probeRes.exceptionDetails)}`);
    }
    const probe = probeRes && probeRes.result ? probeRes.result.value : {};
    if (probe && Array.isArray(probe.images)) {
      probe.images = probe.images.map((img) => ({ ...img, src: sanitizeUrl(img.src) }));
    }
    if (probe && probe.url) {
      probe.url = sanitizeUrl(probe.url);
    }
    fs.writeFileSync(path.join(outDir, 'probe.json'), JSON.stringify(probe, null, 2), 'utf8');

    const networkList = Array.from(requests.values());
    fs.writeFileSync(path.join(outDir, 'network.json'), JSON.stringify(networkList, null, 2), 'utf8');

    const fullShot = await client.send('Page.captureScreenshot', {
      format: 'png',
      captureBeyondViewport: true,
    });
    fs.writeFileSync(path.join(outDir, 'screenshot.png'), Buffer.from(fullShot.data, 'base64'));

    const vpShot = await client.send('Page.captureScreenshot', {
      format: 'png',
      captureBeyondViewport: false,
    });
    fs.writeFileSync(path.join(outDir, 'viewport.png'), Buffer.from(vpShot.data, 'base64'));

    try {
      const cookieRes = await client.send('Network.getAllCookies');
      cookies = (cookieRes.cookies || []).map((c) => ({
        name: c.name,
        domain: c.domain,
        path: c.path,
        expires: c.expires,
        size: c.size,
        httpOnly: Boolean(c.httpOnly),
        secure: Boolean(c.secure),
        session: Boolean(c.session),
        sameSite: c.sameSite || null,
        priority: c.priority || null,
      }));
    } catch {
      cookies = null;
    }

    const files = fs.readdirSync(outDir).sort();
    return {
      summary: {
        route,
        outDir: path.relative(__dirname, outDir),
        url: targetUrl,
        finalUrl: probe.url || '',
        title: probe.title || '',
        readyState: readyState || probe.readyState || '',
        requestCount: networkList.length,
        rootVarCount: Array.isArray(probe.rootCustomProperties) ? probe.rootCustomProperties.length : 0,
        landmarkCount: Array.isArray(probe.landmarks) ? probe.landmarks.length : 0,
        fontCount: Array.isArray(probe.fonts) ? probe.fonts.length : 0,
        stylesheetCount: Array.isArray(probe.stylesheets) ? probe.stylesheets.length : 0,
        ok: true,
        error: null,
        elapsedMs: Date.now() - startedAt,
        files,
      },
      cookies,
    };
  } catch (err) {
    const networkList = Array.from(requests.values());
    return {
      summary: {
        route,
        outDir: path.relative(__dirname, outDir),
        url: targetUrl,
        finalUrl: '',
        title: '',
        readyState: '',
        requestCount: networkList.length,
        ok: false,
        error: err && err.message ? err.message : String(err),
        elapsedMs: Date.now() - startedAt,
        files: fs.existsSync(outDir) ? fs.readdirSync(outDir).sort() : [],
      },
      cookies,
    };
  } finally {
    if (client) client.close();
    if (target && target.id) await closeTarget(target.id);
  }
}

async function main() {
  fs.mkdirSync(OUT_ROOT, { recursive: true });
  const summaries = [];
  let cookieInventory = null;

  for (const route of ROUTES) {
    process.stdout.write(`[capture] ${route} ... `);
    const { summary, cookies } = await captureRoute(route);
    summaries.push(summary);
    if (!cookieInventory && Array.isArray(cookies)) {
      cookieInventory = cookies;
    }
    if (summary.ok) {
      console.log(
        `ok (${summary.requestCount} reqs, ${summary.files.length} files, ${summary.elapsedMs}ms) title="${summary.title}"`
      );
    } else {
      console.log(`ERROR: ${summary.error}`);
    }
  }

  fs.writeFileSync(
    path.join(OUT_ROOT, 'cookie-inventory.json'),
    JSON.stringify(cookieInventory || [], null, 2),
    'utf8'
  );
  fs.writeFileSync(
    path.join(OUT_ROOT, 'summary.json'),
    JSON.stringify(
      {
        capturedAt: new Date().toISOString(),
        cdpBase: CDP_BASE,
        routes: summaries,
      },
      null,
      2
    ),
    'utf8'
  );

  const failed = summaries.filter((s) => !s.ok);
  console.log(`\nDone: ${summaries.length - failed.length}/${summaries.length} routes ok.`);
  if (failed.length > 0) {
    process.exitCode = 1;
  }
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
