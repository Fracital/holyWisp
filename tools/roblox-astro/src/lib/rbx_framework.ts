/**
 * Strict TypeScript micro-frontend loader & runtime modeling Roblox's WebApps stack
 * (BundleVerifier, EnvironmentUrls, EventBus, ComponentRegistry, and persistent-overlay SPA Router)
 * with zero jQuery, zero Angular, and zero React runtime overhead.
 */

// ---- Bootstrap & Meta Types -------------------------------------------------------------------

export interface RbxUserMeta {
  userId: number;
  name: string;
  displayName: string;
  isAuthenticated: boolean;
  isUnder13: boolean;
  isPremium: boolean;
  isAdmin: boolean;
  created: string;
}

export interface RbxEnvironmentMeta {
  domain: string;
  isTestingSite: boolean;
  locale: string;
  countryCode: string;
}

export interface RbxEnvironmentUrls {
  domain: string;
  apiBase: string;
  cdnBase: string;
  wsBase: string;
  omniBundleUrl: string;
  gamesApi: string;
  catalogApi: string;
  thumbnailsApi: string;
  usersApi: string;
  chatWsUrl: string;
}

export interface RbxPageMeta {
  internalPageName: string;
  route: string;
  title: string;
  appMode: string;
  retryHeaderEnabled: boolean;
}

export interface RbxDeviceMeta {
  deviceType: 'computer' | 'phone' | 'tablet' | 'console' | string;
  operatingSystem: string;
  isInApp: boolean;
  isDesktop: boolean;
  isPhone: boolean;
  isTablet: boolean;
  isConsole: boolean;
  isTouch: boolean;
}

export interface RbxBundleDescriptor {
  src: string;
  type: 'js' | 'css';
  critical: boolean;
  lazy: boolean;
  integrity?: string;
  deps: string[];
}

export interface RbxBootstrapPayload {
  version: number;
  requestId: number;
  user: RbxUserMeta | null;
  environment: RbxEnvironmentMeta;
  environmentUrls: RbxEnvironmentUrls;
  page: RbxPageMeta;
  device: RbxDeviceMeta;
  csrfToken: string | null;
  bundles: Record<string, RbxBundleDescriptor>;
}

declare global {
  interface Window {
    __ROBLOX_BOOTSTRAP__?: RbxBootstrapPayload;
    __RBX_FRAMEWORK__?: RbxFrameworkRuntime;
  }
}

// ---- EnvironmentUrls & SSR <meta> Hydrator ----------------------------------------------------

function readMetaDataset(name: string): DOMStringMap | null {
  if (typeof document === 'undefined') return null;
  const el = document.querySelector<HTMLMetaElement>(`meta[name="${name}"]`);
  return el ? el.dataset : null;
}

function parseBoolAttr(val: string | undefined, fallback = false): boolean {
  if (val === undefined) return fallback;
  return val.toLowerCase() === 'true';
}

export function hydrateBootstrapFromDocument(): RbxBootstrapPayload {
  if (typeof window !== 'undefined' && window.__ROBLOX_BOOTSTRAP__) {
    return window.__ROBLOX_BOOTSTRAP__;
  }

  const userDs = readMetaDataset('user-data');
  const envDs = readMetaDataset('environment-meta');
  const pageDs = readMetaDataset('page-meta');
  const devDs = readMetaDataset('device-meta');
  const locDs = readMetaDataset('locale-data');
  const coreDs = readMetaDataset('core-content-data');
  const csrfDs = readMetaDataset('csrf-token');

  const userIdNum = userDs?.userid ? Number.parseInt(userDs.userid, 10) : 0;
  const isAuthed = Boolean(userDs && userDs.authenticated !== 'false' && userIdNum > 0);
  const user: RbxUserMeta | null = isAuthed
    ? {
        userId: userIdNum,
        name: userDs?.name ?? '',
        displayName: userDs?.displayname ?? userDs?.name ?? '',
        isAuthenticated: true,
        isUnder13: parseBoolAttr(userDs?.isunder13),
        isPremium: parseBoolAttr(userDs?.ispremiumuser),
        isAdmin: parseBoolAttr(userDs?.isadmin),
        created: userDs?.created ?? '',
      }
    : null;

  const domain = envDs?.domain ?? 'roblox.com';
  const apiBase = '/roblox';

  return {
    version: 1,
    requestId: 0,
    user,
    environment: {
      domain,
      isTestingSite: parseBoolAttr(envDs?.isTestingSite),
      locale: locDs?.languageCode ?? 'en_us',
      countryCode: locDs?.countryCode ?? 'US',
    },
    environmentUrls: {
      domain,
      apiBase,
      cdnBase: '',
      wsBase: '',
      omniBundleUrl: `${apiBase}/omni-bundle`,
      gamesApi: `${apiBase}/games`,
      catalogApi: `${apiBase}/catalog`,
      thumbnailsApi: `${apiBase}/thumbnails`,
      usersApi: `${apiBase}/users`,
      chatWsUrl: `${apiBase}/chat/ws`,
    },
    page: {
      internalPageName: pageDs?.internalPageName ?? 'Home',
      route: pageDs?.route ?? (typeof location !== 'undefined' ? location.pathname : '/'),
      title: typeof document !== 'undefined' ? document.title : '',
      appMode: coreDs?.appMode ?? 'Roblox',
      retryHeaderEnabled: parseBoolAttr(coreDs?.retryHeaderEnabled, true),
    },
    device: {
      deviceType: devDs?.deviceType ?? 'computer',
      operatingSystem: devDs?.operatingSystem ?? 'unknown',
      isInApp: parseBoolAttr(devDs?.isInApp),
      isDesktop: parseBoolAttr(devDs?.isDesktop, true),
      isPhone: parseBoolAttr(devDs?.isPhone),
      isTablet: parseBoolAttr(devDs?.isTablet),
      isConsole: parseBoolAttr(devDs?.isConsole),
      isTouch: parseBoolAttr(devDs?.isTouch),
    },
    csrfToken: csrfDs?.token ?? null,
    bundles: {},
  };
}

// ---- Typed Cross-Island EventBus --------------------------------------------------------------

export interface RbxEventMap {
  'bundle:loaded': { name: string; src: string; durationMs: number };
  'bundle:error': { name: string; src: string; attempt: number; error: string };
  'island:mounted': { name: string; element: HTMLElement; durationMs: number };
  'island:unmounted': { name: string; element: HTMLElement };
  'island:error': { name: string; element: HTMLElement; error: unknown };
  'router:before-navigate': { from: string; to: string };
  'router:after-navigate': { from: string; to: string; title: string; overlayPreserved: boolean };
  'auth:changed': { user: RbxUserMeta | null };
  'csrf:rotated': { token: string };
}

type EventHandler<T> = (payload: T) => void;

export class RbxEventBus {
  private readonly listeners = new Map<string, Set<EventHandler<unknown>>>();

  on<K extends keyof RbxEventMap>(event: K, handler: EventHandler<RbxEventMap[K]>): () => void {
    let set = this.listeners.get(event);
    if (!set) {
      set = new Set();
      this.listeners.set(event, set);
    }
    const wrapped = handler as EventHandler<unknown>;
    set.add(wrapped);
    return () => this.off(event, handler);
  }

  once<K extends keyof RbxEventMap>(event: K, handler: EventHandler<RbxEventMap[K]>): () => void {
    const unsub = this.on(event, (payload) => {
      unsub();
      handler(payload);
    });
    return unsub;
  }

  off<K extends keyof RbxEventMap>(event: K, handler: EventHandler<RbxEventMap[K]>): void {
    const set = this.listeners.get(event);
    if (!set) return;
    set.delete(handler as EventHandler<unknown>);
    if (set.size === 0) this.listeners.delete(event);
  }

  emit<K extends keyof RbxEventMap>(event: K, payload: RbxEventMap[K]): void {
    const set = this.listeners.get(event);
    if (!set) return;
    for (const fn of Array.from(set)) {
      try {
        fn(payload);
      } catch (err) {
        console.error(`[RbxEventBus] listener error for "${event}":`, err);
      }
    }
  }
}

// ---- BundleVerifier (Roblox.BundleDetector + Topological Dependency Loader) -------------------

export interface BundleLoadRecord {
  name: string;
  src: string;
  type: 'js' | 'css';
  status: 'loading' | 'loaded' | 'failed';
  attempts: number;
  durationMs: number;
  error?: string;
}

export class RbxBundleVerifier {
  private readonly manifest = new Map<string, RbxBundleDescriptor>();
  private readonly inflight = new Map<string, Promise<void>>();
  private readonly records = new Map<string, BundleLoadRecord>();
  private readonly maxRetries: number;
  private readonly bus: RbxEventBus;

  constructor(bus: RbxEventBus, initialManifest?: Record<string, RbxBundleDescriptor>, maxRetries = 2) {
    this.bus = bus;
    this.maxRetries = maxRetries;
    if (initialManifest) {
      this.registerManifest(initialManifest);
    }
  }

  registerManifest(bundles: Record<string, RbxBundleDescriptor>): void {
    for (const [name, desc] of Object.entries(bundles)) {
      this.manifest.set(name, desc);
    }
  }

  getRecord(name: string): BundleLoadRecord | undefined {
    return this.records.get(name);
  }

  getAllRecords(): BundleLoadRecord[] {
    return Array.from(this.records.values());
  }

  /**
   * Resolve and load `name` along with all transitive dependencies in topological order.
   * Detects circular dependencies and deduplicates concurrent loads.
   */
  async load(name: string, stack: Set<string> = new Set()): Promise<void> {
    const existing = this.records.get(name);
    if (existing?.status === 'loaded') return;

    const pending = this.inflight.get(name);
    if (pending) return pending;

    const desc = this.manifest.get(name);
    if (!desc) {
      throw new Error(`Unknown bundle "${name}"`);
    }
    if (stack.has(name)) {
      throw new Error(`Circular bundle dependency detected: ${Array.from(stack).join(' -> ')} -> ${name}`);
    }

    const nextStack = new Set(stack);
    nextStack.add(name);

    const promise = (async () => {
      if (desc.deps.length > 0) {
        await Promise.all(desc.deps.map((dep) => this.load(dep, nextStack)));
      }
      await this.fetchWithRetry(name, desc);
    })().finally(() => {
      this.inflight.delete(name);
    });

    this.inflight.set(name, promise);
    return promise;
  }

  /**
   * Scan existing DOM `<script data-bundlename>` / `<link data-bundlename>` tags and mark them loaded.
   */
  verifyExistingDomBundles(): void {
    if (typeof document === 'undefined') return;
    const nodes = document.querySelectorAll<HTMLElement>('script[data-bundlename], link[data-bundlename]');
    nodes.forEach((node) => {
      const name = node.dataset.bundlename;
      if (!name || this.records.has(name)) return;
      const isCss = node.tagName === 'LINK';
      const src = isCss ? (node as HTMLLinkElement).href : (node as HTMLScriptElement).src;
      this.records.set(name, {
        name,
        src,
        type: isCss ? 'css' : 'js',
        status: 'loaded',
        attempts: 1,
        durationMs: 0,
      });
    });
  }

  private async fetchWithRetry(name: string, desc: RbxBundleDescriptor): Promise<void> {
    const started = performance.now();
    const record: BundleLoadRecord = {
      name,
      src: desc.src,
      type: desc.type,
      status: 'loading',
      attempts: 0,
      durationMs: 0,
    };
    this.records.set(name, record);

    let lastErr = '';
    for (let attempt = 1; attempt <= this.maxRetries + 1; attempt++) {
      record.attempts = attempt;
      try {
        await this.injectAssetTag(name, desc, attempt);
        record.status = 'loaded';
        record.durationMs = Math.max(0, performance.now() - started);
        this.bus.emit('bundle:loaded', { name, src: desc.src, durationMs: record.durationMs });
        return;
      } catch (err) {
        lastErr = err instanceof Error ? err.message : String(err);
        this.bus.emit('bundle:error', { name, src: desc.src, attempt, error: lastErr });
        if (attempt <= this.maxRetries) {
          await new Promise<void>((r) => window.setTimeout(r, 150 * attempt));
        }
      }
    }

    record.status = 'failed';
    record.error = lastErr;
    record.durationMs = Math.max(0, performance.now() - started);
    throw new Error(`Bundle "${name}" failed after ${record.attempts} attempts: ${lastErr}`);
  }

  private injectAssetTag(name: string, desc: RbxBundleDescriptor, attempt: number): Promise<void> {
    if (typeof document === 'undefined') {
      return Promise.resolve();
    }
    const cacheBust = attempt > 1 ? `${desc.src.includes('?') ? '&' : '?'}rbx_retry=${attempt}` : '';
    const url = `${desc.src}${cacheBust}`;

    return new Promise<void>((resolve, reject) => {
      if (desc.type === 'css') {
        const link = document.createElement('link');
        link.rel = 'stylesheet';
        link.href = url;
        link.dataset.bundlename = name;
        if (desc.integrity) {
          link.integrity = desc.integrity;
          link.crossOrigin = 'anonymous';
        }
        link.onload = () => resolve();
        link.onerror = () => {
          link.remove();
          reject(new Error(`CSS load error: ${url}`));
        };
        document.head.appendChild(link);
        return;
      }

      const script = document.createElement('script');
      script.type = 'module';
      script.src = url;
      script.dataset.bundlename = name;
      if (desc.integrity) {
        script.integrity = desc.integrity;
        script.crossOrigin = 'anonymous';
      }
      script.onload = () => resolve();
      script.onerror = () => {
        script.remove();
        reject(new Error(`JS load error: ${url}`));
      };
      document.head.appendChild(script);
    });
  }
}

// ---- ComponentRegistry (Lazy Islands + Error Boundaries + MutationObserver) -------------------

export interface IslandContext {
  element: HTMLElement;
  props: Record<string, unknown>;
  runtime: RbxFrameworkRuntime;
}

export type IslandCleanup = () => void;

export interface IslandDefinition {
  name: string;
  bundle?: string;
  lazy?: boolean;
  mount: (ctx: IslandContext) => IslandCleanup | void | Promise<IslandCleanup | void>;
  renderError?: (element: HTMLElement, error: unknown) => void;
}

interface MountedIsland {
  name: string;
  cleanup: IslandCleanup | null;
}

export class RbxComponentRegistry {
  private readonly definitions = new Map<string, IslandDefinition>();
  private readonly mounted = new WeakMap<HTMLElement, MountedIsland>();
  private readonly pending = new WeakSet<HTMLElement>();
  private mutationObserver: MutationObserver | null = null;
  private intersectionObserver: IntersectionObserver | null = null;
  private readonly runtime: RbxFrameworkRuntime;

  constructor(runtime: RbxFrameworkRuntime) {
    this.runtime = runtime;
  }

  register(def: IslandDefinition): void {
    this.definitions.set(def.name, def);
  }

  /**
   * Scan `root` for `[data-rbx-island]` elements and mount them (or defer via IntersectionObserver).
   */
  hydrateTree(root: ParentNode = document): void {
    const nodes = root.querySelectorAll<HTMLElement>('[data-rbx-island]');
    nodes.forEach((el) => this.scheduleElement(el));
    if (root instanceof HTMLElement && root.hasAttribute('data-rbx-island')) {
      this.scheduleElement(root);
    }
  }

  /**
   * Unmount any mounted islands inside `root` cleanly (invoking cleanup callbacks).
   */
  unmountTree(root: ParentNode): void {
    const nodes = root.querySelectorAll<HTMLElement>('[data-rbx-island]');
    nodes.forEach((el) => this.unmountElement(el));
    if (root instanceof HTMLElement && root.hasAttribute('data-rbx-island')) {
      this.unmountElement(root);
    }
  }

  /**
   * Start a MutationObserver on `target` so dynamically inserted DOM islands auto-hydrate
   * and removed islands clean up without memory leaks.
   */
  observe(target: Node = document.body): void {
    if (this.mutationObserver || typeof MutationObserver === 'undefined') return;
    this.mutationObserver = new MutationObserver((records) => {
      for (const rec of records) {
        rec.addedNodes.forEach((node) => {
          if (node instanceof HTMLElement) this.hydrateTree(node);
        });
        rec.removedNodes.forEach((node) => {
          if (node instanceof HTMLElement) this.unmountTree(node);
        });
      }
    });
    this.mutationObserver.observe(target, { childList: true, subtree: true });
  }

  disconnect(): void {
    this.mutationObserver?.disconnect();
    this.mutationObserver = null;
    this.intersectionObserver?.disconnect();
    this.intersectionObserver = null;
  }

  private scheduleElement(el: HTMLElement): void {
    if (this.mounted.has(el) || this.pending.has(el)) return;
    const name = el.dataset.rbxIsland;
    if (!name) return;
    const def = this.definitions.get(name);
    if (!def) return;

    const isLazy = def.lazy === true || el.dataset.rbxLazy === 'true';
    if (isLazy && typeof IntersectionObserver !== 'undefined') {
      if (!this.intersectionObserver) {
        this.intersectionObserver = new IntersectionObserver(
          (entries) => {
            for (const entry of entries) {
              if (!entry.isIntersecting) continue;
              const target = entry.target as HTMLElement;
              this.intersectionObserver?.unobserve(target);
              void this.mountElement(target, def);
            }
          },
          { rootMargin: '160px 0px' },
        );
      }
      this.pending.add(el);
      this.intersectionObserver.observe(el);
      return;
    }

    void this.mountElement(el, def);
  }

  private async mountElement(el: HTMLElement, def: IslandDefinition): Promise<void> {
    if (this.mounted.has(el)) return;
    this.pending.add(el);
    const started = performance.now();

    try {
      if (def.bundle) {
        await this.runtime.bundles.load(def.bundle);
      }
      if (!el.isConnected) return;

      const props = parseIslandProps(el.dataset.rbxProps);
      const cleanup = await def.mount({ element: el, props, runtime: this.runtime });
      this.mounted.set(el, { name: def.name, cleanup: typeof cleanup === 'function' ? cleanup : null });
      el.dataset.rbxHydrated = 'true';
      this.runtime.bus.emit('island:mounted', {
        name: def.name,
        element: el,
        durationMs: Math.max(0, performance.now() - started),
      });
    } catch (err) {
      // Per-widget error boundary: isolate failures so the rest of the page stays interactive.
      el.dataset.rbxError = 'true';
      this.runtime.bus.emit('island:error', { name: def.name, element: el, error: err });
      if (def.renderError) {
        def.renderError(el, err);
      } else {
        renderDefaultErrorBoundary(el, def.name);
      }
    } finally {
      this.pending.delete(el);
    }
  }

  private unmountElement(el: HTMLElement): void {
    const rec = this.mounted.get(el);
    if (!rec) return;
    this.mounted.delete(el);
    try {
      rec.cleanup?.();
    } catch (err) {
      console.error(`[RbxComponentRegistry] cleanup error for "${rec.name}":`, err);
    }
    delete el.dataset.rbxHydrated;
    this.runtime.bus.emit('island:unmounted', { name: rec.name, element: el });
  }
}

function parseIslandProps(raw: string | undefined): Record<string, unknown> {
  if (!raw) return {};
  try {
    const parsed: unknown = JSON.parse(raw);
    return parsed && typeof parsed === 'object' && !Array.isArray(parsed)
      ? (parsed as Record<string, unknown>)
      : {};
  } catch {
    return {};
  }
}

function renderDefaultErrorBoundary(el: HTMLElement, islandName: string): void {
  el.textContent = '';
  const box = document.createElement('div');
  box.className = 'rbx-island-error';
  box.setAttribute('role', 'alert');
  box.textContent = `Widget "${islandName}" failed to load.`;
  el.appendChild(box);
}

// ---- SPA pushState Router (Preserves Persistent #rbx-play-overlay / WASM Player) --------------

export interface SpaRouterOptions {
  mainSelector?: string;
  persistentSelectors?: string[];
  onNavigate?: (url: URL) => void;
}

export class RbxSpaRouter {
  private readonly mainSelector: string;
  private readonly persistentSelectors: string[];
  private readonly runtime: RbxFrameworkRuntime;
  private readonly onNavigate?: (url: URL) => void;
  private activeController: AbortController | null = null;
  private installed = false;

  constructor(runtime: RbxFrameworkRuntime, opts: SpaRouterOptions = {}) {
    this.runtime = runtime;
    this.mainSelector = opts.mainSelector ?? '#container-main';
    this.persistentSelectors = opts.persistentSelectors ?? ['#rbx-play-overlay'];
    this.onNavigate = opts.onNavigate;
  }

  install(): void {
    if (this.installed || typeof window === 'undefined' || typeof document === 'undefined') return;
    this.installed = true;
    document.addEventListener('click', this.handleClick);
    window.addEventListener('popstate', this.handlePopState);
  }

  uninstall(): void {
    if (!this.installed || typeof window === 'undefined' || typeof document === 'undefined') return;
    this.installed = false;
    document.removeEventListener('click', this.handleClick);
    window.removeEventListener('popstate', this.handlePopState);
    this.activeController?.abort();
    this.activeController = null;
  }

  async navigate(href: string, push = true): Promise<boolean> {
    const targetUrl = new URL(href, window.location.origin);
    if (targetUrl.origin !== window.location.origin) {
      window.location.assign(targetUrl.href);
      return false;
    }

    const from = window.location.pathname + window.location.search;
    const to = targetUrl.pathname + targetUrl.search;
    if (from === to && push) return true;

    this.activeController?.abort();
    const controller = new AbortController();
    this.activeController = controller;

    this.runtime.bus.emit('router:before-navigate', { from, to });

    try {
      const res = await fetch(targetUrl.href, {
        credentials: 'same-origin',
        headers: { 'X-Rbx-Spa-Nav': '1', Accept: 'text/html' },
        signal: controller.signal,
      });
      if (!res.ok) {
        window.location.assign(targetUrl.href);
        return false;
      }

      const html = await res.text();
      const doc = new DOMParser().parseFromString(html, 'text/html');
      const incomingMain = doc.querySelector<HTMLElement>(this.mainSelector);
      const currentMain = document.querySelector<HTMLElement>(this.mainSelector);
      if (!incomingMain || !currentMain) {
        window.location.assign(targetUrl.href);
        return false;
      }

      // Park persistent overlays (e.g. #rbx-play-overlay hosting the live WASM player) in
      // document.body so replacing #container-main never tears down the WebGL/WASM canvas.
      let overlayPreserved = false;
      const preservedIds = new Set<string>();
      for (const sel of this.persistentSelectors) {
        const liveEl = document.querySelector<HTMLElement>(sel);
        if (!liveEl) continue;
        if (currentMain.contains(liveEl)) {
          document.body.appendChild(liveEl);
        }
        overlayPreserved = true;
        if (liveEl.id) preservedIds.add(liveEl.id);
      }

      // Strip duplicate persistent overlays from incoming HTML so IDs remain unique.
      for (const id of preservedIds) {
        const dup = incomingMain.querySelector<HTMLElement>(`#${CSS.escape(id)}`);
        dup?.remove();
      }

      this.runtime.components.unmountTree(currentMain);
      currentMain.replaceChildren(...Array.from(incomingMain.childNodes));

      if (doc.title) {
        document.title = doc.title;
      }
      this.syncPageMeta(doc);

      if (push) {
        window.history.pushState({ rbxSpa: true, url: to }, '', targetUrl.href);
      }
      window.scrollTo(0, 0);

      this.runtime.components.hydrateTree(currentMain);
      this.onNavigate?.(targetUrl);
      this.runtime.bus.emit('router:after-navigate', {
        from,
        to,
        title: document.title,
        overlayPreserved,
      });
      return true;
    } catch (err) {
      if (err instanceof DOMException && err.name === 'AbortError') {
        return false;
      }
      window.location.assign(targetUrl.href);
      return false;
    }
  }

  private syncPageMeta(incomingDoc: Document): void {
    const incomingMeta = incomingDoc.querySelector<HTMLMetaElement>('meta[name="page-meta"]');
    if (!incomingMeta) return;
    let currentMeta = document.querySelector<HTMLMetaElement>('meta[name="page-meta"]');
    if (!currentMeta) {
      currentMeta = document.createElement('meta');
      currentMeta.name = 'page-meta';
      document.head.appendChild(currentMeta);
    }
    for (const attr of Array.from(incomingMeta.attributes)) {
      if (attr.name.startsWith('data-')) {
        currentMeta.setAttribute(attr.name, attr.value);
      }
    }
    this.runtime.bootstrap.page.internalPageName =
      incomingMeta.dataset.internalPageName ?? this.runtime.bootstrap.page.internalPageName;
    this.runtime.bootstrap.page.route = incomingMeta.dataset.route ?? window.location.pathname;
  }

  private readonly handleClick = (ev: MouseEvent): void => {
    if (ev.defaultPrevented || ev.button !== 0 || ev.metaKey || ev.ctrlKey || ev.shiftKey || ev.altKey) {
      return;
    }
    const target = ev.target;
    if (!(target instanceof Element)) return;
    const anchor = target.closest<HTMLAnchorElement>('a[href]');
    if (!anchor) return;
    if (anchor.target && anchor.target !== '_self') return;
    if (anchor.hasAttribute('download') || anchor.dataset.rbxNoSpa === 'true') return;

    const href = anchor.getAttribute('href');
    if (!href || href.startsWith('#') || href.startsWith('mailto:') || href.startsWith('javascript:')) {
      return;
    }
    const url = new URL(href, window.location.origin);
    if (url.origin !== window.location.origin) return;

    ev.preventDefault();
    void this.navigate(url.href, true);
  };

  private readonly handlePopState = (): void => {
    void this.navigate(window.location.href, false);
  };
}

// ---- Unified Framework Runtime ----------------------------------------------------------------

export class RbxFrameworkRuntime {
  readonly bootstrap: RbxBootstrapPayload;
  readonly urls: RbxEnvironmentUrls;
  readonly bus: RbxEventBus;
  readonly bundles: RbxBundleVerifier;
  readonly components: RbxComponentRegistry;
  readonly router: RbxSpaRouter;

  constructor(bootstrap?: RbxBootstrapPayload, routerOpts?: SpaRouterOptions) {
    this.bootstrap = bootstrap ?? hydrateBootstrapFromDocument();
    this.urls = this.bootstrap.environmentUrls;
    this.bus = new RbxEventBus();
    this.bundles = new RbxBundleVerifier(this.bus, this.bootstrap.bundles);
    this.components = new RbxComponentRegistry(this);
    this.router = new RbxSpaRouter(this, routerOpts);
  }

  start(enableSpaRouter = true): this {
    this.bundles.verifyExistingDomBundles();
    this.components.hydrateTree(document);
    this.components.observe(document.body);
    if (enableSpaRouter) {
      this.router.install();
    }
    return this;
  }

  stop(): void {
    this.router.uninstall();
    this.components.disconnect();
  }

  getCsrfToken(): string | null {
    return this.bootstrap.csrfToken;
  }

  setCsrfToken(token: string): void {
    this.bootstrap.csrfToken = token;
    const meta = document.querySelector<HTMLMetaElement>('meta[name="csrf-token"]');
    if (meta) meta.dataset.token = token;
    this.bus.emit('csrf:rotated', { token });
  }
}

export function initRbxFramework(routerOpts?: SpaRouterOptions, enableSpaRouter = true): RbxFrameworkRuntime {
  if (typeof window !== 'undefined' && window.__RBX_FRAMEWORK__) {
    return window.__RBX_FRAMEWORK__;
  }
  const rt = new RbxFrameworkRuntime(undefined, routerOpts).start(enableSpaRouter);
  if (typeof window !== 'undefined') {
    window.__RBX_FRAMEWORK__ = rt;
  }
  return rt;
}
