// Client-side History API router for the Roblox Studio 0.578 shell (/studio/*).
// Keeps the URL under /studio in sync with the active Studio view, ribbon tab,
// dock panel, Play mode, and active Script editor without full page reloads.

export const STUDIO_BASE_PATH = '/studio';

export type StudioView =
  | 'studio'
  | 'start'
  | 'play'
  | 'toolbox'
  | 'explorer'
  | 'properties'
  | 'output'
  | 'debugger'
  | 'script'
  | 'view';

export type StudioPlayMode = 'play' | 'playHere' | 'run';

export interface StudioRouteParams {
  name?: string;
  view?: string;
  mode?: StudioPlayMode;
  placeId?: string;
  title?: string;
  id?: number | string;
  [key: string]: string | number | boolean | undefined;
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
  parsePath(pathname: string, search?: string): StudioRoute;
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
  return trimmed.startsWith('/') ? trimmed : `/${trimmed}`;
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

function preserveQueryParams(
  existingSearch: string,
  params: StudioRouteParams,
  view: StudioView,
): string {
  const sp = new URLSearchParams(existingSearch.startsWith('?') ? existingSearch.slice(1) : existingSearch);

  if (params.placeId !== undefined) {
    if (params.placeId) sp.set('placeId', String(params.placeId));
    else sp.delete('placeId');
  }
  if (params.title !== undefined) {
    if (params.title) sp.set('title', String(params.title));
    else sp.delete('title');
  }

  if (view === 'play' && params.mode && params.mode !== 'play') {
    sp.set('mode', params.mode);
  } else {
    sp.delete('mode');
  }

  if (view === 'script' && params.id !== undefined && String(params.id).length > 0) {
    sp.set('scriptId', String(params.id));
  } else {
    sp.delete('scriptId');
  }

  const qs = sp.toString();
  return qs ? `?${qs}` : '';
}

/**
 * Parse a pathname + optional query string under `/studio` into a structured `StudioRoute`.
 */
export function parseStudioPath(
  pathname: string,
  search = '',
  basePath = STUDIO_BASE_PATH,
): StudioRoute {
  const base = normalizeBase(basePath);
  const cleanPath = (pathname || base).replace(/\/+$/, '') || '/';
  const sp = new URLSearchParams(search.startsWith('?') ? search.slice(1) : search);
  const params: StudioRouteParams = {};

  const placeId = sp.get('placeId');
  if (placeId) params.placeId = placeId;
  const title = sp.get('title');
  if (title) params.title = title;

  let rel = '';
  if (cleanPath === base) {
    rel = '';
  } else if (cleanPath.startsWith(`${base}/`)) {
    rel = cleanPath.slice(base.length + 1);
  } else {
    return {
      view: 'studio',
      params,
      path: base,
      search: preserveQueryParams(search, params, 'studio'),
    };
  }

  const segments = rel.split('/').filter(Boolean);
  if (segments.length === 0) {
    return {
      view: 'studio',
      params,
      path: base,
      search: preserveQueryParams(search, params, 'studio'),
    };
  }

  const head = segments[0].toLowerCase();

  if (head === 'scripts' || head === 'script') {
    const rawName = segments.slice(1).map(safeDecode).join('/');
    const scriptId = sp.get('scriptId');
    if (rawName) params.name = rawName;
    if (scriptId) params.id = Number.isFinite(Number(scriptId)) ? Number(scriptId) : scriptId;
    const outPath = rawName ? `${base}/scripts/${encodeURIComponent(rawName)}` : `${base}/scripts`;
    return {
      view: 'script',
      params,
      path: outPath,
      search: preserveQueryParams(search, params, 'script'),
    };
  }

  if (head === 'view') {
    const rawView = segments.slice(1).map(safeDecode).join('/');
    const viewSlug = slugifyViewName(rawView || 'home') || 'home';
    params.view = viewSlug;
    return {
      view: 'view',
      params,
      path: `${base}/view/${encodeURIComponent(viewSlug)}`,
      search: preserveQueryParams(search, params, 'view'),
    };
  }

  if (head === 'play') {
    const rawMode = (sp.get('mode') || segments[1] || 'play').trim();
    if (rawMode === 'playHere' || rawMode === 'run' || rawMode === 'play') {
      params.mode = rawMode;
    }
    return {
      view: 'play',
      params,
      path: `${base}/play`,
      search: preserveQueryParams(search, params, 'play'),
    };
  }

  if (KNOWN_SIMPLE_VIEWS.has(head as StudioView)) {
    const view = head as StudioView;
    return {
      view,
      params,
      path: `${base}/${view}`,
      search: preserveQueryParams(search, params, view),
    };
  }

  // Treat unknown single segments (e.g., /studio/home, /studio/model) as ribbon view aliases.
  const aliasSlug = slugifyViewName(head);
  if (aliasSlug) {
    params.view = aliasSlug;
    return {
      view: 'view',
      params,
      path: `${base}/view/${encodeURIComponent(aliasSlug)}`,
      search: preserveQueryParams(search, params, 'view'),
    };
  }

  return {
    view: 'studio',
    params,
    path: base,
    search: preserveQueryParams(search, params, 'studio'),
  };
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

  if (typeof view === 'string' && view.startsWith('/')) {
    const url = new URL(view, 'https://roblox.in.net');
    const parsed = parseStudioPath(url.pathname, url.search, base);
    const mergedParams: StudioRouteParams = { ...parsed.params, ...params };
    return buildStudioPath(parsed.view, mergedParams, base);
  }

  const normalized = String(view || 'studio').trim().toLowerCase() as StudioView;
  let path = base;

  if (normalized === 'studio') {
    path = base;
  } else if (normalized === 'script') {
    const scriptName = String(params.name || params.id || '').trim();
    path = scriptName ? `${base}/scripts/${encodeURIComponent(scriptName)}` : `${base}/scripts`;
  } else if (normalized === 'view') {
    const viewSlug = slugifyViewName(String(params.view || 'home')) || 'home';
    path = `${base}/view/${encodeURIComponent(viewSlug)}`;
  } else if (KNOWN_SIMPLE_VIEWS.has(normalized)) {
    path = `${base}/${normalized}`;
  } else {
    const slug = slugifyViewName(normalized);
    path = slug ? `${base}/view/${encodeURIComponent(slug)}` : base;
  }

  const currentSearch = typeof window !== 'undefined' ? window.location.search : '';
  const search = preserveQueryParams(currentSearch, params, normalized);
  return `${path}${search}`;
}

let activeRouter: StudioRouter | null = null;

function getWasm(): StudioWasmBridge | null {
  if (typeof window === 'undefined') return null;
  return window.__STUDIO_WASM__ ?? null;
}

function isEditorVisible(): boolean {
  const editor = document.getElementById('studio-editor');
  return Boolean(editor && !editor.hidden);
}

function isPlayActive(): boolean {
  const wrap = document.getElementById('st-viewport-wrap');
  return Boolean(wrap && wrap.classList.contains('is-playing'));
}

function isToolboxOpen(): boolean {
  const leftCol = document.getElementById('st-left-col');
  return Boolean(leftCol && !leftCol.hidden);
}

function getActiveScriptInfo(): { id: number; name: string } | null {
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
  const selected = document.querySelector<HTMLElement>('#st-tabs .st-tab[aria-selected="true"]');
  if (!selected) return null;
  const label = (selected.textContent || '').trim();
  return label ? slugifyViewName(label) : null;
}

function ensureEditorOpen(wasm: StudioWasmBridge): boolean {
  const st = wasm.getState();
  if (!st) return false;
  if (st.screen === 0) {
    // Open the default Baseplate template (template id 0) so deep links land in the editor.
    wasm.dispatchEvent(5, 0);
    return true;
  }
  return true;
}

function clickPlaceDocTab(): void {
  const placeTab = document.querySelector<HTMLElement>('#st-docstrip [data-doctab="place"]');
  if (placeTab && !placeTab.classList.contains('is-active')) {
    placeTab.click();
  }
}

function stopPlayIfActive(wasm: StudioWasmBridge): void {
  if (!isPlayActive()) return;
  const stopBtn = document.querySelector<HTMLButtonElement>('#st-qab [data-qab="stop"]');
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

function openScriptByRoute(wasm: StudioWasmBridge, params: StudioRouteParams): boolean {
  const targetName = String(params.name || '').trim();
  const targetId = params.id !== undefined ? Number(params.id) : NaN;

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
      return true;
    }
  }

  // 2. Search Explorer tree for a matching Script/LocalScript/ModuleScript
  const st = wasm.getState();
  const nodes = st?.explorer || [];
  let match = nodes.find(
    (n) =>
      SCRIPT_CLASSES.has(n.className) &&
      ((Number.isFinite(targetId) && targetId > 0 && n.id === targetId) ||
        (targetName && n.name === targetName)),
  );
  if (!match && targetName) {
    const lower = targetName.toLowerCase();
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
  const byId = new Map<number, StudioWasmExplorerNode>();
  for (const n of nodes) byId.set(n.id, n);
  let guard = 0;
  while (curParent > 0 && guard++ < 32) {
    ancestors.unshift(curParent);
    curParent = byId.get(curParent)?.parentId ?? 0;
  }
  for (const aid of ancestors) {
    const row = document.querySelector<HTMLElement>(`#st-explorer-tree .st-exp-row[data-exp-id="${aid}"]`);
    const twisty = row?.querySelector<HTMLElement>('.st-exp-twisty');
    if (twisty && !row?.classList.contains('is-expanded')) {
      twisty.click();
    }
  }

  const scriptRow = document.querySelector<HTMLElement>(
    `#st-explorer-tree .st-exp-row[data-exp-id="${match.id}"]`,
  );
  if (scriptRow) {
    scriptRow.dispatchEvent(new MouseEvent('dblclick', { bubbles: true, cancelable: true }));
    return true;
  }
  return false;
}

function focusDockElement(dockId: string): void {
  const dock = document.getElementById(dockId);
  if (!dock || dock.hidden) return;
  dock.dataset.routerActive = '1';
  dock.scrollIntoView?.({ block: 'nearest', inline: 'nearest' });
  window.setTimeout(() => {
    delete dock.dataset.routerActive;
  }, 600);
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
    typeof window !== 'undefined' ? window.location.pathname : basePath,
    typeof window !== 'undefined' ? window.location.search : '',
    basePath,
  );
  let applyingRoute = false;
  let pendingRoute: StudioRoute | null = null;
  let bootPollTimer: number | null = null;
  let domSyncTimer: number | null = null;
  let mutationObserver: MutationObserver | null = null;
  let destroyed = false;

  const emitRoute = (next: StudioRoute, prev: StudioRoute | null): void => {
    if (typeof document !== 'undefined') {
      document.documentElement.dataset.studioRoute = next.path;
      document.documentElement.dataset.studioView = next.view;
    }
    for (const fn of listeners) {
      try {
        fn(next, prev);
      } catch {
        // Keep other listeners running.
      }
    }
    if (typeof window !== 'undefined') {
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
        stopPlayIfActive(wasm);
        if (st.screen !== 0) {
          wasm.dispatchEvent(7, 0);
        }
        return true;
      }

      if (route.view === 'studio') {
        // On /studio, keep Start Page if user is on Start Page without a placeId,
        // otherwise return from Play or Script Editor to the 3D Place viewport.
        if (st.screen === 1) {
          stopPlayIfActive(wasm);
          clickPlaceDocTab();
        }
        return true;
      }

      // All other views live inside the Place Editor; auto-open default place on deep link.
      ensureEditorOpen(wasm);

      switch (route.view) {
        case 'play': {
          clickPlaceDocTab();
          if (!isPlayActive()) {
            const mode = route.params.mode || 'play';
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
          document.getElementById('st-explorer-tree')?.focus?.();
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
      window.setTimeout(() => {
        applyingRoute = false;
      }, 0);
    }
  };

  const scheduleBootPoll = (): void => {
    if (bootPollTimer !== null || destroyed) return;
    let attempts = 0;
    bootPollTimer = window.setInterval(() => {
      attempts++;
      const wasm = getWasm();
      if (wasm && wasm.getState()) {
        if (bootPollTimer !== null) {
          window.clearInterval(bootPollTimer);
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
          window.clearInterval(bootPollTimer);
          bootPollTimer = null;
        }
      }
    }, 50);
  };

  const commitHistory = (
    route: StudioRoute,
    opts: { replace?: boolean; skipHistory?: boolean; silent?: boolean },
  ): StudioRoute => {
    const prev = currentRoute;
    const fullUrl = `${route.path}${route.search}`;
    const currentUrl =
      typeof window !== 'undefined' ? `${window.location.pathname}${window.location.search}` : '';

    currentRoute = route;

    if (!opts.skipHistory && typeof window !== 'undefined' && window.history) {
      if (fullUrl !== currentUrl) {
        if (opts.replace) {
          window.history.replaceState({ studioRoute: route }, '', fullUrl);
        } else {
          window.history.pushState({ studioRoute: route }, '', fullUrl);
        }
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
    const parsedUrl = new URL(targetUrl, 'https://roblox.in.net');
    const route = parseStudioPath(parsedUrl.pathname, parsedUrl.search, basePath);
    return commitHistory(route, {
      replace: Boolean(navOpts.replace),
      silent: Boolean(navOpts.silent),
    });
  };

  const replace = (view: StudioView | string, params: StudioRouteParams = {}): StudioRoute =>
    navigate(view, params, { replace: true });

  const syncFromDom = (syncOpts: { replace?: boolean } = {}): StudioRoute => {
    if (applyingRoute || destroyed) return currentRoute;
    const useReplace = syncOpts.replace !== false;

    if (!isEditorVisible()) {
      const startEl = document.getElementById('studio-start');
      if (startEl && !startEl.hidden && currentRoute.view !== 'studio' && currentRoute.view !== 'start') {
        return navigate('start', {}, { replace: useReplace, silent: true });
      }
      return currentRoute;
    }

    if (isPlayActive()) {
      if (currentRoute.view !== 'play') {
        return navigate('play', {}, { replace: useReplace, silent: true });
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

    if (currentRoute.view === 'play' || currentRoute.view === 'script' || currentRoute.view === 'start') {
      const tabSlug = getActiveRibbonTabSlug();
      if (tabSlug && tabSlug !== 'home') {
        return navigate('view', { view: tabSlug }, { replace: useReplace, silent: true });
      }
      return navigate('studio', {}, { replace: useReplace, silent: true });
    }

    return currentRoute;
  };

  // Intercept popstate (browser Back / Forward) and swap views in place with no reload.
  const onPopState = (): void => {
    if (destroyed) return;
    const next = parseStudioPath(window.location.pathname, window.location.search, basePath);
    commitHistory(next, { skipHistory: true, silent: false });
  };

  // Intercept in-app clicks: internal /studio links, ribbon tabs, Play/Stop, doc tabs, docks.
  const onDocumentClick = (ev: MouseEvent): void => {
    if (destroyed || applyingRoute) return;
    const target = ev.target as HTMLElement | null;
    if (!target) return;

    // 1. Intercept same-origin <a href="/studio..."> clicks with no modifier keys.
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
      try {
        const dest = new URL(anchor.href, window.location.origin);
        if (
          dest.origin === window.location.origin &&
          (dest.pathname === basePath || dest.pathname.startsWith(`${basePath}/`))
        ) {
          ev.preventDefault();
          const parsed = parseStudioPath(dest.pathname, dest.search, basePath);
          commitHistory(parsed, { replace: false, silent: false });
          return;
        }
      } catch {
        // Ignore invalid URLs.
      }
    }

    // 2. Ribbon tab switches (Home / Model / Avatar / Test / View / Plugins / UI) -> pushState
    const tabBtn = target.closest('#st-tabs .st-tab[data-tab-idx]') as HTMLElement | null;
    if (tabBtn) {
      const slug = slugifyViewName(tabBtn.textContent || '');
      if (slug) {
        window.setTimeout(() => {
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
        window.setTimeout(() => {
          if (!applyingRoute && isPlayActive()) {
            navigate('play', {}, { replace: false, silent: true });
          }
        }, 0);
      } else if (cmd === 'stop') {
        window.setTimeout(() => {
          if (!applyingRoute && !isPlayActive()) {
            navigate('studio', {}, { replace: false, silent: true });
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
      if (act === 'simulationPlayFromCameraAction' || lbl === 'play here') {
        window.setTimeout(() => {
          if (!applyingRoute && isPlayActive()) {
            navigate('play', { mode: 'playHere' }, { replace: false, silent: true });
          }
        }, 0);
      } else if (act === 'simulationRunAction' || lbl === 'run') {
        window.setTimeout(() => {
          if (!applyingRoute && isPlayActive()) {
            navigate('play', { mode: 'run' }, { replace: false, silent: true });
          }
        }, 0);
      } else if (act === 'simulationPlayAction' || lbl === 'play') {
        window.setTimeout(() => {
          if (!applyingRoute && isPlayActive()) {
            navigate('play', {}, { replace: false, silent: true });
          }
        }, 0);
      } else if (act === 'simulationStopAction' || lbl === 'stop') {
        window.setTimeout(() => {
          if (!applyingRoute && !isPlayActive()) {
            navigate('studio', {}, { replace: false, silent: true });
          }
        }, 0);
      } else if (act === 'luaToolboxAction' || lbl === 'toolbox') {
        window.setTimeout(() => {
          if (!applyingRoute) {
            if (isToolboxOpen()) {
              navigate('toolbox', {}, { replace: false, silent: true });
            } else if (currentRoute.view === 'toolbox') {
              navigate('studio', {}, { replace: true, silent: true });
            }
          }
        }, 0);
      } else if (act === 'toggleObjectExplorerDockAction' || lbl === 'explorer') {
        window.setTimeout(() => {
          if (!applyingRoute && !document.getElementById('st-dock-explorer')?.hidden) {
            navigate('explorer', {}, { replace: false, silent: true });
          }
        }, 0);
      } else if (act === 'togglePropertiesDockAction' || lbl === 'properties') {
        window.setTimeout(() => {
          if (!applyingRoute && !document.getElementById('st-dock-properties')?.hidden) {
            navigate('properties', {}, { replace: false, silent: true });
          }
        }, 0);
      } else if (act === 'toggleOutputDockAction' || lbl === 'output') {
        window.setTimeout(() => {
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
      window.setTimeout(() => {
        if (applyingRoute) return;
        const script = getActiveScriptInfo();
        if (script) {
          navigate(
            'script',
            { name: script.name, id: script.id || undefined },
            { replace: wasScript, silent: true },
          );
        } else if (isEditorVisible()) {
          navigate('studio', {}, { replace: false, silent: true });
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

    // 7. Dock close button -> if closing active routed dock, replaceState back to /studio
    const closeDockBtn = target.closest('[data-close-dock]') as HTMLElement | null;
    if (closeDockBtn) {
      const dock = closeDockBtn.dataset.closeDock;
      if (dock && currentRoute.view === dock) {
        navigate('studio', {}, { replace: true, silent: true });
      }
    }
  };

  // Double-clicking a script in Explorer opens a script tab; sync URL cleanly.
  const onDocumentDblClick = (ev: MouseEvent): void => {
    if (destroyed || applyingRoute) return;
    const target = ev.target as HTMLElement | null;
    if (!target?.closest('#st-explorer-tree')) return;
    const wasScript = currentRoute.view === 'script';
    window.setTimeout(() => {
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
    if (mutationObserver || destroyed || typeof MutationObserver === 'undefined') return;
    const appEl = document.getElementById('studio-app');
    if (!appEl) return;
    mutationObserver = new MutationObserver(() => {
      if (applyingRoute || destroyed) return;
      if (domSyncTimer !== null) window.clearTimeout(domSyncTimer);
      domSyncTimer = window.setTimeout(() => {
        domSyncTimer = null;
        syncFromDom({ replace: true });
      }, 30);
    });
    mutationObserver.observe(appEl, {
      subtree: true,
      attributes: true,
      attributeFilter: ['hidden', 'class', 'data-script-id'],
    });
  };

  if (typeof window !== 'undefined') {
    window.addEventListener('popstate', onPopState);
    document.addEventListener('click', onDocumentClick);
    document.addEventListener('dblclick', onDocumentDblClick);

    // Record initial route state in history so Back/Forward always has structured state.
    if (window.history) {
      const canonical = `${currentRoute.path}${currentRoute.search}`;
      window.history.replaceState({ studioRoute: currentRoute }, '', canonical);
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
      if (typeof window !== 'undefined') window.history.back();
    },
    forward: () => {
      if (typeof window !== 'undefined') window.history.forward();
    },
    getRoute: () => currentRoute,
    parsePath: (pathname, search = '') => parseStudioPath(pathname, search, basePath),
    buildPath: (view, params = {}) => buildStudioPath(view, params, basePath),
    subscribe: (listener) => {
      listeners.add(listener);
      return () => {
        listeners.delete(listener);
      };
    },
    syncFromDom,
    destroy: () => {
      destroyed = true;
      if (bootPollTimer !== null) {
        window.clearInterval(bootPollTimer);
        bootPollTimer = null;
      }
      if (domSyncTimer !== null) {
        window.clearTimeout(domSyncTimer);
        domSyncTimer = null;
      }
      if (mutationObserver) {
        mutationObserver.disconnect();
        mutationObserver = null;
      }
      if (typeof window !== 'undefined') {
        window.removeEventListener('popstate', onPopState);
        document.removeEventListener('click', onDocumentClick);
        document.removeEventListener('dblclick', onDocumentDblClick);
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
    typeof window !== 'undefined' ? window.location.pathname : STUDIO_BASE_PATH,
    typeof window !== 'undefined' ? window.location.search : '',
  );
}

/**
 * Subscribe to Studio route changes. Returns an unsubscribe function.
 */
export function onRouteChange(listener: StudioRouteListener): () => void {
  const router = activeRouter ?? bootStudioRouter({ applyInitial: false });
  return router.subscribe(listener);
}
