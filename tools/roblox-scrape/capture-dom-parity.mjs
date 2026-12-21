#!/usr/bin/env node
/**
 * Headless Chrome CDP DOM + Interaction Parity Capture for roblox.com
 *
 * Hard rules enforced:
 *  - Read-only: all non-GET/HEAD requests are aborted via Fetch domain.
 *  - Rate-limited: <= 2 req/s for route navigations and CSS fetches.
 *  - No auth, no cookies/tokens logged, no CAPTCHA interaction.
 *  - Isolated ephemeral Chrome profile (never touches port 9222).
 */

import fs from 'node:fs';
import path from 'node:path';
import os from 'node:os';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const REPO_ROOT = path.resolve(__dirname, '../..');
const OUT_DIR = path.join(REPO_ROOT, 'docs/roblox-parity');
const CSS_DIR = path.join(OUT_DIR, 'roblox-css');

const BASE_ORIGIN = 'https://www.roblox.com';
const ROUTES = process.env.ROUTES
  ? process.env.ROUTES.split(',').map((s) => s.trim()).filter(Boolean)
  : [
    '/',
    '/home',
    '/catalog',
    '/games/1818',
    '/login',
    '/signup',
    '/library',
    '/avatar',
    '/develop',
    '/create',
    '/marketplace',
    '/search/users',
  ];
const MERGE_EXISTING = process.env.MERGE_EXISTING === '1';
const SKIP_CSS_DOWNLOAD = process.env.SKIP_CSS_DOWNLOAD === '1';

const VIEWPORT = { width: 1440, height: 900 };
const RATE_LIMIT_MS = 650; // <= 1.54 req/s (strictly <= 2 req/s)
const NAV_TIMEOUT_MS = 25000;
const SETTLE_MS = 2800;

const SENSITIVE_QS_RE = /^(access_token|token|auth|auth_token|id_token|code|signature|sig|x-amz-signature|x-amz-security-token|roblosecurity|cookie|session|password|secret|csrf)$/i;

function sanitizeUrl(raw) {
  if (!raw || typeof raw !== 'string') return '';
  if (raw.startsWith('data:')) return `data:...(${raw.length} chars)`;
  try {
    const u = new URL(raw);
    for (const k of Array.from(u.searchParams.keys())) {
      if (SENSITIVE_QS_RE.test(k)) u.searchParams.set(k, '[REDACTED]');
    }
    return u.toString();
  } catch {
    return raw;
  }
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function findChromeBinary() {
  const candidates = [
    process.env.CHROME_BIN,
    '/home/dev/.cache/ms-playwright/chromium-1243/chrome-linux64/chrome',
    '/opt/google/chrome/chrome',
    '/usr/bin/google-chrome',
    '/usr/bin/chromium',
    '/usr/bin/chromium-browser',
  ].filter(Boolean);
  for (const bin of candidates) {
    if (fs.existsSync(bin)) return bin;
  }
  throw new Error('No Chrome/Chromium binary found');
}

async function launchChrome() {
  const chromeBin = findChromeBinary();
  const userDataDir = fs.mkdtempSync(path.join(os.tmpdir(), 'rbx-dom-parity-'));
  const args = [
    '--headless=new',
    '--no-sandbox',
    '--disable-setuid-sandbox',
    '--disable-dev-shm-usage',
    '--disable-gpu',
    '--disable-background-networking',
    '--disable-default-apps',
    '--disable-extensions',
    '--disable-sync',
    '--no-first-run',
    '--remote-debugging-port=0',
    `--user-data-dir=${userDataDir}`,
    `--window-size=${VIEWPORT.width},${VIEWPORT.height}`,
    'about:blank',
  ];

  const proc = spawn(chromeBin, args, { stdio: ['ignore', 'pipe', 'pipe'] });

  const wsUrl = await new Promise((resolve, reject) => {
    let stderr = '';
    const timer = setTimeout(() => {
      reject(new Error(`Chrome failed to expose DevTools WS within 15s. stderr: ${stderr.slice(-500)}`));
    }, 15000);

    proc.stderr.on('data', (chunk) => {
      stderr += chunk.toString('utf8');
      const m = stderr.match(/DevTools listening on (ws:\/\/[^\s]+)/);
      if (m) {
        clearTimeout(timer);
        resolve(m[1]);
      }
    });
    proc.on('exit', (code) => {
      clearTimeout(timer);
      reject(new Error(`Chrome exited early (${code}): ${stderr.slice(-500)}`));
    });
  });

  const port = new URL(wsUrl).port;
  const cleanup = () => {
    try { proc.kill('SIGKILL'); } catch {}
    try { fs.rmSync(userDataDir, { recursive: true, force: true }); } catch {}
  };
  process.once('exit', cleanup);
  process.once('SIGINT', () => { cleanup(); process.exit(130); });
  process.once('SIGTERM', () => { cleanup(); process.exit(143); });
  return {
    proc,
    port,
    httpBase: `http://127.0.0.1:${port}`,
    userDataDir,
    async close() {
      try {
        proc.kill('SIGTERM');
      } catch {}
      await sleep(300);
      cleanup();
    },
  };
}

class CdpSession {
  constructor(wsUrl) {
    this.wsUrl = wsUrl;
    this.ws = null;
    this.nextId = 1;
    this.pending = new Map();
    this.listeners = new Map();
  }

  async connect() {
    await new Promise((resolve, reject) => {
      const ws = new WebSocket(this.wsUrl);
      this.ws = ws;
      ws.addEventListener('open', () => resolve());
      ws.addEventListener('error', (err) => reject(err));
      ws.addEventListener('message', (ev) => {
        let msg;
        try {
          msg = JSON.parse(typeof ev.data === 'string' ? ev.data : ev.data.toString());
        } catch {
          return;
        }
        if (msg.id) {
          const entry = this.pending.get(msg.id);
          if (entry) {
            this.pending.delete(msg.id);
            if (msg.error) entry.reject(new Error(`${entry.method}: ${msg.error.message}`));
            else entry.resolve(msg.result);
          }
        } else if (msg.method) {
          const handlers = this.listeners.get(msg.method);
          if (handlers) {
            for (const fn of handlers) {
              try {
                fn(msg.params || {});
              } catch {}
            }
          }
        }
      });
    });
  }

  send(method, params = {}, timeoutMs = 15000) {
    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        if (this.pending.has(id)) {
          this.pending.delete(id);
          reject(new Error(`${method} timed out after ${timeoutMs}ms`));
        }
      }, timeoutMs);
      this.pending.set(id, {
        resolve: (v) => { clearTimeout(timer); resolve(v); },
        reject: (e) => { clearTimeout(timer); reject(e); },
        method,
      });
      try {
        this.ws.send(JSON.stringify({ id, method, params }));
      } catch (err) {
        clearTimeout(timer);
        this.pending.delete(id);
        reject(err);
      }
    });
  }

  on(method, fn) {
    if (!this.listeners.has(method)) this.listeners.set(method, new Set());
    this.listeners.get(method).add(fn);
    return () => this.listeners.get(method)?.delete(fn);
  }

  close() {
    try {
      this.ws?.close();
    } catch {}
  }
}

async function createPageSession(httpBase) {
  let res = await fetch(`${httpBase}/json/new?about:blank`, { method: 'PUT' });
  if (!res.ok) res = await fetch(`${httpBase}/json/new?about:blank`);
  const target = await res.json();
  const cdp = new CdpSession(target.webSocketDebuggerUrl);
  await cdp.connect();
  return { cdp, targetId: target.id };
}

async function closePageTarget(httpBase, targetId) {
  try {
    await fetch(`${httpBase}/json/close/${encodeURIComponent(targetId)}`);
  } catch {}
}

/**
 * In-page DOM + CSSOM + Geometry + ARIA + Interaction collector.
 */
const EXTRACT_DOM_SCRIPT = `(() => {
  const num = (v) => {
    const n = parseFloat(v);
    return Number.isFinite(n) ? Math.round(n * 100) / 100 : 0;
  };
  const parseMs = (str) => {
    if (!str || str === '0s' || str === '0ms') return 0;
    const parts = str.split(',').map((s) => s.trim());
    const vals = parts.map((p) => {
      if (p.endsWith('ms')) return parseFloat(p) || 0;
      if (p.endsWith('s')) return (parseFloat(p) || 0) * 1000;
      return 0;
    });
    return Math.round(Math.max(...vals) * 100) / 100;
  };
  const rectOf = (el) => {
    const r = el.getBoundingClientRect();
    return {
      x: Math.round(r.x * 10) / 10,
      y: Math.round(r.y * 10) / 10,
      width: Math.round(r.width * 10) / 10,
      height: Math.round(r.height * 10) / 10,
    };
  };
  const isVisible = (el, cs) => {
    if (!cs) cs = getComputedStyle(el);
    if (cs.display === 'none' || cs.visibility === 'hidden' || cs.opacity === '0') return false;
    const r = el.getBoundingClientRect();
    return r.width > 0 && r.height > 0;
  };
  const sigOf = (el) => {
    const tag = el.tagName.toLowerCase();
    const id = el.id ? '#' + el.id : '';
    const cls = typeof el.className === 'string'
      ? el.className.trim().split(/\\s+/).filter(Boolean).slice(0, 4).map((c) => '.' + c).join('')
      : '';
    return tag + id + cls;
  };
  const ariaOf = (el) => {
    const out = {};
    for (const attr of el.attributes) {
      if (attr.name === 'role' || attr.name === 'tabindex' || attr.name.startsWith('aria-')) {
        out[attr.name] = attr.value;
      }
    }
    return out;
  };
  const styleSummary = (el, cs) => {
    if (!cs) cs = getComputedStyle(el);
    return {
      display: cs.display,
      position: cs.position,
      zIndex: cs.zIndex,
      backgroundColor: cs.backgroundColor,
      color: cs.color,
      fontFamily: cs.fontFamily,
      fontSize: cs.fontSize,
      fontWeight: cs.fontWeight,
      lineHeight: cs.lineHeight,
      letterSpacing: cs.letterSpacing,
      borderRadius: cs.borderRadius,
      border: cs.border,
      borderBottom: cs.borderBottom,
      boxShadow: cs.boxShadow,
      backdropFilter: cs.backdropFilter || cs.webkitBackdropFilter || 'none',
      padding: cs.padding,
      margin: cs.margin,
      gap: cs.gap,
      opacity: cs.opacity,
      transform: cs.transform,
      transitionProperty: cs.transitionProperty,
      transitionDuration: cs.transitionDuration,
      transitionTimingFunction: cs.transitionTimingFunction,
      transitionDelay: cs.transitionDelay,
      animationName: cs.animationName,
      animationDuration: cs.animationDuration,
      animationTimingFunction: cs.animationTimingFunction,
      animationDelay: cs.animationDelay,
      animationIterationCount: cs.animationIterationCount,
    };
  };

  const CATEGORIES = [
    { key: 'topNav', selectors: ['#header', '.rbx-header', 'header', '[role="banner"]', '[data-testid="navigation-header"]'] },
    { key: 'topNavLink', selectors: ['#header a.nav-menu-title', '.rbx-header a.nav-menu-title', '.rbx-navbar a', 'header nav a'] },
    { key: 'topNavSearch', selectors: ['#navbar-search-input', 'input[type="search"]', '#header input', '.navbar-search input'] },
    { key: 'topNavLogo', selectors: ['.icon-logo', '.icon-logo-r', '.navbar-brand', '#header .navbar-header a'] },
    { key: 'sidebar', selectors: ['#navigation', '.rbx-left-col', '[data-testid="left-navigation"]', 'aside nav', '.left-col-list'] },
    { key: 'sidebarLink', selectors: ['#navigation a', '.rbx-left-col a', '.left-col-list a'] },
    { key: 'footer', selectors: ['#footer-container', 'footer', '.footer', '[role="contentinfo"]'] },
    { key: 'footerLink', selectors: ['#footer-container a', 'footer a'] },
    { key: 'gameCard', selectors: ['.game-card-container', '.game-card', '[data-testid="game-tile"]', '.list-item.game-card', '.featured-game-container'] },
    { key: 'gameCardThumb', selectors: ['.game-card-thumb-container', '.game-card-thumb', '.thumbnail-2d-container'] },
    { key: 'catalogCard', selectors: ['.item-card-container', '.item-card', '.catalog-item-container', '[data-testid="item-card"]'] },
    { key: 'primaryButton', selectors: ['.btn-cta-lg', '.btn-cta-md', '.btn-primary-lg', '.btn-primary-md', '.btn-growth-lg', '.btn-common-play-game-lg', 'button[type="submit"]'] },
    { key: 'secondaryButton', selectors: ['.btn-secondary-md', '.btn-secondary-sm', '.btn-control-md', '.btn-control-sm', 'button.btn-secondary-xs'] },
    { key: 'playButton', selectors: ['.btn-common-play-game-lg', '[data-testid="play-button"]', '.game-play-buttons button'] },
    { key: 'input', selectors: ['input[type="text"]', 'input[type="password"]', 'input[type="email"]', '.form-control', 'select.input-field'] },
    { key: 'modal', selectors: ['.modal', '.modal-dialog', '.modal-content', '[role="dialog"]', '[aria-modal="true"]'] },
    { key: 'dropdown', selectors: ['.dropdown-menu', '[role="menu"]', '[role="listbox"]', '.popover', '.rbx-popover-content'] },
    { key: 'toast', selectors: ['.alert', '[role="alert"]', '[role="status"]', '.toast', '.notification-stream-container', '.system-feedback'] },
    { key: 'skeleton', selectors: ['.shimmer', '[class*="shimmer"]', '[class*="skeleton"]', '.spinner', '[class*="loading"]'] },
    { key: 'emptyState', selectors: ['.section-content-off', '[class*="empty"]', '[class*="no-results"]'] },
    { key: 'tabBar', selectors: ['.rbx-tabs-horizontal', '[role="tablist"]', '.nav-tabs'] },
    { key: 'tabItem', selectors: ['.rbx-tab', '[role="tab"]', '.nav-tabs li a'] },
    { key: 'accordion', selectors: ['[aria-expanded]', '[class*="accordion"]', '.filter-panel', '.collapse'] },
    { key: 'loginCard', selectors: ['#login-container', '.login-container', '.signup-container', '#signup-container', '.landing-signup-container', 'form[name="loginForm"]'] },
  ];

  const elements = {};
  for (const cat of CATEGORIES) {
    let found = null;
    let matchedSelector = null;
    let totalMatches = 0;
    for (const sel of cat.selectors) {
      let list = [];
      try { list = Array.from(document.querySelectorAll(sel)); } catch {}
      totalMatches += list.length;
      if (!found && list.length > 0) {
        const vis = list.find((el) => isVisible(el));
        found = vis || list[0];
        matchedSelector = sel;
      }
    }
    if (found) {
      const cs = getComputedStyle(found);
      const r = rectOf(found);
      elements[cat.key] = {
        selector: matchedSelector,
        signature: sigOf(found),
        tag: found.tagName.toLowerCase(),
        visible: isVisible(found, cs),
        matchCount: totalMatches,
        textSample: (found.innerText || found.getAttribute('placeholder') || found.getAttribute('aria-label') || '').trim().slice(0, 80),
        durationMs: Math.max(parseMs(cs.transitionDuration), parseMs(cs.animationDuration)),
        easing: cs.transitionDuration !== '0s' ? cs.transitionTimingFunction : cs.animationTimingFunction,
        delayMs: Math.max(parseMs(cs.transitionDelay), parseMs(cs.animationDelay)),
        geometry: r,
        aria: ariaOf(found),
        styles: styleSummary(found, cs),
      };
    }
  }

  // Scan ALL elements in DOM for non-trivial transitions, animations, z-index, backdrop-filter, aria-*
  const motionElements = [];
  const zIndexLayers = [];
  const backdropElements = [];
  const ariaSummary = {
    roles: {},
    ariaExpandedCount: 0,
    ariaHaspopupCount: 0,
    ariaModalCount: 0,
    ariaLiveCount: 0,
    ariaSelectedCount: 0,
    ariaControlsCount: 0,
    tabindexNegativeCount: 0,
    tabindexZeroCount: 0,
  };

  const allEls = Array.from(document.querySelectorAll('*'));
  for (const el of allEls) {
    const cs = getComputedStyle(el);
    const tDur = parseMs(cs.transitionDuration);
    const aDur = parseMs(cs.animationDuration);
    if ((tDur > 0 && cs.transitionProperty !== 'none') || (aDur > 0 && cs.animationName !== 'none')) {
      if (motionElements.length < 120) {
        motionElements.push({
          signature: sigOf(el),
          visible: isVisible(el, cs),
          transitionProperty: cs.transitionProperty,
          transitionDurationMs: tDur,
          transitionTimingFunction: cs.transitionTimingFunction,
          transitionDelayMs: parseMs(cs.transitionDelay),
          animationName: cs.animationName,
          animationDurationMs: aDur,
          animationTimingFunction: cs.animationTimingFunction,
          animationDelayMs: parseMs(cs.animationDelay),
        });
      }
    }
    const zi = parseInt(cs.zIndex, 10);
    if (Number.isFinite(zi) && zi !== 0 && zIndexLayers.length < 80) {
      zIndexLayers.push({
        signature: sigOf(el),
        position: cs.position,
        zIndex: zi,
        visible: isVisible(el, cs),
      });
    }
    const bf = cs.backdropFilter || cs.webkitBackdropFilter;
    if (bf && bf !== 'none' && backdropElements.length < 40) {
      backdropElements.push({
        signature: sigOf(el),
        backdropFilter: bf,
        backgroundColor: cs.backgroundColor,
        visible: isVisible(el, cs),
      });
    }
    const role = el.getAttribute('role');
    if (role) ariaSummary.roles[role] = (ariaSummary.roles[role] || 0) + 1;
    if (el.hasAttribute('aria-expanded')) ariaSummary.ariaExpandedCount++;
    if (el.hasAttribute('aria-haspopup')) ariaSummary.ariaHaspopupCount++;
    if (el.hasAttribute('aria-modal')) ariaSummary.ariaModalCount++;
    if (el.hasAttribute('aria-live')) ariaSummary.ariaLiveCount++;
    if (el.hasAttribute('aria-selected')) ariaSummary.ariaSelectedCount++;
    if (el.hasAttribute('aria-controls')) ariaSummary.ariaControlsCount++;
    const ti = el.getAttribute('tabindex');
    if (ti === '-1') ariaSummary.tabindexNegativeCount++;
    else if (ti === '0') ariaSummary.tabindexZeroCount++;
  }

  // Collect stylesheets & scripts from DOM
  const stylesheets = Array.from(document.querySelectorAll('link[rel="stylesheet"]'))
    .map((l) => l.href)
    .filter(Boolean);
  const scripts = Array.from(document.querySelectorAll('script[src]'))
    .map((s) => s.src)
    .filter(Boolean);

  // Extract CSS custom properties from :root / html / body
  const rootTokens = {};
  try {
    const rootStyle = getComputedStyle(document.documentElement);
    for (const sheet of Array.from(document.styleSheets)) {
      let rules;
      try { rules = sheet.cssRules; } catch { continue; }
      for (const r of Array.from(rules || [])) {
        if (r.selectorText && (r.selectorText.includes(':root') || r.selectorText.includes('.light-theme') || r.selectorText.includes('.dark-theme'))) {
          for (let i = 0; i < r.style.length; i++) {
            const prop = r.style[i];
            if (prop.startsWith('--')) {
              const val = rootStyle.getPropertyValue(prop).trim() || r.style.getPropertyValue(prop).trim();
              if (val) rootTokens[prop] = val;
            }
          }
        }
      }
    }
  } catch {}

  const bodyCs = getComputedStyle(document.body);
  return {
    title: document.title,
    finalUrl: location.href,
    domNodeCount: allEls.length,
    bodyStyle: {
      backgroundColor: bodyCs.backgroundColor,
      color: bodyCs.color,
      fontFamily: bodyCs.fontFamily,
      fontSize: bodyCs.fontSize,
      lineHeight: bodyCs.lineHeight,
      overflowX: bodyCs.overflowX,
      overflowY: bodyCs.overflowY,
    },
    htmlClasses: document.documentElement.className,
    bodyClasses: document.body.className,
    elements,
    motionElements,
    zIndexLayers: zIndexLayers.sort((a, b) => b.zIndex - a.zIndex),
    backdropElements,
    ariaSummary,
    stylesheets,
    scripts,
    rootTokenCount: Object.keys(rootTokens).length,
    rootTokensSample: Object.fromEntries(Object.entries(rootTokens).slice(0, 120)),
  };
})()`;

async function probeHoverStates(cdp) {
  // Find visible interactive targets and measure style delta on real CDP mouseMoved
  const targetsRes = await cdp.send('Runtime.evaluate', {
    expression: `(() => {
      const sels = [
        ['topNavLink', '#header a.nav-menu-title, .rbx-navbar a, header nav a'],
        ['primaryButton', '.btn-cta-lg, .btn-cta-md, .btn-primary-lg, .btn-primary-md, .btn-growth-lg, .btn-common-play-game-lg, button[type="submit"]'],
        ['secondaryButton', '.btn-secondary-md, .btn-secondary-sm, .btn-control-md'],
        ['gameCard', '.game-card-container, .game-card, [data-testid="game-tile"]'],
        ['catalogCard', '.item-card-container, .item-card'],
        ['tabItem', '.rbx-tab, [role="tab"]'],
        ['footerLink', '#footer-container a, footer a'],
      ];
      const out = [];
      for (const [key, sel] of sels) {
        const list = Array.from(document.querySelectorAll(sel));
        const el = list.find((e) => {
          const r = e.getBoundingClientRect();
          const cs = getComputedStyle(e);
          return r.width > 4 && r.height > 4 && r.top >= 0 && r.bottom <= window.innerHeight && cs.visibility !== 'hidden' && cs.display !== 'none';
        });
        if (el) {
          const r = el.getBoundingClientRect();
          const cs = getComputedStyle(el);
          el.setAttribute('data-parity-probe', key);
          out.push({
            key,
            cx: Math.round(r.left + r.width / 2),
            cy: Math.round(r.top + r.height / 2),
            before: {
              backgroundColor: cs.backgroundColor,
              color: cs.color,
              borderColor: cs.borderColor,
              boxShadow: cs.boxShadow,
              transform: cs.transform,
              opacity: cs.opacity,
              textDecorationLine: cs.textDecorationLine,
              filter: cs.filter,
            },
            transitionDuration: cs.transitionDuration,
            transitionTimingFunction: cs.transitionTimingFunction,
          });
        }
      }
      return out;
    })()`,
    returnByValue: true,
  });

  const targets = targetsRes?.result?.value || [];
  const results = {};

  for (const t of targets) {
    try {
      await cdp.send('Input.dispatchMouseEvent', {
        type: 'mouseMoved',
        x: t.cx,
        y: t.cy,
      });
      await sleep(180);
      const afterRes = await cdp.send('Runtime.evaluate', {
        expression: `(() => {
          const el = document.querySelector('[data-parity-probe="${t.key}"]');
          if (!el) return null;
          const cs = getComputedStyle(el);
          return {
            backgroundColor: cs.backgroundColor,
            color: cs.color,
            borderColor: cs.borderColor,
            boxShadow: cs.boxShadow,
            transform: cs.transform,
            opacity: cs.opacity,
            textDecorationLine: cs.textDecorationLine,
            filter: cs.filter,
          };
        })()`,
        returnByValue: true,
      });
      const after = afterRes?.result?.value;
      if (after) {
        const delta = {};
        for (const k of Object.keys(t.before)) {
          if (t.before[k] !== after[k]) delta[k] = { from: t.before[k], to: after[k] };
        }
        results[t.key] = {
          transitionDuration: t.transitionDuration,
          transitionTimingFunction: t.transitionTimingFunction,
          hoverDelta: delta,
        };
      }
    } catch {}
  }

  // Move mouse away
  try {
    await cdp.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 1, y: 1 });
  } catch {}
  return results;
}

async function probeInteractions(cdp) {
  // Read-only safe interaction probes:
  // 1) Focus search input -> check if dropdown opens, press Escape -> check close
  // 2) Tab switching on [role="tab"] / .rbx-tab (pure client-side)
  // 3) Accordion [aria-expanded] toggle
  // 4) Scroll behavior (sticky header / scroll listeners)
  const report = {};

  // Probe search focus + dropdown + Escape
  const searchProbe = await cdp.send('Runtime.evaluate', {
    expression: `(() => {
      const inp = document.querySelector('#navbar-search-input, input[type="search"]');
      if (!inp) return null;
      const r = inp.getBoundingClientRect();
      if (r.width === 0 || r.height === 0) return null;
      const beforeCs = getComputedStyle(inp);
      inp.focus();
      const afterCs = getComputedStyle(inp);
      return {
        found: true,
        cx: Math.round(r.left + r.width / 2),
        cy: Math.round(r.top + r.height / 2),
        focusDelta: {
          borderColor: beforeCs.borderColor !== afterCs.borderColor ? { from: beforeCs.borderColor, to: afterCs.borderColor } : null,
          boxShadow: beforeCs.boxShadow !== afterCs.boxShadow ? { from: beforeCs.boxShadow, to: afterCs.boxShadow } : null,
          outline: beforeCs.outline !== afterCs.outline ? { from: beforeCs.outline, to: afterCs.outline } : null,
        },
        aria: {
          role: inp.getAttribute('role'),
          ariaLabel: inp.getAttribute('aria-label'),
          ariaAutocomplete: inp.getAttribute('aria-autocomplete'),
          placeholder: inp.getAttribute('placeholder'),
        },
      };
    })()`,
    returnByValue: true,
  });
  if (searchProbe?.result?.value) {
    report.searchFocus = searchProbe.result.value;
    await cdp.send('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 });
    await cdp.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 });
  }

  // Probe tabs
  const tabProbe = await cdp.send('Runtime.evaluate', {
    expression: `(() => {
      const tabs = Array.from(document.querySelectorAll('[role="tab"], .rbx-tab a, .rbx-tabs-horizontal .rbx-tab'));
      if (tabs.length < 2) return null;
      const labels = tabs.slice(0, 6).map((t) => ({
        text: (t.innerText || '').trim().slice(0, 40),
        role: t.getAttribute('role'),
        ariaSelected: t.getAttribute('aria-selected'),
        classes: t.className,
      }));
      return { count: tabs.length, tabs: labels };
    })()`,
    returnByValue: true,
  });
  if (tabProbe?.result?.value) report.tabs = tabProbe.result.value;

  // Probe accordions / aria-expanded controls
  const accProbe = await cdp.send('Runtime.evaluate', {
    expression: `(() => {
      const els = Array.from(document.querySelectorAll('[aria-expanded]'));
      if (!els.length) return null;
      return {
        count: els.length,
        samples: els.slice(0, 8).map((el) => ({
          tag: el.tagName.toLowerCase(),
          text: (el.innerText || el.getAttribute('aria-label') || '').trim().slice(0, 50),
          ariaExpanded: el.getAttribute('aria-expanded'),
          ariaControls: el.getAttribute('aria-controls'),
          ariaHaspopup: el.getAttribute('aria-haspopup'),
        })),
      };
    })()`,
    returnByValue: true,
  });
  if (accProbe?.result?.value) report.expandables = accProbe.result.value;

  // Probe scroll + sticky chrome
  const scrollProbe = await cdp.send('Runtime.evaluate', {
    expression: `(() => {
      const header = document.querySelector('#header, .rbx-header, header');
      const beforeY = header ? header.getBoundingClientRect().top : null;
      const docH = document.documentElement.scrollHeight;
      const winH = window.innerHeight;
      window.scrollTo(0, Math.min(600, Math.max(0, docH - winH)));
      const afterY = header ? header.getBoundingClientRect().top : null;
      const scrolled = window.scrollY;
      window.scrollTo(0, 0);
      return {
        scrollHeight: docH,
        viewportHeight: winH,
        scrollable: docH > winH,
        testedScrollY: scrolled,
        headerSticky: header ? (beforeY === afterY && scrolled > 0) : null,
      };
    })()`,
    returnByValue: true,
  });
  if (scrollProbe?.result?.value) report.scroll = scrollProbe.result.value;

  return report;
}

async function captureRoute(httpBase, routePath, globalBundles) {
  const url = `${BASE_ORIGIN}${routePath}`;
  const { cdp, targetId } = await createPageSession(httpBase);
  const routeCss = new Set();
  const routeJs = new Set();
  const blockedMethods = [];

  try {
    await cdp.send('Page.enable');
    await cdp.send('Network.enable');
    await cdp.send('DOM.enable');
    await cdp.send('Emulation.setDeviceMetricsOverride', {
      width: VIEWPORT.width,
      height: VIEWPORT.height,
      deviceScaleFactor: 1,
      mobile: false,
    });

    // Enforce strict read-only: abort all non-GET/HEAD requests
    await cdp.send('Fetch.enable', { patterns: [{ urlPattern: '*' }] });
    cdp.on('Fetch.requestPaused', async (ev) => {
      const method = (ev.request?.method || 'GET').toUpperCase();
      if (method !== 'GET' && method !== 'HEAD') {
        blockedMethods.push({ method, url: sanitizeUrl(ev.request?.url || '') });
        try {
          await cdp.send('Fetch.failRequest', { requestId: ev.requestId, errorReason: 'Aborted' });
        } catch {}
        return;
      }
      try {
        await cdp.send('Fetch.continueRequest', { requestId: ev.requestId });
      } catch {}
    });

    let docStatus = 0;
    cdp.on('Network.responseReceived', (ev) => {
      const rUrl = ev.response?.url || '';
      const mime = (ev.response?.mimeType || '').toLowerCase();
      if (ev.type === 'Document' && !docStatus) {
        docStatus = ev.response?.status || 0;
      }
      if (ev.type === 'Stylesheet' || mime.includes('text/css') || /\.css(\?|$)/i.test(rUrl)) {
        const clean = sanitizeUrl(rUrl);
        if (clean.startsWith('http')) {
          routeCss.add(clean);
          globalBundles.css.add(clean);
        }
      } else if (ev.type === 'Script' || mime.includes('javascript') || /\.js(\?|$)/i.test(rUrl)) {
        const clean = sanitizeUrl(rUrl);
        if (clean.startsWith('http')) {
          routeJs.add(clean);
          globalBundles.js.add(clean);
        }
      }
    });

    let loadResolve;
    const loadPromise = new Promise((r) => { loadResolve = r; });
    cdp.on('Page.loadEventFired', () => loadResolve('load'));

    await cdp.send('Page.navigate', { url }, 30000);
    await Promise.race([loadPromise, sleep(NAV_TIMEOUT_MS)]);
    await sleep(SETTLE_MS);

    const domRes = await cdp.send('Runtime.evaluate', {
      expression: EXTRACT_DOM_SCRIPT,
      returnByValue: true,
    });
    const domData = domRes?.result?.value || {};
    for (const s of domData.stylesheets || []) {
      const clean = sanitizeUrl(s);
      if (clean.startsWith('http')) {
        routeCss.add(clean);
        globalBundles.css.add(clean);
      }
    }
    for (const s of domData.scripts || []) {
      const clean = sanitizeUrl(s);
      if (clean.startsWith('http')) {
        routeJs.add(clean);
        globalBundles.js.add(clean);
      }
    }

    const hoverStates = await probeHoverStates(cdp);
    const interactions = await probeInteractions(cdp);

    // Attach hover states onto matching elements
    if (domData.elements) {
      for (const [k, v] of Object.entries(hoverStates)) {
        if (domData.elements[k]) {
          domData.elements[k].states = { hover: v.hoverDelta };
        }
      }
    }

    return {
      route: routePath,
      requestedUrl: url,
      finalUrl: sanitizeUrl(domData.finalUrl || url),
      httpStatus: docStatus,
      title: domData.title || '',
      domNodeCount: domData.domNodeCount || 0,
      htmlClasses: domData.htmlClasses || '',
      bodyClasses: domData.bodyClasses || '',
      bodyStyle: domData.bodyStyle || {},
      elements: domData.elements || {},
      motionElements: domData.motionElements || [],
      zIndexLayers: domData.zIndexLayers || [],
      backdropElements: domData.backdropElements || [],
      ariaSummary: domData.ariaSummary || {},
      interactions,
      hoverStates,
      cssBundles: Array.from(routeCss),
      jsBundles: Array.from(routeJs),
      rootTokenCount: domData.rootTokenCount || 0,
      rootTokensSample: domData.rootTokensSample || {},
      blockedNonGetCount: blockedMethods.length,
    };
  } finally {
    cdp.close();
    await closePageTarget(httpBase, targetId);
  }
}

function safeCssFilename(urlStr, idx) {
  try {
    const u = new URL(urlStr);
    const base = path.basename(u.pathname).replace(/[^a-zA-Z0-9._-]/g, '_') || 'bundle';
    const host = u.hostname.replace(/[^a-zA-Z0-9.-]/g, '_');
    const name = base.endsWith('.css') ? base : `${base}.css`;
    return `${String(idx).padStart(2, '0')}_${host}_${name}`.slice(0, 140);
  } catch {
    return `${String(idx).padStart(2, '0')}_bundle.css`;
  }
}

async function downloadCssBundles(cssUrls) {
  fs.mkdirSync(CSS_DIR, { recursive: true });
  const saved = [];
  let idx = 1;
  for (const url of cssUrls) {
    await sleep(RATE_LIMIT_MS);
    try {
      const res = await fetch(url, {
        method: 'GET',
        headers: {
          'User-Agent': 'Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/134.0.0.0 Safari/537.36',
          Accept: 'text/css,*/*;q=0.1',
        },
      });
      if (!res.ok) {
        saved.push({ url, status: res.status, file: null, bytes: 0 });
        continue;
      }
      const text = await res.text();
      const fname = safeCssFilename(url, idx++);
      const fpath = path.join(CSS_DIR, fname);
      fs.writeFileSync(fpath, text, 'utf8');
      saved.push({ url, status: res.status, file: fname, bytes: Buffer.byteLength(text, 'utf8') });
      console.log(`  [css] ${res.status} ${fname} (${text.length} bytes)`);
    } catch (err) {
      saved.push({ url, status: 0, file: null, bytes: 0, error: String(err.message || err) });
    }
  }
  return saved;
}

async function main() {
  fs.mkdirSync(OUT_DIR, { recursive: true });
  fs.mkdirSync(CSS_DIR, { recursive: true });

  console.log('Launching isolated headless Chrome...');
  const chrome = await launchChrome();
  console.log(`Chrome CDP ready on ${chrome.httpBase}`);

  const globalBundles = { css: new Set(), js: new Set() };
  const routeResults = {};

  try {
    for (const route of ROUTES) {
      console.log(`\n[route] Capturing ${route} ...`);
      try {
        const data = await Promise.race([
          captureRoute(chrome.httpBase, route, globalBundles),
          new Promise((_, rej) => setTimeout(() => rej(new Error('route timeout (45s)')), 45000)),
        ]);
        routeResults[route] = data;
        const elCount = Object.keys(data.elements || {}).length;
        console.log(
          `  -> status=${data.httpStatus} final=${data.finalUrl} dom=${data.domNodeCount} elements=${elCount} motion=${data.motionElements.length} css=${data.cssBundles.length} js=${data.jsBundles.length}`
        );
      } catch (err) {
        console.error(`  -> ERROR on ${route}: ${err.message}`);
        routeResults[route] = { route, error: String(err.message || err), elements: {} };
      }
      await sleep(RATE_LIMIT_MS);
    }
  } finally {
    await chrome.close();
  }

  const rawOutPath = path.join(OUT_DIR, 'raw-capture.json');
  let mergedRoutes = routeResults;
  let prevRaw = null;
  if (MERGE_EXISTING && fs.existsSync(rawOutPath)) {
    prevRaw = JSON.parse(fs.readFileSync(rawOutPath, 'utf8'));
    mergedRoutes = { ...(prevRaw.routes || {}), ...routeResults };
    for (const r of Object.values(mergedRoutes)) {
      for (const u of r.cssBundles || []) globalBundles.css.add(u);
      for (const u of r.jsBundles || []) globalBundles.js.add(u);
    }
  }

  const uniqueCss = Array.from(globalBundles.css).sort();
  const uniqueJs = Array.from(globalBundles.js).sort();
  let downloadedCss = prevRaw?.downloadedCss || [];
  if (!SKIP_CSS_DOWNLOAD) {
    console.log(`\nDownloading ${uniqueCss.length} unique CSS bundles (rate-limited <= 2 req/s)...`);
    downloadedCss = await downloadCssBundles(uniqueCss);
    fs.writeFileSync(
      path.join(CSS_DIR, 'bundles.json'),
      JSON.stringify({ capturedAt: new Date().toISOString(), css: downloadedCss, js: uniqueJs }, null, 2) + '\n',
      'utf8'
    );
  }

  fs.writeFileSync(
    rawOutPath,
    JSON.stringify(
      {
        capturedAt: new Date().toISOString(),
        viewport: VIEWPORT,
        routeCount: Object.keys(mergedRoutes).length,
        routes: mergedRoutes,
        cssBundleCount: uniqueCss.length,
        jsBundleCount: uniqueJs.length,
        downloadedCss,
      },
      null,
      2
    ) + '\n',
    'utf8'
  );

  console.log(`\nRaw capture complete: ${rawOutPath}`);
  console.log(`CSS bundles saved in: ${CSS_DIR}`);
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
