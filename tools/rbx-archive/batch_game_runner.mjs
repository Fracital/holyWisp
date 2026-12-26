#!/usr/bin/env node
// Batch Playwright+Firefox diagnostic runner across live games on roblox.int.eli.gift.
// Usage:
//   node tools/rbx-archive/batch_game_runner.mjs [--limit 25] [--places 1818,189707] [--concurrency 3] [--wait-ms 12000] [--out path.json] [--md path.md]

import { createRequire } from 'node:module';
import fs from 'node:fs';
import path from 'node:path';

const require = createRequire(import.meta.url);
const { firefox } = require('/home/dev/src/roblox/node_modules/playwright');

const BASE_URL = 'https://roblox.int.eli.gift';
const PRIORITY_PLACES = [
  1818,      // Crossroads
  189707,    // Natural Disaster Survival
  192800,    // Work at a Pizza Place
  142823291, // Murder Mystery 2
  226682729, // Egg Hunt
  13822889,  // Lumber Tycoon 2
  18164449,  // Bee Swarm / Classic
  4214419,   // Building With Friends
  342910,    // Welcome to the Town of Robloxia
];

const DEFAULT_OUT = '/home/dev/.gemini/antigravity/brain/2411d36b-d176-4ac1-ad5c-993c757cc7ed/scratch/batch_diag_report.json';
const DEFAULT_MD = '/home/dev/.gemini/antigravity/brain/2411d36b-d176-4ac1-ad5c-993c757cc7ed/batch_diag_report.md';

const SCRIPT_ERR_RE = /\b(Script|Luau|attempt to|is not a valid member|nil|stack begin|FatalRuntimeError|Exception|Timeout|Error)\b/i;

function parseArgs(argv) {
  const opts = {
    limit: 25,
    places: null,
    concurrency: 3,
    waitMs: 12000,
    out: DEFAULT_OUT,
    md: DEFAULT_MD,
  };
  for (let i = 2; i < argv.length; i++) {
    const a = argv[i];
    if (a === '--limit' && argv[i + 1]) opts.limit = Math.max(1, Number(argv[++i]) || 25);
    else if (a === '--places' && argv[i + 1]) {
      opts.places = argv[++i]
        .split(',')
        .map((s) => Number(s.trim()))
        .filter((n) => Number.isFinite(n) && n > 0);
    } else if (a === '--concurrency' && argv[i + 1]) {
      opts.concurrency = Math.max(1, Math.min(6, Number(argv[++i]) || 3));
    } else if (a === '--wait-ms' && argv[i + 1]) {
      opts.waitMs = Math.max(3000, Number(argv[++i]) || 12000);
    } else if (a === '--out' && argv[i + 1]) opts.out = argv[++i];
    else if (a === '--md' && argv[i + 1]) opts.md = argv[++i];
  }
  return opts;
}

function normalizeUrlPath(raw) {
  try {
    const u = new URL(raw);
    const p = u.pathname
      .replace(/\/[0-9a-f]{16,}/g, '/:hex')
      .replace(/\/\d{3,}/g, '/:id');
    return `${u.host}${p}`;
  } catch {
    return String(raw).slice(0, 120);
  }
}

function normalizeErrSig(text) {
  return String(text || '')
    .replace(/\s+/g, ' ')
    .trim()
    .replace(/0x[0-9a-f]+/gi, '0x*')
    .replace(/\b\d{4,}\b/g, '*')
    .replace(/https?:\/\/[^\s)]+/g, (m) => normalizeUrlPath(m))
    .slice(0, 180);
}

async function fetchPlayablePlaces(limit) {
  const seen = new Set();
  const list = [];
  for (const id of PRIORITY_PLACES) {
    if (!seen.has(id)) {
      seen.add(id);
      list.push({ placeId: id, title: `place_${id}` });
    }
  }
  try {
    const res = await fetch(`${BASE_URL}/roblox/catalog/entries?sort=popular&limit=100`);
    if (res.ok) {
      const data = await res.json();
      const items = Array.isArray(data?.entries) ? data.entries : (Array.isArray(data?.items) ? data.items : (Array.isArray(data) ? data : []));
      for (const row of items) {
        if (list.length >= limit) break;
        const pid = Number(row?.robloxPlaceId || row?.placeId || row?.place_id || 0);
        if (!pid || !Number.isFinite(pid) || seen.has(pid)) continue;
        const rcc = String(row?.placeFile || row?.rccPlace || row?.placeName || '');
        if (!rcc || rcc.toLowerCase() === 'baseplate') continue;
        seen.add(pid);
        list.push({ placeId: pid, title: String(row?.title || row?.name || `place_${pid}`) });
      }
    }
  } catch {
    // Fall back to priority places only if catalog/entries is unavailable.
  }
  return list.slice(0, limit);
}

async function checkCanvasNonBlank(page) {
  try {
    const buf = await page.screenshot({ type: 'png', timeout: 10000 });
    const bytes = buf ? buf.length : 0;
    return { ok: bytes > 14000, bytes };
  } catch (e) {
    return { ok: false, reason: String(e?.message || e).slice(0, 80) };
  }
}

async function probeOnePlace(browser, item, waitMs) {
  const { placeId, title } = item;
  const started = Date.now();
  const result = {
    placeId,
    title,
    status: 'ok',
    roomId: null,
    durationMs: 0,
    err260: 0,
    err277: 0,
    unexp: 0,
    animErr: 0,
    meshErr: 0,
    nonBlank: false,
    canvasInfo: null,
    weaponFired: false,
    http404s: [],
    scriptErrors: [],
    fatal: null,
  };

  let ctx = null;
  try {
    ctx = await browser.newContext({ viewport: { width: 1280, height: 720 }, ignoreHTTPSErrors: true });
    const page = await ctx.newPage();

    page.on('websocket', (w) => {
      const m = w.url().match(/[?&]room=([0-9a-f]+)/i);
      if (m && !result.roomId) result.roomId = m[1];
    });

    page.on('response', (resp) => {
      if (resp.status() === 404) {
        result.http404s.push(normalizeUrlPath(resp.url()));
      }
      const u = resp.url();
      const m = /\/rcc\/rooms\/([0-9a-f]{12,})\/join/i.exec(u);
      if (m && !result.roomId) result.roomId = m[1];
    });

    page.on('pageerror', (err) => {
      result.scriptErrors.push(normalizeErrSig(`pageerror: ${err?.message || err}`));
    });

    page.on('console', (msg) => {
      const text = msg.text() || '';
      if (/Error Code:\s*260/i.test(text)) result.err260++;
      if (/Error Code:\s*277/i.test(text)) result.err277++;
      if (/Unexpected error|FatalRuntimeError/i.test(text)) result.unexp++;
      if (/Failed to load animation|Animation.*failed/i.test(text)) result.animErr++;
      if (/Failed to load mesh|Mesh.*failed/i.test(text)) result.meshErr++;
      if (!result.roomId) {
        const rm = /room=([0-9a-f]{12,})/i.exec(text);
        if (rm) result.roomId = rm[1];
      }
      if (msg.type() === 'error' || SCRIPT_ERR_RE.test(text)) {
        result.scriptErrors.push(normalizeErrSig(text));
      }
    });

    await page.goto(`${BASE_URL}/games/${placeId}`, { waitUntil: 'networkidle', timeout: 45000 });
    const pageTitle = await page.title().catch(() => '');
    if (pageTitle && title.startsWith('place_')) result.title = pageTitle.replace(/\s*\|\s*.*$/, '').slice(0, 60);

    await page.waitForTimeout(1000);
    await page.locator('#game-play-btn').click({ timeout: 10000 });
    await page.waitForTimeout(800);
    const guestBtn = page.locator('button:has-text("Play as Guest")').first();
    if (await guestBtn.isVisible().catch(() => false)) {
      await guestBtn.click({ timeout: 5000 });
    }

    // Wait for /play-frame iframe and WebClient boot.
    const deadline = Date.now() + waitMs + 15000;
    let playFrame = null;
    while (Date.now() < deadline) {
      playFrame = page.frames().find((f) => f.url().includes('/play-frame')) || null;
      if (playFrame) break;
      await page.waitForTimeout(300);
    }
    if (!playFrame) {
      result.status = 'no_play_frame';
      result.fatal = 'play-frame iframe did not appear';
      return result;
    }

    await page.waitForTimeout(waitMs);

    // Test weapon activation: focus canvas, press 1 + click, press 3 + click.
    try {
      const box = await playFrame.locator('canvas').first().boundingBox({ timeout: 3000 });
      if (box && box.width > 20 && box.height > 20) {
        const cx = box.x + box.width / 2;
        const cy = box.y + box.height / 2;
        await page.mouse.click(cx, cy);
        await page.waitForTimeout(150);
        await page.keyboard.press('Digit1');
        await page.waitForTimeout(150);
        await page.mouse.click(cx, cy);
        await page.waitForTimeout(300);
        await page.keyboard.press('Digit3');
        await page.waitForTimeout(150);
        await page.mouse.click(cx, cy);
        await page.waitForTimeout(500);
        result.weaponFired = true;
      }
    } catch {
      // Canvas interaction failure is recorded via weaponFired=false.
    }

    const canvasInfo = await checkCanvasNonBlank(page);
    result.canvasInfo = canvasInfo;
    result.nonBlank = Boolean(canvasInfo?.ok);

    if (result.err260 > 0 || result.err277 > 0 || result.unexp > 0) {
      result.status = 'fail_error_code';
    } else if (!result.nonBlank) {
      result.status = 'blank_canvas';
    }
  } catch (err) {
    result.status = 'timeout_or_exception';
    result.fatal = String(err?.message || err).slice(0, 160);
  } finally {
    result.durationMs = Date.now() - started;
    if (ctx) await ctx.close().catch(() => {});
  }
  return result;
}

function buildMarkdown(report) {
  const lines = [];
  lines.push('# Batch game diagnostic report');
  lines.push('');
  lines.push(`- Timestamp: \`${report.generatedAt}\``);
  lines.push(`- Places tested: \`${report.results.length}\``);
  lines.push(`- OK: \`${report.summary.ok}\`, Error code: \`${report.summary.failErrorCode}\`, Blank: \`${report.summary.blank}\`, Timeout/Other: \`${report.summary.other}\``);
  lines.push('');
  lines.push('## Per-place results');
  lines.push('');
  lines.push('| Place ID | Title | Status | Room | err260 | err277 | unexp | animErr | meshErr | 404s | ScriptErr | NonBlank | Weapon | ms |');
  lines.push('| --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- | ---: |');
  for (const r of report.results) {
    const safeTitle = String(r.title || '').replace(/\|/g, '/').slice(0, 36);
    lines.push(
      `| ${r.placeId} | ${safeTitle} | ${r.status} | ${r.roomId || '-'} | ${r.err260} | ${r.err277} | ${r.unexp} | ${r.animErr} | ${r.meshErr} | ${r.http404s.length} | ${r.scriptErrors.length} | ${r.nonBlank ? 'yes' : 'NO'} | ${r.weaponFired ? 'yes' : 'no'} | ${r.durationMs} |`
    );
  }
  lines.push('');
  lines.push('## Top 20 non-image script / API errors');
  lines.push('');
  lines.push('| Count | Example places | Signature |');
  lines.push('| ---: | --- | --- |');
  const nonImgErrors = report.topErrors.filter(
    (e) => !/Asset \(Image\)|Redirecting WebWorker|TombstoneCache/i.test(e.sig)
  );
  if (nonImgErrors.length === 0) {
    lines.push('| 0 | - | none |');
  } else {
    for (const e of nonImgErrors.slice(0, 20)) {
      lines.push(`| ${e.count} | ${e.places.slice(0, 5).join(', ')} | \`${e.sig.replace(/`/g, "'")}\` |`);
    }
  }
  lines.push('');
  lines.push('## Top 20 script / console error signatures');
  lines.push('');
  lines.push('| Count | Example places | Signature |');
  lines.push('| ---: | --- | --- |');
  for (const e of report.topErrors.slice(0, 20)) {
    lines.push(`| ${e.count} | ${e.places.slice(0, 5).join(', ')} | \`${e.sig.replace(/`/g, "'")}\` |`);
  }
  lines.push('');
  lines.push('## Top 15 HTTP 404 paths');
  lines.push('');
  lines.push('| Count | Example places | Path |');
  lines.push('| ---: | --- | --- |');
  for (const h of report.top404s.slice(0, 15)) {
    lines.push(`| ${h.count} | ${h.places.slice(0, 5).join(', ')} | \`${h.path.replace(/`/g, "'")}\` |`);
  }
  lines.push('');
  const flagged = report.results.filter((r) => r.err260 > 0 || r.err277 > 0 || r.unexp > 0 || !r.nonBlank || r.status !== 'ok');
  lines.push('## Flagged places');
  lines.push('');
  if (flagged.length === 0) {
    lines.push('None.');
  } else {
    for (const r of flagged) {
      lines.push(`- \`${r.placeId}\` (${r.title}): status=\`${r.status}\` err260=${r.err260} err277=${r.err277} unexp=${r.unexp} nonBlank=${r.nonBlank}${r.fatal ? ` fatal=\`${r.fatal}\`` : ''}`);
    }
  }
  lines.push('');
  return lines.join('\n');
}

async function main() {
  const opts = parseArgs(process.argv);
  const places = opts.places
    ? opts.places.map((id) => ({ placeId: id, title: `place_${id}` }))
    : await fetchPlayablePlaces(opts.limit);

  console.log(`Starting batch sweep: ${places.length} places, concurrency=${opts.concurrency}, waitMs=${opts.waitMs}`);
  const browser = await firefox.launch({
    executablePath: '/home/dev/.cache/ms-playwright/firefox-1543/firefox/firefox',
    headless: true,
    firefoxUserPrefs: { 'webgl.force-enabled': true, 'webgl.disabled': false, 'layers.acceleration.force-enabled': true },
  });
  const results = [];
  let idx = 0;

  async function worker() {
    while (idx < places.length) {
      const i = idx++;
      const item = places[i];
      const r = await probeOnePlace(browser, item, opts.waitMs);
      results[i] = r;
      console.log(
        `[${i + 1}/${places.length}] ${r.placeId} (${r.status}) err260=${r.err260} err277=${r.err277} unexp=${r.unexp} scriptErr=${r.scriptErrors.length} 404=${r.http404s.length} nonBlank=${r.nonBlank} ${r.durationMs}ms`
      );
    }
  }

  await Promise.all(Array.from({ length: Math.min(opts.concurrency, places.length) }, () => worker()));
  await browser.close();

  const errMap = new Map();
  const h404Map = new Map();
  for (const r of results) {
    for (const sig of r.scriptErrors) {
      const cur = errMap.get(sig) || { sig, count: 0, places: new Set() };
      cur.count++;
      cur.places.add(r.placeId);
      errMap.set(sig, cur);
    }
    for (const p of r.http404s) {
      const cur = h404Map.get(p) || { path: p, count: 0, places: new Set() };
      cur.count++;
      cur.places.add(r.placeId);
      h404Map.set(p, cur);
    }
  }

  const topErrors = Array.from(errMap.values())
    .sort((a, b) => b.count - a.count)
    .map((x) => ({ sig: x.sig, count: x.count, places: Array.from(x.places) }));
  const top404s = Array.from(h404Map.values())
    .sort((a, b) => b.count - a.count)
    .map((x) => ({ path: x.path, count: x.count, places: Array.from(x.places) }));

  const summary = {
    ok: results.filter((r) => r.status === 'ok').length,
    failErrorCode: results.filter((r) => r.status === 'fail_error_code').length,
    blank: results.filter((r) => r.status === 'blank_canvas').length,
    other: results.filter((r) => !['ok', 'fail_error_code', 'blank_canvas'].includes(r.status)).length,
  };

  const report = {
    generatedAt: new Date().toISOString(),
    summary,
    results,
    topErrors,
    top404s,
  };

  fs.mkdirSync(path.dirname(opts.out), { recursive: true });
  fs.mkdirSync(path.dirname(opts.md), { recursive: true });
  fs.writeFileSync(opts.out, JSON.stringify(report, null, 2));
  fs.writeFileSync(opts.md, buildMarkdown(report));
  console.log(`DONE: ok=${summary.ok} failErrorCode=${summary.failErrorCode} blank=${summary.blank} other=${summary.other}`);
  console.log(`JSON: ${opts.out}`);
  console.log(`MD:   ${opts.md}`);
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
