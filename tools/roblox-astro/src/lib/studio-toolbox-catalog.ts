// Roblox Studio 0.578 Toolbox Catalog, Drag-and-Drop, Category Popup Menu, and Item Tooltip.
// Pure TypeScript, zero external dependencies.
// Solves index-keyed drag corruption (e.g. Paintball Gun #47532 resolving to a Hat)
// by keying every Toolbox item and drag payload by stable catalogId ("asset:<assetId>").

export type ToolboxCategoryId = 'models' | 'decals' | 'meshes' | 'audio' | 'plugins';
export type ToolboxSortMode = 'relevance' | 'popular' | 'newest' | 'votes';
export type CatalogItemId = `asset:${number}`;

export interface ToolboxCatalogEntry {
  /** Stable canonical identifier ("asset:<assetId>"), never a list index. */
  readonly catalogId: CatalogItemId;
  readonly assetId: number;
  readonly assetTypeId: number;
  readonly assetType: string;
  readonly name: string;
  readonly description: string;
  readonly creatorId?: number;
  readonly creatorName: string;
  readonly creatorType: string;
  readonly creatorVerified: boolean;
  readonly isEndorsed: boolean;
  readonly voteUp: number;
  readonly voteDown: number;
  readonly price: number;
  readonly isOffSale: boolean;
  readonly thumbnailUrl: string;
  readonly category: ToolboxCategoryId;
  readonly subcategory?: string;
}

export interface ToolboxDragPayload {
  readonly version: 2;
  readonly catalogId: CatalogItemId;
  readonly assetId: number;
  readonly assetTypeId: number;
  readonly category: ToolboxCategoryId;
  readonly name: string;
}

export interface ToolboxSubcategoryDef {
  readonly id: string;
  readonly label: string;
  readonly keyword?: string;
}

export interface ToolboxCategoryDef {
  readonly id: ToolboxCategoryId;
  readonly label: string;
  readonly assetTypeId: number;
  readonly subcategories: readonly ToolboxSubcategoryDef[];
}

export const TOOLBOX_DRAG_MIME = 'application/x-roblox-toolbox';
export const TOOLBOX_INSTANCE_DRAG_MIME = 'application/x-roblox-instance';

// Roblox Studio 0.578 matched interaction timings & thresholds
export const TOOLBOX_TIMINGS = {
  /** Minimum pointer travel before a click becomes a drag (Studio 0.578 Qt startDragDistance = 5px). */
  DRAG_THRESHOLD_PX: 5,
  /** Category submenu hover-open delay (Studio 0.578 QMenu submenuPopupDelay). */
  SUBMENU_OPEN_DELAY_MS: 120,
  /** Category submenu hover-close grace window for diagonal pointer travel. */
  SUBMENU_CLOSE_DELAY_MS: 180,
  /** Item tooltip hover-show delay (Studio 0.578 Toolbox AssetPreview hover delay). */
  TOOLTIP_SHOW_DELAY_MS: 400,
  /** Item tooltip hide grace window when moving off a card. */
  TOOLTIP_HIDE_DELAY_MS: 80,
  /** Search input debounce interval. */
  SEARCH_DEBOUNCE_MS: 150,
  /** Viewport clamp margin for popups and tooltips. */
  POPUP_VIEWPORT_MARGIN_PX: 6,
  /** Drag ghost cursor offset. */
  DRAG_GHOST_OFFSET_PX: 12,
} as const;

export const CATEGORY_ASSET_TYPE_ID: Record<ToolboxCategoryId, number> = {
  models: 10,
  decals: 13,
  meshes: 40,
  audio: 3,
  plugins: 38,
};

// Avatar accessory / hat assetTypeIds that must never leak into Toolbox Models/Meshes/Decals/Audio/Plugins
const AVATAR_ACCESSORY_ASSET_TYPE_IDS = new Set<number>([
  8, // Hat
  41, // HairAccessory
  42, // FaceAccessory
  43, // NeckAccessory
  44, // ShoulderAccessory
  45, // FrontAccessory
  46, // BackAccessory
  47, // WaistAccessory
]);

export const TOOLBOX_CATEGORY_TREE: readonly ToolboxCategoryDef[] = [
  {
    id: 'models',
    label: 'Models',
    assetTypeId: 10,
    subcategories: [
      { id: 'all', label: 'All Models' },
      { id: 'weapons', label: 'Weapons & Gear', keyword: 'gun sword weapon' },
      { id: 'vehicles', label: 'Vehicles', keyword: 'car vehicle' },
      { id: 'buildings', label: 'Buildings', keyword: 'house building restaurant' },
      { id: 'nature', label: 'Nature & Terrain', keyword: 'grass tree sky' },
      { id: 'npcs', label: 'Characters & NPCs', keyword: 'npc dummy rig' },
      { id: 'gameplay', label: 'Gameplay & Spawns', keyword: 'spawn admin' },
    ],
  },
  {
    id: 'decals',
    label: 'Images',
    assetTypeId: 13,
    subcategories: [
      { id: 'all', label: 'All Images' },
      { id: 'decals', label: 'Decals', keyword: 'decal' },
      { id: 'textures', label: 'Textures', keyword: 'texture' },
      { id: 'ui', label: 'UI & Icons', keyword: 'icon ui' },
    ],
  },
  {
    id: 'meshes',
    label: 'Meshes',
    assetTypeId: 40,
    subcategories: [
      { id: 'all', label: 'All Meshes' },
      { id: 'props', label: 'Props', keyword: 'prop' },
      { id: 'architecture', label: 'Architecture', keyword: 'wall building' },
      { id: 'weapons', label: 'Weapons', keyword: 'sword gun' },
    ],
  },
  {
    id: 'audio',
    label: 'Audio',
    assetTypeId: 3,
    subcategories: [
      { id: 'all', label: 'All Audio' },
      { id: 'music', label: 'Music', keyword: 'music' },
      { id: 'sfx', label: 'Sound Effects', keyword: 'sfx sound' },
    ],
  },
  {
    id: 'plugins',
    label: 'Plugins',
    assetTypeId: 38,
    subcategories: [
      { id: 'all', label: 'All Plugins' },
      { id: 'building', label: 'Building Tools', keyword: 'build mirror part' },
      { id: 'ui', label: 'UI Tools', keyword: 'gui scale text' },
      { id: 'optimization', label: 'Optimization', keyword: 'mesh optimization' },
    ],
  },
];

// Canonical verified public Roblox models (matching public/data/toolbox/models.json)
export const VERIFIED_TOOLBOX_MODELS: readonly ToolboxCatalogEntry[] = [
  {
    catalogId: 'asset:10100805',
    assetId: 10100805,
    assetTypeId: 10,
    assetType: 'Model',
    name: 'Grass Baseplate',
    description: '',
    creatorId: 1,
    creatorName: 'Roblox',
    creatorType: 'User',
    creatorVerified: true,
    isEndorsed: false,
    voteUp: 8500,
    voteDown: 1500,
    price: 0,
    isOffSale: false,
    thumbnailUrl: 'https://tr.rbxcdn.com/180DAY-2ef231873c0849d85cbf0497684cc2a4/150/150/Model/Png/noFilter',
    category: 'models',
  },
  {
    catalogId: 'asset:47433',
    assetId: 47433,
    assetTypeId: 10,
    assetType: 'Model',
    name: 'Sword',
    description: 'It slices, it dices. One click to slash, double click to lunge. Lunging does 3x damage.',
    creatorId: 1,
    creatorName: 'Roblox',
    creatorType: 'User',
    creatorVerified: true,
    isEndorsed: false,
    voteUp: 18200,
    voteDown: 1800,
    price: 0,
    isOffSale: false,
    thumbnailUrl: 'https://tr.rbxcdn.com/180DAY-9c20751d400e0bb46624e52a3da81a9e/150/150/Model/Png/noFilter',
    category: 'models',
  },
  {
    catalogId: 'asset:53326',
    assetId: 53326,
    assetTypeId: 10,
    assetType: 'Model',
    name: 'Neutral Spawn Location',
    description:
      'This Spawn Location can also be inserted directly into your Workspace through studio. More information on Spawns can be found on developer.roblox.com',
    creatorId: 1,
    creatorName: 'Roblox',
    creatorType: 'User',
    creatorVerified: true,
    isEndorsed: true,
    voteUp: 47500,
    voteDown: 2500,
    price: 0,
    isOffSale: false,
    thumbnailUrl: 'https://tr.rbxcdn.com/180DAY-120aaa93d79ae64dd102c0fadfe8fcb4/150/150/Model/Png/noFilter',
    category: 'models',
  },
  {
    catalogId: 'asset:17274156146',
    assetId: 17274156146,
    assetTypeId: 10,
    assetType: 'Model',
    name: 'Ball',
    description: 'This is a Ball',
    creatorId: 3529469,
    creatorName: 'Roblox Resources',
    creatorType: 'Group',
    creatorVerified: true,
    isEndorsed: false,
    voteUp: 6300,
    voteDown: 700,
    price: 0,
    isOffSale: false,
    thumbnailUrl: 'https://tr.rbxcdn.com/180DAY-c9546552caf040da35dc3ad48d9c775d/150/150/Model/Png/noFilter',
    category: 'models',
  },
  {
    catalogId: 'asset:591067775',
    assetId: 591067775,
    assetTypeId: 10,
    assetType: 'Model',
    name: 'Sunless Blue Sky Skybox',
    description: '',
    creatorId: 1422248,
    creatorName: 'Yourius',
    creatorType: 'User',
    creatorVerified: true,
    isEndorsed: false,
    voteUp: 19000,
    voteDown: 1000,
    price: 0,
    isOffSale: false,
    thumbnailUrl: 'https://tr.rbxcdn.com/180DAY-e08ab8c4e84d99d614b7d28b5e03ecda/150/150/Model/Png/noFilter',
    category: 'models',
  },
  {
    catalogId: 'asset:47532',
    assetId: 47532,
    assetTypeId: 10,
    assetType: 'Model',
    name: 'Paintball Gun',
    description: 'A non-violent weapon that is just for fun. Chase your friends around and paint the town red!',
    creatorId: 1,
    creatorName: 'Roblox',
    creatorType: 'User',
    creatorVerified: true,
    isEndorsed: false,
    voteUp: 0,
    voteDown: 0,
    price: 0,
    isOffSale: false,
    thumbnailUrl: 'https://tr.rbxcdn.com/180DAY-087e25e12a1c1d2b9e4a217346138891/150/150/Model/Png/noFilter',
    category: 'models',
  },
];

export function makeCatalogId(assetId: number): CatalogItemId | null {
  if (!Number.isFinite(assetId) || assetId <= 0) return null;
  const normalized = Math.trunc(assetId);
  if (normalized <= 0) return null;
  return `asset:${normalized}`;
}

export function parseCatalogId(raw: string | null | undefined): number | null {
  if (!raw || typeof raw !== 'string') return null;
  const m = raw.trim().match(/^asset:(\d+)$/);
  if (!m) return null;
  const n = Number(m[1]);
  return Number.isSafeInteger(n) && n > 0 ? n : null;
}

export function isAvatarAccessoryRow(raw: Record<string, unknown>): boolean {
  const typeId = Number(raw.assetTypeId ?? (raw.asset as Record<string, unknown> | undefined)?.typeId ?? 0);
  if (AVATAR_ACCESSORY_ASSET_TYPE_IDS.has(typeId)) return true;
  const typeName = String(raw.assetType ?? (raw.asset as Record<string, unknown> | undefined)?.typeName ?? '')
    .trim()
    .toLowerCase();
  if (typeName === 'hat' || typeName.endsWith('accessory')) return true;
  return false;
}

export function normalizeCatalogEntry(
  raw: Record<string, unknown>,
  category: ToolboxCategoryId,
): ToolboxCatalogEntry | null {
  if (!raw || typeof raw !== 'object') return null;
  // Never admit avatar Hats / Accessories (e.g. from marketplace-featured.json) into Toolbox categories.
  if (isAvatarAccessoryRow(raw)) return null;

  const assetObj = (raw.asset && typeof raw.asset === 'object' ? raw.asset : null) as Record<string, unknown> | null;
  const creatorObj = (raw.creator && typeof raw.creator === 'object' ? raw.creator : null) as
    | Record<string, unknown>
    | null;
  const votingObj = (raw.voting && typeof raw.voting === 'object' ? raw.voting : null) as
    | Record<string, unknown>
    | null;

  const assetId = Math.trunc(Number(raw.assetId ?? raw.id ?? assetObj?.id ?? 0));
  const catalogId = makeCatalogId(assetId);
  if (!catalogId) return null;

  const assetTypeId = Math.trunc(
    Number(raw.assetTypeId ?? assetObj?.typeId ?? CATEGORY_ASSET_TYPE_ID[category]),
  );
  if (AVATAR_ACCESSORY_ASSET_TYPE_IDS.has(assetTypeId)) return null;

  const price = Math.max(0, Number(raw.price ?? raw.lowestPrice ?? 0) || 0);
  return {
    catalogId,
    assetId,
    assetTypeId,
    assetType: String(raw.assetType ?? assetObj?.typeName ?? ''),
    name: String(raw.name ?? assetObj?.name ?? 'Untitled'),
    description: String(raw.description ?? assetObj?.description ?? ''),
    creatorId: Number(raw.creatorId ?? creatorObj?.id ?? 0) || undefined,
    creatorName: String(raw.creatorName ?? creatorObj?.name ?? 'Roblox'),
    creatorType: String(raw.creatorType ?? creatorObj?.type ?? 'User'),
    creatorVerified: Boolean(
      raw.creatorVerified ?? raw.creatorHasVerifiedBadge ?? creatorObj?.hasVerifiedBadge,
    ),
    isEndorsed: Boolean(raw.isEndorsed ?? assetObj?.isEndorsed),
    voteUp: Math.max(0, Number(raw.voteUp ?? votingObj?.upVotes ?? 0) || 0),
    voteDown: Math.max(0, Number(raw.voteDown ?? votingObj?.downVotes ?? 0) || 0),
    price,
    isOffSale: Boolean(raw.isOffSale),
    thumbnailUrl: String(raw.thumbnailUrl ?? raw.thumbUrl ?? ''),
    category,
    subcategory: typeof raw.subcategory === 'string' ? raw.subcategory : undefined,
  };
}

/**
 * Authoritative stable-ID catalog registry.
 * Every lookup is keyed by CatalogItemId ("asset:<assetId>") or numeric assetId.
 * Never falls back to array index.
 */
export class ToolboxCatalogRegistry {
  private readonly byCatalogId = new Map<CatalogItemId, ToolboxCatalogEntry>();
  private readonly byAssetId = new Map<number, ToolboxCatalogEntry>();

  constructor(seed: readonly ToolboxCatalogEntry[] = VERIFIED_TOOLBOX_MODELS) {
    this.registerMany(seed);
  }

  register(entry: ToolboxCatalogEntry): void {
    const cid = makeCatalogId(entry.assetId);
    if (!cid || cid !== entry.catalogId) return;
    if (AVATAR_ACCESSORY_ASSET_TYPE_IDS.has(entry.assetTypeId)) return;
    this.byCatalogId.set(cid, entry);
    this.byAssetId.set(entry.assetId, entry);
  }

  registerMany(entries: readonly ToolboxCatalogEntry[]): void {
    for (const entry of entries) {
      this.register(entry);
    }
  }

  registerRawRows(rows: readonly Record<string, unknown>[], category: ToolboxCategoryId): ToolboxCatalogEntry[] {
    const accepted: ToolboxCatalogEntry[] = [];
    for (const row of rows) {
      const normalized = normalizeCatalogEntry(row, category);
      if (normalized) {
        this.register(normalized);
        accepted.push(normalized);
      }
    }
    return accepted;
  }

  resolveByCatalogId(catalogId: string | null | undefined): ToolboxCatalogEntry | null {
    const assetId = parseCatalogId(catalogId);
    if (assetId === null) return null;
    return this.byAssetId.get(assetId) ?? null;
  }

  resolveByAssetId(assetId: number): ToolboxCatalogEntry | null {
    if (!Number.isSafeInteger(assetId) || assetId <= 0) return null;
    return this.byAssetId.get(assetId) ?? null;
  }

  /**
   * Resolve a drag payload at drop time strictly via stable catalogId / assetId.
   * Never falls back to a list index. Rejects payloads whose catalogId and assetId disagree.
   */
  resolveDragPayload(raw: string | ToolboxDragPayload | null | undefined): ToolboxCatalogEntry | null {
    if (!raw) return null;
    let parsed: Partial<ToolboxDragPayload> | null = null;
    if (typeof raw === 'string') {
      try {
        parsed = JSON.parse(raw) as Partial<ToolboxDragPayload>;
      } catch {
        // Also accept bare "asset:<id>" string
        return this.resolveByCatalogId(raw);
      }
    } else if (typeof raw === 'object') {
      parsed = raw;
    }
    if (!parsed) return null;

    const fromCatalogId = parseCatalogId(parsed.catalogId);
    const fromAssetId =
      typeof parsed.assetId === 'number' && Number.isSafeInteger(parsed.assetId) && parsed.assetId > 0
        ? parsed.assetId
        : null;

    if (fromCatalogId !== null && fromAssetId !== null && fromCatalogId !== fromAssetId) {
      return null;
    }

    const resolvedId = fromCatalogId ?? fromAssetId;
    if (resolvedId === null) return null;
    return this.resolveByAssetId(resolvedId);
  }

  /** Resolve a DOM element's catalog entry using data-tb-catalog-id / data-tb-asset-id (never data-tb-idx). */
  resolveFromElement(el: HTMLElement | null): ToolboxCatalogEntry | null {
    if (!el) return null;
    const card = el.closest<HTMLElement>('[data-tb-catalog-id], [data-tb-asset-id]');
    if (!card) return null;
    const cid = card.dataset.tbCatalogId;
    if (cid) {
      const hit = this.resolveByCatalogId(cid);
      if (hit) return hit;
    }
    const rawAid = card.dataset.tbAssetId;
    if (rawAid && /^\d+$/.test(rawAid)) {
      return this.resolveByAssetId(Number(rawAid));
    }
    return null;
  }

  findByName(name: string): ToolboxCatalogEntry | null {
    const target = name.trim().toLowerCase();
    if (!target) return null;
    for (const entry of this.byAssetId.values()) {
      if (entry.name.trim().toLowerCase() === target) return entry;
    }
    return null;
  }

  size(): number {
    return this.byAssetId.size;
  }
}

export function serializeToolboxDragPayload(entry: ToolboxCatalogEntry): string {
  const payload: ToolboxDragPayload = {
    version: 2,
    catalogId: entry.catalogId,
    assetId: entry.assetId,
    assetTypeId: entry.assetTypeId,
    category: entry.category,
    name: entry.name,
  };
  return JSON.stringify(payload);
}

/**
 * Search, subcategory-filter, and sort Toolbox items matching Studio 0.578 behavior.
 */
export function filterAndSortToolboxCatalog(
  entries: readonly ToolboxCatalogEntry[],
  opts: {
    category?: ToolboxCategoryId;
    subcategoryId?: string;
    query?: string;
    sort?: ToolboxSortMode;
  } = {},
): ToolboxCatalogEntry[] {
  const q = (opts.query || '').trim().toLowerCase();
  const catDef = opts.category
    ? TOOLBOX_CATEGORY_TREE.find((c) => c.id === opts.category)
    : undefined;
  const subDef =
    opts.subcategoryId && opts.subcategoryId !== 'all'
      ? catDef?.subcategories.find((s) => s.id === opts.subcategoryId)
      : undefined;
  const subTokens = subDef?.keyword
    ? subDef.keyword
        .toLowerCase()
        .split(/\s+/)
        .filter(Boolean)
    : [];

  const filtered = entries.filter((it) => {
    if (opts.category && it.category !== opts.category) return false;
    if (subTokens.length > 0) {
      const hay = `${it.name} ${it.description} ${it.subcategory || ''}`.toLowerCase();
      if (!subTokens.some((tok) => hay.includes(tok))) return false;
    }
    if (!q) return true;
    return (
      it.name.toLowerCase().includes(q) ||
      it.description.toLowerCase().includes(q) ||
      it.creatorName.toLowerCase().includes(q) ||
      it.catalogId.toLowerCase() === q ||
      String(it.assetId).includes(q)
    );
  });

  const sort = opts.sort || 'relevance';
  if (sort === 'popular') {
    return [...filtered].sort((a, b) => b.voteUp - a.voteUp || b.assetId - a.assetId);
  }
  if (sort === 'votes') {
    return [...filtered].sort(
      (a, b) => b.voteUp - b.voteDown - (a.voteUp - a.voteDown) || b.voteUp - a.voteUp,
    );
  }
  if (sort === 'newest') {
    return [...filtered].sort((a, b) => b.assetId - a.assetId);
  }
  if (q) {
    return [...filtered].sort((a, b) => {
      const aExact = a.name.toLowerCase().startsWith(q) ? 0 : 1;
      const bExact = b.name.toLowerCase().startsWith(q) ? 0 : 1;
      if (aExact !== bExact) return aExact - bExact;
      return b.voteUp - a.voteUp;
    });
  }
  return filtered;
}

// ============================================================================
// 2. 1:1 Studio 0.578 Drag-and-Drop Controller (Toolbox -> Viewport / Explorer)
// ============================================================================

export interface ToolboxDragControllerOptions {
  registry: ToolboxCatalogRegistry;
  viewportEl: HTMLElement;
  explorerEl?: HTMLElement | null;
  toolboxEl?: HTMLElement | null;
  thresholdPx?: number;
  onViewportHover?: (entry: ToolboxCatalogEntry, clientX: number, clientY: number) => void;
  onViewportLeave?: (entry: ToolboxCatalogEntry) => void;
  onViewportDrop: (entry: ToolboxCatalogEntry, clientX: number, clientY: number) => void | Promise<void>;
  onExplorerDrop?: (entry: ToolboxCatalogEntry, targetNodeId: number) => void | Promise<void>;
  onCancel?: (entry: ToolboxCatalogEntry) => void;
  onClickInsert?: (entry: ToolboxCatalogEntry) => void;
}

export interface ToolboxDragController {
  /** Attach pointer-down drag initiation to a card element (keyed by data-tb-catalog-id). */
  bindCard(cardEl: HTMLElement): () => void;
  /** Cancel any in-progress drag cleanly. */
  cancel(): void;
  /** True while a drag is actively past the threshold. */
  isDragging(): boolean;
  destroy(): void;
}

function isPointInsideRect(el: HTMLElement | null | undefined, x: number, y: number): boolean {
  if (!el || el.hidden) return false;
  const r = el.getBoundingClientRect();
  return r.width > 0 && r.height > 0 && x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

function findExplorerRowAtPoint(
  explorerEl: HTMLElement | null | undefined,
  x: number,
  y: number,
): { row: HTMLElement; nodeId: number } | null {
  if (!explorerEl || !isPointInsideRect(explorerEl, x, y)) return null;
  const hit = typeof document.elementFromPoint === 'function' ? document.elementFromPoint(x, y) : null;
  const row = (hit as HTMLElement | null)?.closest<HTMLElement>('.st-exp-row[data-exp-id]');
  if (!row || !explorerEl.contains(row)) return null;
  const nodeId = Number(row.dataset.expId || 0);
  if (!Number.isSafeInteger(nodeId) || nodeId <= 0) return null;
  return { row, nodeId };
}

export function createToolboxDragController(opts: ToolboxDragControllerOptions): ToolboxDragController {
  const threshold = Math.max(2, opts.thresholdPx ?? TOOLBOX_TIMINGS.DRAG_THRESHOLD_PX);
  let activeDrag: {
    entry: ToolboxCatalogEntry;
    ghostEl: HTMLElement;
    badgeEl: HTMLElement;
    inViewport: boolean;
    highlightedRow: HTMLElement | null;
    cleanupListeners: () => void;
  } | null = null;
  let destroyed = false;

  const clearHighlights = () => {
    opts.viewportEl.classList.remove('is-tb-drop-target');
    if (activeDrag?.highlightedRow) {
      activeDrag.highlightedRow.classList.remove('is-drop-target');
      activeDrag.highlightedRow = null;
    }
  };

  const finishCleanup = () => {
    if (!activeDrag) return;
    const drag = activeDrag;
    activeDrag = null;
    clearHighlights();
    opts.viewportEl.classList.remove('is-tb-drop-target');
    drag.cleanupListeners();
    drag.ghostEl.remove();
  };

  const cancel = () => {
    if (!activeDrag) return;
    const entry = activeDrag.entry;
    if (activeDrag.inViewport) {
      opts.onViewportLeave?.(entry);
    }
    finishCleanup();
    opts.onCancel?.(entry);
  };

  const buildGhost = (entry: ToolboxCatalogEntry, sourceEl: HTMLElement) => {
    const ghost = document.createElement('div');
    ghost.className = 'st-tb-drag-ghost';
    ghost.dataset.tbCatalogId = entry.catalogId;
    ghost.style.position = 'fixed';
    ghost.style.pointerEvents = 'none';
    ghost.style.zIndex = '2600';

    const existingImg = sourceEl.querySelector<HTMLImageElement>('.st-tb-thumb-wrap img');
    if (existingImg?.src) {
      const img = document.createElement('img');
      img.className = existingImg.classList.contains('is-fallback')
        ? 'st-tb-drag-ghost-img is-fallback'
        : 'st-tb-drag-ghost-img';
      img.src = existingImg.currentSrc || existingImg.src;
      img.alt = '';
      ghost.appendChild(img);
    }

    const meta = document.createElement('div');
    meta.className = 'st-tb-drag-ghost-meta';
    const nameEl = document.createElement('div');
    nameEl.className = 'st-tb-drag-ghost-name';
    nameEl.textContent = entry.name;
    const badgeEl = document.createElement('div');
    badgeEl.className = 'st-tb-drag-ghost-sub';
    badgeEl.textContent = entry.creatorName;
    meta.append(nameEl, badgeEl);
    ghost.appendChild(meta);
    return { ghost, badgeEl };
  };

  const bindCard = (cardEl: HTMLElement): (() => void) => {
    let suppressNextClick = false;

    const onNativeDragStart = (ev: DragEvent) => {
      // Prevent HTML5 ghost conflict when pointer drag controller owns the gesture.
      ev.preventDefault();
    };

    const onPointerDown = (ev: PointerEvent) => {
      if (destroyed || ev.button !== 0) return;
      // Resolve strictly via stable catalogId / assetId on the card (never list index).
      const catalogId = cardEl.dataset.tbCatalogId;
      const entry = opts.registry.resolveByCatalogId(catalogId) ?? opts.registry.resolveFromElement(cardEl);
      if (!entry) return;

      const startX = ev.clientX;
      const startY = ev.clientY;
      let started = false;

      const onPreMove = (me: PointerEvent) => {
        if (started) return;
        const dist = Math.hypot(me.clientX - startX, me.clientY - startY);
        if (dist < threshold) return;
        started = true;
        suppressNextClick = true;
        window.removeEventListener('pointermove', onPreMove, true);
        window.removeEventListener('pointerup', onPreUp, true);
        window.removeEventListener('pointercancel', onPreUp, true);

        // Re-resolve from authoritative registry by stable catalogId at drag-start time.
        const resolved = opts.registry.resolveByCatalogId(entry.catalogId);
        if (!resolved) return;

        const { ghost, badgeEl } = buildGhost(resolved, cardEl);
        ghost.style.left = `${me.clientX + TOOLBOX_TIMINGS.DRAG_GHOST_OFFSET_PX}px`;
        ghost.style.top = `${me.clientY + TOOLBOX_TIMINGS.DRAG_GHOST_OFFSET_PX}px`;
        document.body.appendChild(ghost);

        const onDragMove = (de: PointerEvent) => {
          if (!activeDrag) return;
          ghost.style.left = `${de.clientX + TOOLBOX_TIMINGS.DRAG_GHOST_OFFSET_PX}px`;
          ghost.style.top = `${de.clientY + TOOLBOX_TIMINGS.DRAG_GHOST_OFFSET_PX}px`;

          const overToolbox = isPointInsideRect(opts.toolboxEl, de.clientX, de.clientY);
          const overViewport = !overToolbox && isPointInsideRect(opts.viewportEl, de.clientX, de.clientY);
          const expHit = !overToolbox && !overViewport
            ? findExplorerRowAtPoint(opts.explorerEl, de.clientX, de.clientY)
            : null;

          if (activeDrag.highlightedRow && activeDrag.highlightedRow !== expHit?.row) {
            activeDrag.highlightedRow.classList.remove('is-drop-target');
            activeDrag.highlightedRow = null;
          }

          if (overViewport) {
            opts.viewportEl.classList.add('is-tb-drop-target');
            activeDrag.inViewport = true;
            ghost.style.opacity = '0.92';
            badgeEl.textContent = 'Drop in Viewport';
            opts.onViewportHover?.(resolved, de.clientX, de.clientY);
          } else {
            opts.viewportEl.classList.remove('is-tb-drop-target');
            if (activeDrag.inViewport) {
              activeDrag.inViewport = false;
              opts.onViewportLeave?.(resolved);
            }
            if (expHit) {
              expHit.row.classList.add('is-drop-target');
              activeDrag.highlightedRow = expHit.row;
              ghost.style.opacity = '0.95';
              const rowLabel = expHit.row.querySelector('.st-exp-name')?.textContent?.trim() || `#${expHit.nodeId}`;
              badgeEl.textContent = `Insert into ${rowLabel}`;
            } else {
              ghost.style.opacity = overToolbox ? '0.55' : '0.7';
              badgeEl.textContent = overToolbox ? 'Cancel' : 'Drop on Viewport or Explorer';
            }
          }
        };

        const onDragUp = (ue: PointerEvent) => {
          if (!activeDrag) return;
          // Final authoritative lookup at drop time by stable catalogId (never index).
          const droppedEntry = opts.registry.resolveByCatalogId(activeDrag.entry.catalogId);
          const overToolbox = isPointInsideRect(opts.toolboxEl, ue.clientX, ue.clientY);
          const overViewport = !overToolbox && isPointInsideRect(opts.viewportEl, ue.clientX, ue.clientY);
          const expHit = !overToolbox && !overViewport
            ? findExplorerRowAtPoint(opts.explorerEl, ue.clientX, ue.clientY)
            : null;

          finishCleanup();
          window.setTimeout(() => {
            suppressNextClick = false;
          }, 80);

          if (!droppedEntry || overToolbox) {
            opts.onCancel?.(resolved);
            return;
          }
          if (overViewport) {
            void opts.onViewportDrop(droppedEntry, ue.clientX, ue.clientY);
            return;
          }
          if (expHit && opts.onExplorerDrop) {
            void opts.onExplorerDrop(droppedEntry, expHit.nodeId);
            return;
          }
          opts.onCancel?.(droppedEntry);
        };

        const onKeyDown = (ke: KeyboardEvent) => {
          if (ke.key === 'Escape') {
            ke.preventDefault();
            cancel();
          }
        };

        const cleanupListeners = () => {
          window.removeEventListener('pointermove', onDragMove, true);
          window.removeEventListener('pointerup', onDragUp, true);
          window.removeEventListener('pointercancel', cancel, true);
          window.removeEventListener('keydown', onKeyDown, true);
          window.removeEventListener('blur', cancel);
        };

        activeDrag = {
          entry: resolved,
          ghostEl: ghost,
          badgeEl,
          inViewport: false,
          highlightedRow: null,
          cleanupListeners,
        };

        window.addEventListener('pointermove', onDragMove, true);
        window.addEventListener('pointerup', onDragUp, true);
        window.addEventListener('pointercancel', cancel, true);
        window.addEventListener('keydown', onKeyDown, true);
        window.addEventListener('blur', cancel);
        onDragMove(me);
      };

      const onPreUp = () => {
        window.removeEventListener('pointermove', onPreMove, true);
        window.removeEventListener('pointerup', onPreUp, true);
        window.removeEventListener('pointercancel', onPreUp, true);
      };

      window.addEventListener('pointermove', onPreMove, true);
      window.addEventListener('pointerup', onPreUp, true);
      window.addEventListener('pointercancel', onPreUp, true);
    };

    const onClick = (ev: MouseEvent) => {
      if (suppressNextClick) {
        ev.preventDefault();
        ev.stopPropagation();
        return;
      }
      if (!opts.onClickInsert) return;
      const entry = opts.registry.resolveFromElement(cardEl);
      if (entry) opts.onClickInsert(entry);
    };

    cardEl.addEventListener('dragstart', onNativeDragStart);
    cardEl.addEventListener('pointerdown', onPointerDown);
    cardEl.addEventListener('click', onClick);

    return () => {
      cardEl.removeEventListener('dragstart', onNativeDragStart);
      cardEl.removeEventListener('pointerdown', onPointerDown);
      cardEl.removeEventListener('click', onClick);
    };
  };

  return {
    bindCard,
    cancel,
    isDragging: () => activeDrag !== null,
    destroy: () => {
      destroyed = true;
      cancel();
    },
  };
}

// ============================================================================
// 2b. Dragging an existing instance in the 3D Viewport (Move or Reparent)
// ============================================================================

export interface ViewportInstanceDragOptions {
  viewportEl: HTMLElement;
  explorerEl?: HTMLElement | null;
  thresholdPx?: number;
  pickInstanceAt: (clientX: number, clientY: number) => { id: number; name: string } | null;
  onMoveInViewport: (instanceId: number, clientX: number, clientY: number) => void;
  onDropInViewport: (instanceId: number, clientX: number, clientY: number) => void;
  onReparentToExplorer?: (instanceId: number, targetParentId: number) => void;
  onCancel?: (instanceId: number) => void;
}

export function createViewportInstanceDragController(opts: ViewportInstanceDragOptions): {
  beginPointerDown(ev: PointerEvent): boolean;
  cancel(): void;
  isDragging(): boolean;
} {
  const threshold = Math.max(2, opts.thresholdPx ?? TOOLBOX_TIMINGS.DRAG_THRESHOLD_PX);
  let active: {
    id: number;
    name: string;
    ghost: HTMLElement;
    highlightedRow: HTMLElement | null;
    cleanup: () => void;
  } | null = null;

  const stop = () => {
    if (!active) return;
    const cur = active;
    active = null;
    if (cur.highlightedRow) cur.highlightedRow.classList.remove('is-drop-target');
    opts.viewportEl.classList.remove('is-tb-drop-target');
    cur.cleanup();
    cur.ghost.remove();
  };

  const cancel = () => {
    if (!active) return;
    const id = active.id;
    stop();
    opts.onCancel?.(id);
  };

  const beginPointerDown = (ev: PointerEvent): boolean => {
    if (ev.button !== 0) return false;
    const picked = opts.pickInstanceAt(ev.clientX, ev.clientY);
    if (!picked || picked.id <= 0) return false;

    const startX = ev.clientX;
    const startY = ev.clientY;
    let started = false;

    const onPreMove = (me: PointerEvent) => {
      if (started) return;
      if (Math.hypot(me.clientX - startX, me.clientY - startY) < threshold) return;
      started = true;
      window.removeEventListener('pointermove', onPreMove, true);
      window.removeEventListener('pointerup', onPreUp, true);
      window.removeEventListener('pointercancel', onPreUp, true);

      const ghost = document.createElement('div');
      ghost.className = 'st-tb-drag-ghost';
      ghost.style.position = 'fixed';
      ghost.style.pointerEvents = 'none';
      ghost.style.zIndex = '2600';
      ghost.textContent = picked.name;
      ghost.style.display = 'none';
      document.body.appendChild(ghost);

      const onMove = (de: PointerEvent) => {
        if (!active) return;
        const inVp = isPointInsideRect(opts.viewportEl, de.clientX, de.clientY);
        const expHit = !inVp ? findExplorerRowAtPoint(opts.explorerEl, de.clientX, de.clientY) : null;

        if (active.highlightedRow && active.highlightedRow !== expHit?.row) {
          active.highlightedRow.classList.remove('is-drop-target');
          active.highlightedRow = null;
        }

        if (inVp) {
          ghost.style.display = 'none';
          opts.viewportEl.classList.add('is-tb-drop-target');
          opts.onMoveInViewport(picked.id, de.clientX, de.clientY);
        } else {
          opts.viewportEl.classList.remove('is-tb-drop-target');
          ghost.style.display = '';
          ghost.style.left = `${de.clientX + TOOLBOX_TIMINGS.DRAG_GHOST_OFFSET_PX}px`;
          ghost.style.top = `${de.clientY + TOOLBOX_TIMINGS.DRAG_GHOST_OFFSET_PX}px`;
          if (expHit && expHit.nodeId !== picked.id) {
            expHit.row.classList.add('is-drop-target');
            active.highlightedRow = expHit.row;
            const rowLabel = expHit.row.querySelector('.st-exp-name')?.textContent?.trim() || `#${expHit.nodeId}`;
            ghost.textContent = `Move ${picked.name} -> ${rowLabel}`;
          } else {
            ghost.textContent = picked.name;
          }
        }
      };

      const onUp = (ue: PointerEvent) => {
        if (!active) return;
        const inVp = isPointInsideRect(opts.viewportEl, ue.clientX, ue.clientY);
        const expHit = !inVp ? findExplorerRowAtPoint(opts.explorerEl, ue.clientX, ue.clientY) : null;
        stop();
        if (inVp) {
          opts.onDropInViewport(picked.id, ue.clientX, ue.clientY);
        } else if (expHit && expHit.nodeId !== picked.id && opts.onReparentToExplorer) {
          opts.onReparentToExplorer(picked.id, expHit.nodeId);
        } else {
          opts.onCancel?.(picked.id);
        }
      };

      const onKey = (ke: KeyboardEvent) => {
        if (ke.key === 'Escape') {
          ke.preventDefault();
          cancel();
        }
      };

      const cleanup = () => {
        window.removeEventListener('pointermove', onMove, true);
        window.removeEventListener('pointerup', onUp, true);
        window.removeEventListener('pointercancel', cancel, true);
        window.removeEventListener('keydown', onKey, true);
        window.removeEventListener('blur', cancel);
      };

      active = { id: picked.id, name: picked.name, ghost, highlightedRow: null, cleanup };
      window.addEventListener('pointermove', onMove, true);
      window.addEventListener('pointerup', onUp, true);
      window.addEventListener('pointercancel', cancel, true);
      window.addEventListener('keydown', onKey, true);
      window.addEventListener('blur', cancel);
      onMove(me);
    };

    const onPreUp = () => {
      window.removeEventListener('pointermove', onPreMove, true);
      window.removeEventListener('pointerup', onPreUp, true);
      window.removeEventListener('pointercancel', onPreUp, true);
    };

    window.addEventListener('pointermove', onPreMove, true);
    window.addEventListener('pointerup', onPreUp, true);
    window.addEventListener('pointercancel', onPreUp, true);
    return true;
  };

  return {
    beginPointerDown,
    cancel,
    isDragging: () => active !== null,
  };
}

// ============================================================================
// 3a. 1:1 Studio 0.578 Toolbox Category Popup Menu (Hover/Click + Keyboard)
// ============================================================================

export interface ToolboxCategoryMenuOptions {
  anchorEl: HTMLElement;
  activeCategory: ToolboxCategoryId;
  activeSubcategory?: string;
  onSelect: (category: ToolboxCategoryId, subcategoryId: string) => void;
  onClose?: () => void;
}

export interface ToolboxCategoryMenuHandle {
  close(): void;
  element: HTMLElement;
}

export function openToolboxCategoryMenu(opts: ToolboxCategoryMenuOptions): ToolboxCategoryMenuHandle {
  const margin = TOOLBOX_TIMINGS.POPUP_VIEWPORT_MARGIN_PX;
  const menu = document.createElement('div');
  menu.className = 'st-tb-cat-menu st-ctx-menu';
  menu.setAttribute('role', 'menu');
  menu.setAttribute('aria-label', 'Toolbox Categories');

  let submenuEl: HTMLElement | null = null;
  let openSubTimer: number | null = null;
  let closeSubTimer: number | null = null;
  let activeCatIdx = Math.max(
    0,
    TOOLBOX_CATEGORY_TREE.findIndex((c) => c.id === opts.activeCategory),
  );
  let activeSubIdx = -1;
  let closed = false;

  const clearTimers = () => {
    if (openSubTimer !== null) {
      window.clearTimeout(openSubTimer);
      openSubTimer = null;
    }
    if (closeSubTimer !== null) {
      window.clearTimeout(closeSubTimer);
      closeSubTimer = null;
    }
  };

  const closeSubmenu = () => {
    if (submenuEl) {
      submenuEl.remove();
      submenuEl = null;
    }
    activeSubIdx = -1;
  };

  const close = () => {
    if (closed) return;
    closed = true;
    clearTimers();
    closeSubmenu();
    menu.remove();
    document.removeEventListener('mousedown', onOutsideMouseDown, true);
    document.removeEventListener('keydown', onKeyDown, true);
    opts.onClose?.();
  };

  const catButtons: HTMLButtonElement[] = [];
  let subButtons: HTMLButtonElement[] = [];

  const highlightCat = (idx: number) => {
    activeCatIdx = (idx + catButtons.length) % catButtons.length;
    catButtons.forEach((btn, i) => {
      const sel = i === activeCatIdx;
      btn.classList.toggle('is-active', sel);
      btn.setAttribute('aria-expanded', sel && submenuEl !== null ? 'true' : 'false');
    });
  };

  const highlightSub = (idx: number) => {
    if (subButtons.length === 0) return;
    activeSubIdx = (idx + subButtons.length) % subButtons.length;
    subButtons.forEach((btn, i) => {
      btn.classList.toggle('is-active', i === activeSubIdx);
    });
  };

  const showSubmenu = (cat: ToolboxCategoryDef, anchorBtn: HTMLElement, focusFirst = false) => {
    clearTimers();
    closeSubmenu();

    const sub = document.createElement('div');
    sub.className = 'st-tb-cat-submenu st-ctx-submenu';
    sub.setAttribute('role', 'menu');
    sub.setAttribute('aria-label', `${cat.label} Subcategories`);
    subButtons = [];

    for (let i = 0; i < cat.subcategories.length; i++) {
      const sc = cat.subcategories[i];
      const item = document.createElement('button');
      item.type = 'button';
      item.className = 'st-ctx-item st-tb-cat-subitem';
      item.setAttribute('role', 'menuitem');
      const isSelected = cat.id === opts.activeCategory && (opts.activeSubcategory || 'all') === sc.id;
      if (isSelected) item.classList.add('is-selected');
      item.textContent = sc.label;

      item.addEventListener('mouseenter', () => {
        clearTimers();
        highlightSub(i);
      });
      item.addEventListener('click', (ev) => {
        ev.stopPropagation();
        opts.onSelect(cat.id, sc.id);
        close();
      });
      subButtons.push(item);
      sub.appendChild(item);
    }

    sub.addEventListener('mouseenter', () => clearTimers());
    sub.addEventListener('mouseleave', () => {
      clearTimers();
      closeSubTimer = window.setTimeout(() => {
        closeSubTimer = null;
        closeSubmenu();
      }, TOOLBOX_TIMINGS.SUBMENU_CLOSE_DELAY_MS);
    });
    sub.addEventListener('mousedown', (ev) => ev.stopPropagation());

    document.body.appendChild(sub);
    submenuEl = sub;

    const btnRect = anchorBtn.getBoundingClientRect();
    const subRect = sub.getBoundingClientRect();
    const subW = subRect.width || 176;
    const subH = subRect.height || 180;
    let left = btnRect.right - 1;
    if (left + subW > window.innerWidth - margin) {
      left = Math.max(margin, btnRect.left - subW + 1);
    }
    let top = btnRect.top - 4;
    if (top + subH > window.innerHeight - margin) {
      top = Math.max(margin, window.innerHeight - subH - margin);
    }
    sub.style.left = `${Math.round(left)}px`;
    sub.style.top = `${Math.round(top)}px`;

    anchorBtn.setAttribute('aria-expanded', 'true');
    if (focusFirst && subButtons.length > 0) {
      highlightSub(0);
    }
  };

  TOOLBOX_CATEGORY_TREE.forEach((cat, idx) => {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'st-ctx-item st-tb-cat-item has-submenu';
    btn.setAttribute('role', 'menuitem');
    btn.setAttribute('aria-haspopup', 'menu');
    btn.setAttribute('aria-expanded', 'false');
    if (cat.id === opts.activeCategory) btn.classList.add('is-selected');

    const label = document.createElement('span');
    label.className = 'st-ctx-label';
    label.textContent = cat.label;
    const arrow = document.createElement('span');
    arrow.className = 'st-ctx-arrow';
    arrow.textContent = '>';
    btn.append(label, arrow);

    btn.addEventListener('mouseenter', () => {
      clearTimers();
      highlightCat(idx);
      openSubTimer = window.setTimeout(() => {
        openSubTimer = null;
        showSubmenu(cat, btn, false);
      }, TOOLBOX_TIMINGS.SUBMENU_OPEN_DELAY_MS);
    });

    btn.addEventListener('click', (ev) => {
      ev.stopPropagation();
      highlightCat(idx);
      showSubmenu(cat, btn, true);
    });

    catButtons.push(btn);
    menu.appendChild(btn);
  });

  menu.addEventListener('mousedown', (ev) => ev.stopPropagation());
  document.body.appendChild(menu);

  const anchorRect = opts.anchorEl.getBoundingClientRect();
  const menuRect = menu.getBoundingClientRect();
  const menuW = menuRect.width || 168;
  const menuH = menuRect.height || 180;
  let left = anchorRect.left;
  let top = anchorRect.bottom + 2;
  if (left + menuW > window.innerWidth - margin) {
    left = Math.max(margin, window.innerWidth - menuW - margin);
  }
  if (top + menuH > window.innerHeight - margin && anchorRect.top - menuH - 2 >= margin) {
    top = anchorRect.top - menuH - 2;
  }
  menu.style.left = `${Math.round(Math.max(margin, left))}px`;
  menu.style.top = `${Math.round(Math.max(margin, top))}px`;

  highlightCat(activeCatIdx);

  const onOutsideMouseDown = (ev: MouseEvent) => {
    const t = ev.target as Node | null;
    if (!t) return;
    if (menu.contains(t) || (submenuEl && submenuEl.contains(t)) || opts.anchorEl.contains(t)) {
      return;
    }
    close();
  };

  const onKeyDown = (ev: KeyboardEvent) => {
    if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      close();
      opts.anchorEl.focus();
      return;
    }
    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      ev.stopPropagation();
      if (submenuEl && subButtons.length > 0) {
        highlightSub(activeSubIdx + 1);
      } else {
        highlightCat(activeCatIdx + 1);
      }
      return;
    }
    if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      ev.stopPropagation();
      if (submenuEl && subButtons.length > 0) {
        highlightSub(activeSubIdx - 1);
      } else {
        highlightCat(activeCatIdx - 1);
      }
      return;
    }
    if (ev.key === 'ArrowRight') {
      ev.preventDefault();
      ev.stopPropagation();
      const cat = TOOLBOX_CATEGORY_TREE[activeCatIdx];
      const btn = catButtons[activeCatIdx];
      if (cat && btn) showSubmenu(cat, btn, true);
      return;
    }
    if (ev.key === 'ArrowLeft') {
      if (submenuEl) {
        ev.preventDefault();
        ev.stopPropagation();
        closeSubmenu();
      }
      return;
    }
    if (ev.key === 'Enter' || ev.key === ' ') {
      ev.preventDefault();
      ev.stopPropagation();
      const cat = TOOLBOX_CATEGORY_TREE[activeCatIdx];
      if (!cat) return;
      if (submenuEl && activeSubIdx >= 0 && cat.subcategories[activeSubIdx]) {
        opts.onSelect(cat.id, cat.subcategories[activeSubIdx].id);
        close();
      } else {
        const btn = catButtons[activeCatIdx];
        if (btn) showSubmenu(cat, btn, true);
      }
    }
  };

  document.addEventListener('mousedown', onOutsideMouseDown, true);
  document.addEventListener('keydown', onKeyDown, true);

  return { close, element: menu };
}

// ============================================================================
// 3b. 1:1 Studio 0.578 Toolbox Item Tooltip (Name, Desc, Creator, Cost, Unavail)
// ============================================================================

export interface ToolboxTooltipOptions {
  isUnavailable?: (assetId: number) => boolean;
  showDelayMs?: number;
  hideDelayMs?: number;
}

export interface ToolboxTooltipController {
  scheduleShow(entry: ToolboxCatalogEntry, anchorEl: HTMLElement): void;
  scheduleHide(): void;
  hideNow(): void;
  destroy(): void;
}

export function formatToolboxCost(entry: ToolboxCatalogEntry, unavailable: boolean): string {
  if (unavailable) return 'Not available';
  if (entry.isOffSale) return 'Off Sale';
  if (entry.price > 0) return `R$ ${entry.price.toLocaleString()}`;
  return 'Free';
}

export function createToolboxTooltipController(opts: ToolboxTooltipOptions = {}): ToolboxTooltipController {
  const showDelay = opts.showDelayMs ?? TOOLBOX_TIMINGS.TOOLTIP_SHOW_DELAY_MS;
  const hideDelay = opts.hideDelayMs ?? TOOLBOX_TIMINGS.TOOLTIP_HIDE_DELAY_MS;
  const margin = TOOLBOX_TIMINGS.POPUP_VIEWPORT_MARGIN_PX;

  let tooltipEl: HTMLElement | null = null;
  let showTimer: number | null = null;
  let hideTimer: number | null = null;
  let destroyed = false;

  const clearTimers = () => {
    if (showTimer !== null) {
      window.clearTimeout(showTimer);
      showTimer = null;
    }
    if (hideTimer !== null) {
      window.clearTimeout(hideTimer);
      hideTimer = null;
    }
  };

  const hideNow = () => {
    clearTimers();
    if (tooltipEl) {
      tooltipEl.classList.remove('is-open');
      tooltipEl.setAttribute('aria-hidden', 'true');
    }
  };

  const ensureEl = (): HTMLElement => {
    if (tooltipEl) return tooltipEl;
    const el = document.createElement('div');
    el.className = 'st-tb-hover-preview st-tb-tooltip';
    el.setAttribute('role', 'tooltip');
    el.setAttribute('aria-hidden', 'true');
    document.body.appendChild(el);
    tooltipEl = el;
    return el;
  };

  const renderTooltip = (entry: ToolboxCatalogEntry, anchorEl: HTMLElement) => {
    if (destroyed) return;
    const el = ensureEl();
    const unavailable = Boolean(opts.isUnavailable?.(entry.assetId));
    const costLabel = formatToolboxCost(entry, unavailable);

    el.innerHTML = '';

    const titleEl = document.createElement('div');
    titleEl.className = 'st-tb-hover-preview-title';
    titleEl.textContent = entry.name;
    el.appendChild(titleEl);

    const creatorEl = document.createElement('div');
    creatorEl.className = 'st-tb-hover-preview-meta';
    creatorEl.textContent = `By ${entry.creatorName}${entry.creatorVerified ? ' (Verified)' : ''} | #${entry.assetId}`;
    el.appendChild(creatorEl);

    const costEl = document.createElement('div');
    costEl.className = unavailable ? 'st-tb-tooltip-cost is-unavailable' : 'st-tb-tooltip-cost';
    costEl.textContent = unavailable ? 'Not available: asset cannot be loaded' : `Cost: ${costLabel}`;
    el.appendChild(costEl);

    if (entry.description.trim()) {
      const descEl = document.createElement('div');
      descEl.className = 'st-tb-hover-preview-desc';
      descEl.textContent = entry.description.trim();
      el.appendChild(descEl);
    }

    const totalVotes = entry.voteUp + entry.voteDown;
    if (totalVotes > 0) {
      const pct = Math.round((entry.voteUp / totalVotes) * 100);
      const votesEl = document.createElement('div');
      votesEl.className = 'st-tb-hover-preview-votes';
      votesEl.textContent = `${pct}% positive (${entry.voteUp.toLocaleString()} up, ${entry.voteDown.toLocaleString()} down)`;
      el.appendChild(votesEl);
    }

    const hintEl = document.createElement('div');
    hintEl.className = 'st-tb-hover-preview-hint';
    hintEl.textContent = unavailable
      ? 'Unavailable in current session'
      : 'Click or drag into Viewport / Explorer to insert';
    el.appendChild(hintEl);

    el.classList.add('is-open');
    el.setAttribute('aria-hidden', 'false');

    const rect = anchorEl.getBoundingClientRect();
    const pvRect = el.getBoundingClientRect();
    const pvW = pvRect.width || 216;
    const pvH = pvRect.height || 140;

    let left = rect.right + margin;
    if (left + pvW > window.innerWidth - margin) {
      left = rect.left - pvW - margin;
    }
    if (left < margin) {
      left = Math.max(margin, window.innerWidth - pvW - margin);
    }
    let top = rect.top;
    if (top + pvH > window.innerHeight - margin) {
      top = Math.max(margin, window.innerHeight - pvH - margin);
    }
    el.style.left = `${Math.round(left)}px`;
    el.style.top = `${Math.round(top)}px`;
  };

  return {
    scheduleShow(entry: ToolboxCatalogEntry, anchorEl: HTMLElement) {
      if (destroyed) return;
      clearTimers();
      showTimer = window.setTimeout(() => {
        showTimer = null;
        renderTooltip(entry, anchorEl);
      }, showDelay);
    },
    scheduleHide() {
      if (showTimer !== null) {
        window.clearTimeout(showTimer);
        showTimer = null;
      }
      if (hideTimer !== null) window.clearTimeout(hideTimer);
      hideTimer = window.setTimeout(() => {
        hideTimer = null;
        hideNow();
      }, hideDelay);
    },
    hideNow,
    destroy() {
      destroyed = true;
      hideNow();
      if (tooltipEl) {
        tooltipEl.remove();
        tooltipEl = null;
      }
    },
  };
}

// ============================================================================
// 4. Aligned Toolbox Card DOM Builder (Stable catalogId, zero data-tb-idx)
// ============================================================================

export function createToolboxCardElement(
  entry: ToolboxCatalogEntry,
  opts: { thumbSrc: string; fallbackSrc?: string; isFallback?: boolean; unavailable?: boolean },
): HTMLDivElement {
  const card = document.createElement('div');
  card.className = opts.unavailable ? 'st-tb-card is-unavailable' : 'st-tb-card';
  card.setAttribute('role', 'button');
  card.tabIndex = 0;
  card.draggable = true;
  // Strictly keyed by stable catalogId & assetId, NEVER list index (data-tb-idx).
  card.dataset.tbCatalogId = entry.catalogId;
  card.dataset.tbAssetId = String(entry.assetId);

  const thumbWrap = document.createElement('div');
  thumbWrap.className = 'st-tb-thumb-wrap';
  const img = document.createElement('img');
  const fallbackSrc =
    opts.fallbackSrc ||
    (entry.category === 'audio'
      ? '/studio-icons/shared_audio.png'
      : entry.category === 'plugins'
        ? '/studio-icons/ribbon_manageplugins_32.png'
        : entry.category === 'decals'
          ? '/studio-icons/ribbon_imagelabel_32.png'
          : entry.category === 'meshes'
            ? '/studio-icons/ribbon_part_32.png'
            : '/studio-icons/ribbon_toolbox_32.png');
  img.src = opts.thumbSrc || fallbackSrc;
  img.alt = '';
  img.draggable = false;
  if (opts.isFallback || !opts.thumbSrc) {
    img.classList.add('is-fallback');
  } else {
    img.addEventListener('error', () => {
      if (img.src.endsWith(fallbackSrc)) return;
      img.src = fallbackSrc;
      img.classList.add('is-fallback');
    });
  }
  thumbWrap.appendChild(img);

  const metaWrap = document.createElement('div');
  metaWrap.className = 'st-tb-card-meta';

  const titleEl = document.createElement('div');
  titleEl.className = 'st-tb-title';
  titleEl.textContent = entry.name;

  const creatorRow = document.createElement('div');
  creatorRow.className = 'st-tb-creator-row';
  const creatorName = document.createElement('span');
  creatorName.className = 'st-tb-creator-name';
  creatorName.textContent = entry.creatorName;
  creatorRow.appendChild(creatorName);
  if (entry.creatorVerified) {
    const badge = document.createElement('span');
    badge.className = 'st-tb-verified';
    badge.title = 'Verified Creator';
    creatorRow.appendChild(badge);
  }

  metaWrap.append(titleEl, creatorRow);
  card.append(thumbWrap, metaWrap);
  return card;
}
