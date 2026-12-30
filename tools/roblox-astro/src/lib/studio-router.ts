// Client-side History API router for the Roblox Studio 0.751 shell (/studio/*).
// Keeps the URL under /studio in sync with the active Studio view, ribbon tab,
// dock panel, Play/TeamTest mode, active Script editor, and roblox-studio: deep links
// without full page reloads.

export const STUDIO_BASE_PATH = '/studio';

export type StudioView =
  | 'studio'
  | 'start'
  | 'place'
  | 'play'
  | 'toolbox'
  | 'explorer'
  | 'properties'
  | 'output'
  | 'debugger'
  | 'script'
  | 'view';

export type StudioPlayMode = 'play' | 'playHere' | 'run' | 'teamTest';

export type StudioLaunchMode = 'Edit' | 'EditLocal' | 'StartPage' | 'TeamTest' | 'Play';

export interface StudioProtocolLaunch {
  launchMode: StudioLaunchMode;
  task?: string;
  placeId?: string;
  universeId?: string;
  newPlace?: boolean;
  localFile?: string;
  roomId?: string;
  templateId?: number;
  templateSlug?: string;
  playMode?: StudioPlayMode;
  scriptName?: string;
  scriptId?: number;
  line?: number;
  col?: number;
  robloxLocale?: string;
  gameLocale?: string;
  channel?: string;
  launchExp?: string;
}

export interface StudioRouteParams {
  name?: string;
  view?: string;
  mode?: StudioPlayMode;
  launchMode?: StudioLaunchMode;
  task?: string;
  placeId?: string;
  universeId?: string;
  localFile?: string;
  roomId?: string;
  templateId?: number;
  slug?: string;
  title?: string;
  unknown?: boolean;
  id?: number | string;
  line?: number;
  col?: number;
  [key: string]: string | number | boolean | undefined;
}

export interface StudioTemplateEntry {
  readonly templateId: number;
  readonly placeId: string;
  readonly name: string;
  readonly slug: string;
  readonly aliases?: readonly string[];
}

/**
 * Canonical template table matching src/studio_decomp/wasm_ui_driver.c:249-266
 * (k_templates[0..15]) and TEMPLATE_PLACE_IDS in studio-wasm-ui.ts:455-472.
 */
export const STUDIO_PLACE_TEMPLATES: readonly StudioTemplateEntry[] = [
  { templateId: 0, placeId: '95206881', name: 'Baseplate', slug: 'baseplate' },
  { templateId: 1, placeId: '6560363541', name: 'Classic Baseplate', slug: 'classic-baseplate' },
  { templateId: 2, placeId: '95206192', name: 'Flat Terrain', slug: 'flat-terrain' },
  { templateId: 3, placeId: '18636963376', name: 'Platformer', slug: 'platformer' },
  { templateId: 4, placeId: '17823019220', name: 'Laser Tag', slug: 'laser-tag' },
  { templateId: 5, placeId: '84442400172515', name: '[Studio Beta] Boneheads', slug: 'studio-beta-boneheads', aliases: ['boneheads'] },
  { templateId: 6, placeId: '110446511895848', name: 'UGC Homestore', slug: 'ugc-homestore' },
  { templateId: 7, placeId: '17823017290', name: 'FPS System', slug: 'fps-system' },
  { templateId: 8, placeId: '16078915506', name: 'Racing', slug: 'racing' },
  { templateId: 9, placeId: '203812057', name: 'Classic Obby', slug: 'classic-obby' },
  { templateId: 10, placeId: '520390648', name: 'Village', slug: 'village' },
  { templateId: 11, placeId: '203810088', name: 'Castle', slug: 'castle' },
  { templateId: 12, placeId: '366130569', name: 'Suburban', slug: 'suburban' },
  { templateId: 13, placeId: '264719325', name: 'Pirate Island', slug: 'pirate-island' },
  { templateId: 14, placeId: '379736082', name: 'Starting Place', slug: 'starting-place' },
  { templateId: 15, placeId: '13165709401', name: 'Modern City', slug: 'modern-city' },
];

const LAST_PLACE_STORAGE_KEY = 'rbx-studio-last-place';

interface PersistedPlaceRecord {
  placeId?: string;
  universeId?: string;
  templateId?: number;
  title?: string;
  slug?: string;
  localFile?: string;
}

function findTemplateByPlaceId(placeId: string): StudioTemplateEntry | undefined {
  return STUDIO_PLACE_TEMPLATES.find((t) => t.placeId === placeId);
}

function findTemplateBySlugOrName(raw: string): StudioTemplateEntry | undefined {
  const norm = slugifyViewName(raw);
  if (!norm) return undefined;
  return STUDIO_PLACE_TEMPLATES.find(
    (t) =>
      t.slug === norm ||
      slugifyViewName(t.name) === norm ||
      Boolean(t.aliases?.some((a) => slugifyViewName(a) === norm)),
  );
}

function findTemplateById(id: number): StudioTemplateEntry | undefined {
  return STUDIO_PLACE_TEMPLATES.find((t) => t.templateId === id);
}

/**
 * Look up a canonical Studio 0.751 template by template index (0..15), placeId, slug, name, or alias.
 */
export function findStudioTemplate(query: string | number): StudioTemplateEntry | undefined {
  if (typeof query === 'number') {
    return Number.isInteger(query) ? findTemplateById(query) : undefined;
  }
  const s = String(query || '').trim();
  if (!s) return undefined;
  if (/^\d{1,2}$/.test(s)) {
    const byIdx = findTemplateById(Number(s));
    if (byIdx) return byIdx;
  }
  return findTemplateByPlaceId(s) || findTemplateBySlugOrName(s);
}

function persistOpenPlace(rec: PersistedPlaceRecord): void {
  try {
    if (typeof window !== 'undefined' && window.localStorage) {
      const safe: PersistedPlaceRecord = {};
      if (rec.placeId && isPositiveNumericId(String(rec.placeId))) safe.placeId = String(rec.placeId);
      if (rec.universeId && isPositiveNumericId(String(rec.universeId))) safe.universeId = String(rec.universeId);
      if (rec.templateId !== undefined && findTemplateById(Number(rec.templateId))) {
        safe.templateId = Number(rec.templateId);
      }
      if (rec.title) {
        const cleanTitle = sanitizeStudioText(String(rec.title), 128);
        if (cleanTitle) safe.title = cleanTitle;
      }
      if (rec.slug) {
        const cleanSlug = sanitizeStudioText(String(rec.slug), 128);
        if (cleanSlug) safe.slug = cleanSlug;
      }
      if (rec.localFile) {
        const cleanFile = sanitizeLocalFilePath(String(rec.localFile));
        if (cleanFile) safe.localFile = cleanFile;
      }
      window.localStorage.setItem(LAST_PLACE_STORAGE_KEY, JSON.stringify(safe));
    }
  } catch {
    // Ignore storage quota/privacy errors.
  }
}

function loadPersistedPlace(): PersistedPlaceRecord | null {
  try {
    if (typeof window === 'undefined' || !window.localStorage) return null;
    const raw = window.localStorage.getItem(LAST_PLACE_STORAGE_KEY);
    if (!raw) return null;
    const parsed = JSON.parse(raw) as PersistedPlaceRecord | null;
    if (!parsed || typeof parsed !== 'object') return null;
    const safe: PersistedPlaceRecord = {};
    if (parsed.placeId && isPositiveNumericId(String(parsed.placeId))) safe.placeId = String(parsed.placeId);
    if (parsed.universeId && isPositiveNumericId(String(parsed.universeId))) safe.universeId = String(parsed.universeId);
    if (parsed.templateId !== undefined && findTemplateById(Number(parsed.templateId))) {
      safe.templateId = Number(parsed.templateId);
    }
    if (parsed.title) {
      const cleanTitle = sanitizeStudioText(String(parsed.title), 128);
      if (cleanTitle) safe.title = cleanTitle;
    }
    if (parsed.slug) {
      const cleanSlug = sanitizeStudioText(String(parsed.slug), 128);
      if (cleanSlug) safe.slug = cleanSlug;
    }
    if (parsed.localFile) {
      const cleanFile = sanitizeLocalFilePath(String(parsed.localFile));
      if (cleanFile) safe.localFile = cleanFile;
    }
    return safe;
  } catch {
    return null;
  }
}

function isPositiveNumericId(s: string): boolean {
  return /^[1-9][0-9]{0,16}$/.test(s);
}

const DANGEROUS_SCHEME_RE = /^(?:javascript|vbscript|data|file|blob):/i;
const CONTROL_CHARS_RE = /[\u0000-\u001F\u007F]/g;
const BIDI_CHARS_RE = /[\u202A-\u202E\u2066-\u2069\u200E\u200F\u061C]/g;

function safeDecodeStable(raw: string, maxPasses = 3): string {
  let cur = String(raw || '');
  for (let i = 0; i < maxPasses; i++) {
    const next = safeDecode(cur);
    if (next === cur) break;
    cur = next;
  }
  return cur;
}

function parsePositiveIntClamped(raw: string | null | undefined, max = 1_000_000): number | undefined {
  const s = String(raw || '').trim();
  if (!/^[1-9][0-9]{0,7}$/.test(s)) return undefined;
  const n = Number(s);
  return Number.isSafeInteger(n) && n >= 1 && n <= max ? n : undefined;
}

/**
 * Strip control characters, Unicode bidi overrides, NUL bytes, and dangerous URI schemes
 * from free-form text (titles, script names, slugs) and clamp length.
 */
export function sanitizeStudioText(raw: string, maxLen = 128): string {
  const cleaned = String(raw || '')
    .replace(CONTROL_CHARS_RE, '')
    .replace(BIDI_CHARS_RE, '')
    .trim();
  if (!cleaned) return '';
  if (DANGEROUS_SCHEME_RE.test(cleaned) || DANGEROUS_SCHEME_RE.test(safeDecodeStable(cleaned).trim())) {
    return '';
  }
  return cleaned.length > maxLen ? cleaned.slice(0, maxLen) : cleaned;
}

/**
 * Sanitize a multiplayer / TeamTest room identifier.
 */
export function sanitizeRoomId(raw: string): string {
  const cleaned = String(raw || '')
    .replace(CONTROL_CHARS_RE, '')
    .replace(BIDI_CHARS_RE, '')
    .trim();
  if (!cleaned) return '';
  const safe = cleaned.replace(/[^A-Za-z0-9._-]/g, '');
  return safe.slice(0, 64);
}

/**
 * Sanitize a local place file path for EditLocal launch mode.
 * Decodes iteratively to block multi-encoded traversal (`%252e%252e`),
 * strips control/bidi chars, rejects dangerous URI schemes and `..` traversal,
 * normalizes separators, and returns a safe relative path or filename.
 */
export function sanitizeLocalFilePath(raw: string): string {
  let decoded = safeDecodeStable(String(raw || ''))
    .replace(CONTROL_CHARS_RE, '')
    .replace(BIDI_CHARS_RE, '')
    .trim();
  // Strip matching outer quotes from Windows/macOS command-line protocol arguments.
  if (
    (decoded.startsWith('"') && decoded.endsWith('"') && decoded.length >= 2) ||
    (decoded.startsWith("'") && decoded.endsWith("'") && decoded.length >= 2)
  ) {
    decoded = decoded.slice(1, -1).trim();
  }
  if (!decoded || DANGEROUS_SCHEME_RE.test(decoded)) return '';
  // Reject UNC network share paths (\\server\share or //server/share).
  if (/^(?:\\\\|\/\/)/.test(decoded)) return '';
  // Normalize backslashes and collapse repeated slashes; strip leading drive/root prefixes.
  const normalized = decoded
    .replace(/\\/g, '/')
    .replace(/^[A-Za-z]:\/+/, '')
    .replace(/^\/+/, '')
    .replace(/\/+/g, '/');
  const parts: string[] = [];
  for (const seg of normalized.split('/')) {
    const s = seg.trim();
    if (!s || s === '.') continue;
    if (s === '..') return '';
    if (/[<>:"|?*]/.test(s)) return '';
    parts.push(s);
  }
  if (parts.length === 0) return '';
  const joined = parts.join('/');
  return joined.length > 260 ? '' : joined;
}

/**
 * Sanitize a Script name / path segment (rejects traversal and control chars).
 */
function sanitizeScriptName(raw: string): string {
  const cleaned = sanitizeStudioText(safeDecodeStable(raw), 160);
  if (!cleaned) return '';
  const segs = cleaned
    .replace(/\\/g, '/')
    .split('/')
    .filter((s) => s && s !== '.' && s !== '..');
  return segs.join('/');
}

function normalizePlayMode(raw: string | null | undefined): StudioPlayMode | undefined {
  const key = String(raw || '')
    .trim()
    .toLowerCase()
    .replace(/[-_\s]+/g, '');
  if (!key) return undefined;
  if (key === 'play' || key === 'startclient' || key === 'test') return 'play';
  if (key === 'playhere' || key === 'playfromcamera') return 'playHere';
  if (key === 'run' || key === 'server' || key === 'startserver') return 'run';
  if (key === 'teamtest' || key === 'team') return 'teamTest';
  return undefined;
}

function normalizeLaunchMode(
  launchModeRaw?: string | null,
  taskRaw?: string | null,
): StudioLaunchMode | undefined {
  const lm = String(launchModeRaw || '')
    .trim()
    .toLowerCase()
    .replace(/[-_\s]+/g, '');
  const tk = String(taskRaw || '')
    .trim()
    .toLowerCase()
    .replace(/[-_\s]+/g, '');

  if (lm === 'teamtest' || tk === 'teamtest') return 'TeamTest';
  if (lm === 'editlocal' || tk === 'editlocal' || tk === 'openlocal') return 'EditLocal';
  if (lm === 'startpage' || lm === 'start' || lm === 'open' || tk === 'startpage') return 'StartPage';
  if (
    lm === 'play' ||
    lm === 'playhere' ||
    lm === 'run' ||
    lm === 'startclient' ||
    lm === 'startserver' ||
    lm === 'test' ||
    tk === 'playplace' ||
    tk === 'play' ||
    tk === 'startclient' ||
    tk === 'startserver'
  ) {
    return 'Play';
  }
  if (
    lm === 'edit' ||
    lm === 'build' ||
    tk === 'editplace' ||
    tk === 'openplace' ||
    tk === 'newplace' ||
    tk === 'newbaseplate' ||
    tk === 'createnew' ||
    tk === 'edit'
  ) {
    return 'Edit';
  }
  return undefined;
}

/**
 * Parse a Roblox Studio 0.751 protocol URI into structured launch parameters.
 * Supports:
 *   - `roblox-studio:1+launchmode:edit+task:EditPlace+placeId:1818+universeId:47545+...`
 *   - `roblox-studio:1+launchmode:teamtest+placeId:1818+roomId:alpha`
 *   - `roblox-studio:1+launchmode:editlocal+localFile:MyPlace.rbxl`
 *   - `roblox-studio:1+launchmode:startpage`
 *   - `roblox-studio://edit?placeId=1818&universeId=47545`
 */
export function parseStudioProtocolUri(rawUri: string): StudioProtocolLaunch | null {
  const trimmed = String(rawUri || '').trim();
  const schemeMatch = trimmed.match(/^roblox-studio(?:-auth)?:([^#]*)(?:#.*)?$/i);
  if (!schemeMatch) return null;

  let body = schemeMatch[1].trim().replace(/\/+$/, '');
  const kv = new Map<string, string>();
  let pathAction = '';

  if (body.startsWith('//')) {
    const withoutSlashes = body.slice(2);
    const qIdx = withoutSlashes.indexOf('?');
    const pathPart = qIdx >= 0 ? withoutSlashes.slice(0, qIdx) : withoutSlashes;
    const queryPart = qIdx >= 0 ? withoutSlashes.slice(qIdx + 1) : '';
    const pathSegs = pathPart.split('/').filter(Boolean);
    if (pathSegs.length > 0) pathAction = safeDecode(pathSegs[0]);
    if (pathSegs.length > 1 && isPositiveNumericId(pathSegs[1])) {
      kv.set('placeid', pathSegs[1]);
    }
    const sp = new URLSearchParams(queryPart);
    for (const [k, v] of sp.entries()) {
      kv.set(k.trim().toLowerCase(), v.trim());
    }
  } else {
    // Standard `1+key:val+key2:val2` (or `&`-delimited) protocol format.
    const tokens = body.split(/[+&]/).filter(Boolean);
    for (const tok of tokens) {
      if (tok === '1' || tok === '2') continue;
      const sepIdx = tok.search(/[:=]/);
      if (sepIdx <= 0) {
        if (!pathAction) pathAction = safeDecode(tok);
        continue;
      }
      const key = safeDecode(tok.slice(0, sepIdx)).trim().toLowerCase();
      const val = safeDecode(tok.slice(sepIdx + 1)).trim();
      if (key) kv.set(key, val);
    }
  }

  const rawPlaceId = kv.get('placeid') || kv.get('assetid') || '';
  const placeId = isPositiveNumericId(rawPlaceId) ? rawPlaceId : undefined;
  const isZeroNewPlace = rawPlaceId === '0';
  const rawUniverseId = kv.get('universeid') || '';
  const universeId = isPositiveNumericId(rawUniverseId) ? rawUniverseId : undefined;
  const rawLocalFile = kv.get('localfile') || kv.get('file') || kv.get('rbxl') || '';
  const localFile = rawLocalFile ? sanitizeLocalFilePath(rawLocalFile) || undefined : undefined;
  const rawRoomId = kv.get('roomid') || kv.get('jobid') || '';
  const roomId = rawRoomId ? sanitizeRoomId(rawRoomId) || undefined : undefined;
  const rawTask = kv.get('task') ? sanitizeStudioText(kv.get('task')!, 48) : undefined;
  const rawLaunchMode = kv.get('launchmode') || pathAction;
  const playMode = normalizePlayMode(kv.get('mode') || kv.get('playmode') || rawLaunchMode || rawTask);

  // Extract nested placeId/universeId from Roblox's placelauncherurl parameter if not set directly.
  let plPlaceId: string | undefined;
  let plUniverseId: string | undefined;
  const rawLauncherUrl = kv.get('placelauncherurl') || '';
  if (rawLauncherUrl && (!placeId || !universeId)) {
    const decodedLauncher = safeDecodeStable(rawLauncherUrl);
    const mPid = decodedLauncher.match(/[?&]placeid=([1-9][0-9]{0,16})/i);
    if (mPid && isPositiveNumericId(mPid[1])) plPlaceId = mPid[1];
    const mUid = decodedLauncher.match(/[?&]universeid=([1-9][0-9]{0,16})/i);
    if (mUid && isPositiveNumericId(mUid[1])) plUniverseId = mUid[1];
  }
  const resolvedPlaceId = placeId || plPlaceId;
  const resolvedUniverseId = universeId || plUniverseId;

  let templateId: number | undefined;
  let templateSlug: string | undefined;
  const rawTmpl = kv.get('templateid') || kv.get('template') || '';
  if (rawTmpl) {
    const asNum = Number(rawTmpl);
    const byId = /^\d+$/.test(rawTmpl) ? findTemplateById(asNum) : undefined;
    const bySlug = byId || findTemplateBySlugOrName(rawTmpl) || findTemplateByPlaceId(rawTmpl);
    if (bySlug) {
      templateId = bySlug.templateId;
      templateSlug = bySlug.slug;
    }
  }

  let launchMode = normalizeLaunchMode(rawLaunchMode, rawTask);
  if (!launchMode) {
    if (localFile) launchMode = 'EditLocal';
    else if (roomId) launchMode = 'TeamTest';
    else if (resolvedPlaceId || templateId !== undefined) launchMode = 'Edit';
    else launchMode = 'StartPage';
  }

  const rawScriptName = kv.get('script') || kv.get('scriptname') || '';
  const scriptName = rawScriptName ? sanitizeScriptName(rawScriptName) || undefined : undefined;
  const rawScriptId = kv.get('scriptid') || '';
  const scriptId = isPositiveNumericId(rawScriptId) ? Number(rawScriptId) : undefined;
  const line = parsePositiveIntClamped(kv.get('line'));
  const col = parsePositiveIntClamped(kv.get('col') || kv.get('column'));

  const out: StudioProtocolLaunch = { launchMode };
  if (rawTask) out.task = rawTask;
  if (resolvedPlaceId) out.placeId = resolvedPlaceId;
  if (resolvedUniverseId) out.universeId = resolvedUniverseId;
  if (isZeroNewPlace && !resolvedPlaceId && launchMode === 'Edit') out.newPlace = true;
  if (localFile) out.localFile = localFile;
  if (roomId) out.roomId = roomId;
  if (templateId !== undefined) out.templateId = templateId;
  if (templateSlug) out.templateSlug = templateSlug;
  if (launchMode === 'TeamTest') out.playMode = 'teamTest';
  else if (launchMode === 'Play') out.playMode = playMode || 'play';
  if (scriptName) out.scriptName = scriptName;
  if (scriptId !== undefined) out.scriptId = scriptId;
  if (line !== undefined) out.line = line;
  if (col !== undefined) out.col = col;

  const robloxLocale = kv.get('robloxlocale');
  if (robloxLocale && /^[a-z]{2}(?:[_-][a-z0-9]{2,4})?$/i.test(robloxLocale)) {
    out.robloxLocale = robloxLocale;
  }
  const gameLocale = kv.get('gamelocale');
  if (gameLocale && /^[a-z]{2}(?:[_-][a-z0-9]{2,4})?$/i.test(gameLocale)) {
    out.gameLocale = gameLocale;
  }
  const channel = kv.get('channel');
  if (channel) out.channel = sanitizeStudioText(channel, 48) || undefined;
  const launchExp = kv.get('launchexp');
  if (launchExp) out.launchExp = sanitizeStudioText(launchExp, 48) || undefined;

  return out;
}

/**
 * Build a canonical Roblox Studio 0.751 `roblox-studio:1+...` protocol URI.
 */
export function buildStudioProtocolUri(params: Partial<StudioProtocolLaunch>): string {
  const mode = params.launchMode || 'StartPage';
  const parts: string[] = ['1'];
  const modeToken =
    mode === 'Edit'
      ? 'edit'
      : mode === 'EditLocal'
        ? 'editlocal'
        : mode === 'TeamTest'
          ? 'teamtest'
          : mode === 'Play'
            ? 'play'
            : 'startpage';
  parts.push(`launchmode:${modeToken}`);

  const task =
    params.task ||
    (mode === 'Edit'
      ? 'EditPlace'
      : mode === 'EditLocal'
        ? 'EditLocal'
        : mode === 'TeamTest'
          ? 'TeamTest'
          : mode === 'Play'
            ? 'PlayPlace'
            : 'StartPage');
  parts.push(`task:${encodeURIComponent(sanitizeStudioText(task, 48) || 'StartPage')}`);

  if (params.placeId && isPositiveNumericId(String(params.placeId))) {
    parts.push(`placeId:${params.placeId}`);
  }
  if (params.universeId && isPositiveNumericId(String(params.universeId))) {
    parts.push(`universeId:${params.universeId}`);
  }
  if (params.localFile) {
    const safeFile = sanitizeLocalFilePath(params.localFile);
    if (safeFile) parts.push(`localFile:${encodeURIComponent(safeFile)}`);
  }
  if (params.roomId) {
    const safeRoom = sanitizeRoomId(params.roomId);
    if (safeRoom) parts.push(`roomId:${encodeURIComponent(safeRoom)}`);
  }
  if (params.templateId !== undefined && findTemplateById(params.templateId)) {
    parts.push(`templateId:${params.templateId}`);
  }
  if (params.scriptName) {
    const safeScript = sanitizeScriptName(params.scriptName);
    if (safeScript) parts.push(`scriptName:${encodeURIComponent(safeScript)}`);
  }
  if (params.scriptId !== undefined && isPositiveNumericId(String(params.scriptId))) {
    parts.push(`scriptId:${params.scriptId}`);
  }
  if (params.line !== undefined) {
    const safeLine = parsePositiveIntClamped(String(params.line));
    if (safeLine !== undefined) parts.push(`line:${safeLine}`);
  }
  if (params.col !== undefined) {
    const safeCol = parsePositiveIntClamped(String(params.col));
    if (safeCol !== undefined) parts.push(`col:${safeCol}`);
  }
  if (params.robloxLocale) parts.push(`robloxLocale:${encodeURIComponent(params.robloxLocale)}`);
  if (params.gameLocale) parts.push(`gameLocale:${encodeURIComponent(params.gameLocale)}`);
  if (params.channel !== undefined) parts.push(`channel:${encodeURIComponent(params.channel)}`);
  parts.push(`LaunchExp:${encodeURIComponent(params.launchExp || 'InApp')}`);

  return `roblox-studio:${parts.join('+')}`;
}

/**
 * Convert a parsed `StudioRoute` back into a canonical Roblox Studio 0.751
 * `roblox-studio:1+...` protocol launch URI.
 */
export function routeToProtocolUri(route: StudioRoute): string {
  const p = route.params || {};
  if (route.view === 'start' || route.view === 'studio') {
    return buildStudioProtocolUri({ launchMode: 'StartPage' });
  }
  if (route.view === 'play') {
    const isTeamTest = p.mode === 'teamTest' || p.launchMode === 'TeamTest' || Boolean(p.roomId);
    return buildStudioProtocolUri({
      launchMode: isTeamTest ? 'TeamTest' : 'Play',
      task: isTeamTest
        ? 'TeamTest'
        : p.mode === 'run'
          ? 'StartServer'
          : p.mode === 'playHere'
            ? 'PlayHere'
            : 'PlayPlace',
      placeId: p.placeId ? String(p.placeId) : undefined,
      universeId: p.universeId ? String(p.universeId) : undefined,
      roomId: p.roomId ? String(p.roomId) : undefined,
      playMode: p.mode,
    });
  }
  if (route.view === 'script') {
    return buildStudioProtocolUri({
      launchMode: 'Edit',
      task: 'EditPlace',
      placeId: p.placeId ? String(p.placeId) : undefined,
      universeId: p.universeId ? String(p.universeId) : undefined,
      scriptName: p.name ? String(p.name) : undefined,
      scriptId: p.id !== undefined && isPositiveNumericId(String(p.id)) ? Number(p.id) : undefined,
      line: p.line,
      col: p.col,
    });
  }
  if (route.view === 'place' && p.localFile) {
    return buildStudioProtocolUri({
      launchMode: 'EditLocal',
      task: 'EditLocal',
      localFile: String(p.localFile),
    });
  }
  if (route.view === 'place') {
    return buildStudioProtocolUri({
      launchMode: 'Edit',
      task: 'EditPlace',
      placeId: p.placeId ? String(p.placeId) : undefined,
      universeId: p.universeId ? String(p.universeId) : undefined,
      templateId: p.templateId !== undefined ? Number(p.templateId) : undefined,
    });
  }
  return buildStudioProtocolUri({
    launchMode: 'Edit',
    task: 'EditPlace',
    placeId: p.placeId ? String(p.placeId) : undefined,
    universeId: p.universeId ? String(p.universeId) : undefined,
  });
}

export interface StudioRoute {
  view: StudioView;
  params: StudioRouteParams;
  path: string;
  search: string;
}

export interface NavigateOptions {
  /** Use history.replaceState instead of history.pushState. */
  replace?: boolean;
  /** Update the URL without re-applying DOM/WASM view state. */
  silent?: boolean;
}

export type StudioRouteListener = (route: StudioRoute, prev: StudioRoute | null) => void;

export interface StudioRouterOptions {
  /** Base path prefix; defaults to "/studio". */
  basePath?: string;
  /** Automatically apply the initial URL deep-link once Studio boots. Defaults to true. */
  applyInitial?: boolean;
}

export interface StudioRouter {
  navigate(view: StudioView | string, params?: StudioRouteParams, opts?: NavigateOptions): StudioRoute;
  replace(view: StudioView | string, params?: StudioRouteParams): StudioRoute;
  back(): void;
  forward(): void;
  getRoute(): StudioRoute;
  parsePath(pathname: string, search?: string, hash?: string): StudioRoute;
  buildPath(view: StudioView | string, params?: StudioRouteParams): string;
  subscribe(listener: StudioRouteListener): () => void;
  syncFromDom(opts?: { replace?: boolean }): StudioRoute;
  destroy(): void;
}

interface StudioWasmExplorerNode {
  id: number;
  parentId: number;
  name: string;
  className: string;
}

interface StudioWasmState {
  screen: number;
  tabs?: string[];
  activeTab?: number;
  placeTitle?: string;
  selectedId?: number;
  simState?: number;
  docks?: {
    explorer?: boolean;
    properties?: boolean;
    output?: boolean;
    commandBar?: boolean;
  };
  explorer?: StudioWasmExplorerNode[];
}

interface StudioWasmBridge {
  dispatchEvent: (kind: number, id?: number, arg?: string) => void;
  getState: () => StudioWasmState | null;
  launchPlayMode?: (
    mode: string,
    opts?: { roomId?: string; teamTest?: boolean; owned?: boolean; placeId?: string; universeId?: string },
  ) => void;
  getLiveRoomInfo?: () => {
    roomId?: string;
    placeId?: string;
    owned?: boolean;
    teamTestRoomId?: string;
  };
}

declare global {
  interface Window {
    __STUDIO_WASM__?: StudioWasmBridge;
    __STUDIO_ROUTER__?: StudioRouter;
  }
}

const SCRIPT_CLASSES = new Set(['Script', 'LocalScript', 'ModuleScript']);

const KNOWN_SIMPLE_VIEWS = new Set<StudioView>([
  'start',
  'play',
  'toolbox',
  'explorer',
  'properties',
  'output',
  'debugger',
]);

function normalizeBase(basePath: string): string {
  const trimmed = basePath.trim().replace(/\/+$/, '');
  if (!trimmed) return '/';
  return trimmed.startsWith('/') ? trimmed : `/${trimmed}`;
}

function joinBase(base: string, suffix: string): string {
  const cleanSuffix = suffix.replace(/^\/+/, '');
  if (!cleanSuffix) return base;
  return base === '/' ? `/${cleanSuffix}` : `${base}/${cleanSuffix}`;
}

function isPathUnderBase(pathname: string, base: string): boolean {
  const clean = (pathname || '/').replace(/\/+$/, '') || '/';
  if (base === '/') return true;
  return clean === base || clean.startsWith(`${base}/`);
}

function getQueryParamCI(sp: URLSearchParams, ...names: string[]): string | null {
  for (const name of names) {
    const direct = sp.get(name);
    if (direct !== null && direct.length > 0) return direct;
  }
  const wanted = new Set(names.map((n) => n.toLowerCase()));
  for (const [k, v] of sp.entries()) {
    if (wanted.has(k.toLowerCase()) && v.length > 0) return v;
  }
  return null;
}

function deleteQueryKeysCI(sp: URLSearchParams, names: Iterable<string>): void {
  const wanted = new Set(Array.from(names, (n) => n.toLowerCase()));
  const toDelete: string[] = [];
  for (const k of sp.keys()) {
    if (wanted.has(k.toLowerCase())) toDelete.push(k);
  }
  for (const k of toDelete) sp.delete(k);
}

function slugifyViewName(name: string): string {
  return name
    .trim()
    .toLowerCase()
    .replace(/[^a-z0-9]+/g, '-')
    .replace(/^-+|-+$/g, '');
}

function safeDecode(seg: string): string {
  try {
    return decodeURIComponent(seg);
  } catch {
    return seg;
  }
}

const INTERNAL_ORIGIN = 'https://roblox.int.eli.gift';

const TRANSIENT_QUERY_KEYS = [
  'launchmode',
  'task',
  'template',
  'templateid',
  'uri',
  'protocol',
  'assetid',
  'jobid',
  'file',
  'rbxl',
  'script',
  'scriptname',
  'browsertrackerid',
  'launchtime',
  'launchexp',
  'robloxlocale',
  'gamelocale',
  'channel',
  'placelauncherurl',
  // Sensitive auth/ticket parameters that must never persist in browser history URLs.
  'gameinfo',
  'ticket',
  'authticket',
  'token',
  'authtoken',
  'roblosecurity',
  'cookie',
  'password',
  'secret',
];

function preserveQueryParams(
  existingSearch: string,
  params: StudioRouteParams,
  view: StudioView,
): string {
  const sp = new URLSearchParams(existingSearch.startsWith('?') ? existingSearch.slice(1) : existingSearch);

  // Capture existing values case-insensitively before deduplicating managed keys.
  const existingPid = getQueryParamCI(sp, 'placeId', 'assetId');
  const existingUid = getQueryParamCI(sp, 'universeId');
  const existingTitle = getQueryParamCI(sp, 'title');

  // Strip transient one-shot launch query parameters and case-variant duplicates of managed keys.
  deleteQueryKeysCI(sp, [
    ...TRANSIENT_QUERY_KEYS,
    'placeId',
    'universeId',
    'title',
    'localFile',
    'mode',
    'roomId',
    'scriptId',
    'line',
    'col',
    'column',
  ]);

  // Sanitize any remaining passthrough query parameters (strip control/bidi chars, drop dangerous schemes/oversize).
  const passthroughEntries = Array.from(sp.entries());
  for (const [k, v] of passthroughEntries) {
    const cleanKey = k.replace(CONTROL_CHARS_RE, '').replace(BIDI_CHARS_RE, '').trim();
    const cleanVal = v.replace(CONTROL_CHARS_RE, '').replace(BIDI_CHARS_RE, '');
    if (
      !cleanKey ||
      cleanKey.length > 64 ||
      cleanVal.length > 256 ||
      DANGEROUS_SCHEME_RE.test(cleanVal.trim()) ||
      DANGEROUS_SCHEME_RE.test(safeDecodeStable(cleanVal).trim())
    ) {
      sp.delete(k);
    } else if (cleanKey !== k || cleanVal !== v) {
      sp.delete(k);
      sp.set(cleanKey, cleanVal);
    }
  }

  if (params.placeId !== undefined) {
    const pid = String(params.placeId).trim();
    if (pid && isPositiveNumericId(pid)) sp.set('placeId', pid);
  } else if (existingPid && isPositiveNumericId(existingPid.trim())) {
    sp.set('placeId', existingPid.trim());
  }

  if (view === 'place' || view === 'play') {
    if (params.universeId !== undefined) {
      const uid = String(params.universeId).trim();
      if (uid && isPositiveNumericId(uid)) sp.set('universeId', uid);
    } else if (existingUid && isPositiveNumericId(existingUid.trim())) {
      sp.set('universeId', existingUid.trim());
    }
  }

  if (params.title !== undefined) {
    const cleanTitle = sanitizeStudioText(String(params.title), 128);
    if (cleanTitle) sp.set('title', cleanTitle);
  } else if (existingTitle !== null) {
    const cleanTitle = sanitizeStudioText(existingTitle, 128);
    if (cleanTitle) sp.set('title', cleanTitle);
  }

  if (view === 'place' && params.localFile) {
    const cleanFile = sanitizeLocalFilePath(String(params.localFile));
    if (cleanFile) sp.set('localFile', cleanFile);
  }

  if (view === 'play' && params.mode && params.mode !== 'play') {
    sp.set('mode', params.mode);
  }

  if (view === 'play' && params.roomId) {
    const cleanRoom = sanitizeRoomId(String(params.roomId));
    if (cleanRoom) sp.set('roomId', cleanRoom);
  }

  if (view === 'script') {
    if (params.id !== undefined && String(params.id).length > 0) {
      const idStr = String(params.id).trim();
      if (isPositiveNumericId(idStr)) sp.set('scriptId', idStr);
    }
    if (params.line !== undefined) {
      const safeLine = parsePositiveIntClamped(String(params.line));
      if (safeLine !== undefined) sp.set('line', String(safeLine));
    }
    if (params.col !== undefined) {
      const safeCol = parsePositiveIntClamped(String(params.col));
      if (safeCol !== undefined) sp.set('col', String(safeCol));
    }
  }

  const qs = sp.toString();
  return qs ? `?${qs}` : '';
}

function routeFromProtocolLaunch(
  launch: StudioProtocolLaunch,
  base: string,
  search = '',
): StudioRoute {
  const params: StudioRouteParams = { launchMode: launch.launchMode };
  if (launch.task) params.task = launch.task;
  if (launch.placeId) params.placeId = launch.placeId;
  if (launch.universeId) params.universeId = launch.universeId;

  if (launch.launchMode === 'StartPage') {
    return {
      view: 'start',
      params,
      path: joinBase(base, 'start'),
      search: preserveQueryParams(search, { ...params, placeId: '', title: '' }, 'start'),
    };
  }

  if (launch.launchMode === 'TeamTest' || launch.launchMode === 'Play') {
    const mode: StudioPlayMode = launch.launchMode === 'TeamTest' ? 'teamTest' : launch.playMode || 'play';
    params.mode = mode;
    if (launch.roomId) params.roomId = launch.roomId;
    return {
      view: 'play',
      params,
      path: joinBase(base, 'play'),
      search: preserveQueryParams(search, params, 'play'),
    };
  }

  if (launch.launchMode === 'EditLocal' && launch.localFile) {
    params.localFile = launch.localFile;
    const baseName = launch.localFile.split('/').pop() || launch.localFile;
    const cleanTitle = sanitizeStudioText(baseName.replace(/\.rbxlx?$/i, ''), 128) || 'Local Place';
    params.title = cleanTitle;
    params.slug = slugifyViewName(cleanTitle) || 'local-place';
    return {
      view: 'place',
      params,
      path: joinBase(base, `place/${encodeURIComponent(params.slug)}`),
      search: preserveQueryParams(
        search,
        { ...params, placeId: '', title: cleanTitle, localFile: launch.localFile },
        'place',
      ),
    };
  }

  if (launch.scriptName || launch.scriptId !== undefined) {
    if (launch.scriptName) params.name = launch.scriptName;
    if (launch.scriptId !== undefined) params.id = launch.scriptId;
    if (launch.line !== undefined) params.line = launch.line;
    if (launch.col !== undefined) params.col = launch.col;
    const outPath = launch.scriptName
      ? joinBase(base, `scripts/${encodeURIComponent(launch.scriptName)}`)
      : joinBase(base, 'scripts');
    return {
      view: 'script',
      params,
      path: outPath,
      search: preserveQueryParams(search, params, 'script'),
    };
  }

  const tmpl =
    (launch.templateId !== undefined ? findTemplateById(launch.templateId) : undefined) ||
    (launch.placeId ? findTemplateByPlaceId(launch.placeId) : undefined) ||
    (launch.templateSlug ? findTemplateBySlugOrName(launch.templateSlug) : undefined);

  if (tmpl) {
    params.placeId = tmpl.placeId;
    params.templateId = tmpl.templateId;
    params.slug = tmpl.slug;
    params.title = tmpl.name;
    return {
      view: 'place',
      params,
      path: joinBase(base, tmpl.placeId),
      search: preserveQueryParams(search, { ...params, placeId: '', title: tmpl.name }, 'place'),
    };
  }

  if (launch.placeId) {
    return {
      view: 'place',
      params,
      path: joinBase(base, launch.placeId),
      search: preserveQueryParams(search, { ...params, placeId: '' }, 'place'),
    };
  }

  // NewPlace / NewBaseplate / Edit with placeId:0 opens default Baseplate (template 0).
  const taskNorm = String(launch.task || '').trim().toLowerCase().replace(/[-_\s]+/g, '');
  if (
    launch.launchMode === 'Edit' &&
    (launch.newPlace || taskNorm === 'newplace' || taskNorm === 'newbaseplate' || taskNorm === 'createnew')
  ) {
    const baseplate = STUDIO_PLACE_TEMPLATES[0];
    params.placeId = baseplate.placeId;
    params.templateId = baseplate.templateId;
    params.slug = baseplate.slug;
    params.title = baseplate.name;
    return {
      view: 'place',
      params,
      path: joinBase(base, baseplate.placeId),
      search: preserveQueryParams(search, { ...params, placeId: '', title: baseplate.name }, 'place'),
    };
  }

  return {
    view: 'start',
    params: { launchMode: 'StartPage' },
    path: joinBase(base, 'start'),
    search: preserveQueryParams(search, { placeId: '', title: '' }, 'start'),
  };
}

/**
 * Parse a pathname + optional query string + optional hash under `/studio`
 * (or a `roblox-studio:` protocol URI) into a structured `StudioRoute`.
 */
export function parseStudioPath(
  pathname: string,
  search = '',
  basePath = STUDIO_BASE_PATH,
  hash = '',
): StudioRoute {
  const base = normalizeBase(basePath);

  // Direct roblox-studio: protocol URI support.
  const rawInput = String(pathname ?? '').trim();
  if (/^roblox-studio(?:-auth)?:/i.test(rawInput)) {
    const parsedProto = parseStudioProtocolUri(rawInput);
    if (parsedProto) {
      return routeFromProtocolLaunch(parsedProto, base, search);
    }
  }

  // Split inline #hash or ?search if caller passed a combined string in pathname/search.
  let rawPath = rawInput || base;
  let rawSearch = String(search ?? '');
  let rawHash = String(hash ?? '');

  const pathHashIdx = rawPath.indexOf('#');
  if (pathHashIdx >= 0) {
    if (!rawHash) rawHash = rawPath.slice(pathHashIdx);
    rawPath = rawPath.slice(0, pathHashIdx);
  }
  const pathQueryIdx = rawPath.indexOf('?');
  if (pathQueryIdx >= 0) {
    if (!rawSearch) rawSearch = rawPath.slice(pathQueryIdx);
    rawPath = rawPath.slice(0, pathQueryIdx);
  }
  const searchHashIdx = rawSearch.indexOf('#');
  if (searchHashIdx >= 0) {
    if (!rawHash) rawHash = rawSearch.slice(searchHashIdx);
    rawSearch = rawSearch.slice(0, searchHashIdx);
  }

  const sp = new URLSearchParams(rawSearch.startsWith('?') ? rawSearch.slice(1) : rawSearch);

  // Protocol URI passed via ?uri=roblox-studio:... or ?protocol=roblox-studio:...
  const protoParamRaw = getQueryParamCI(sp, 'uri', 'protocol') || '';
  const protoParam = protoParamRaw ? safeDecodeStable(protoParamRaw).trim() : '';
  if (protoParam && /^roblox-studio(?:-auth)?:/i.test(protoParam)) {
    const parsedProto = parseStudioProtocolUri(protoParam);
    if (parsedProto) {
      return routeFromProtocolLaunch(parsedProto, base, rawSearch);
    }
  }

  // Merge hash fragment deep links (#/studio/..., #placeId=1818&..., or #play).
  const hashBody = rawHash.startsWith('#') ? rawHash.slice(1).trim() : rawHash.trim();
  let hashRoutePath = '';
  if (hashBody) {
    if (/^roblox-studio(?:-auth)?:/i.test(hashBody)) {
      const parsedProto = parseStudioProtocolUri(hashBody);
      if (parsedProto) return routeFromProtocolLaunch(parsedProto, base, rawSearch);
    } else if (hashBody.startsWith('/')) {
      const hqIdx = hashBody.indexOf('?');
      hashRoutePath = hqIdx >= 0 ? hashBody.slice(0, hqIdx) : hashBody;
      if (hqIdx >= 0) {
        const hsp = new URLSearchParams(hashBody.slice(hqIdx + 1));
        for (const [k, v] of hsp.entries()) {
          if (!getQueryParamCI(sp, k)) sp.set(k, v);
        }
      }
    } else if (hashBody.includes('=')) {
      const hsp = new URLSearchParams(hashBody);
      for (const [k, v] of hsp.entries()) {
        if (!getQueryParamCI(sp, k)) sp.set(k, v);
      }
    } else if (KNOWN_SIMPLE_VIEWS.has(hashBody.toLowerCase() as StudioView)) {
      hashRoutePath = joinBase(base, hashBody.toLowerCase());
    }
  }

  const normalizedSearch = sp.toString() ? `?${sp.toString()}` : '';
  const cleanPath = (rawPath || base).replace(/\/+$/, '') || '/';
  const params: StudioRouteParams = {};

  const rawPlaceId = (getQueryParamCI(sp, 'placeId', 'assetId') || '').trim();
  if (rawPlaceId && isPositiveNumericId(rawPlaceId)) params.placeId = rawPlaceId;
  const rawUniverseId = (getQueryParamCI(sp, 'universeId') || '').trim();
  if (rawUniverseId && isPositiveNumericId(rawUniverseId)) params.universeId = rawUniverseId;
  const rawTitle = getQueryParamCI(sp, 'title');
  if (rawTitle) {
    const cleanTitle = sanitizeStudioText(rawTitle, 128);
    if (cleanTitle) params.title = cleanTitle;
  }

  let rel = '';
  if (base === '/') {
    rel = cleanPath.replace(/^\/+/, '');
  } else if (cleanPath === base) {
    rel = '';
  } else if (cleanPath.startsWith(`${base}/`)) {
    rel = cleanPath.slice(base.length + 1);
  } else {
    return {
      view: 'studio',
      params,
      path: base,
      search: preserveQueryParams(normalizedSearch, params, 'studio'),
    };
  }

  // If on root /studio and a hash path like #/studio/play or #/place/1818 was given, route it.
  if (!rel && hashRoutePath) {
    const normalizedHashPath = hashRoutePath.replace(/\/+$/, '') || '/';
    if (isPathUnderBase(normalizedHashPath, base)) {
      return parseStudioPath(normalizedHashPath, normalizedSearch, base, '');
    }
    return parseStudioPath(joinBase(base, normalizedHashPath), normalizedSearch, base, '');
  }

  // Normalize dot segments and reject path traversal (`..`) so history URLs never escape `base`.
  const rawSegments = rel.split('/').filter(Boolean);
  const segments: string[] = [];
  for (const seg of rawSegments) {
    const decodedSeg = safeDecodeStable(seg).trim();
    if (decodedSeg === '.') continue;
    if (decodedSeg === '..' || /(?:^|[\\/])\.\.(?:[\\/]|$)/.test(decodedSeg)) {
      return {
        view: 'studio',
        params,
        path: base,
        search: preserveQueryParams(normalizedSearch, { ...params, placeId: '', title: '' }, 'studio'),
      };
    }
    segments.push(seg);
  }

  if (segments.length === 0) {
    // Check Studio 0.751 query-string launch parameters on /studio?...
    const rawLaunchMode = getQueryParamCI(sp, 'launchmode', 'launchMode');
    const rawTask = getQueryParamCI(sp, 'task');
    const rawLocalFile = getQueryParamCI(sp, 'localFile', 'file', 'rbxl');
    const rawTemplate = getQueryParamCI(sp, 'templateId', 'template');
    const rawRoom = getQueryParamCI(sp, 'roomId', 'jobId');
    const rawMode = getQueryParamCI(sp, 'mode', 'playMode');
    const launchMode = normalizeLaunchMode(rawLaunchMode, rawTask);
    const cleanLocalFile = rawLocalFile ? sanitizeLocalFilePath(rawLocalFile) : '';
    const cleanRoom = rawRoom ? sanitizeRoomId(rawRoom) : '';
    const cleanPlayMode = normalizePlayMode(rawMode || rawLaunchMode || rawTask);

    if (launchMode === 'StartPage') {
      return {
        view: 'start',
        params: { ...params, launchMode: 'StartPage', ...(rawTask ? { task: sanitizeStudioText(rawTask, 48) } : {}) },
        path: joinBase(base, 'start'),
        search: preserveQueryParams(normalizedSearch, { ...params, placeId: '', title: '' }, 'start'),
      };
    }

    if (launchMode === 'TeamTest' || cleanPlayMode === 'teamTest') {
      const playParams: StudioRouteParams = {
        ...params,
        mode: 'teamTest',
        launchMode: 'TeamTest',
      };
      if (rawTask) playParams.task = sanitizeStudioText(rawTask, 48);
      if (cleanRoom) playParams.roomId = cleanRoom;
      return {
        view: 'play',
        params: playParams,
        path: joinBase(base, 'play'),
        search: preserveQueryParams(normalizedSearch, playParams, 'play'),
      };
    }

    if (launchMode === 'Play' || cleanPlayMode) {
      const playParams: StudioRouteParams = {
        ...params,
        mode: cleanPlayMode || 'play',
        launchMode: 'Play',
      };
      if (rawTask) playParams.task = sanitizeStudioText(rawTask, 48);
      if (cleanRoom) playParams.roomId = cleanRoom;
      return {
        view: 'play',
        params: playParams,
        path: joinBase(base, 'play'),
        search: preserveQueryParams(normalizedSearch, playParams, 'play'),
      };
    }

    if (launchMode === 'EditLocal' || cleanLocalFile) {
      if (cleanLocalFile) {
        const baseName = cleanLocalFile.split('/').pop() || cleanLocalFile;
        const cleanTitle = params.title || sanitizeStudioText(baseName.replace(/\.rbxlx?$/i, ''), 128) || 'Local Place';
        const slug = slugifyViewName(cleanTitle) || 'local-place';
        const localParams: StudioRouteParams = {
          ...params,
          launchMode: 'EditLocal',
          localFile: cleanLocalFile,
          title: cleanTitle,
          slug,
        };
        if (rawTask) localParams.task = sanitizeStudioText(rawTask, 48);
        return {
          view: 'place',
          params: localParams,
          path: joinBase(base, `place/${encodeURIComponent(slug)}`),
          search: preserveQueryParams(
            normalizedSearch,
            { ...localParams, placeId: '', title: cleanTitle, localFile: cleanLocalFile },
            'place',
          ),
        };
      }
      return {
        view: 'place',
        params: { ...params, launchMode: 'EditLocal', slug: 'local-file', unknown: true },
        path: joinBase(base, 'place/local-file'),
        search: preserveQueryParams(normalizedSearch, { ...params, placeId: '' }, 'place'),
      };
    }

    if (rawTemplate) {
      const tmpl =
        (/^\d+$/.test(rawTemplate.trim()) ? findTemplateById(Number(rawTemplate.trim())) : undefined) ||
        findTemplateByPlaceId(rawTemplate.trim()) ||
        findTemplateBySlugOrName(rawTemplate);
      if (tmpl) {
        const tmplParams: StudioRouteParams = {
          ...params,
          placeId: tmpl.placeId,
          templateId: tmpl.templateId,
          slug: tmpl.slug,
          title: tmpl.name,
          launchMode: launchMode || 'Edit',
        };
        return {
          view: 'place',
          params: tmplParams,
          path: joinBase(base, tmpl.placeId),
          search: preserveQueryParams(normalizedSearch, { ...tmplParams, placeId: '', title: tmpl.name }, 'place'),
        };
      }
    }

    if (params.placeId) {
      const tmpl = findTemplateByPlaceId(params.placeId);
      const placeParams: StudioRouteParams = {
        ...params,
        launchMode: launchMode || 'Edit',
      };
      if (rawTask) placeParams.task = sanitizeStudioText(rawTask, 48);
      if (tmpl) {
        placeParams.templateId = tmpl.templateId;
        placeParams.slug = tmpl.slug;
        placeParams.title = tmpl.name;
      }
      return {
        view: 'place',
        params: placeParams,
        path: joinBase(base, params.placeId),
        search: preserveQueryParams(
          normalizedSearch,
          { ...placeParams, placeId: '', title: placeParams.title || '' },
          'place',
        ),
      };
    }

    return {
      view: 'studio',
      params,
      path: base,
      search: preserveQueryParams(normalizedSearch, params, 'studio'),
    };
  }

  const head = segments[0].toLowerCase();

  if (head === 'scripts' || head === 'script') {
    const rawName = sanitizeScriptName(segments.slice(1).map(safeDecode).join('/'));
    const scriptId = (getQueryParamCI(sp, 'scriptId') || '').trim();
    const line = parsePositiveIntClamped(getQueryParamCI(sp, 'line'));
    const col = parsePositiveIntClamped(getQueryParamCI(sp, 'col', 'column'));
    if (rawName) params.name = rawName;
    if (scriptId && isPositiveNumericId(scriptId)) params.id = Number(scriptId);
    if (line !== undefined) params.line = line;
    if (col !== undefined) params.col = col;
    const outPath = rawName ? joinBase(base, `scripts/${encodeURIComponent(rawName)}`) : joinBase(base, 'scripts');
    return {
      view: 'script',
      params,
      path: outPath,
      search: preserveQueryParams(normalizedSearch, params, 'script'),
    };
  }

  if (head === 'view') {
    const rawView = segments.slice(1).map(safeDecode).join('/');
    const viewSlug = slugifyViewName(rawView || 'home') || 'home';
    params.view = viewSlug;
    return {
      view: 'view',
      params,
      path: joinBase(base, `view/${encodeURIComponent(viewSlug)}`),
      search: preserveQueryParams(normalizedSearch, params, 'view'),
    };
  }

  if (head === 'play' || head === 'teamtest') {
    const rawMode = head === 'teamtest' ? 'teamTest' : (getQueryParamCI(sp, 'mode', 'playMode') || segments[1] || 'play').trim();
    const parsedMode = normalizePlayMode(rawMode);
    if (parsedMode) {
      params.mode = parsedMode;
    }
    if (parsedMode === 'teamTest') {
      params.launchMode = 'TeamTest';
    }
    const roomId = sanitizeRoomId(getQueryParamCI(sp, 'roomId', 'jobId') || '');
    if (roomId) params.roomId = roomId;
    return {
      view: 'play',
      params,
      path: joinBase(base, 'play'),
      search: preserveQueryParams(normalizedSearch, params, 'play'),
    };
  }

  if (KNOWN_SIMPLE_VIEWS.has(head as StudioView)) {
    const view = head as StudioView;
    if (view === 'start') params.launchMode = 'StartPage';
    return {
      view,
      params,
      path: joinBase(base, view),
      search: preserveQueryParams(normalizedSearch, params, view),
    };
  }

  // Place routes: /studio/place/<id-or-slug>, /studio/edit/<id-or-slug>, /studio/template/<id-or-slug>
  if (head === 'place' || head === 'edit' || head === 'template') {
    const seg = sanitizeStudioText(safeDecode(segments[1] || ''), 128);
    const localFileRaw = getQueryParamCI(sp, 'localFile', 'file', 'rbxl');
    const localFileParam = localFileRaw ? sanitizeLocalFilePath(localFileRaw) : '';
    if (localFileParam) {
      params.launchMode = 'EditLocal';
      params.localFile = localFileParam;
      const baseName = localFileParam.split('/').pop() || localFileParam;
      const cleanTitle = params.title || sanitizeStudioText(baseName.replace(/\.rbxlx?$/i, ''), 128) || 'Local Place';
      params.title = cleanTitle;
      params.slug = slugifyViewName(seg || cleanTitle) || 'local-place';
      return {
        view: 'place',
        params,
        path: joinBase(base, `place/${encodeURIComponent(params.slug)}`),
        search: preserveQueryParams(
          normalizedSearch,
          { ...params, placeId: '', title: cleanTitle, localFile: localFileParam },
          'place',
        ),
      };
    }
    if (!seg) {
      return {
        view: 'studio',
        params,
        path: base,
        search: preserveQueryParams(normalizedSearch, params, 'studio'),
      };
    }
    const byTemplateIdx = head === 'template' && /^\d+$/.test(seg) ? findTemplateById(Number(seg)) : undefined;
    const byId = byTemplateIdx || findTemplateByPlaceId(seg);
    if (byId) {
      params.placeId = byId.placeId;
      params.templateId = byId.templateId;
      params.slug = byId.slug;
      params.title = byId.name;
      params.launchMode = 'Edit';
      return {
        view: 'place',
        params,
        path: joinBase(base, byId.placeId),
        search: preserveQueryParams(normalizedSearch, { ...params, placeId: '', title: byId.name }, 'place'),
      };
    }
    const bySlug = findTemplateBySlugOrName(seg);
    if (bySlug) {
      params.placeId = bySlug.placeId;
      params.templateId = bySlug.templateId;
      params.slug = bySlug.slug;
      params.title = bySlug.name;
      params.launchMode = 'Edit';
      return {
        view: 'place',
        params,
        path: joinBase(base, bySlug.placeId),
        search: preserveQueryParams(normalizedSearch, { ...params, placeId: '', title: bySlug.name }, 'place'),
      };
    }
    if (isPositiveNumericId(seg)) {
      params.placeId = seg;
      params.launchMode = 'Edit';
      if (segments[2] && !params.title) {
        const slugTitle = sanitizeStudioText(safeDecode(segments[2]).replace(/-/g, ' '), 128);
        if (slugTitle) params.title = slugTitle;
      }
      return {
        view: 'place',
        params,
        path: joinBase(base, seg),
        search: preserveQueryParams(normalizedSearch, { ...params, placeId: '', title: params.title || '' }, 'place'),
      };
    }
    if (params.placeId && isPositiveNumericId(params.placeId)) {
      const qPid = String(params.placeId);
      const qTmpl = findTemplateByPlaceId(qPid);
      params.launchMode = 'Edit';
      if (qTmpl) {
        params.templateId = qTmpl.templateId;
        params.slug = qTmpl.slug;
        params.title = qTmpl.name;
      } else {
        params.slug = seg;
      }
      return {
        view: 'place',
        params,
        path: joinBase(base, qPid),
        search: preserveQueryParams(normalizedSearch, { ...params, placeId: '', title: params.title || '' }, 'place'),
      };
    }
    params.slug = seg;
    params.unknown = true;
    return {
      view: 'place',
      params,
      path: joinBase(base, `place/${encodeURIComponent(seg)}`),
      search: preserveQueryParams(normalizedSearch, { ...params, placeId: '' }, 'place'),
    };
  }

  // Direct numeric placeId under /studio/<placeId> (e.g. /studio/95206881, /studio/1818, /studio/1818/Crossroads)
  if (isPositiveNumericId(segments[0])) {
    const pid = segments[0];
    const tmpl = findTemplateByPlaceId(pid);
    params.placeId = pid;
    params.launchMode = 'Edit';
    if (tmpl) {
      params.templateId = tmpl.templateId;
      params.slug = tmpl.slug;
      params.title = tmpl.name;
    } else if (segments[1] && !params.title) {
      const slugTitle = sanitizeStudioText(safeDecode(segments[1]).replace(/-/g, ' '), 128);
      if (slugTitle) params.title = slugTitle;
    }
    return {
      view: 'place',
      params,
      path: joinBase(base, pid),
      search: preserveQueryParams(normalizedSearch, { ...params, placeId: '', title: params.title || '' }, 'place'),
    };
  }

  // Known template slug directly under /studio/<slug> (e.g. /studio/baseplate)
  const tmplByHead = findTemplateBySlugOrName(segments[0]);
  if (tmplByHead) {
    params.placeId = tmplByHead.placeId;
    params.templateId = tmplByHead.templateId;
    params.slug = tmplByHead.slug;
    params.title = tmplByHead.name;
    params.launchMode = 'Edit';
    return {
      view: 'place',
      params,
      path: joinBase(base, tmplByHead.placeId),
      search: preserveQueryParams(normalizedSearch, { ...params, placeId: '', title: tmplByHead.name }, 'place'),
    };
  }

  // Treat unknown single segments (e.g., /studio/home, /studio/model) as ribbon view aliases.
  const KNOWN_RIBBON_TABS = new Set(['home', 'model', 'avatar', 'test', 'view', 'plugins', 'ui']);
  const aliasSlug = slugifyViewName(head);
  if (aliasSlug && KNOWN_RIBBON_TABS.has(aliasSlug)) {
    params.view = aliasSlug;
    return {
      view: 'view',
      params,
      path: joinBase(base, `view/${encodeURIComponent(aliasSlug)}`),
      search: preserveQueryParams(normalizedSearch, params, 'view'),
    };
  }

  // Unknown place slug paired with a numeric ?placeId=<id> normalizes cleanly to /studio/<id>.
  if (params.placeId && isPositiveNumericId(params.placeId)) {
    const qPid = String(params.placeId);
    const qTmpl = findTemplateByPlaceId(qPid);
    params.launchMode = 'Edit';
    if (qTmpl) {
      params.templateId = qTmpl.templateId;
      params.slug = qTmpl.slug;
      params.title = qTmpl.name;
    } else {
      params.slug = sanitizeStudioText(safeDecode(segments[0]), 128);
    }
    return {
      view: 'place',
      params,
      path: joinBase(base, qPid),
      search: preserveQueryParams(normalizedSearch, { ...params, placeId: '', title: params.title || '' }, 'place'),
    };
  }

  // Any other unknown /studio/<segment> is an unknown place id -> honest error state.
  const rawUnknown = sanitizeStudioText(safeDecodeStable(segments[0]), 128);
  const cleanUnknownSlug = rawUnknown && rawUnknown !== '.' && rawUnknown !== '..' ? rawUnknown : 'unknown';
  params.slug = cleanUnknownSlug;
  params.unknown = true;
  return {
    view: 'place',
    params,
    path: joinBase(base, encodeURIComponent(cleanUnknownSlug)),
    search: preserveQueryParams(normalizedSearch, { ...params, placeId: '' }, 'place'),
  };
}

/**
 * Parse a Roblox web URL, Creator Hub URL, `roblox-studio:` protocol URI, or `/studio/*` path
 * into a canonical `StudioRoute` (returns `null` if the input is not a recognized Studio deep link).
 */
export function parseRobloxDeepLink(input: string, basePath = STUDIO_BASE_PATH): StudioRoute | null {
  const trimmed = String(input || '').trim();
  if (!trimmed) return null;
  const base = normalizeBase(basePath);

  if (/^roblox-studio(?:-auth)?:/i.test(trimmed)) {
    const parsedProto = parseStudioProtocolUri(trimmed);
    return parsedProto ? routeFromProtocolLaunch(parsedProto, base) : null;
  }

  if (trimmed.startsWith('/')) {
    const safePath = `/${trimmed.replace(/^\/+/, '')}`;
    const url = new URL(safePath, INTERNAL_ORIGIN);
    if (url.origin !== INTERNAL_ORIGIN || !isPathUnderBase(url.pathname, base)) return null;
    return parseStudioPath(url.pathname, url.search, base, url.hash);
  }

  try {
    const url = new URL(trimmed);
    if (url.protocol !== 'https:' && url.protocol !== 'http:') return null;
    const host = url.hostname.toLowerCase();

    // Creator Hub: /dashboard/creations/experiences/<universeId>/places/<placeId>/...
    // or /dashboard/creations/experiences/<universeId>/overview
    if (host === 'create.roblox.com' || host.endsWith('.create.roblox.com')) {
      const m = url.pathname.match(/\/experiences\/([1-9][0-9]{0,16})(?:\/places\/([1-9][0-9]{0,16}))?/i);
      if (m) {
        const universeId = m[1];
        const placeId = m[2];
        if (placeId) {
          return parseStudioPath(joinBase(base, placeId), `?universeId=${universeId}`, base);
        }
        return parseStudioPath(base, `?universeId=${universeId}&launchmode=startpage`, base);
      }
      const qPid = getQueryParamCI(url.searchParams, 'placeId', 'assetId');
      if (qPid && isPositiveNumericId(qPid.trim())) {
        return parseStudioPath(base, url.search, base, url.hash);
      }
    }

    // Mobile / web share deep-link wrapper: https://ro.blox.com/Ebh5?af_dp=roblox%3A%2F%2FplaceId%3D1818
    if (host === 'ro.blox.com') {
      const afDp = getQueryParamCI(url.searchParams, 'af_dp', 'deep_link_value');
      if (afDp) {
        const decodedDp = safeDecodeStable(afDp).trim();
        if (/^roblox-studio(?:-auth)?:/i.test(decodedDp)) {
          const parsedProto = parseStudioProtocolUri(decodedDp);
          if (parsedProto) return routeFromProtocolLaunch(parsedProto, base);
        }
        const dpMatch = decodedDp.match(/placeId[=:](\d{1,17})/i);
        if (dpMatch && isPositiveNumericId(dpMatch[1])) {
          return parseStudioPath(joinBase(base, dpMatch[1]), '', base);
        }
      }
    }

    // Roblox Game page: /games/<placeId>/<optional-slug>, /<locale>/games/<placeId>, /places/<placeId>, or /games/start?placeId=<id>
    if (host === 'roblox.com' || host === 'www.roblox.com' || host.endsWith('.roblox.com')) {
      const gm = url.pathname.match(/^\/(?:[a-z]{2}(?:-[a-z]{2})?\/)?(?:games|places)\/([1-9][0-9]{0,16})(?:\/([^/?#]+))?/i);
      if (gm) {
        const pid = gm[1];
        const slugTitle = gm[2] ? sanitizeStudioText(safeDecode(gm[2]).replace(/-/g, ' '), 128) : '';
        const q = slugTitle ? `?title=${encodeURIComponent(slugTitle)}` : '';
        return parseStudioPath(joinBase(base, pid), q, base);
      }
      const qPid = getQueryParamCI(url.searchParams, 'placeId', 'assetId');
      if (qPid && isPositiveNumericId(qPid.trim())) {
        return parseStudioPath(base, url.search, base, url.hash);
      }
    }

    const allowedStudioHosts = new Set(['roblox.int.eli.gift', 'localhost', '127.0.0.1']);
    if (typeof window !== 'undefined' && window.location?.hostname) {
      allowedStudioHosts.add(window.location.hostname.toLowerCase());
    }
    if (allowedStudioHosts.has(host) && isPathUnderBase(url.pathname, base)) {
      return parseStudioPath(url.pathname, url.search, base, url.hash);
    }
  } catch {
    return null;
  }

  return null;
}

/**
 * Build a canonical `/studio/...` path (without origin) for a view + params.
 */
export function buildStudioPath(
  view: StudioView | string,
  params: StudioRouteParams = {},
  basePath = STUDIO_BASE_PATH,
): string {
  const base = normalizeBase(basePath);

  if (typeof view === 'string' && /^roblox-studio(?:-auth)?:/i.test(view.trim())) {
    const parsed = parseStudioPath(view, '', base);
    const mergedParams: StudioRouteParams = { ...parsed.params, ...params };
    return buildStudioPath(parsed.view, mergedParams, base);
  }

  if (typeof view === 'string' && /^https?:\/\//i.test(view.trim())) {
    const parsed = parseRobloxDeepLink(view, base);
    if (!parsed) return base;
    const mergedParams: StudioRouteParams = { ...parsed.params, ...params };
    return buildStudioPath(parsed.view, mergedParams, base);
  }

  if (typeof view === 'string' && view.startsWith('/')) {
    // Reject protocol-relative paths like //evil.com/... by collapsing leading slashes.
    const safePath = `/${view.replace(/^\/+/, '')}`;
    const url = new URL(safePath, INTERNAL_ORIGIN);
    if (url.origin !== INTERNAL_ORIGIN) return base;
    const parsed = parseStudioPath(url.pathname, url.search, base, url.hash);
    const mergedParams: StudioRouteParams = { ...parsed.params, ...params };
    return buildStudioPath(parsed.view, mergedParams, base);
  }

  const rawNormalized = String(view || 'studio').trim().toLowerCase();
  let effectiveParams: StudioRouteParams = params;
  let normalized: StudioView;
  if (rawNormalized === 'teamtest') {
    normalized = 'play';
    effectiveParams = { ...params, mode: 'teamTest', launchMode: 'TeamTest' };
  } else if (rawNormalized === 'scripts') {
    normalized = 'script';
  } else if (rawNormalized === 'edit' || rawNormalized === 'template') {
    normalized = 'place';
  } else {
    normalized = rawNormalized as StudioView;
  }
  let path = base;
  let resolvedPlaceTitle: string | undefined;

  if (normalized === 'studio') {
    path = base;
  } else if (normalized === 'place') {
    const pid = effectiveParams.placeId ? String(effectiveParams.placeId).trim() : '';
    const cleanLocalFile = effectiveParams.localFile ? sanitizeLocalFilePath(String(effectiveParams.localFile)) : '';
    const tmpl =
      (effectiveParams.templateId !== undefined ? findTemplateById(Number(effectiveParams.templateId)) : undefined) ||
      (pid ? findTemplateByPlaceId(pid) : undefined) ||
      (effectiveParams.slug ? findTemplateBySlugOrName(String(effectiveParams.slug)) : undefined) ||
      (effectiveParams.title ? findTemplateBySlugOrName(String(effectiveParams.title)) : undefined);
    if (cleanLocalFile) {
      const baseName = cleanLocalFile.split('/').pop() || cleanLocalFile;
      resolvedPlaceTitle =
        sanitizeStudioText(String(effectiveParams.title || ''), 128) ||
        sanitizeStudioText(baseName.replace(/\.rbxlx?$/i, ''), 128) ||
        'Local Place';
      const slug = slugifyViewName(String(effectiveParams.slug || resolvedPlaceTitle)) || 'local-place';
      path = joinBase(base, `place/${encodeURIComponent(slug)}`);
    } else if (tmpl) {
      path = joinBase(base, tmpl.placeId);
      resolvedPlaceTitle = tmpl.name;
    } else if (pid && isPositiveNumericId(pid)) {
      path = joinBase(base, pid);
      resolvedPlaceTitle = effectiveParams.title ? sanitizeStudioText(String(effectiveParams.title), 128) : '';
    } else if (effectiveParams.slug) {
      const cleanSlug = sanitizeStudioText(String(effectiveParams.slug), 128);
      path = cleanSlug && cleanSlug !== '.' && cleanSlug !== '..' ? joinBase(base, `place/${encodeURIComponent(cleanSlug)}`) : base;
      resolvedPlaceTitle = effectiveParams.title ? sanitizeStudioText(String(effectiveParams.title), 128) : '';
    } else {
      path = base;
      resolvedPlaceTitle = '';
    }
  } else if (normalized === 'script') {
    const scriptName = sanitizeScriptName(String(effectiveParams.name || effectiveParams.id || ''));
    path = scriptName ? joinBase(base, `scripts/${encodeURIComponent(scriptName)}`) : joinBase(base, 'scripts');
  } else if (normalized === 'view') {
    const viewSlug = slugifyViewName(String(effectiveParams.view || 'home')) || 'home';
    path = joinBase(base, `view/${encodeURIComponent(viewSlug)}`);
  } else if (KNOWN_SIMPLE_VIEWS.has(normalized)) {
    path = joinBase(base, normalized);
  } else {
    const slug = slugifyViewName(normalized);
    path = slug ? joinBase(base, `view/${encodeURIComponent(slug)}`) : base;
  }

  const currentSearch = typeof window !== 'undefined' && window.location ? window.location.search : '';
  // Always clear stale placeId/universeId/title on place/start routes and stale localFile when opening a cloud place.
  const searchParams: StudioRouteParams =
    normalized === 'place'
      ? {
          ...effectiveParams,
          placeId: '',
          universeId: effectiveParams.universeId ?? '',
          localFile: effectiveParams.localFile ?? '',
          title: resolvedPlaceTitle ?? '',
        }
      : normalized === 'studio' || normalized === 'start'
        ? {
            ...effectiveParams,
            placeId: effectiveParams.placeId ?? '',
            universeId: effectiveParams.universeId ?? '',
            title: effectiveParams.title ?? '',
          }
        : effectiveParams;
  const search = preserveQueryParams(currentSearch, searchParams, normalized);
  return `${path}${search}`;
}

let activeRouter: StudioRouter | null = null;

function getWasm(): StudioWasmBridge | null {
  if (typeof window === 'undefined') return null;
  return window.__STUDIO_WASM__ ?? null;
}

function isEditorVisible(): boolean {
  if (typeof document === 'undefined') return false;
  const editor = document.getElementById('studio-editor');
  return Boolean(editor && !editor.hidden);
}

function isPlayActive(): boolean {
  if (typeof document === 'undefined') return false;
  const wrap = document.getElementById('st-viewport-wrap');
  return Boolean(wrap && wrap.classList.contains('is-playing'));
}

function isToolboxOpen(): boolean {
  if (typeof document === 'undefined') return false;
  const leftCol = document.getElementById('st-left-col');
  return Boolean(leftCol && !leftCol.hidden);
}

function getActiveScriptInfo(): { id: number; name: string } | null {
  if (typeof document === 'undefined') return null;
  const scriptEditor = document.getElementById('st-script-editor');
  if (!scriptEditor || scriptEditor.hidden) return null;
  const activeTab = document.querySelector<HTMLElement>('#st-docstrip [data-script-tab-id].is-active');
  if (activeTab) {
    const id = Number(activeTab.dataset.scriptTabId || 0);
    const titleEl = activeTab.querySelector<HTMLElement>('.st-doctab-title');
    const name = (titleEl?.textContent || '').trim() || (id > 0 ? `Script_${id}` : 'Script');
    return { id, name };
  }
  const ta = document.getElementById('st-script-textarea') as HTMLTextAreaElement | null;
  const id = Number(ta?.dataset.scriptId || 0);
  if (id > 0) return { id, name: `Script_${id}` };
  return null;
}

function getActiveRibbonTabSlug(): string | null {
  if (typeof document === 'undefined') return null;
  const selected = document.querySelector<HTMLElement>('#st-tabs .st-tab[aria-selected="true"]');
  if (!selected) return null;
  const label = (selected.textContent || '').trim();
  return label ? slugifyViewName(label) : null;
}

function ensureEditorOpen(wasm: StudioWasmBridge, params?: StudioRouteParams): boolean {
  const st = wasm.getState();
  if (!st) return false;

  if (params) {
    const localFile = params.localFile ? sanitizeLocalFilePath(String(params.localFile)) : '';
    if (localFile) {
      const baseName = localFile.split('/').pop() || localFile;
      const title =
        (params.title ? sanitizeStudioText(String(params.title), 128) : '') ||
        sanitizeStudioText(baseName.replace(/\.rbxlx?$/i, ''), 128) ||
        'Local Place';
      const alreadySame = st.screen === 1 && (st.placeTitle || '').trim() === title;
      if (!alreadySame) wasm.dispatchEvent(6, 0, `0|${title}`);
      return true;
    }

    const pid = params.placeId ? String(params.placeId).trim() : '';
    const tmpl =
      (params.templateId !== undefined ? findTemplateById(Number(params.templateId)) : undefined) ||
      (pid ? findTemplateByPlaceId(pid) : undefined);
    if (tmpl) {
      const alreadySame = st.screen === 1 && slugifyViewName(st.placeTitle || '') === tmpl.slug;
      if (!alreadySame) wasm.dispatchEvent(5, tmpl.templateId);
      return true;
    }
    if (pid && isPositiveNumericId(pid)) {
      const title = (params.title ? sanitizeStudioText(String(params.title), 128) : '') || `Place ${pid}`;
      const alreadySame = st.screen === 1 && (st.placeTitle || '').trim() === title;
      if (!alreadySame) wasm.dispatchEvent(6, 0, `${pid}|${title}`);
      return true;
    }
  }

  if (st.screen === 0) {
    // Open the default Baseplate template (template id 0) so deep links land in the editor.
    wasm.dispatchEvent(5, 0);
    return true;
  }
  return true;
}

/**
 * Format a Roblox Studio 0.751 window/document title for a given route.
 */
export function formatStudioPageTitle(route: StudioRoute): string {
  const suffix = 'Roblox Studio';
  switch (route.view) {
    case 'start':
    case 'studio':
      return suffix;
    case 'place': {
      const label =
        (route.params.title ? sanitizeStudioText(String(route.params.title), 96) : '') ||
        (route.params.placeId && isPositiveNumericId(String(route.params.placeId))
          ? `Place ${route.params.placeId}`
          : '') ||
        (route.params.slug ? sanitizeStudioText(String(route.params.slug), 96) : '');
      return label ? `${label} - ${suffix}` : suffix;
    }
    case 'script': {
      const name = route.params.name ? sanitizeStudioText(String(route.params.name), 96) : 'Script';
      return `${name} - ${suffix}`;
    }
    case 'play': {
      const mode = route.params.mode;
      const label =
        mode === 'teamTest'
          ? 'Team Test'
          : mode === 'run'
            ? 'Run'
            : mode === 'playHere'
              ? 'Play Here'
              : 'Play';
      return `${label} - ${suffix}`;
    }
    case 'view': {
      const tab = route.params.view ? sanitizeStudioText(String(route.params.view), 32) : 'Home';
      const cap = tab ? tab.charAt(0).toUpperCase() + tab.slice(1) : 'Home';
      return `${cap} - ${suffix}`;
    }
    default: {
      const cap = route.view.charAt(0).toUpperCase() + route.view.slice(1);
      return `${cap} - ${suffix}`;
    }
  }
}

function clickPlaceDocTab(): void {
  if (typeof document === 'undefined') return;
  const placeTab = document.querySelector<HTMLElement>('#st-docstrip [data-doctab="place"]');
  if (placeTab && !placeTab.classList.contains('is-active')) {
    placeTab.click();
  }
}

function stopPlayIfActive(wasm: StudioWasmBridge): void {
  if (!isPlayActive()) return;
  const stopBtn =
    typeof document !== 'undefined'
      ? document.querySelector<HTMLButtonElement>('#st-qab [data-qab="stop"]')
      : null;
  if (stopBtn && !stopBtn.disabled) {
    stopBtn.click();
  } else {
    wasm.dispatchEvent(9, 25);
  }
}

function switchRibbonTabBySlug(wasm: StudioWasmBridge, slug: string): boolean {
  const target = slugifyViewName(slug);
  if (!target) return false;
  const st = wasm.getState();
  const tabs = st?.tabs || [];
  for (let i = 0; i < tabs.length; i++) {
    if (slugifyViewName(tabs[i]) === target) {
      if (st?.activeTab !== i) {
        wasm.dispatchEvent(8, i);
      }
      return true;
    }
  }
  if (typeof document === 'undefined') return false;
  const tabEls = document.querySelectorAll<HTMLElement>('#st-tabs .st-tab[data-tab-idx]');
  for (const el of tabEls) {
    if (slugifyViewName(el.textContent || '') === target) {
      el.click();
      return true;
    }
  }
  return false;
}

function openToolboxDock(wasm: StudioWasmBridge): void {
  if (typeof document === 'undefined') return;
  if (isToolboxOpen()) {
    document.getElementById('st-dock-toolbox')?.focus?.();
    return;
  }
  const tryClickToolboxBtn = (): boolean => {
    const btn = document.querySelector<HTMLButtonElement>(
      '#st-ribbon-body [data-rib-action="luaToolboxAction"], #st-ribbon-body [data-rib-id="luaToolboxAction"]',
    );
    if (btn && !btn.disabled) {
      btn.click();
      return true;
    }
    return false;
  };
  if (tryClickToolboxBtn()) return;
  // Switch temporarily to View or Home tab where Toolbox button lives.
  const prevTab = wasm.getState()?.activeTab ?? 0;
  if (switchRibbonTabBySlug(wasm, 'view') && tryClickToolboxBtn()) {
    if (wasm.getState()?.activeTab !== prevTab) wasm.dispatchEvent(8, prevTab);
    return;
  }
  if (switchRibbonTabBySlug(wasm, 'home') && tryClickToolboxBtn()) {
    if (wasm.getState()?.activeTab !== prevTab) wasm.dispatchEvent(8, prevTab);
  }
}

function openDebuggerDock(wasm: StudioWasmBridge): void {
  if (typeof document === 'undefined') return;
  const dock = document.getElementById('st-dock-debugger');
  if (dock && !dock.hidden) return;
  const tryClick = (): boolean => {
    const btn = document.querySelector<HTMLButtonElement>(
      '#st-ribbon-body [data-rib-action*="debugger" i], #st-ribbon-body [data-rib-label*="Call Stack" i], #st-ribbon-body [data-rib-label*="Watch" i]',
    );
    if (btn && !btn.disabled) {
      btn.click();
      return true;
    }
    return false;
  };
  if (tryClick()) return;
  const prevTab = wasm.getState()?.activeTab ?? 0;
  if (switchRibbonTabBySlug(wasm, 'view')) {
    tryClick();
    if (wasm.getState()?.activeTab !== prevTab) wasm.dispatchEvent(8, prevTab);
  }
}

function jumpScriptCaret(line?: number, col?: number): void {
  if (typeof document === 'undefined' || !line || line < 1) return;
  const ta = document.getElementById('st-script-textarea') as HTMLTextAreaElement | null;
  if (!ta) return;
  const text = ta.value || '';
  let pos = 0;
  let curLine = 1;
  while (curLine < line && pos < text.length) {
    const nl = text.indexOf('\n', pos);
    if (nl < 0) {
      pos = text.length;
      break;
    }
    pos = nl + 1;
    curLine++;
  }
  if (col && col > 1) {
    const nl = text.indexOf('\n', pos);
    const lineEnd = nl < 0 ? text.length : nl;
    pos = Math.min(pos + col - 1, lineEnd);
  }
  ta.focus?.();
  ta.setSelectionRange?.(pos, pos);
  if (typeof window !== 'undefined' && typeof CustomEvent === 'function') {
    window.dispatchEvent(new CustomEvent('studio-script-goto', { detail: { line, col: col || 1 } }));
  }
}

function openScriptByRoute(wasm: StudioWasmBridge, params: StudioRouteParams): boolean {
  if (typeof document === 'undefined') return false;
  const targetName = sanitizeScriptName(String(params.name || ''));
  const targetId = params.id !== undefined ? Number(params.id) : NaN;
  const targetLine = params.line !== undefined ? parsePositiveIntClamped(String(params.line)) : undefined;
  const targetCol = params.col !== undefined ? parsePositiveIntClamped(String(params.col)) : undefined;

  // 1. Check already-open script tabs in #st-docstrip
  const openTabs = document.querySelectorAll<HTMLElement>('#st-docstrip [data-script-tab-id]');
  for (const tab of openTabs) {
    const tabId = Number(tab.dataset.scriptTabId || 0);
    const tabName = (tab.querySelector('.st-doctab-title')?.textContent || '').trim();
    if (
      (Number.isFinite(targetId) && targetId > 0 && tabId === targetId) ||
      (targetName && tabName.toLowerCase() === targetName.toLowerCase())
    ) {
      tab.click();
      if (targetLine !== undefined) jumpScriptCaret(targetLine, targetCol);
      return true;
    }
  }

  // 2. Search Explorer tree for a matching Script/LocalScript/ModuleScript
  const st = wasm.getState();
  const nodes = st?.explorer || [];
  const byId = new Map<number, StudioWasmExplorerNode>();
  for (const n of nodes) byId.set(n.id, n);

  const buildNodePath = (node: StudioWasmExplorerNode): string => {
    const parts: string[] = [node.name];
    let cur = node.parentId;
    let guard = 0;
    while (cur > 0 && guard++ < 32) {
      const p = byId.get(cur);
      if (!p) break;
      parts.unshift(p.name);
      cur = p.parentId;
    }
    return parts.join('/');
  };

  let match = nodes.find(
    (n) =>
      SCRIPT_CLASSES.has(n.className) &&
      ((Number.isFinite(targetId) && targetId > 0 && n.id === targetId) ||
        (targetName && n.name === targetName)),
  );
  if (!match && targetName && targetName.includes('/')) {
    const targetPathLower = targetName.toLowerCase();
    match = nodes.find((n) => {
      if (!SCRIPT_CLASSES.has(n.className)) return false;
      const fullPath = buildNodePath(n).toLowerCase();
      return fullPath === targetPathLower || fullPath.endsWith(`/${targetPathLower}`);
    });
  }
  if (!match && targetName) {
    const leafName = targetName.includes('/') ? targetName.split('/').pop() || targetName : targetName;
    const lower = leafName.toLowerCase();
    match = nodes.find((n) => SCRIPT_CLASSES.has(n.className) && n.name.toLowerCase() === lower);
  }
  if (!match && !targetName) {
    match = nodes.find((n) => SCRIPT_CLASSES.has(n.className));
  }
  if (!match) return false;

  // Ensure Explorer dock is open so the row exists in the DOM, then double-click it.
  if (st?.docks && !st.docks.explorer) {
    wasm.dispatchEvent(9, 20);
  }

  // Expand ancestor rows if needed so the target script row renders.
  const ancestors: number[] = [];
  let curParent = match.parentId;
  let guard = 0;
  while (curParent > 0 && guard++ < 32) {
    ancestors.unshift(curParent);
    curParent = byId.get(curParent)?.parentId ?? 0;
  }
  for (const aid of ancestors) {
    const safeAid = Math.trunc(aid);
    if (!Number.isFinite(safeAid) || safeAid <= 0) continue;
    const row = document.querySelector<HTMLElement>(`#st-explorer-tree .st-exp-row[data-exp-id="${safeAid}"]`);
    const twisty = row?.querySelector<HTMLElement>('.st-exp-twisty');
    if (twisty && !row?.classList.contains('is-expanded')) {
      twisty.click();
    }
  }

  const safeMatchId = Math.trunc(match.id);
  if (!Number.isFinite(safeMatchId) || safeMatchId <= 0) return false;
  const scriptRow = document.querySelector<HTMLElement>(
    `#st-explorer-tree .st-exp-row[data-exp-id="${safeMatchId}"]`,
  );
  if (scriptRow) {
    scriptRow.dispatchEvent(new MouseEvent('dblclick', { bubbles: true, cancelable: true }));
    if (targetLine !== undefined) {
      globalThis.setTimeout(() => jumpScriptCaret(targetLine, targetCol), 0);
    }
    return true;
  }
  return false;
}

function clearPlaceErrorBanner(): void {
  if (typeof document === 'undefined') return;
  document.getElementById('st-router-place-error')?.remove();
}

function showPlaceErrorBanner(rawId: string, onBackToStart: () => void): void {
  if (typeof document === 'undefined') return;
  clearPlaceErrorBanner();
  const host = document.getElementById('studio-app') || document.body;
  if (!host) return;
  const banner = document.createElement('div');
  banner.id = 'st-router-place-error';
  banner.setAttribute('role', 'alert');
  banner.style.cssText =
    'position:fixed;top:44px;left:50%;transform:translateX(-50%);z-index:9500;' +
    'background:#fff3f3;color:#8a1f1f;border:1px solid #d98282;border-radius:4px;' +
    'padding:10px 14px;font-family:var(--st-font,Builder Sans,Source Sans Pro,Segoe UI,sans-serif);font-size:12px;' +
    'display:flex;align-items:center;gap:12px;box-shadow:0 4px 16px rgba(0,0,0,0.18);';
  const msg = document.createElement('span');
  const safeId = sanitizeStudioText(rawId, 96) || 'unknown';
  msg.textContent = `Unknown Studio place "${safeId}". Choose a template or game from the Start Page.`;
  const btn = document.createElement('button');
  btn.type = 'button';
  btn.textContent = 'Back to Start Page';
  btn.style.cssText =
    'padding:4px 10px;border:1px solid #b55;border-radius:3px;background:#fff;color:#8a1f1f;cursor:pointer;font-size:11.5px;';
  btn.addEventListener('click', () => {
    clearPlaceErrorBanner();
    onBackToStart();
  });
  banner.appendChild(msg);
  banner.appendChild(btn);
  host.appendChild(banner);
}

function resolvePlaceParamsFromTitle(title: string | undefined): StudioRouteParams | null {
  const clean = sanitizeStudioText(title || '', 128);
  if (!clean) return null;
  const tmpl = findTemplateBySlugOrName(clean);
  if (tmpl) {
    return {
      placeId: tmpl.placeId,
      templateId: tmpl.templateId,
      slug: tmpl.slug,
      title: tmpl.name,
    };
  }
  const persisted = loadPersistedPlace();
  if (persisted?.title && persisted.title.toLowerCase() === clean.toLowerCase()) {
    if (persisted.localFile) {
      return {
        launchMode: 'EditLocal',
        localFile: persisted.localFile,
        title: persisted.title,
        slug: persisted.slug || slugifyViewName(persisted.title) || 'local-place',
      };
    }
    if (persisted.placeId) {
      return {
        placeId: persisted.placeId,
        universeId: persisted.universeId,
        title: persisted.title,
        slug: persisted.slug,
      };
    }
  }
  const m = clean.match(/\b(\d{4,16})\b/);
  if (m && isPositiveNumericId(m[1])) {
    const uid = persisted?.placeId === m[1] ? persisted.universeId : undefined;
    return { placeId: m[1], ...(uid ? { universeId: uid } : {}), title: clean };
  }
  const slug = slugifyViewName(clean);
  return slug ? { slug, title: clean } : null;
}

function focusDockElement(dockId: string): void {
  if (typeof document === 'undefined') return;
  const dock = document.getElementById(dockId);
  if (!dock || dock.hidden) return;
  dock.dataset.routerActive = '1';
  dock.scrollIntoView?.({ block: 'nearest', inline: 'nearest' });
  globalThis.setTimeout(() => {
    delete dock.dataset.routerActive;
  }, 600);
}

function safeHistoryUpdate(method: 'pushState' | 'replaceState', state: unknown, url: string): void {
  try {
    if (typeof window !== 'undefined' && window.history && typeof window.history[method] === 'function') {
      window.history[method](state, '', url);
    }
  } catch {
    // Ignore SecurityError in sandboxed iframes or opaque origins.
  }
}

/**
 * Boot and mount the Studio shell client-side router.
 * Safe to call multiple times; returns the active singleton router instance.
 */
export function bootStudioRouter(opts: StudioRouterOptions = {}): StudioRouter {
  if (activeRouter) return activeRouter;

  const basePath = normalizeBase(opts.basePath || STUDIO_BASE_PATH);
  const applyInitial = opts.applyInitial !== false;
  const listeners = new Set<StudioRouteListener>();

  let currentRoute: StudioRoute = parseStudioPath(
    typeof window !== 'undefined' && window.location ? window.location.pathname : basePath,
    typeof window !== 'undefined' && window.location ? window.location.search : '',
    basePath,
    typeof window !== 'undefined' && window.location ? window.location.hash : '',
  );
  let applyingRoute = false;
  let pendingRoute: StudioRoute | null = null;
  let bootPollTimer: ReturnType<typeof setInterval> | null = null;
  let domSyncTimer: ReturnType<typeof setTimeout> | null = null;
  let applyResetTimer: ReturnType<typeof setTimeout> | null = null;
  const pendingTimers = new Set<ReturnType<typeof setTimeout>>();
  let mutationObserver: MutationObserver | null = null;
  let destroyed = false;

  const scheduleTimeout = (fn: () => void, ms = 0): void => {
    if (destroyed) return;
    const id = globalThis.setTimeout(() => {
      pendingTimers.delete(id);
      if (destroyed) return;
      fn();
    }, ms);
    pendingTimers.add(id);
  };

  const navigateToActivePlaceOrStudio = (replaceMode = false): StudioRoute => {
    const wasm = getWasm();
    const st = wasm?.getState();
    const placeParams = st?.screen === 1 ? resolvePlaceParamsFromTitle(st.placeTitle) : null;
    if (placeParams) {
      return navigate('place', placeParams, { replace: replaceMode, silent: true });
    }
    return navigate('studio', {}, { replace: replaceMode, silent: true });
  };

  const getActivePlayContext = (): Partial<StudioRouteParams> => {
    const ctx: Partial<StudioRouteParams> = {};
    const liveInfo = getWasm()?.getLiveRoomInfo?.();
    if (liveInfo?.placeId && isPositiveNumericId(liveInfo.placeId)) {
      ctx.placeId = liveInfo.placeId;
    } else if (currentRoute.params.placeId && isPositiveNumericId(String(currentRoute.params.placeId))) {
      ctx.placeId = String(currentRoute.params.placeId);
    }
    if (currentRoute.params.universeId && isPositiveNumericId(String(currentRoute.params.universeId))) {
      ctx.universeId = String(currentRoute.params.universeId);
    }
    return ctx;
  };

  const emitRoute = (next: StudioRoute, prev: StudioRoute | null): void => {
    if (typeof document !== 'undefined') {
      if (document.documentElement) {
        document.documentElement.dataset.studioRoute = next.path;
        document.documentElement.dataset.studioView = next.view;
        if (next.params.launchMode) {
          document.documentElement.dataset.studioLaunchMode = next.params.launchMode;
        } else {
          delete document.documentElement.dataset.studioLaunchMode;
        }
      }
      document.title = formatStudioPageTitle(next);
    }
    for (const fn of listeners) {
      try {
        fn(next, prev);
      } catch {
        // Keep other listeners running.
      }
    }
    if (typeof window !== 'undefined' && typeof CustomEvent === 'function') {
      window.dispatchEvent(
        new CustomEvent('studio-route-change', {
          detail: { route: next, prev },
        }),
      );
    }
  };

  const applyRouteToShell = (route: StudioRoute): boolean => {
    const wasm = getWasm();
    if (!wasm || !wasm.getState()) {
      pendingRoute = route;
      scheduleBootPoll();
      return false;
    }

    applyingRoute = true;
    try {
      const st = wasm.getState();
      if (!st) return false;

      if (route.view === 'start') {
        clearPlaceErrorBanner();
        stopPlayIfActive(wasm);
        if (st.screen !== 0) {
          wasm.dispatchEvent(7, 0);
        }
        return true;
      }

      if (route.view === 'studio') {
        clearPlaceErrorBanner();
        stopPlayIfActive(wasm);
        // Returning to /studio via Back from an open place returns to Start Page.
        if (st.screen === 1) {
          wasm.dispatchEvent(7, 0);
        }
        return true;
      }

      if (route.view === 'place') {
        stopPlayIfActive(wasm);
        if (route.params.unknown) {
          if (st.screen !== 0) wasm.dispatchEvent(7, 0);
          showPlaceErrorBanner(String(route.params.slug || route.params.placeId || ''), () => {
            navigate('studio', {}, { replace: false, silent: false });
          });
          return true;
        }
        clearPlaceErrorBanner();
        const localFile = route.params.localFile ? sanitizeLocalFilePath(String(route.params.localFile)) : '';
        if (localFile) {
          const baseName = localFile.split('/').pop() || localFile;
          const title =
            (route.params.title ? sanitizeStudioText(String(route.params.title), 128) : '') ||
            sanitizeStudioText(baseName.replace(/\.rbxlx?$/i, ''), 128) ||
            'Local Place';
          const alreadySame = st.screen === 1 && (st.placeTitle || '').trim() === title;
          if (!alreadySame) {
            wasm.dispatchEvent(6, 0, `0|${title}`);
          } else {
            clickPlaceDocTab();
          }
          persistOpenPlace({
            localFile,
            title,
            slug: route.params.slug ? String(route.params.slug) : slugifyViewName(title),
          });
          return true;
        }
        const pid = route.params.placeId ? String(route.params.placeId) : '';
        const tmpl =
          (route.params.templateId !== undefined ? findTemplateById(Number(route.params.templateId)) : undefined) ||
          (pid ? findTemplateByPlaceId(pid) : undefined) ||
          (route.params.slug ? findTemplateBySlugOrName(String(route.params.slug)) : undefined);
        if (tmpl) {
          const alreadySame = st.screen === 1 && slugifyViewName(st.placeTitle || '') === tmpl.slug;
          if (!alreadySame) {
            wasm.dispatchEvent(5, tmpl.templateId);
          } else {
            clickPlaceDocTab();
          }
          persistOpenPlace({
            placeId: tmpl.placeId,
            templateId: tmpl.templateId,
            title: tmpl.name,
            slug: tmpl.slug,
          });
          return true;
        }
        if (pid && isPositiveNumericId(pid)) {
          const persisted = loadPersistedPlace();
          const title =
            (route.params.title ? String(route.params.title) : '') ||
            (persisted?.placeId === pid && persisted.title ? persisted.title : '') ||
            `Place ${pid}`;
          const alreadySame = st.screen === 1 && (st.placeTitle || '').trim() === title;
          if (!alreadySame) {
            wasm.dispatchEvent(6, 0, `${pid}|${title}`);
          } else {
            clickPlaceDocTab();
          }
          persistOpenPlace({
            placeId: pid,
            universeId: route.params.universeId ? String(route.params.universeId) : undefined,
            title,
          });
          return true;
        }
        showPlaceErrorBanner(String(route.params.slug || pid || 'unknown'), () => {
          navigate('studio', {}, { replace: false, silent: false });
        });
        return true;
      }

      // All other views live inside the Place Editor; auto-open target place (or default Baseplate) on deep link.
      ensureEditorOpen(wasm, route.params);

      switch (route.view) {
        case 'play': {
          clickPlaceDocTab();
          if (!isPlayActive()) {
            const mode = route.params.mode || 'play';
            const isTeamTest = mode === 'teamTest' || route.params.launchMode === 'TeamTest' || Boolean(route.params.roomId);
            if (isTeamTest && wasm.launchPlayMode) {
              wasm.launchPlayMode('play', {
                roomId: route.params.roomId ? String(route.params.roomId) : undefined,
                teamTest: true,
                owned: !route.params.roomId,
                placeId: route.params.placeId ? String(route.params.placeId) : undefined,
                universeId: route.params.universeId ? String(route.params.universeId) : undefined,
              });
            } else if (wasm.launchPlayMode && (mode === 'play' || mode === 'playHere' || mode === 'run')) {
              const directMode = mode === 'run' ? 'run' : mode === 'playHere' ? 'playHere' : 'play';
              wasm.launchPlayMode(directMode, {
                placeId: route.params.placeId ? String(route.params.placeId) : undefined,
                universeId: route.params.universeId ? String(route.params.universeId) : undefined,
              });
            } else if (typeof document !== 'undefined') {
              if (mode === 'playHere') {
                const btn = document.querySelector<HTMLButtonElement>(
                  '#st-ribbon-body [data-rib-action="simulationPlayFromCameraAction"]',
                );
                if (btn && !btn.disabled) btn.click();
                else document.querySelector<HTMLButtonElement>('#st-qab [data-qab="play"]')?.click();
              } else if (mode === 'run') {
                const btn = document.querySelector<HTMLButtonElement>(
                  '#st-ribbon-body [data-rib-action="simulationRunAction"]',
                );
                if (btn && !btn.disabled) btn.click();
                else document.querySelector<HTMLButtonElement>('#st-qab [data-qab="play"]')?.click();
              } else {
                document.querySelector<HTMLButtonElement>('#st-qab [data-qab="play"]')?.click();
              }
            }
          }
          break;
        }
        case 'toolbox': {
          openToolboxDock(wasm);
          focusDockElement('st-dock-toolbox');
          break;
        }
        case 'explorer': {
          const latest = wasm.getState();
          if (latest?.docks && !latest.docks.explorer) {
            wasm.dispatchEvent(9, 20);
          }
          focusDockElement('st-dock-explorer');
          if (typeof document !== 'undefined') {
            document.getElementById('st-explorer-tree')?.focus?.();
          }
          break;
        }
        case 'properties': {
          const latest = wasm.getState();
          if (latest?.docks && !latest.docks.properties) {
            wasm.dispatchEvent(9, 21);
          }
          focusDockElement('st-dock-properties');
          break;
        }
        case 'output': {
          const latest = wasm.getState();
          if (latest?.docks && !latest.docks.output) {
            wasm.dispatchEvent(9, 22);
          }
          focusDockElement('st-dock-output');
          break;
        }
        case 'debugger': {
          openDebuggerDock(wasm);
          focusDockElement('st-dock-debugger');
          break;
        }
        case 'view': {
          stopPlayIfActive(wasm);
          clickPlaceDocTab();
          switchRibbonTabBySlug(wasm, route.params.view || 'home');
          break;
        }
        case 'script': {
          stopPlayIfActive(wasm);
          openScriptByRoute(wasm, route.params);
          break;
        }
      }
      return true;
    } finally {
      if (applyResetTimer !== null) {
        globalThis.clearTimeout(applyResetTimer);
      }
      applyResetTimer = globalThis.setTimeout(() => {
        applyResetTimer = null;
        applyingRoute = false;
      }, 0);
    }
  };

  const scheduleBootPoll = (): void => {
    if (bootPollTimer !== null || destroyed) return;
    let attempts = 0;
    bootPollTimer = globalThis.setInterval(() => {
      if (destroyed) {
        if (bootPollTimer !== null) {
          globalThis.clearInterval(bootPollTimer);
          bootPollTimer = null;
        }
        return;
      }
      attempts++;
      const wasm = getWasm();
      if (wasm && wasm.getState()) {
        if (bootPollTimer !== null) {
          globalThis.clearInterval(bootPollTimer);
          bootPollTimer = null;
        }
        if (pendingRoute) {
          const toApply = pendingRoute;
          pendingRoute = null;
          applyRouteToShell(toApply);
        }
        attachDomObserver();
      } else if (attempts >= 200) {
        if (bootPollTimer !== null) {
          globalThis.clearInterval(bootPollTimer);
          bootPollTimer = null;
        }
      }
    }, 50);
  };

  const commitHistory = (
    route: StudioRoute,
    opts: { replace?: boolean; skipHistory?: boolean; silent?: boolean },
  ): StudioRoute => {
    if (destroyed) return currentRoute;
    const prev = currentRoute;
    const fullUrl = `${route.path}${route.search}`;
    const currentUrl =
      typeof window !== 'undefined' && window.location
        ? `${window.location.pathname}${window.location.search}${window.location.hash || ''}`
        : '';

    currentRoute = route;

    if (!opts.skipHistory && typeof window !== 'undefined' && window.history) {
      if (fullUrl !== currentUrl) {
        safeHistoryUpdate(opts.replace ? 'replaceState' : 'pushState', { studioRoute: route }, fullUrl);
      }
    }

    if (!opts.silent) {
      applyRouteToShell(route);
    }

    if (prev.path !== route.path || prev.search !== route.search || prev.view !== route.view) {
      emitRoute(route, prev);
    }
    return route;
  };

  const navigate = (
    view: StudioView | string,
    params: StudioRouteParams = {},
    navOpts: NavigateOptions = {},
  ): StudioRoute => {
    const targetUrl = buildStudioPath(view, params, basePath);
    const parsedUrl = new URL(targetUrl, INTERNAL_ORIGIN);
    const route = parseStudioPath(parsedUrl.pathname, parsedUrl.search, basePath, parsedUrl.hash);
    return commitHistory(route, {
      replace: Boolean(navOpts.replace),
      silent: Boolean(navOpts.silent),
    });
  };

  const replace = (view: StudioView | string, params: StudioRouteParams = {}): StudioRoute =>
    navigate(view, params, { replace: true });

  const syncFromDom = (syncOpts: { replace?: boolean } = {}): StudioRoute => {
    if (applyingRoute || destroyed || typeof document === 'undefined') return currentRoute;
    const useReplace = syncOpts.replace !== false;

    if (!isEditorVisible()) {
      const startEl = document.getElementById('studio-start');
      if (startEl && !startEl.hidden && currentRoute.view !== 'studio' && currentRoute.view !== 'start' && !currentRoute.params.unknown) {
        return navigate('studio', {}, { replace: useReplace, silent: true });
      }
      return currentRoute;
    }

    if (isPlayActive()) {
      const liveInfo = getWasm()?.getLiveRoomInfo?.();
      const liveRoomId = sanitizeRoomId(liveInfo?.teamTestRoomId || liveInfo?.roomId || '');
      const isTeamTest = Boolean(liveInfo?.teamTestRoomId || currentRoute.params.mode === 'teamTest');
      const nextRoomId = liveRoomId || currentRoute.params.roomId;
      if (
        currentRoute.view !== 'play' ||
        (nextRoomId && currentRoute.params.roomId !== nextRoomId) ||
        (isTeamTest && currentRoute.params.mode !== 'teamTest')
      ) {
        const playParams: StudioRouteParams = {};
        if (isTeamTest) playParams.mode = 'teamTest';
        else if (currentRoute.params.mode) playParams.mode = currentRoute.params.mode;
        if (nextRoomId) playParams.roomId = nextRoomId;
        if (liveInfo?.placeId && isPositiveNumericId(liveInfo.placeId)) {
          playParams.placeId = liveInfo.placeId;
        } else if (currentRoute.params.placeId) {
          playParams.placeId = currentRoute.params.placeId;
        }
        return navigate('play', playParams, { replace: useReplace, silent: true });
      }
      return currentRoute;
    }

    const activeScript = getActiveScriptInfo();
    if (activeScript) {
      if (
        currentRoute.view !== 'script' ||
        currentRoute.params.name !== activeScript.name ||
        Number(currentRoute.params.id || 0) !== activeScript.id
      ) {
        return navigate(
          'script',
          { name: activeScript.name, id: activeScript.id || undefined },
          { replace: useReplace, silent: true },
        );
      }
      return currentRoute;
    }

    // When the Place Editor is open, keep the URL on /studio/<placeId> so reload & Back work.
    const wasm = getWasm();
    const st = wasm?.getState();
    if (st && st.screen === 1) {
      const placeParams = resolvePlaceParamsFromTitle(st.placeTitle);
      if (placeParams) {
        const expectedUrl = buildStudioPath('place', placeParams, basePath);
        const expectedParsed = new URL(expectedUrl, INTERNAL_ORIGIN);
        const currentUrl = `${currentRoute.path}${currentRoute.search}`;
        if (
          currentRoute.view === 'studio' ||
          currentRoute.view === 'start' ||
          (currentRoute.view === 'place' && currentUrl !== expectedUrl)
        ) {
          persistOpenPlace({
            placeId: placeParams.placeId ? String(placeParams.placeId) : undefined,
            templateId: placeParams.templateId !== undefined ? Number(placeParams.templateId) : undefined,
            title: placeParams.title ? String(placeParams.title) : st.placeTitle,
            slug: placeParams.slug ? String(placeParams.slug) : undefined,
          });
          // Push when opening from Start Page or switching to a different place;
          // replace when only normalizing the query string for the same place.
          const samePlace = currentRoute.view === 'place' && currentRoute.path === expectedParsed.pathname;
          return navigate('place', placeParams, { replace: samePlace, silent: true });
        }
      }
    }

    if (currentRoute.view === 'play' || currentRoute.view === 'script' || currentRoute.view === 'start') {
      const placeParams = st?.screen === 1 ? resolvePlaceParamsFromTitle(st.placeTitle) : null;
      if (placeParams) {
        return navigate('place', placeParams, { replace: useReplace, silent: true });
      }
      const tabSlug = getActiveRibbonTabSlug();
      if (tabSlug && tabSlug !== 'home') {
        return navigate('view', { view: tabSlug }, { replace: useReplace, silent: true });
      }
      return navigate('studio', {}, { replace: useReplace, silent: true });
    }

    return currentRoute;
  };

  // Intercept popstate (browser Back / Forward) and hashchange and swap views in place with no reload.
  const onPopState = (): void => {
    if (destroyed || typeof window === 'undefined' || !window.location) return;
    if (!isPathUnderBase(window.location.pathname, basePath)) return;
    const next = parseStudioPath(
      window.location.pathname,
      window.location.search,
      basePath,
      window.location.hash,
    );
    commitHistory(next, { skipHistory: true, silent: false });
  };

  const onHashChange = (): void => {
    if (destroyed || typeof window === 'undefined' || !window.location) return;
    if (!window.location.hash) return;
    const next = parseStudioPath(
      window.location.pathname,
      window.location.search,
      basePath,
      window.location.hash,
    );
    commitHistory(next, { replace: true, silent: false });
  };

  // Intercept in-app clicks: internal /studio links, roblox-studio: deep links, ribbon tabs, Play/Stop, doc tabs, docks.
  const onDocumentClick = (ev: MouseEvent): void => {
    if (destroyed || applyingRoute) return;
    const target = ev.target as HTMLElement | null;
    if (!target) return;

    // 1. Intercept same-origin <a href="/studio..."> and <a href="roblox-studio:..."> clicks with no modifier keys.
    const anchor = target.closest('a[href]') as HTMLAnchorElement | null;
    if (
      anchor &&
      ev.button === 0 &&
      !ev.metaKey &&
      !ev.ctrlKey &&
      !ev.shiftKey &&
      !ev.altKey &&
      !anchor.hasAttribute('download') &&
      (!anchor.target || anchor.target === '_self')
    ) {
      const rawHref = (anchor.getAttribute('href') || '').trim();
      if (/^roblox-studio(?:-auth)?:/i.test(rawHref)) {
        ev.preventDefault();
        const parsed = parseStudioPath(rawHref, '', basePath);
        commitHistory(parsed, { replace: false, silent: false });
        return;
      }
      try {
        const dest = new URL(anchor.href, window.location.origin);
        if (dest.origin === window.location.origin && isPathUnderBase(dest.pathname, basePath)) {
          ev.preventDefault();
          const parsed = parseStudioPath(dest.pathname, dest.search, basePath, dest.hash);
          commitHistory(parsed, { replace: false, silent: false });
          return;
        }
      } catch {
        // Ignore invalid URLs.
      }
    }

    // 1b. Start Page template / game / recent place cards -> immediate pushState to /studio/<placeId>
    const tmplCard = target.closest('[data-open-template]') as HTMLElement | null;
    if (tmplCard) {
      const tid = Number(tmplCard.dataset.openTemplate || 0);
      const tmpl = findTemplateById(tid);
      if (tmpl) {
        clearPlaceErrorBanner();
        persistOpenPlace({
          placeId: tmpl.placeId,
          templateId: tmpl.templateId,
          title: tmpl.name,
          slug: tmpl.slug,
        });
        navigate(
          'place',
          { placeId: tmpl.placeId, templateId: tmpl.templateId, slug: tmpl.slug, title: tmpl.name },
          { replace: false, silent: true },
        );
      }
      return;
    }

    const gameCard = target.closest('[data-open-game]') as HTMLElement | null;
    if (gameCard) {
      const pid = (gameCard.dataset.placeId || gameCard.dataset.openGame || '').trim();
      const uid = (gameCard.dataset.universeId || '').trim();
      const title = sanitizeStudioText(
        gameCard.dataset.placeTitle || gameCard.querySelector('.st-card-title')?.textContent || '',
        128,
      );
      if (pid && isPositiveNumericId(pid)) {
        clearPlaceErrorBanner();
        const validUid = isPositiveNumericId(uid) ? uid : undefined;
        persistOpenPlace({ placeId: pid, universeId: validUid, title: title || `Place ${pid}` });
        navigate(
          'place',
          { placeId: pid, universeId: validUid, title: title || undefined },
          { replace: false, silent: true },
        );
      }
      return;
    }

    const recentCard = target.closest('[data-open-recent]') as HTMLElement | null;
    if (recentCard) {
      const rawLocal = recentCard.dataset.localFile ? sanitizeLocalFilePath(recentCard.dataset.localFile) : '';
      const rawName = sanitizeStudioText(
        (recentCard.dataset.recentName || recentCard.textContent || '').replace(/\.rbxlx?$/i, ''),
        128,
      );
      if (rawLocal) {
        clearPlaceErrorBanner();
        const title = rawName || sanitizeStudioText((rawLocal.split('/').pop() || rawLocal).replace(/\.rbxlx?$/i, ''), 128) || 'Local Place';
        const slug = slugifyViewName(title) || 'local-place';
        persistOpenPlace({ localFile: rawLocal, title, slug });
        navigate('place', { launchMode: 'EditLocal', localFile: rawLocal, title, slug }, { replace: false, silent: true });
        return;
      }
      const placeParams = resolvePlaceParamsFromTitle(rawName);
      if (placeParams) {
        clearPlaceErrorBanner();
        persistOpenPlace({
          placeId: placeParams.placeId ? String(placeParams.placeId) : undefined,
          templateId: placeParams.templateId !== undefined ? Number(placeParams.templateId) : undefined,
          title: placeParams.title ? String(placeParams.title) : rawName,
          slug: placeParams.slug ? String(placeParams.slug) : undefined,
        });
        navigate('place', placeParams, { replace: false, silent: true });
      }
      return;
    }

    // 2. Ribbon tab switches (Home / Model / Avatar / Test / View / Plugins / UI) -> pushState
    const tabBtn = target.closest('#st-tabs .st-tab[data-tab-idx]') as HTMLElement | null;
    if (tabBtn) {
      const slug = slugifyViewName(tabBtn.textContent || '');
      if (slug) {
        scheduleTimeout(() => {
          if (!applyingRoute) {
            navigate('view', { view: slug }, { replace: false, silent: true });
          }
        }, 0);
      }
      return;
    }

    // 3. QAB Play / Stop buttons -> pushState
    const qabBtn = target.closest('#st-qab [data-qab]') as HTMLButtonElement | null;
    if (qabBtn && !qabBtn.disabled) {
      const cmd = qabBtn.dataset.qab;
      if (cmd === 'play') {
        scheduleTimeout(() => {
          if (!applyingRoute && isPlayActive()) {
            navigate('play', getActivePlayContext(), { replace: false, silent: true });
          }
        }, 0);
      } else if (cmd === 'stop') {
        scheduleTimeout(() => {
          if (!applyingRoute && !isPlayActive()) {
            navigateToActivePlaceOrStudio(false);
          }
        }, 0);
      }
      return;
    }

    // 4. Ribbon Play / Stop / Toolbox / Dock buttons -> pushState
    const ribBtn = target.closest('#st-ribbon-body .st-rib-btn, #st-ribbon-body .st-rib-btn-small') as HTMLButtonElement | null;
    if (ribBtn && !ribBtn.disabled) {
      const act = ribBtn.dataset.ribAction || ribBtn.dataset.ribId || '';
      const lbl = (ribBtn.dataset.ribLabel || '').trim().toLowerCase();
      if (act === 'simulationTeamTestAction' || lbl === 'team test') {
        scheduleTimeout(() => {
          if (!applyingRoute && isPlayActive()) {
            const liveInfo = getWasm()?.getLiveRoomInfo?.();
            const roomId = sanitizeRoomId(liveInfo?.teamTestRoomId || liveInfo?.roomId || '');
            navigate(
              'play',
              { ...getActivePlayContext(), mode: 'teamTest', ...(roomId ? { roomId } : {}) },
              { replace: false, silent: true },
            );
          }
        }, 0);
      } else if (act === 'simulationPlayFromCameraAction' || lbl === 'play here') {
        scheduleTimeout(() => {
          if (!applyingRoute && isPlayActive()) {
            navigate('play', { ...getActivePlayContext(), mode: 'playHere' }, { replace: false, silent: true });
          }
        }, 0);
      } else if (act === 'simulationRunAction' || lbl === 'run') {
        scheduleTimeout(() => {
          if (!applyingRoute && isPlayActive()) {
            navigate('play', { ...getActivePlayContext(), mode: 'run' }, { replace: false, silent: true });
          }
        }, 0);
      } else if (act === 'simulationPlayAction' || lbl === 'play') {
        scheduleTimeout(() => {
          if (!applyingRoute && isPlayActive()) {
            navigate('play', getActivePlayContext(), { replace: false, silent: true });
          }
        }, 0);
      } else if (act === 'simulationStopAction' || lbl === 'stop') {
        scheduleTimeout(() => {
          if (!applyingRoute && !isPlayActive()) {
            navigateToActivePlaceOrStudio(false);
          }
        }, 0);
      } else if (act === 'luaToolboxAction' || lbl === 'toolbox') {
        scheduleTimeout(() => {
          if (!applyingRoute) {
            if (isToolboxOpen()) {
              navigate('toolbox', {}, { replace: false, silent: true });
            } else if (currentRoute.view === 'toolbox') {
              navigateToActivePlaceOrStudio(true);
            }
          }
        }, 0);
      } else if (act === 'toggleObjectExplorerDockAction' || lbl === 'explorer') {
        scheduleTimeout(() => {
          if (!applyingRoute && !document.getElementById('st-dock-explorer')?.hidden) {
            navigate('explorer', {}, { replace: false, silent: true });
          }
        }, 0);
      } else if (act === 'togglePropertiesDockAction' || lbl === 'properties') {
        scheduleTimeout(() => {
          if (!applyingRoute && !document.getElementById('st-dock-properties')?.hidden) {
            navigate('properties', {}, { replace: false, silent: true });
          }
        }, 0);
      } else if (act === 'toggleOutputDockAction' || lbl === 'output') {
        scheduleTimeout(() => {
          if (!applyingRoute && !document.getElementById('st-dock-output')?.hidden) {
            navigate('output', {}, { replace: false, silent: true });
          }
        }, 0);
      }
      return;
    }

    // 5. Doc strip clicks (place tab vs script tabs) -> pushState for view switch, replaceState for script-to-script
    const docStripHit = target.closest('#st-docstrip');
    if (docStripHit) {
      const wasScript = currentRoute.view === 'script';
      scheduleTimeout(() => {
        if (applyingRoute) return;
        const script = getActiveScriptInfo();
        if (script) {
          navigate(
            'script',
            { name: script.name, id: script.id || undefined },
            { replace: wasScript, silent: true },
          );
        } else if (isEditorVisible()) {
          navigateToActivePlaceOrStudio(false);
        } else {
          navigate('start', {}, { replace: false, silent: true });
        }
      }, 0);
      return;
    }

    // 6. Dock titlebar click -> replaceState to reflect focused dock panel
    const titlebar = target.closest('.st-dock-titlebar');
    if (titlebar && !target.closest('[data-close-dock]')) {
      const dockPanel = titlebar.closest('.st-dock-panel') as HTMLElement | null;
      if (dockPanel?.id === 'st-dock-toolbox') {
        navigate('toolbox', {}, { replace: true, silent: true });
      } else if (dockPanel?.id === 'st-dock-explorer') {
        navigate('explorer', {}, { replace: true, silent: true });
      } else if (dockPanel?.id === 'st-dock-properties') {
        navigate('properties', {}, { replace: true, silent: true });
      } else if (dockPanel?.id === 'st-dock-output') {
        navigate('output', {}, { replace: true, silent: true });
      } else if (dockPanel?.id === 'st-dock-debugger') {
        navigate('debugger', {}, { replace: true, silent: true });
      }
      return;
    }

    // 7. Dock close button -> if closing active routed dock, replaceState back to active place or /studio
    const closeDockBtn = target.closest('[data-close-dock]') as HTMLElement | null;
    if (closeDockBtn) {
      const dock = closeDockBtn.dataset.closeDock;
      if (dock && currentRoute.view === dock) {
        navigateToActivePlaceOrStudio(true);
      }
    }
  };

  // Double-clicking a script in Explorer opens a script tab; sync URL cleanly.
  const onDocumentDblClick = (ev: MouseEvent): void => {
    if (destroyed || applyingRoute) return;
    const target = ev.target as HTMLElement | null;
    if (!target?.closest('#st-explorer-tree')) return;
    const wasScript = currentRoute.view === 'script';
    scheduleTimeout(() => {
      if (applyingRoute) return;
      const script = getActiveScriptInfo();
      if (script) {
        navigate(
          'script',
          { name: script.name, id: script.id || undefined },
          { replace: wasScript, silent: true },
        );
      }
    }, 0);
  };

  const attachDomObserver = (): void => {
    if (mutationObserver || destroyed || typeof MutationObserver === 'undefined' || typeof document === 'undefined') return;
    const appEl = document.getElementById('studio-app');
    if (!appEl) return;
    mutationObserver = new MutationObserver(() => {
      if (applyingRoute || destroyed) return;
      if (domSyncTimer !== null) globalThis.clearTimeout(domSyncTimer);
      domSyncTimer = globalThis.setTimeout(() => {
        domSyncTimer = null;
        if (!destroyed) syncFromDom({ replace: true });
      }, 30);
    });
    mutationObserver.observe(appEl, {
      subtree: true,
      attributes: true,
      attributeFilter: ['hidden', 'class', 'data-script-id'],
    });
  };

  const onPageHide = (): void => {
    router.destroy();
  };

  if (typeof window !== 'undefined') {
    window.addEventListener('popstate', onPopState);
    window.addEventListener('hashchange', onHashChange);
    window.addEventListener('pagehide', onPageHide, { once: true });
    if (typeof document !== 'undefined') {
      document.addEventListener('click', onDocumentClick);
      document.addEventListener('dblclick', onDocumentDblClick);
    }

    // Record initial route state in history so Back/Forward always has structured state.
    if (window.history) {
      const canonical = `${currentRoute.path}${currentRoute.search}`;
      safeHistoryUpdate('replaceState', { studioRoute: currentRoute }, canonical);
    }
    emitRoute(currentRoute, null);

    if (applyInitial) {
      applyRouteToShell(currentRoute);
    }
    attachDomObserver();
    if (!getWasm()) {
      scheduleBootPoll();
    }
  }

  const router: StudioRouter = {
    navigate,
    replace,
    back: () => {
      if (!destroyed && typeof window !== 'undefined' && window.history) window.history.back();
    },
    forward: () => {
      if (!destroyed && typeof window !== 'undefined' && window.history) window.history.forward();
    },
    getRoute: () => currentRoute,
    parsePath: (pathname, search = '', hash = '') => parseStudioPath(pathname, search, basePath, hash),
    buildPath: (view, params = {}) => buildStudioPath(view, params, basePath),
    subscribe: (listener) => {
      if (destroyed) return () => {};
      listeners.add(listener);
      return () => {
        listeners.delete(listener);
      };
    },
    syncFromDom,
    destroy: () => {
      if (destroyed) return;
      destroyed = true;
      pendingRoute = null;
      if (bootPollTimer !== null) {
        globalThis.clearInterval(bootPollTimer);
        bootPollTimer = null;
      }
      if (domSyncTimer !== null) {
        globalThis.clearTimeout(domSyncTimer);
        domSyncTimer = null;
      }
      if (applyResetTimer !== null) {
        globalThis.clearTimeout(applyResetTimer);
        applyResetTimer = null;
      }
      for (const id of pendingTimers) {
        globalThis.clearTimeout(id);
      }
      pendingTimers.clear();
      if (mutationObserver) {
        mutationObserver.disconnect();
        mutationObserver = null;
      }
      clearPlaceErrorBanner();
      if (typeof window !== 'undefined') {
        window.removeEventListener('popstate', onPopState);
        window.removeEventListener('hashchange', onHashChange);
        window.removeEventListener('pagehide', onPageHide);
        if (typeof document !== 'undefined') {
          document.removeEventListener('click', onDocumentClick);
          document.removeEventListener('dblclick', onDocumentDblClick);
        }
        if (window.__STUDIO_ROUTER__ === router) {
          delete window.__STUDIO_ROUTER__;
        }
      }
      listeners.clear();
      if (activeRouter === router) {
        activeRouter = null;
      }
    },
  };

  activeRouter = router;
  if (typeof window !== 'undefined') {
    window.__STUDIO_ROUTER__ = router;
  }
  return router;
}

/**
 * Navigate to a Studio view using the active router (booting it if needed).
 */
export function navigate(
  view: StudioView | string,
  params: StudioRouteParams = {},
  opts: NavigateOptions = {},
): StudioRoute {
  const router = activeRouter ?? bootStudioRouter({ applyInitial: false });
  return router.navigate(view, params, opts);
}

/**
 * Replace the current Studio URL/state without pushing a new history entry.
 */
export function replaceRoute(
  view: StudioView | string,
  params: StudioRouteParams = {},
): StudioRoute {
  const router = activeRouter ?? bootStudioRouter({ applyInitial: false });
  return router.replace(view, params);
}

/**
 * Get the current Studio route.
 */
export function getCurrentRoute(): StudioRoute {
  if (activeRouter) return activeRouter.getRoute();
  return parseStudioPath(
    typeof window !== 'undefined' && window.location ? window.location.pathname : STUDIO_BASE_PATH,
    typeof window !== 'undefined' && window.location ? window.location.search : '',
    STUDIO_BASE_PATH,
    typeof window !== 'undefined' && window.location ? window.location.hash : '',
  );
}

/**
 * Subscribe to Studio route changes. Returns an unsubscribe function.
 */
export function onRouteChange(listener: StudioRouteListener): () => void {
  const router = activeRouter ?? bootStudioRouter({ applyInitial: false });
  return router.subscribe(listener);
}
