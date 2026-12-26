#!/usr/bin/env node
// Automated full-site E2E regression gate for roblox.int.eli.gift.
// Verifies all core routes, zero pageerrors/console errors, zero broken images,
// zero /thumbs/ or /roblox/ 404s, catalog pagination parity (popular vs updated),
// and live /rcc/places + /home playable counts.
import { createRequire } from 'node:module';
const require = createRequire(import.meta.url);
const { firefox } = require('/home/dev/src/roblox/node_modules/playwright');

const BASE = 'https://roblox.int.eli.gift';
const ROUTES = [
  '/home',
  '/charts',
  '/catalog',
  '/my/account',
  '/my/avatar',
  '/inventory',
  '/giveaways',
  '/tix',
  '/admin',
  '/games/1818',
];

async function walkCatalog(sort) {
  const seen = new Set();
  let dups = 0;
  let total = 0;
  let cursor = null;
  for (let page = 0; page < 60; page++) {
    const url = `${BASE}/roblox/catalog/entries?sort=${sort}&limit=100${cursor ? '&cursor=' + encodeURIComponent(cursor) : ''}`;
    const res = await fetch(url);
    if (!res.ok) throw new Error(`catalog ${sort} page ${page} HTTP ${res.status}`);
    const data = await res.json();
    const entries = data.entries || [];
    total += entries.length;
    for (const e of entries) {
      if (seen.has(e.placeId)) dups++;
      else seen.add(e.placeId);
    }
    if (!data.hasMore || !data.nextCursor) break;
    cursor = data.nextCursor;
  }
  return { sort, total, unique: seen.size, dups };
}

let failures = 0;
function check(label, ok, detail) {
  const tag = ok ? 'PASS' : 'FAIL';
  console.log(`[${tag}] ${label}: ${detail}`);
  if (!ok) failures++;
}

// 1. API checks
const placesRes = await fetch(`${BASE}/rcc/places`);
const placesJson = await placesRes.json();
const placesCount = Array.isArray(placesJson) ? placesJson.length : (placesJson.places || []).length;
check('/rcc/places', placesRes.ok && placesCount >= 1000, `HTTP ${placesRes.status}, count=${placesCount}`);

const pop = await walkCatalog('popular');
const upd = await walkCatalog('updated');
check('catalog sort=popular no-dup', pop.dups === 0, `total=${pop.total} unique=${pop.unique} dups=${pop.dups}`);
check('catalog popular == updated', pop.unique === upd.unique, `popular=${pop.unique} updated=${upd.unique}`);

// 2. Browser checks across all core routes
const browser = await firefox.launch({
  executablePath: '/home/dev/.cache/ms-playwright/firefox-1543/firefox/firefox',
  headless: true,
});
try {
  for (const r of ROUTES) {
    const ctx = await browser.newContext({ viewport: { width: 1280, height: 800 } });
    const p = await ctx.newPage();
    const pageErrs = [];
    const consoleErrs = [];
    const bad404 = [];
    p.on('pageerror', (e) => pageErrs.push(e.message));
    p.on('console', (m) => {
      if (m.type() === 'error') consoleErrs.push(m.text().slice(0, 140));
    });
    p.on('response', (res) => {
      if (res.status() === 404) {
        const path = new URL(res.url()).pathname;
        if (path.startsWith('/thumbs/') || path.startsWith('/roblox/')) {
          bad404.push(`${res.status()} ${path}`);
        }
      }
    });
    const resp = await p.goto(`${BASE}${r}`, { waitUntil: 'networkidle', timeout: 45000 });
    await p.waitForTimeout(r === '/home' ? 8000 : 1500);
    const brokenImgs = await p.evaluate(() =>
      [...document.images]
        .filter((i) => i.complete && i.naturalWidth === 0)
        .map((i) => i.getAttribute('src'))
    );
    const ok =
      resp &&
      resp.status() === 200 &&
      pageErrs.length === 0 &&
      consoleErrs.length === 0 &&
      brokenImgs.length === 0 &&
      bad404.length === 0;
    check(
      `route ${r}`,
      ok,
      `HTTP=${resp?.status()} pageErr=${pageErrs.length} consoleErr=${consoleErrs.length} brokenImgs=${brokenImgs.length} 404=${bad404.length}`
    );
    if (brokenImgs.length) console.log('  brokenImgs:', brokenImgs.slice(0, 6));
    if (bad404.length) console.log('  404s:', [...new Set(bad404)].slice(0, 6));
    if (consoleErrs.length) console.log('  consoleErrs:', consoleErrs.slice(0, 4));
    if (pageErrs.length) console.log('  pageErrs:', pageErrs.slice(0, 4));
    if (r === '/home') {
      const cnt = Number((await p.textContent('#home-all-count').catch(() => '0')) || '0');
      check('/home playable count', cnt >= 950, `count=${cnt}`);
    }
    await ctx.close();
  }
} finally {
  await browser.close();
}

console.log(`\nDONE: failures=${failures}`);
process.exit(failures === 0 ? 0 : 1);
