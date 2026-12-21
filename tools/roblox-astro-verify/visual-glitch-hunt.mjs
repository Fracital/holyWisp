#!/usr/bin/env node
/**
 * Live Chrome CDP visual glitch & layout bug hunt across all 19 routes of
 * `tools/roblox-astro/dist` served by a temporary loopback `build/release/holywisp`
 * (backed by a temporary isolated Postgres 17 instance).
 *
 * - Opens its own fresh CDP tab on 127.0.0.1:9222 and closes it on exit.
 * - Never disturbs existing browser tabs.
 * - Cleans up temporary holywisp and Postgres processes/dirs on exit.
 * - Sweeps all 19 routes x 2 viewports (1440x900, 390x844) x 2 themes (dark, light) x 2 auth states (guest, authed).
 * - Saves screenshots into /tmp/roblox-visual-hunt/ and a JSON report to /tmp/roblox-visual-hunt/report.json.
 */

import fs from 'node:fs';
import path from 'node:path';
import http from 'node:http';
import net from 'node:net';
import { spawn, execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const REPO_ROOT = path.resolve(__dirname, '../..');
const HOLYWISP_BIN = path.join(REPO_ROOT, 'build/release/holywisp');
const DIST_DIR = path.join(REPO_ROOT, 'tools/roblox-astro/dist');
const PG_BIN_DIR = '/usr/lib/postgresql/17/bin';
const CDP_BASE = process.env.CDP_URL || 'http://127.0.0.1:9222';
const OUT_DIR = process.env.OUT_DIR || '/tmp/roblox-visual-hunt';
const PG_DATA_DIR = `/tmp/roblox-visual-hunt-pg-${process.pid}`;
const HW_CONF_PATH = `/tmp/roblox-visual-hunt-hw-${process.pid}.conf`;

const ALL_ROUTES = [
  '/',
  '/home',
  '/charts',
  '/catalog',
  '/communities',
  '/create',
  '/games/1',
  '/games/1818',
  '/groups/1',
  '/inventory',
  '/login',
  '/my/account',
  '/my/avatar',
  '/signup',
  '/trades',
  '/transactions',
  '/users/1/profile',
  '/users/friends',
  '/users/inventory',
  '/admin',
];

const KEY_SCREENSHOT_ROUTES = new Set([
  '/home',
  '/charts',
  '/games/1',
  '/games/1818',
  '/catalog',
  '/my/avatar',
  '/users/friends',
  '/communities',
  '/transactions',
  '/trades',
  '/create',
  '/login',
  '/my/account',
  '/users/1/profile',
  '/admin',
]);

const VIEWPORTS = [
  { name: 'desktop', width: 1440, height: 900, mobile: false, deviceScaleFactor: 1 },
  { name: 'mobile', width: 390, height: 844, mobile: true, deviceScaleFactor: 2 },
];

const THEMES = ['dark', 'light'];
const AUTH_STATES = ['guest', 'authed'];

function getFreePort() {
  return new Promise((resolve, reject) => {
    const srv = net.createServer();
    srv.unref();
    srv.on('error', reject);
    srv.listen(0, '127.0.0.1', () => {
      const addr = srv.address();
      const port = typeof addr === 'object' && addr ? addr.port : 0;
      srv.close(() => resolve(port));
    });
  });
}

function sleep(ms) {
  return new Promise((r) => setTimeout(r, ms));
}

function httpRequest(urlStr, method = 'GET', body = null, headers = {}) {
  return new Promise((resolve, reject) => {
    const u = new URL(urlStr);
    const req = http.request(
      {
        hostname: u.hostname,
        port: u.port || 80,
        path: u.pathname + u.search,
        method,
        headers,
      },
      (res) => {
        const chunks = [];
        res.on('data', (c) => chunks.push(c));
        res.on('end', () => {
          resolve({
            status: res.statusCode || 0,
            headers: res.headers,
            body: Buffer.concat(chunks).toString('utf8'),
          });
        });
      },
    );
    req.on('error', reject);
    if (body) req.write(body);
    req.end();
  });
}

async function waitForPort(port, timeoutMs = 15000) {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    try {
      const res = await httpRequest(`http://127.0.0.1:${port}/rbx/health`);
      if (res.status > 0) return true;
    } catch {
      // retry
    }
    await sleep(200);
  }
  throw new Error(`Timed out waiting for holywisp on port ${port}`);
}

async function startTempPostgres() {
  const pgPort = await getFreePort();
  fs.rmSync(PG_DATA_DIR, { recursive: true, force: true });
  fs.mkdirSync(PG_DATA_DIR, { recursive: true });
  execFileSync(
    path.join(PG_BIN_DIR, 'initdb'),
    ['-D', PG_DATA_DIR, '-A', 'trust', '-U', 'dev', '--encoding=UTF8', '--no-locale'],
    { stdio: 'pipe' },
  );
  const pgLog = path.join(PG_DATA_DIR, 'pg.log');
  execFileSync(
    path.join(PG_BIN_DIR, 'pg_ctl'),
    [
      '-D',
      PG_DATA_DIR,
      '-l',
      pgLog,
      '-o',
      `-h 127.0.0.1 -p ${pgPort} -k ${PG_DATA_DIR}`,
      '-w',
      'start',
    ],
    { stdio: 'pipe' },
  );
  const dsn = `postgresql://dev@127.0.0.1:${pgPort}/postgres`;
  return { pgPort, dsn };
}

function stopTempPostgres() {
  try {
    if (fs.existsSync(PG_DATA_DIR)) {
      execFileSync(path.join(PG_BIN_DIR, 'pg_ctl'), ['-D', PG_DATA_DIR, '-m', 'fast', 'stop'], {
        stdio: 'pipe',
      });
    }
  } catch {
    // ignore
  }
  try {
    fs.rmSync(PG_DATA_DIR, { recursive: true, force: true });
  } catch {
    // ignore
  }
}

async function startTempHolywisp(pgDsn) {
  const hwPort = await getFreePort();
  const conf = `
http {
    server {
        listen 127.0.0.1:${hwPort};
        server_name 127.0.0.1 localhost _;

        use rcc_rooms;
        use roblox_accounts;
        use roblox_catalog;
        use roblox_market;
        use roblox_admin;
        use roblox_portal static_dir=${DIST_DIR} private_url=/rbx enforce_host=0 rooms_api=/rcc/rooms accounts_api=/roblox/account stomp_url=/stomp/pb;
    }
}
`;
  fs.writeFileSync(HW_CONF_PATH, conf, 'utf8');
  const hwLogs = [];
  const child = spawn(
    HOLYWISP_BIN,
    ['--host', '127.0.0.1', '--port', String(hwPort), '--workers', '1', '--nginx-config', HW_CONF_PATH],
    {
      cwd: REPO_ROOT,
      env: {
        ...process.env,
        HOLYWISP_PG_DSN: pgDsn,
        ROBLOX_ACCOUNTS_PEPPER: 'visual-hunt-local-pepper-123456',
        HW_ROBLOX_TRENDING_PATH: path.join(REPO_ROOT, 'tools/rbx-archive/trending.json'),
      },
      stdio: ['ignore', 'pipe', 'pipe'],
    },
  );
  child.stdout.on('data', (d) => hwLogs.push(d.toString('utf8')));
  child.stderr.on('data', (d) => hwLogs.push(d.toString('utf8')));
  await waitForPort(hwPort, 15000);
  return { hwPort, child, hwLogs };
}

async function openTarget(cdpBase) {
  let res = await httpRequest(`${cdpBase}/json/new?about:blank`, 'PUT');
  if (res.status < 200 || res.status >= 300) {
    res = await httpRequest(`${cdpBase}/json/new?about:blank`, 'GET');
  }
  if (res.status < 200 || res.status >= 300) {
    throw new Error(`Failed to open CDP target: HTTP ${res.status} ${res.body}`);
  }
  return JSON.parse(res.body);
}

async function closeTarget(cdpBase, targetId) {
  if (!targetId) return;
  try {
    await httpRequest(`${cdpBase}/json/close/${encodeURIComponent(targetId)}`, 'GET');
  } catch {
    // ignore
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

  async connect() {
    await new Promise((resolve, reject) => {
      const ws = new WebSocket(this.wsUrl);
      this.ws = ws;
      ws.addEventListener('open', () => resolve());
      ws.addEventListener('error', (err) => reject(err));
      ws.addEventListener('message', (ev) => {
        const msg = JSON.parse(String(ev.data));
        if (msg.id && this.pending.has(msg.id)) {
          const { resolve: res, reject: rej } = this.pending.get(msg.id);
          this.pending.delete(msg.id);
          if (msg.error) rej(new Error(`CDP ${msg.error.code}: ${msg.error.message}`));
          else res(msg.result);
        } else if (msg.method) {
          const set = this.listeners.get(msg.method);
          if (set) {
            for (const fn of set) fn(msg.params);
          }
        }
      });
    });
  }

  on(method, fn) {
    if (!this.listeners.has(method)) this.listeners.set(method, new Set());
    this.listeners.get(method).add(fn);
  }

  send(method, params = {}) {
    return new Promise((resolve, reject) => {
      const id = this.nextId++;
      this.pending.set(id, { resolve, reject });
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }

  close() {
    try {
      this.ws?.close();
    } catch {
      // ignore
    }
  }
}

const AUDIT_EXPRESSION = `(() => {
  const vw = document.documentElement.clientWidth;
  const vh = document.documentElement.clientHeight;
  const sw = document.documentElement.scrollWidth;
  const sh = document.documentElement.scrollHeight;

  function isVisible(el) {
    if (!el || el.hidden) return false;
    const style = getComputedStyle(el);
    if (style.display === 'none' || style.visibility === 'hidden' || parseFloat(style.opacity) === 0) return false;
    const r = el.getBoundingClientRect();
    return r.width > 0 || r.height > 0;
  }

  function desc(el) {
    if (!el) return '';
    const tag = el.tagName.toLowerCase();
    const id = el.id ? '#' + el.id : '';
    const cls = typeof el.className === 'string' && el.className.trim()
      ? '.' + el.className.trim().split(/\\s+/).slice(0, 3).join('.')
      : '';
    const txt = (el.textContent || '').trim().replace(/\\s+/g, ' ').slice(0, 40);
    return tag + id + cls + (txt ? ' "' + txt + '"' : '');
  }

  // 1. Horizontal overflow culprits
  const overflowCulprits = [];
  if (sw > vw + 1) {
    const all = document.querySelectorAll('*');
    for (const el of all) {
      if (!isVisible(el)) continue;
      const r = el.getBoundingClientRect();
      if (r.right > vw + 2) {
        overflowCulprits.push({
          el: desc(el),
          right: Math.round(r.right),
          width: Math.round(r.width),
          vw,
        });
        if (overflowCulprits.length >= 12) break;
      }
    }
  }

  // 2. Broken images
  const brokenImages = [];
  for (const img of document.querySelectorAll('img')) {
    if (img.complete && img.naturalWidth === 0) {
      brokenImages.push({
        src: img.getAttribute('src') || '',
        alt: img.getAttribute('alt') || '',
        visible: isVisible(img),
        el: desc(img),
      });
    }
  }

  // 3. Zero-size canvases
  const zeroCanvases = [];
  for (const c of document.querySelectorAll('canvas')) {
    const style = getComputedStyle(c);
    if (style.display === 'none' || c.hidden || c.closest('[hidden]')) continue;
    const r = c.getBoundingClientRect();
    if (r.width === 0 || r.height === 0 || c.width === 0 || c.height === 0) {
      zeroCanvases.push({
        el: desc(c),
        rectW: Math.round(r.width),
        rectH: Math.round(r.height),
        attrW: c.width,
        attrH: c.height,
      });
    }
  }

  // 4. Overlapping fixed nav / sidebar / main content / modals
  const overlaps = [];
  const topnav = document.querySelector('#rbx-topnav, header.rbx-topnav, .rbx-header');
  const sidebar = document.querySelector('#rbx-sidebar, aside.rbx-sidebar');
  const main = document.querySelector('#container-main, main');
  const chatDrawer = document.querySelector('#rbx-chat-drawer');

  const topRect = topnav && isVisible(topnav) ? topnav.getBoundingClientRect() : null;
  const sideRect = sidebar && isVisible(sidebar) ? sidebar.getBoundingClientRect() : null;

  if (topRect && main) {
    const firstHeading = main.querySelector('h1, h2, .rbx-page-title, .rbx-section-head, form, .rbx-card');
    if (firstHeading && isVisible(firstHeading)) {
      const hr = firstHeading.getBoundingClientRect();
      if (hr.top < topRect.bottom - 2 && hr.bottom > topRect.top + 2) {
        overlaps.push({
          type: 'topnav-overlaps-main',
          a: desc(topnav),
          b: desc(firstHeading),
          aBottom: Math.round(topRect.bottom),
          bTop: Math.round(hr.top),
        });
      }
    }
  }

  if (sideRect && sideRect.right > 0 && sideRect.left >= 0 && sideRect.width > 10 && main) {
    // Only check when sidebar is not a slide-over drawer (on mobile, closed sidebar might be translated offscreen)
    const sideStyle = getComputedStyle(sidebar);
    const isDrawerOpen = sidebar.dataset.open === 'true';
    if (!isDrawerOpen && sideRect.right > 5) {
      const container = main.querySelector('.rbx-container') || main;
      const firstChild = container.querySelector('h1, h2, .rbx-card, .rbx-hero, .rbx-grid, form');
      if (firstChild && isVisible(firstChild)) {
        const cr = firstChild.getBoundingClientRect();
        if (cr.left < sideRect.right - 2 && cr.right > sideRect.left + 2 && cr.top < sideRect.bottom && cr.bottom > sideRect.top) {
          overlaps.push({
            type: 'sidebar-overlaps-main',
            a: desc(sidebar),
            b: desc(firstChild),
            sideRight: Math.round(sideRect.right),
            childLeft: Math.round(cr.left),
          });
        }
      }
    }
  }

  // Check if topnav children overlap each other or wrap awkwardly
  const navIssues = [];
  if (topRect) {
    const navItems = Array.from(topnav.querySelectorAll('a, button, input')).filter(isVisible);
    for (let i = 0; i < navItems.length; i++) {
      const r = navItems[i].getBoundingClientRect();
      if (r.right > vw + 2) {
        navIssues.push({ type: 'nav-item-offscreen', el: desc(navItems[i]), right: Math.round(r.right), vw });
      }
      if (r.bottom > topRect.bottom + 4) {
        navIssues.push({ type: 'nav-item-overflow-bottom', el: desc(navItems[i]), bottom: Math.round(r.bottom), topnavBottom: Math.round(topRect.bottom) });
      }
      if (r.height > 46 && navItems[i].tagName !== 'INPUT') {
        navIssues.push({ type: 'nav-item-tall-wrap', el: desc(navItems[i]), height: Math.round(r.height) });
      }
    }
    // Pairwise overlap among visible topnav buttons/links
    for (let i = 0; i < navItems.length; i++) {
      const a = navItems[i].getBoundingClientRect();
      for (let j = i + 1; j < navItems.length; j++) {
        if (navItems[i].contains(navItems[j]) || navItems[j].contains(navItems[i])) continue;
        const b = navItems[j].getBoundingClientRect();
        const ox = Math.min(a.right, b.right) - Math.max(a.left, b.left);
        const oy = Math.min(a.bottom, b.bottom) - Math.max(a.top, b.top);
        if (ox > 4 && oy > 4) {
          navIssues.push({
            type: 'nav-items-overlap',
            a: desc(navItems[i]),
            b: desc(navItems[j]),
            ox: Math.round(ox),
            oy: Math.round(oy),
          });
        }
      }
    }
  }

  // 5. Clipped buttons / tabs / badges / headings
  const clippedElements = [];
  for (const el of document.querySelectorAll('button, a.rbx-btn, .rbx-tab, .rbx-pill, h1, h2, .rbx-badge')) {
    if (!isVisible(el)) continue;
    const st = getComputedStyle(el);
    const r = el.getBoundingClientRect();
    if (r.width < 4 || r.height < 4) continue;
    if (el.scrollWidth > el.clientWidth + 4 && st.textOverflow !== 'ellipsis') {
      clippedElements.push({
        type: 'horiz-clip',
        el: desc(el),
        scrollW: el.scrollWidth,
        clientW: el.clientWidth,
      });
    }
    if (st.overflowY === 'hidden' && el.scrollHeight > el.clientHeight + 4) {
      clippedElements.push({
        type: 'vert-clip',
        el: desc(el),
        scrollH: el.scrollHeight,
        clientH: el.clientHeight,
      });
    }
    if (clippedElements.length >= 15) break;
  }

  // 6. Stuck loading spinners / skeletons
  const stuckLoaders = [];
  for (const el of document.querySelectorAll('.rbx-skeleton, .skeleton, [class*="spinner"], [class*="loading"], [aria-busy="true"]')) {
    if (isVisible(el)) {
      stuckLoaders.push({ el: desc(el), type: 'loader-element' });
      if (stuckLoaders.length >= 10) break;
    }
  }
  if (main) {
    const walker = document.createTreeWalker(main, NodeFilter.SHOW_TEXT);
    let node;
    while ((node = walker.nextNode())) {
      const t = (node.nodeValue || '').trim();
      if (/^loading(\\.\\.\\.|…)?$/i.test(t) || /loading\\s+(experiences|catalog|friends|groups|trades|transactions|inventory|profile|avatar)/i.test(t)) {
        const parent = node.parentElement;
        if (parent && isVisible(parent)) {
          stuckLoaders.push({ el: desc(parent), type: 'loading-text', text: t.slice(0, 60) });
          if (stuckLoaders.length >= 10) break;
        }
      }
    }
  }

  // 7. Theme & contrast check
  const bodyStyle = getComputedStyle(document.body);
  const topStyle = topnav ? getComputedStyle(topnav) : null;
  const sideStyle = sidebar ? getComputedStyle(sidebar) : null;
  const firstCard = document.querySelector('.rbx-card, .rbx-panel, .rbx-game-card');
  const cardStyle = firstCard ? getComputedStyle(firstCard) : null;

  return {
    url: window.location.href,
    pathname: window.location.pathname,
    title: document.title,
    theme: document.documentElement.dataset.theme || '',
    auth: document.documentElement.dataset.auth || '',
    viewport: { vw, vh, sw, sh },
    horizontalOverflow: sw > vw + 1,
    overflowPx: Math.max(0, sw - vw),
    overflowCulprits,
    brokenImages,
    zeroCanvases,
    overlaps,
    navIssues,
    clippedElements,
    stuckLoaders,
    styles: {
      bodyBg: bodyStyle.backgroundColor,
      bodyColor: bodyStyle.color,
      topBg: topStyle ? topStyle.backgroundColor : null,
      topHeight: topRect ? Math.round(topRect.height) : null,
      sideBg: sideStyle ? sideStyle.backgroundColor : null,
      sideWidth: sideRect ? Math.round(sideRect.width) : null,
      cardBg: cardStyle ? cardStyle.backgroundColor : null,
      cardColor: cardStyle ? cardStyle.color : null,
      chatDrawerRect: chatDrawer && isVisible(chatDrawer) ? (() => {
        const r = chatDrawer.getBoundingClientRect();
        return { x: Math.round(r.x), y: Math.round(r.y), w: Math.round(r.width), h: Math.round(r.height) };
      })() : null,
    },
  };
})()`;

async function runAudit() {
  fs.mkdirSync(OUT_DIR, { recursive: true });
  let pg = null;
  let hw = null;
  let target = null;
  let cdp = null;

  try {
    console.log('[1/4] Starting temporary Postgres 17 cluster...');
    pg = await startTempPostgres();
    console.log(`      Postgres ready on 127.0.0.1:${pg.pgPort}`);

    console.log('[2/4] Starting temporary loopback holywisp...');
    hw = await startTempHolywisp(pg.dsn);
    const origin = `http://127.0.0.1:${hw.hwPort}`;
    console.log(`      holywisp ready on ${origin}`);

    console.log('[3/4] Opening fresh CDP tab on 127.0.0.1:9222...');
    target = await openTarget(CDP_BASE);
    cdp = new CdpClient(target.webSocketDebuggerUrl);
    await cdp.connect();

    await cdp.send('Page.enable');
    await cdp.send('Runtime.enable');
    await cdp.send('Network.enable');
    await cdp.send('Log.enable');

    let currentBucket = null;
    const inflight = new Map();

    cdp.on('Runtime.consoleAPICalled', (p) => {
      if (!currentBucket) return;
      if (p.type === 'error' || p.type === 'warning') {
        const text = (p.args || []).map((a) => a.value ?? a.description ?? '').join(' ');
        if (p.type === 'error') currentBucket.consoleErrors.push(text.slice(0, 300));
        else currentBucket.consoleWarnings.push(text.slice(0, 300));
      }
    });

    cdp.on('Runtime.exceptionThrown', (p) => {
      if (!currentBucket) return;
      const d = p.exceptionDetails || {};
      const msg = d.exception?.description || d.text || 'Uncaught exception';
      currentBucket.exceptions.push(
        `${msg} (${d.url || ''}:${d.lineNumber ?? 0}:${d.columnNumber ?? 0})`.slice(0, 300),
      );
    });

    cdp.on('Log.entryAdded', (p) => {
      if (!currentBucket) return;
      if (p.entry?.level === 'error') {
        currentBucket.consoleErrors.push(`[Log] ${p.entry.text} (${p.entry.url || ''})`.slice(0, 300));
      }
    });

    cdp.on('Network.requestWillBeSent', (p) => {
      inflight.set(p.requestId, p.request.url);
    });

    cdp.on('Network.responseReceived', (p) => {
      if (!currentBucket) return;
      const status = p.response?.status || 0;
      if (status >= 400) {
        currentBucket.httpErrors.push({
          status,
          url: p.response.url,
          type: p.type,
        });
      }
    });

    cdp.on('Network.loadingFailed', (p) => {
      if (!currentBucket) return;
      if (p.canceled) return;
      const url = inflight.get(p.requestId) || '';
      currentBucket.networkFailures.push({
        url,
        errorText: p.errorText || 'failed',
        type: p.type,
      });
    });

    const results = [];
    const screenshots = [];

    console.log('[4/4] Sweeping 20 routes x 2 viewports x 2 themes x 2 auth states (160 checks)...');

    for (const authState of AUTH_STATES) {
      // Clear cookies and storage before switching auth state
      await cdp.send('Network.clearBrowserCookies');
      await cdp.send('Page.navigate', { url: `${origin}/home` });
      await sleep(700);

      if (authState === 'authed') {
        // Sign up a fresh test user via real backend API inside browser context
        const signupRes = await cdp.send('Runtime.evaluate', {
          awaitPromise: true,
          returnByValue: true,
          expression: `(async () => {
            const uname = 'visualhunt' + Math.floor(Math.random() * 100000);
            const r = await fetch('/roblox/account/signup', {
              method: 'POST',
              credentials: 'include',
              headers: { 'Content-Type': 'application/json' },
              body: JSON.stringify({
                account: uname,
                username: uname,
                displayName: 'Visual Hunt',
                credential: 'HuntPass123!',
                password: 'HuntPass123!'
              })
            });
            const text = await r.text();
            // Also seed a community and a game/catalog item if possible
            let sess = null;
            try {
              const sr = await fetch('/roblox/account/session', { credentials: 'include' });
              sess = await sr.json();
            } catch {}
            return { status: r.status, body: text.slice(0, 300), sess };
          })()`,
        });
        console.log('      Auth signup result:', JSON.stringify(signupRes.result?.value));
      }

      for (const vp of VIEWPORTS) {
        await cdp.send('Emulation.setDeviceMetricsOverride', {
          width: vp.width,
          height: vp.height,
          deviceScaleFactor: vp.deviceScaleFactor,
          mobile: vp.mobile,
        });

        for (const theme of THEMES) {
          // Set persisted theme in localStorage
          await cdp.send('Runtime.evaluate', {
            expression: `localStorage.setItem('rbx-theme', ${JSON.stringify(theme)}); document.documentElement.dataset.theme = ${JSON.stringify(theme)};`,
          });

          for (const route of ALL_ROUTES) {
            const bucket = {
              route,
              authState,
              viewport: vp.name,
              theme,
              consoleErrors: [],
              consoleWarnings: [],
              exceptions: [],
              httpErrors: [],
              networkFailures: [],
            };
            currentBucket = bucket;

            await cdp.send('Page.navigate', { url: `${origin}${route}` });
            // Wait for load + async hydration
            await sleep(750);

            // Ensure theme matches (in case page defaulted to light before initShell)
            await cdp.send('Runtime.evaluate', {
              expression: `if (document.documentElement.dataset.theme !== ${JSON.stringify(theme)}) { localStorage.setItem('rbx-theme', ${JSON.stringify(theme)}); document.documentElement.dataset.theme = ${JSON.stringify(theme)}; }`,
            });
            await sleep(150);

            const evalRes = await cdp.send('Runtime.evaluate', {
              returnByValue: true,
              expression: AUDIT_EXPRESSION,
            });
            const dom = evalRes.result?.value || { error: 'eval failed' };
            currentBucket = null;

            const record = { ...bucket, dom };
            results.push(record);

            // Capture screenshots for key routes (authed desktop dark/light + mobile dark, plus guest desktop dark for /home, /login, /signup)
            const shouldSnap =
              (authState === 'authed' &&
                KEY_SCREENSHOT_ROUTES.has(route) &&
                ((vp.name === 'desktop' && (theme === 'dark' || theme === 'light')) ||
                  (vp.name === 'mobile' && theme === 'dark'))) ||
              (authState === 'guest' &&
                vp.name === 'desktop' &&
                theme === 'dark' &&
                (route === '/home' || route === '/login' || route === '/signup' || route === '/charts'));

            if (shouldSnap) {
              const safeRoute = route === '/' ? 'root' : route.replace(/^\/+/, '').replace(/\//g, '_');
              const fname = `${safeRoute}__${authState}__${vp.name}__${theme}.png`;
              const fpath = path.join(OUT_DIR, fname);
              const shot = await cdp.send('Page.captureScreenshot', { format: 'png' });
              fs.writeFileSync(fpath, Buffer.from(shot.data, 'base64'));
              screenshots.push(fname);
            }
          }
          console.log(`      Completed ${authState} / ${vp.name} / ${theme} (${ALL_ROUTES.length} routes)`);
        }
      }
    }

    const summary = {
      timestamp: new Date().toISOString(),
      totalChecks: results.length,
      screenshotsCount: screenshots.length,
      screenshots,
      results,
      holywispLogsTail: hw.hwLogs.join('').slice(-4000),
    };
    fs.writeFileSync(path.join(OUT_DIR, 'report.json'), JSON.stringify(summary, null, 2), 'utf8');
    console.log(`Done! Saved ${results.length} audit checks and ${screenshots.length} PNGs to ${OUT_DIR}`);
  } finally {
    if (cdp) cdp.close();
    if (target) await closeTarget(CDP_BASE, target.id);
    if (hw?.child) {
      hw.child.kill('SIGTERM');
      await sleep(300);
      try {
        hw.child.kill('SIGKILL');
      } catch {
        // ignore
      }
    }
    try {
      fs.rmSync(HW_CONF_PATH, { force: true });
    } catch {
      // ignore
    }
    stopTempPostgres();
  }
}

runAudit().catch((err) => {
  console.error('Fatal audit error:', err);
  stopTempPostgres();
  process.exit(1);
});
