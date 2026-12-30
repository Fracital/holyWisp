// Roblox Studio 0.751 Toolbox Catalog, Drag-and-Drop, Category Popup Menu, and Item Tooltip.
// Pure TypeScript, zero external dependencies.
// Solves index-keyed drag corruption (e.g. Paintball Gun #47532 resolving to a Hat)
// by keying every Toolbox item and drag payload by stable catalogId ("asset:<assetId>").

export type ToolboxCategoryId = 'models' | 'decals' | 'meshes' | 'audio' | 'plugins' | 'videos' | 'fonts';
export type ToolboxSortMode = 'relevance' | 'trending' | 'popular' | 'newest' | 'votes';
export type CatalogItemId = `asset:${number}`;

export interface ToolboxFiatQuantity {
  readonly significand: number;
  readonly exponent: number;
}

export interface ToolboxFiatPrice {
  readonly currencyCode: string;
  readonly quantity: ToolboxFiatQuantity;
}

export interface ToolboxFiatProduct {
  readonly purchasable: boolean;
  readonly price?: ToolboxFiatPrice;
  /** Computed decimal price (significand * 10^exponent), >= 0. */
  readonly amount?: number;
}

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
  /** Alias matching Roblox Creator Store / toolbox-service API (`creator.isVerifiedCreator`). */
  readonly isVerifiedCreator?: boolean;
  readonly isEndorsed: boolean;
  readonly voteUp: number;
  readonly voteDown: number;
  readonly price: number;
  readonly isOffSale: boolean;
  readonly fiatProduct?: ToolboxFiatProduct;
  /** Duration in seconds for Audio (3) and Video (62) assets. */
  readonly durationSeconds?: number;
  readonly createdUtc?: string;
  readonly updatedUtc?: string;
  readonly tags?: readonly string[];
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
  videos: 62,
  fonts: 73,
};

export const CATEGORY_FALLBACK_ICON: Readonly<Record<ToolboxCategoryId, string>> = {
  models: '/studio-icons/ribbon_toolbox_32.png',
  decals: '/studio-icons/ribbon_imagelabel_32.png',
  meshes: '/studio-icons/ribbon_part_32.png',
  audio: '/studio-icons/shared_audio.png',
  plugins: '/studio-icons/ribbon_manageplugins_32.png',
  videos: '/studio-icons/shared_videos.png',
  fonts: '/studio-icons/ribbon_textlabel_32.png',
};

export const ASSET_TYPE_ID_LABELS: Readonly<Record<number, string>> = {
  1: 'Image',
  3: 'Audio',
  4: 'Mesh',
  5: 'Lua',
  9: 'Place',
  10: 'Model',
  13: 'Decal',
  24: 'Animation',
  32: 'Package',
  38: 'Plugin',
  40: 'MeshPart',
  62: 'Video',
  73: 'FontFamily',
};

export interface ToolboxInsertSpec {
  readonly assetId: number;
  readonly catalogId: CatalogItemId;
  readonly assetTypeId: number;
  readonly category: ToolboxCategoryId;
  readonly name: string;
  readonly contentUrl: `rbxassetid://${number}`;
  readonly instanceClass: string;
  readonly defaultParent: string;
  readonly propertyName: string | null;
}

/**
 * Resolve the canonical Roblox Studio 0.751 insertion descriptor (content URI,
 * target Instance class, default parent service, and asset property name) for a
 * Toolbox catalog entry.
 */
export function getToolboxInsertSpec(entry: Pick<ToolboxCatalogEntry, 'assetId' | 'catalogId' | 'assetTypeId' | 'category' | 'name'>): ToolboxInsertSpec {
  const base = {
    assetId: entry.assetId,
    catalogId: entry.catalogId,
    assetTypeId: entry.assetTypeId,
    category: entry.category,
    name: entry.name,
    contentUrl: `rbxassetid://${entry.assetId}` as const,
  };
  switch (entry.assetTypeId) {
    case 3:
      return { ...base, instanceClass: 'Sound', defaultParent: 'SoundService', propertyName: 'SoundId' };
    case 1:
      return { ...base, instanceClass: 'ImageLabel', defaultParent: 'StarterGui', propertyName: 'Image' };
    case 13:
      return { ...base, instanceClass: 'Decal', defaultParent: 'Workspace', propertyName: 'Texture' };
    case 4:
      return { ...base, instanceClass: 'FileMesh', defaultParent: 'Workspace', propertyName: 'MeshId' };
    case 40:
      return { ...base, instanceClass: 'MeshPart', defaultParent: 'Workspace', propertyName: 'MeshId' };
    case 62:
      return { ...base, instanceClass: 'VideoFrame', defaultParent: 'StarterGui', propertyName: 'Video' };
    case 73:
      return { ...base, instanceClass: 'Font', defaultParent: 'StarterGui', propertyName: 'FontFace' };
    case 38:
      return { ...base, instanceClass: 'Plugin', defaultParent: 'PluginService', propertyName: null };
    case 24:
      return { ...base, instanceClass: 'Animation', defaultParent: 'ReplicatedStorage', propertyName: 'AnimationId' };
    case 32:
      return { ...base, instanceClass: 'PackageLink', defaultParent: 'Workspace', propertyName: 'PackageId' };
    case 5:
      return { ...base, instanceClass: 'Script', defaultParent: 'ServerScriptService', propertyName: 'Source' };
    default:
      return { ...base, instanceClass: 'Model', defaultParent: 'Workspace', propertyName: null };
  }
}

/**
 * Return all numeric Roblox `assetTypeId` values belonging to a Toolbox category
 * (e.g. `decals` -> `[1, 13]`, `meshes` -> `[4, 40]`).
 */
export function getToolboxCategoryAssetTypeIds(category: ToolboxCategoryId): readonly number[] {
  if (category === 'decals') return [1, 13];
  if (category === 'meshes') return [4, 40];
  return [CATEGORY_ASSET_TYPE_ID[category]];
}

/**
 * Build the default Studio 0.751 property map for inserting a Toolbox entry into
 * the DataModel during Edit or Play-Test mode.
 */
export function buildToolboxAssetProperties(
  entry: Pick<ToolboxCatalogEntry, 'assetId' | 'catalogId' | 'assetTypeId' | 'category' | 'name'>,
): Record<string, string> {
  const spec = getToolboxInsertSpec(entry);
  const props: Record<string, string> = { Name: spec.name };
  if (spec.propertyName && spec.propertyName !== 'Source') {
    props[spec.propertyName] = spec.contentUrl;
  }
  return props;
}

/**
 * True when a Toolbox entry can be inserted directly into the Studio DataModel
 * (valid stable catalogId, not an avatar accessory, and not off-sale).
 */
export function isContentInsertable(
  entry: Pick<ToolboxCatalogEntry, 'assetId' | 'assetTypeId' | 'isOffSale'>,
): boolean {
  if (makeCatalogId(entry.assetId) === null) return false;
  if (AVATAR_ACCESSORY_ASSET_TYPE_IDS.has(entry.assetTypeId)) return false;
  if (entry.isOffSale) return false;
  return true;
}

export function categoryForAssetTypeId(
  assetTypeId: number | undefined,
  fallback: ToolboxCategoryId = 'models',
): ToolboxCategoryId {
  if (typeof assetTypeId !== 'number' || !Number.isFinite(assetTypeId) || assetTypeId <= 0) {
    return fallback;
  }
  const id = Math.trunc(assetTypeId);
  if (id === 1 || id === 13) return 'decals';
  if (id === 4 || id === 40) return 'meshes';
  if (id === 3) return 'audio';
  if (id === 10) return 'models';
  if (id === 38) return 'plugins';
  if (id === 62) return 'videos';
  if (id === 73) return 'fonts';
  return fallback;
}

/**
 * Parse a Roblox Studio 0.751 category segment or numeric assetTypeId
 * (e.g. "FreeModels", "MarketplaceAudio", "GroupPlugins", "Images", "FontFamily", 62)
 * matching `src/apps/roblox_toolbox.c:parse_asset_type_segment`.
 */
export function parseToolboxCategoryName(raw: string | number | null | undefined): ToolboxCategoryId | null {
  if (raw === null || raw === undefined) return null;
  if (typeof raw === 'number') {
    if (!Number.isFinite(raw) || raw <= 0) return null;
    const id = Math.trunc(raw);
    if (id === 1 || id === 13) return 'decals';
    if (id === 3) return 'audio';
    if (id === 4 || id === 40) return 'meshes';
    if (id === 10) return 'models';
    if (id === 38) return 'plugins';
    if (id === 62) return 'videos';
    if (id === 73) return 'fonts';
    return null;
  }
  const trimmed = String(raw).trim();
  if (!trimmed) return null;
  if (/^\d+$/.test(trimmed)) return parseToolboxCategoryName(Number(trimmed));
  const stripped = trimmed.replace(/^(?:Marketplace|Free|Group|Recent|My)(?=[A-Za-z])/i, '').toLowerCase();
  if (stripped === 'model' || stripped === 'models') return 'models';
  if (stripped === 'image' || stripped === 'images' || stripped === 'decal' || stripped === 'decals') return 'decals';
  if (stripped === 'mesh' || stripped === 'meshes' || stripped === 'meshpart' || stripped === 'meshparts') {
    return 'meshes';
  }
  if (stripped === 'audio' || stripped === 'sound' || stripped === 'sounds' || stripped === 'sfx') return 'audio';
  if (stripped === 'plugin' || stripped === 'plugins') return 'plugins';
  if (stripped === 'video' || stripped === 'videos') return 'videos';
  if (stripped === 'font' || stripped === 'fonts' || stripped === 'fontfamily' || stripped === 'fontfamilies') {
    return 'fonts';
  }
  return null;
}

/**
 * Parse a Roblox Studio 0.751 sort parameter (`sort`, `sortType`, `sortCategory`)
 * matching `src/apps/roblox_toolbox.c` (names and numeric enum codes 0..3).
 */
export function parseToolboxSortDirection(raw: string | number | null | undefined): 'asc' | 'desc' {
  if (raw === null || raw === undefined) return 'desc';
  const s = String(raw).trim().toLowerCase();
  if (s === 'asc' || s === 'ascending' || s === '1') return 'asc';
  return 'desc';
}

export function parseToolboxSortMode(raw: string | number | null | undefined): ToolboxSortMode {
  if (raw === null || raw === undefined) return 'relevance';
  const s = String(raw).trim().toLowerCase();
  if (!s || s === 'relevance' || s === '0') return 'relevance';
  if (s === 'trending') return 'trending';
  if (s === 'popular' || s === 'mosttaken' || s === '1') return 'popular';
  if (s === 'newest' || s === 'updated' || s === 'recentlyupdated' || s === '2') return 'newest';
  if (s === 'votes' || s === 'ratings' || s === 'toprated' || s === '3') return 'votes';
  return 'relevance';
}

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
      { id: 'decals', label: 'Decals', keyword: 'decal poster sticker face smile' },
      { id: 'textures', label: 'Textures', keyword: 'texture stud brick wood grass material tile pattern' },
      { id: 'ui', label: 'UI & Icons', keyword: 'icon ui gui button badge logo hud sign' },
    ],
  },
  {
    id: 'meshes',
    label: 'Meshes',
    assetTypeId: 40,
    subcategories: [
      { id: 'all', label: 'All Meshes' },
      { id: 'props', label: 'Props', keyword: 'prop chair table crate barrel shell tree rock lamp box' },
      { id: 'architecture', label: 'Architecture', keyword: 'wall building door window pillar roof stairs house arch' },
      { id: 'weapons', label: 'Weapons', keyword: 'sword gun rifle blade axe shield' },
    ],
  },
  {
    id: 'audio',
    label: 'Audio',
    assetTypeId: 3,
    subcategories: [
      { id: 'all', label: 'All Audio' },
      { id: 'music', label: 'Music', keyword: 'music theme song piano jazz waltz melody apm monstercat' },
      { id: 'sfx', label: 'Sound Effects', keyword: 'sfx sound click hit punch explosion footsteps wind' },
    ],
  },
  {
    id: 'plugins',
    label: 'Plugins',
    assetTypeId: 38,
    subcategories: [
      { id: 'all', label: 'All Plugins' },
      { id: 'building', label: 'Building Tools', keyword: 'build mirror part align gapfill archimedes surface' },
      { id: 'animation', label: 'Animation & Rigging', keyword: 'animat rig joint motor6d pose' },
      { id: 'ui', label: 'UI Tools', keyword: 'gui scale text ui interface' },
      { id: 'optimization', label: 'Optimization', keyword: 'mesh optimization clean reclass performance' },
    ],
  },
  {
    id: 'videos',
    label: 'Videos',
    assetTypeId: 62,
    subcategories: [
      { id: 'all', label: 'All Videos' },
      { id: 'vfx', label: 'VFX & Loops', keyword: 'vfx loop effect motion' },
      { id: 'ui', label: 'UI & Screens', keyword: 'ui screen intro transition' },
      { id: 'nature', label: 'Ambience & Scenery', keyword: 'sky water fire ambient' },
    ],
  },
  {
    id: 'fonts',
    label: 'Fonts',
    assetTypeId: 73,
    subcategories: [
      { id: 'all', label: 'All Fonts' },
      { id: 'sans', label: 'Sans-Serif', keyword: 'sans builder gotham source' },
      { id: 'serif', label: 'Serif', keyword: 'serif garamond merriweather' },
      { id: 'display', label: 'Display & Stylized', keyword: 'display arcade cartoon sci-fi' },
      { id: 'mono', label: 'Monospace', keyword: 'mono code terminal' },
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
    isVerifiedCreator: true,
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
    isVerifiedCreator: true,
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
    isVerifiedCreator: true,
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
    isVerifiedCreator: true,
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
    isVerifiedCreator: true,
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
    isVerifiedCreator: true,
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
  if (!Number.isSafeInteger(normalized) || normalized <= 0) return null;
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
  const assetObj = (raw.asset && typeof raw.asset === 'object' ? raw.asset : null) as Record<string, unknown> | null;
  const typeId = Number(raw.assetTypeId ?? assetObj?.assetTypeId ?? assetObj?.typeId ?? 0);
  if (AVATAR_ACCESSORY_ASSET_TYPE_IDS.has(typeId)) return true;
  const typeName = String(raw.assetType ?? assetObj?.typeName ?? assetObj?.assetType ?? '')
    .trim()
    .toLowerCase();
  if (typeName === 'hat' || typeName.endsWith('accessory')) return true;
  return false;
}

export function normalizeCreatorType(raw: unknown): string {
  if (raw === 1 || raw === '1') return 'User';
  if (raw === 2 || raw === '2') return 'Group';
  const s = String(raw ?? '').trim();
  if (!s) return 'User';
  const lower = s.toLowerCase();
  if (lower === 'user') return 'User';
  if (lower === 'group' || lower === 'community' || lower === 'communities') return 'Group';
  return s;
}

export function parseFiatProduct(raw: unknown): ToolboxFiatProduct | undefined {
  if (!raw || typeof raw !== 'object') return undefined;
  const obj = raw as Record<string, unknown>;
  const purchasable = Boolean(obj.purchasable);
  const priceObj = (obj.price && typeof obj.price === 'object' ? obj.price : null) as Record<string, unknown> | null;
  const qtyObj = (priceObj?.quantity && typeof priceObj.quantity === 'object' ? priceObj.quantity : null) as
    | Record<string, unknown>
    | null;

  if (!qtyObj) {
    return { purchasable };
  }

  if (
    qtyObj.significand === undefined ||
    qtyObj.significand === null ||
    qtyObj.significand === ''
  ) {
    return { purchasable };
  }

  const significand = Number(qtyObj.significand);
  const expRaw = qtyObj.exponent;
  const exponent =
    expRaw === undefined || expRaw === null || expRaw === '' ? 0 : Number(expRaw);
  if (!Number.isFinite(significand) || significand < 0 || !Number.isFinite(exponent) || Math.abs(exponent) > 12) {
    return { purchasable };
  }

  const currencyCode = String(priceObj?.currencyCode ?? 'USD').trim().toUpperCase() || 'USD';
  const truncSig = Math.trunc(significand);
  const truncExp = Math.trunc(exponent);
  const rawComputed = truncSig * Math.pow(10, truncExp);
  const computed =
    Number.isFinite(rawComputed) && truncExp < 0
      ? Number(rawComputed.toFixed(Math.min(12, -truncExp)))
      : rawComputed;
  const amount = Number.isFinite(computed) && computed >= 0 ? computed : undefined;

  return {
    purchasable,
    price: {
      currencyCode,
      quantity: {
        significand: truncSig,
        exponent: truncExp,
      },
    },
    ...(amount !== undefined ? { amount } : {}),
  };
}

function parseDurationString(s: string): number | undefined {
  const trimmed = s.trim();
  if (!trimmed) return undefined;
  const iso = trimmed.match(/^PT(?:(\d+)H)?(?:(\d+)M)?(?:(\d+(?:\.\d+)?)S)?$/i);
  if (iso && (iso[1] || iso[2] || iso[3])) {
    const secs = Number(iso[1] || 0) * 3600 + Number(iso[2] || 0) * 60 + Number(iso[3] || 0);
    return Number.isFinite(secs) && secs > 0 ? Math.round(secs * 100) / 100 : undefined;
  }
  const hms = trimmed.match(/^(\d+):([0-5]?\d):([0-5]\d(?:\.\d+)?)$/);
  if (hms) {
    const secs = Number(hms[1]) * 3600 + Number(hms[2]) * 60 + Number(hms[3]);
    return Number.isFinite(secs) && secs > 0 ? Math.round(secs * 100) / 100 : undefined;
  }
  const ms = trimmed.match(/^(\d+):([0-5]\d(?:\.\d+)?)$/);
  if (ms) {
    const secs = Number(ms[1]) * 60 + Number(ms[2]);
    return Number.isFinite(secs) && secs > 0 ? Math.round(secs * 100) / 100 : undefined;
  }
  const secOnly = trimmed.match(/^(\d+(?:\.\d+)?)\s*(?:s(?:ec(?:ond)?s?)?)?$/i);
  if (secOnly) {
    const secs = Number(secOnly[1]);
    return Number.isFinite(secs) && secs > 0 ? Math.round(secs * 100) / 100 : undefined;
  }
  return undefined;
}

export function parseDurationSeconds(
  raw: Record<string, unknown>,
  description = '',
): number | undefined {
  const assetObj = (raw.asset && typeof raw.asset === 'object' ? raw.asset : null) as Record<string, unknown> | null;
  const audioObj = (raw.audioDetails && typeof raw.audioDetails === 'object' ? raw.audioDetails : null) as
    | Record<string, unknown>
    | null;
  const videoObj = (raw.videoDetails && typeof raw.videoDetails === 'object' ? raw.videoDetails : null) as
    | Record<string, unknown>
    | null;

  const directCandidates = [
    raw.durationSeconds,
    raw.duration,
    assetObj?.durationSeconds,
    assetObj?.duration,
    audioObj?.durationSeconds,
    audioObj?.duration,
    videoObj?.durationSeconds,
    videoObj?.duration,
  ];
  for (const cand of directCandidates) {
    if (cand === undefined || cand === null || cand === '') continue;
    if (typeof cand === 'number') {
      if (Number.isFinite(cand) && cand > 0) return Math.round(cand * 100) / 100;
    } else if (typeof cand === 'string') {
      const parsed = parseDurationString(cand);
      if (parsed !== undefined) return parsed;
    }
  }

  if (description) {
    const clockMatch = description.match(/\bDuration:\s*(\d+:[0-5]?\d(?::[0-5]\d)?)\b/i);
    if (clockMatch) {
      const parsed = parseDurationString(clockMatch[1]);
      if (parsed !== undefined) return parsed;
    }
    const m = description.match(/\bDuration:\s*(\d+(?:\.\d+)?)\s*s(?:ec(?:ond)?s?)?\b/i);
    if (m) {
      const n = Number(m[1]);
      if (Number.isFinite(n) && n > 0) return Math.round(n * 100) / 100;
    }
  }
  return undefined;
}

export function formatDurationSeconds(seconds: number | undefined): string {
  if (typeof seconds !== 'number' || !Number.isFinite(seconds) || seconds <= 0) return '';
  const total = Math.round(seconds);
  const hours = Math.floor(total / 3600);
  const mins = Math.floor((total % 3600) / 60);
  const secs = total % 60;
  const secStr = secs < 10 ? `0${secs}` : String(secs);
  if (hours > 0) {
    const minStr = mins < 10 ? `0${mins}` : String(mins);
    return `${hours}:${minStr}:${secStr}`;
  }
  return `${mins}:${secStr}`;
}

export interface ToolboxCatalogPage {
  readonly data: readonly ToolboxCatalogEntry[];
  readonly totalResults: number;
  readonly nextPageCursor: string | null;
  readonly previousPageCursor: string | null;
}

/**
 * Unwrap any Roblox Studio 0.751 Toolbox / Creator Store API response envelope
 * (`{ data: [...] }`, `{ results: [...] }`, `{ items: [...] }`, raw array, or single
 * `/creator-store-api/v1/assets/{id}` object) into normalized raw row objects.
 */
export function extractToolboxRows(payload: unknown): Record<string, unknown>[] {
  if (!payload || typeof payload !== 'object') return [];
  if (Array.isArray(payload)) {
    return payload.filter((r): r is Record<string, unknown> => Boolean(r && typeof r === 'object' && !Array.isArray(r)));
  }
  const obj = payload as Record<string, unknown>;
  const directList = obj.data ?? obj.results ?? obj.items ?? obj.creatorStoreAssets;
  if (Array.isArray(directList)) {
    return directList.filter((r): r is Record<string, unknown> => Boolean(r && typeof r === 'object' && !Array.isArray(r)));
  }
  if (directList && typeof directList === 'object' && !Array.isArray(directList)) {
    const nested = directList as Record<string, unknown>;
    const nestedList = nested.items ?? nested.results ?? nested.data ?? nested.creatorStoreAssets;
    if (Array.isArray(nestedList)) {
      return nestedList.filter((r): r is Record<string, unknown> => Boolean(r && typeof r === 'object' && !Array.isArray(r)));
    }
  }
  if (
    (obj.asset && typeof obj.asset === 'object' && !Array.isArray(obj.asset)) ||
    typeof obj.assetId === 'number' ||
    typeof obj.id === 'number'
  ) {
    return [obj];
  }
  return [];
}

function parsePageCursor(cursor: string | null | undefined): number {
  if (!cursor || typeof cursor !== 'string') return 0;
  const trimmed = cursor.trim();
  const m = trimmed.match(/^(?:offset[:_])?(\d+)$/i);
  if (!m) return 0;
  const n = Number(m[1]);
  return Number.isSafeInteger(n) && n >= 0 ? n : 0;
}

/**
 * Cursor-based pagination matching Roblox Studio 0.751 `/toolbox-service/v1/marketplace`
 * (default pageSize = 30, clamped to 1..100).
 */
export function paginateToolboxCatalog(
  entries: readonly ToolboxCatalogEntry[],
  opts: { pageSize?: number; cursor?: string | null } = {},
): ToolboxCatalogPage {
  const rawSize = typeof opts.pageSize === 'number' && Number.isFinite(opts.pageSize) ? Math.trunc(opts.pageSize) : 30;
  const pageSize = Math.min(100, Math.max(1, rawSize));
  const totalResults = entries.length;
  const offset = Math.min(totalResults, parsePageCursor(opts.cursor));
  const end = Math.min(totalResults, offset + pageSize);
  const data = entries.slice(offset, end);
  const nextPageCursor = end < totalResults ? `offset:${end}` : null;
  const previousPageCursor = offset > 0 ? `offset:${Math.max(0, offset - pageSize)}` : null;
  return {
    data,
    totalResults,
    nextPageCursor,
    previousPageCursor,
  };
}

function sanitizeThumbnailUrl(raw: unknown): string {
  const s = String(raw ?? '').trim();
  if (!s) return '';
  if (s.startsWith('/') && !s.startsWith('//')) return s;
  if (/^(?:https?:\/\/|\/\/|data:image\/|rbxassetid:\/\/|rbxthumb:\/\/)/i.test(s)) {
    return s;
  }
  return '';
}

export function getVoteApprovalPercent(entry: Pick<ToolboxCatalogEntry, 'voteUp' | 'voteDown'>): number | null {
  const total = entry.voteUp + entry.voteDown;
  if (total <= 0) return null;
  return Math.round((entry.voteUp / total) * 100);
}

export function normalizeCatalogEntry(
  raw: Record<string, unknown>,
  category: ToolboxCategoryId,
  opts: { inferCategoryFromAssetType?: boolean } = {},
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

  const rawAssetId = Number(raw.assetId ?? raw.id ?? assetObj?.id ?? 0);
  const assetId = Number.isFinite(rawAssetId) ? Math.trunc(rawAssetId) : 0;
  const catalogId = makeCatalogId(assetId);
  if (!catalogId || !Number.isSafeInteger(assetId)) return null;

  const rawTypeId = Number(raw.assetTypeId ?? assetObj?.assetTypeId ?? assetObj?.typeId ?? 0);
  let assetTypeId = Number.isFinite(rawTypeId) && rawTypeId > 0 ? Math.trunc(rawTypeId) : 0;
  if (assetTypeId === 0) {
    const inferredFromName = parseToolboxCategoryName(
      String(raw.assetType ?? assetObj?.typeName ?? assetObj?.assetType ?? ''),
    );
    assetTypeId = inferredFromName ? CATEGORY_ASSET_TYPE_ID[inferredFromName] : CATEGORY_ASSET_TYPE_ID[category];
  }
  if (AVATAR_ACCESSORY_ASSET_TYPE_IDS.has(assetTypeId)) return null;

  const fiatProduct = parseFiatProduct(raw.fiatProduct ?? assetObj?.fiatProduct);
  const priceCand = raw.price ?? raw.lowestPrice;
  const hasExplicitPrice = priceCand !== undefined && priceCand !== null && priceCand !== '';
  const rawPrice = hasExplicitPrice ? Number(priceCand) : Number.NaN;
  const price =
    Number.isFinite(rawPrice) && rawPrice >= 0
      ? rawPrice
      : fiatProduct?.amount !== undefined
        ? fiatProduct.amount
        : 0;

  const description = String(raw.description ?? assetObj?.description ?? '');
  const durationSeconds = parseDurationSeconds(raw, description);

  const rawCreatorId = Number(raw.creatorId ?? creatorObj?.id ?? 0);
  const creatorId =
    Number.isFinite(rawCreatorId) && rawCreatorId > 0 ? Math.trunc(rawCreatorId) : undefined;

  const verified = Boolean(
    raw.creatorVerified ??
      raw.isVerifiedCreator ??
      raw.creatorHasVerifiedBadge ??
      creatorObj?.isVerifiedCreator ??
      creatorObj?.hasVerifiedBadge ??
      creatorObj?.creatorVerified,
  );

  const createdUtc = String(raw.createdUtc ?? assetObj?.createdUtc ?? '').trim() || undefined;
  const updatedUtc = String(raw.updatedUtc ?? assetObj?.updatedUtc ?? '').trim() || undefined;

  const rawTags = Array.isArray(raw.tags)
    ? raw.tags
    : Array.isArray(assetObj?.tags)
      ? assetObj.tags
      : [];
  const rawGenres = Array.isArray(raw.assetGenres)
    ? raw.assetGenres
    : Array.isArray(assetObj?.assetGenres)
      ? assetObj.assetGenres
      : [];
  const tagSeen = new Set<string>();
  const mergedTags: string[] = [];
  const pushTag = (v: unknown) => {
    const s = String(v ?? '').trim();
    if (!s || s.toLowerCase() === 'all') return;
    const key = s.toLowerCase();
    if (tagSeen.has(key)) return;
    tagSeen.add(key);
    mergedTags.push(s);
  };
  for (const t of rawTags) pushTag(t);
  for (const g of rawGenres) pushTag(g);
  if (description) {
    const genreMatch = description.match(/\bGenre:\s*([A-Za-z0-9 &/-]{2,32})/i);
    if (genreMatch) pushTag(genreMatch[1].trim());
  }
  const tags = mergedTags.length > 0 ? mergedTags : undefined;

  const assetTypeRaw = String(raw.assetType ?? assetObj?.typeName ?? assetObj?.assetType ?? '').trim();
  const assetType = assetTypeRaw || ASSET_TYPE_ID_LABELS[assetTypeId] || '';

  const hasExplicitVotes =
    raw.voteUp !== undefined ||
    raw.voteDown !== undefined ||
    raw.upVotes !== undefined ||
    raw.downVotes !== undefined ||
    votingObj?.upVotes !== undefined ||
    votingObj?.downVotes !== undefined;
  let voteUp = Math.max(0, Math.trunc(Number(raw.voteUp ?? raw.upVotes ?? votingObj?.upVotes ?? 0) || 0));
  let voteDown = Math.max(0, Math.trunc(Number(raw.voteDown ?? raw.downVotes ?? votingObj?.downVotes ?? 0) || 0));
  if (!hasExplicitVotes && votingObj) {
    const voteCount = Math.max(0, Math.trunc(Number(votingObj.voteCount ?? 0) || 0));
    const upPct = Number(votingObj.upVotePercent);
    if (voteCount > 0 && Number.isFinite(upPct) && upPct >= 0 && upPct <= 100) {
      voteUp = Math.round((voteCount * upPct) / 100);
      voteDown = Math.max(0, voteCount - voteUp);
    }
  }

  const resolvedCategory = opts.inferCategoryFromAssetType
    ? categoryForAssetTypeId(assetTypeId, category)
    : category;

  return {
    catalogId,
    assetId,
    assetTypeId,
    assetType,
    name: String(raw.name ?? assetObj?.name ?? 'Untitled'),
    description,
    creatorId,
    creatorName: String(raw.creatorName ?? creatorObj?.name ?? 'Roblox'),
    creatorType: normalizeCreatorType(raw.creatorType ?? creatorObj?.type),
    creatorVerified: verified,
    isVerifiedCreator: verified,
    isEndorsed: Boolean(raw.isEndorsed ?? assetObj?.isEndorsed),
    voteUp,
    voteDown,
    price,
    isOffSale: Boolean(raw.isOffSale ?? (raw.isForSale === false || assetObj?.isForSale === false)),
    ...(fiatProduct ? { fiatProduct } : {}),
    ...(durationSeconds !== undefined ? { durationSeconds } : {}),
    ...(createdUtc ? { createdUtc } : {}),
    ...(updatedUtc ? { updatedUtc } : {}),
    ...(tags && tags.length > 0 ? { tags } : {}),
    thumbnailUrl: sanitizeThumbnailUrl(
      raw.thumbnailUrl ??
        raw.thumbUrl ??
        (raw.thumbnail && typeof raw.thumbnail === 'object'
          ? (raw.thumbnail as Record<string, unknown>).url
          : undefined) ??
        assetObj?.thumbnailUrl,
    ),
    category: resolvedCategory,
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

  /**
   * Merge an incoming entry (e.g. from /toolbox-service/v1/items/details) with any existing
   * registered entry for the same assetId, preserving non-empty fields like thumbnailUrl when
   * the detail response omits them.
   */
  merge(entry: ToolboxCatalogEntry): ToolboxCatalogEntry | null {
    const cid = makeCatalogId(entry.assetId);
    if (!cid || cid !== entry.catalogId) return null;
    if (AVATAR_ACCESSORY_ASSET_TYPE_IDS.has(entry.assetTypeId)) return null;
    const prev = this.byAssetId.get(entry.assetId);
    if (!prev) {
      this.register(entry);
      return entry;
    }
    const incomingHasVotes = entry.voteUp + entry.voteDown > 0;
    const prevHasVotes = prev.voteUp + prev.voteDown > 0;
    const mergedTagSeen = new Set<string>();
    const mergedTags: string[] = [];
    for (const t of [...(prev.tags || []), ...(entry.tags || [])]) {
      const key = t.trim().toLowerCase();
      if (!key || mergedTagSeen.has(key)) continue;
      mergedTagSeen.add(key);
      mergedTags.push(t.trim());
    }
    const merged: ToolboxCatalogEntry = {
      ...prev,
      ...entry,
      name: entry.name && entry.name !== 'Untitled' ? entry.name : prev.name,
      description: entry.description || prev.description,
      thumbnailUrl: entry.thumbnailUrl || prev.thumbnailUrl,
      creatorId: entry.creatorId ?? prev.creatorId,
      creatorVerified: Boolean(entry.creatorVerified || prev.creatorVerified),
      isVerifiedCreator: Boolean(entry.isVerifiedCreator ?? entry.creatorVerified ?? prev.isVerifiedCreator ?? prev.creatorVerified),
      isEndorsed: Boolean(entry.isEndorsed || prev.isEndorsed),
      voteUp: incomingHasVotes ? entry.voteUp : prevHasVotes ? prev.voteUp : entry.voteUp,
      voteDown: incomingHasVotes ? entry.voteDown : prevHasVotes ? prev.voteDown : entry.voteDown,
      fiatProduct: entry.fiatProduct ?? prev.fiatProduct,
      durationSeconds: entry.durationSeconds ?? prev.durationSeconds,
      createdUtc: entry.createdUtc ?? prev.createdUtc,
      updatedUtc: entry.updatedUtc ?? prev.updatedUtc,
      tags: mergedTags.length > 0 ? mergedTags : undefined,
      subcategory: entry.subcategory ?? prev.subcategory,
    };
    this.byCatalogId.set(cid, merged);
    this.byAssetId.set(merged.assetId, merged);
    return merged;
  }

  has(idOrCatalogId: number | string): boolean {
    if (typeof idOrCatalogId === 'number') {
      return Number.isSafeInteger(idOrCatalogId) && this.byAssetId.has(idOrCatalogId);
    }
    const parsed = parseCatalogId(idOrCatalogId);
    return parsed !== null && this.byAssetId.has(parsed);
  }

  list(opts?: ToolboxFilterOptions): ToolboxCatalogEntry[] {
    const all = Array.from(this.byAssetId.values());
    return opts ? filterAndSortToolboxCatalog(all, opts) : all;
  }

  listPage(
    opts: ToolboxFilterOptions & { pageSize?: number; cursor?: string | null } = {},
  ): ToolboxCatalogPage {
    const { pageSize, cursor, ...filterOpts } = opts;
    return paginateToolboxCatalog(this.list(filterOpts), { pageSize, cursor });
  }

  listByCategory(category: ToolboxCategoryId): ToolboxCatalogEntry[] {
    return this.list({ category });
  }

  registerPayload(
    payload: unknown,
    category: ToolboxCategoryId,
    opts: { inferCategoryFromAssetType?: boolean; merge?: boolean } = {},
  ): ToolboxCatalogEntry[] {
    return this.registerRawRows(extractToolboxRows(payload), category, opts);
  }

  updateVotes(assetId: number, voteUp: number, voteDown: number): ToolboxCatalogEntry | null {
    if (!Number.isSafeInteger(assetId) || assetId <= 0) return null;
    const prev = this.byAssetId.get(assetId);
    if (!prev) return null;
    const next: ToolboxCatalogEntry = {
      ...prev,
      voteUp: Math.max(0, Math.trunc(Number(voteUp) || 0)),
      voteDown: Math.max(0, Math.trunc(Number(voteDown) || 0)),
    };
    this.byAssetId.set(assetId, next);
    this.byCatalogId.set(next.catalogId, next);
    return next;
  }

  /**
   * Apply a local user vote transition ('up' | 'down' | null) matching
   * `POST/DELETE /toolbox-service/v1/voting/assets/:id/vote`.
   */
  applyVote(
    assetId: number,
    prevVote: 'up' | 'down' | null,
    nextVote: 'up' | 'down' | null,
  ): ToolboxCatalogEntry | null {
    if (!Number.isSafeInteger(assetId) || assetId <= 0) return null;
    const prev = this.byAssetId.get(assetId);
    if (!prev || prevVote === nextVote) return prev ?? null;
    let voteUp = prev.voteUp;
    let voteDown = prev.voteDown;
    if (prevVote === 'up') voteUp = Math.max(0, voteUp - 1);
    else if (prevVote === 'down') voteDown = Math.max(0, voteDown - 1);
    if (nextVote === 'up') voteUp += 1;
    else if (nextVote === 'down') voteDown += 1;
    const next: ToolboxCatalogEntry = { ...prev, voteUp, voteDown };
    this.byAssetId.set(assetId, next);
    this.byCatalogId.set(next.catalogId, next);
    return next;
  }

  remove(idOrCatalogId: number | string): boolean {
    const aid =
      typeof idOrCatalogId === 'number'
        ? Number.isSafeInteger(idOrCatalogId) && idOrCatalogId > 0
          ? idOrCatalogId
          : null
        : parseCatalogId(idOrCatalogId);
    if (aid === null) return false;
    const existing = this.byAssetId.get(aid);
    if (!existing) return false;
    this.byAssetId.delete(aid);
    this.byCatalogId.delete(existing.catalogId);
    return true;
  }

  getStats(): {
    total: number;
    verified: number;
    endorsed: number;
    paid: number;
    byCategory: Record<ToolboxCategoryId, number>;
  } {
    const byCategory: Record<ToolboxCategoryId, number> = {
      models: 0,
      decals: 0,
      meshes: 0,
      audio: 0,
      plugins: 0,
      videos: 0,
      fonts: 0,
    };
    let verified = 0;
    let endorsed = 0;
    let paid = 0;
    for (const entry of this.byAssetId.values()) {
      byCategory[entry.category] = (byCategory[entry.category] || 0) + 1;
      if (entry.creatorVerified || entry.isVerifiedCreator) verified++;
      if (entry.isEndorsed) endorsed++;
      if (!entry.isOffSale && isPaidEntry(entry)) paid++;
    }
    return { total: this.byAssetId.size, verified, endorsed, paid, byCategory };
  }

  exportSnapshot(): ToolboxCatalogEntry[] {
    return Array.from(this.byAssetId.values());
  }

  clear(): void {
    this.byCatalogId.clear();
    this.byAssetId.clear();
  }

  registerRawRows(
    rows: readonly Record<string, unknown>[],
    category: ToolboxCategoryId,
    opts: { inferCategoryFromAssetType?: boolean; merge?: boolean } = {},
  ): ToolboxCatalogEntry[] {
    const accepted: ToolboxCatalogEntry[] = [];
    for (const row of rows) {
      const normalized = normalizeCatalogEntry(row, category, {
        inferCategoryFromAssetType: opts.inferCategoryFromAssetType,
      });
      if (normalized) {
        if (opts.merge) {
          const merged = this.merge(normalized);
          if (merged) accepted.push(merged);
        } else {
          this.register(normalized);
          accepted.push(normalized);
        }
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
        const maybeObj: unknown = JSON.parse(raw);
        if (!maybeObj || typeof maybeObj !== 'object' || Array.isArray(maybeObj)) {
          return null;
        }
        parsed = maybeObj as Partial<ToolboxDragPayload>;
      } catch {
        // Also accept bare "asset:<id>" or "rbxassetid://<id>" string
        const bare = this.resolveByCatalogId(raw);
        if (bare) return bare;
        const rbxId = extractQueryAssetId(raw.trim());
        return rbxId !== null ? this.resolveByAssetId(rbxId) : null;
      }
    } else if (typeof raw === 'object' && !Array.isArray(raw)) {
      parsed = raw;
    }
    if (!parsed) return null;

    if (typeof parsed.assetTypeId === 'number' && AVATAR_ACCESSORY_ASSET_TYPE_IDS.has(parsed.assetTypeId)) {
      return null;
    }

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
    let best: ToolboxCatalogEntry | null = null;
    for (const entry of this.byAssetId.values()) {
      if (entry.name.trim().toLowerCase() !== target) continue;
      if (
        !best ||
        Number(entry.isEndorsed) > Number(best.isEndorsed) ||
        (entry.isEndorsed === best.isEndorsed && entry.voteUp > best.voteUp) ||
        (entry.isEndorsed === best.isEndorsed && entry.voteUp === best.voteUp && entry.assetId < best.assetId)
      ) {
        best = entry;
      }
    }
    return best;
  }

  size(): number {
    return this.byAssetId.size;
  }
}

export function dedupeToolboxEntries(entries: readonly ToolboxCatalogEntry[]): ToolboxCatalogEntry[] {
  const seen = new Map<CatalogItemId, number>();
  const out: ToolboxCatalogEntry[] = [];
  for (const entry of entries) {
    const cid = makeCatalogId(entry.assetId);
    if (!cid || cid !== entry.catalogId) continue;
    if (AVATAR_ACCESSORY_ASSET_TYPE_IDS.has(entry.assetTypeId)) continue;
    const prevIdx = seen.get(cid);
    if (prevIdx === undefined) {
      seen.set(cid, out.length);
      out.push(entry);
    } else {
      const prev = out[prevIdx];
      const entryRichness =
        (entry.description ? 1 : 0) +
        (entry.thumbnailUrl ? 1 : 0) +
        (entry.voteUp + entry.voteDown > 0 ? 1 : 0) +
        (entry.durationSeconds !== undefined ? 1 : 0) +
        (entry.fiatProduct ? 1 : 0);
      const prevRichness =
        (prev.description ? 1 : 0) +
        (prev.thumbnailUrl ? 1 : 0) +
        (prev.voteUp + prev.voteDown > 0 ? 1 : 0) +
        (prev.durationSeconds !== undefined ? 1 : 0) +
        (prev.fiatProduct ? 1 : 0);
      if (entryRichness > prevRichness) {
        out[prevIdx] = entry;
      }
    }
  }
  return out;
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

export interface ToolboxFilterOptions {
  category?: ToolboxCategoryId;
  assetTypeIds?: readonly number[];
  subcategoryId?: string;
  query?: string;
  sort?: ToolboxSortMode;
  sortDirection?: 'asc' | 'desc';
  verifiedOnly?: boolean;
  endorsedOnly?: boolean;
  creatorFilter?: string;
  creatorType?: 'User' | 'Group';
  freeOnly?: boolean;
  minDurationSeconds?: number;
  maxDurationSeconds?: number;
  tags?: readonly string[];
  excludeAssetIds?: readonly number[];
}

/**
 * Serialize Toolbox filter/sort/pagination options into query parameters matching
 * `src/apps/roblox_toolbox.c` (`/toolbox-service/v1/marketplace/:assetTypeId`).
 */
export function buildToolboxQueryParams(
  opts: ToolboxFilterOptions & { pageSize?: number; cursor?: string | null } = {},
): URLSearchParams {
  const qs = new URLSearchParams();
  if (opts.category) {
    qs.set('assetTypeId', String(CATEGORY_ASSET_TYPE_ID[opts.category]));
  }
  const kw = (opts.query || '').trim();
  if (kw) qs.set('keyword', kw);
  if (opts.sort && opts.sort !== 'relevance') qs.set('sort', opts.sort);
  if (opts.sortDirection === 'asc') qs.set('sortDirection', 'asc');
  if (opts.verifiedOnly) qs.set('includeOnlyVerifiedCreators', 'true');
  if (opts.endorsedOnly) qs.set('includeOnlyEndorsed', 'true');

  const creatorRaw = (opts.creatorFilter || '').trim().replace(/^@+/, '');
  if (creatorRaw) {
    if (/^\d+$/.test(creatorRaw)) {
      qs.set('creatorTargetId', creatorRaw);
    } else {
      qs.set('creatorName', creatorRaw);
    }
  }
  if (opts.creatorType) qs.set('creatorType', opts.creatorType);

  if (opts.tags && opts.tags.length > 0) {
    const cleanTags = opts.tags.map((t) => t.trim()).filter(Boolean);
    if (cleanTags.length > 0) qs.set('tags', cleanTags.join(','));
  }

  if (opts.assetTypeIds && opts.assetTypeIds.length > 0) {
    const seen = new Set<number>();
    const ids: number[] = [];
    for (const rawId of opts.assetTypeIds) {
      const n = Math.trunc(rawId);
      if (Number.isSafeInteger(n) && n > 0 && !seen.has(n)) {
        seen.add(n);
        ids.push(n);
      }
    }
    if (ids.length > 0) qs.set('assetTypeIds', ids.join(','));
  }

  if (opts.excludeAssetIds && opts.excludeAssetIds.length > 0) {
    const seen = new Set<number>();
    const ids: number[] = [];
    for (const rawId of opts.excludeAssetIds) {
      const n = Math.trunc(rawId);
      if (Number.isSafeInteger(n) && n > 0 && !seen.has(n)) {
        seen.add(n);
        ids.push(n);
      }
    }
    if (ids.length > 0) qs.set('excludeAssetIds', ids.join(','));
  }

  if (typeof opts.pageSize === 'number' && Number.isFinite(opts.pageSize)) {
    const clamped = Math.min(100, Math.max(1, Math.trunc(opts.pageSize)));
    qs.set('limit', String(clamped));
  }
  const cursor = (opts.cursor || '').trim();
  if (cursor) qs.set('cursor', cursor);

  return qs;
}

function parseBoolParam(raw: string | null): boolean {
  if (!raw) return false;
  const s = raw.trim().toLowerCase();
  return s === 'true' || s === '1' || s === 'yes';
}

/**
 * Parse a query string or `URLSearchParams` into `ToolboxFilterOptions` + pagination,
 * supporting all `src/apps/roblox_toolbox.c` parameter aliases.
 */
export function parseToolboxQueryParams(
  input: string | URLSearchParams,
): ToolboxFilterOptions & { pageSize?: number; cursor?: string } {
  const qs = typeof input === 'string' ? new URLSearchParams(input.replace(/^\?/, '')) : input;
  const out: ToolboxFilterOptions & { pageSize?: number; cursor?: string } = {};

  const catRaw = qs.get('assetTypeId') || qs.get('searchCategoryType') || qs.get('categoryName');
  const cat = parseToolboxCategoryName(catRaw);
  if (cat) out.category = cat;

  const typeIdsRaw = (qs.get('assetTypeIds') ?? '').trim();
  if (typeIdsRaw) {
    const seen = new Set<number>();
    const ids: number[] = [];
    for (const part of typeIdsRaw.split(',')) {
      const n = Math.trunc(Number(part.trim()));
      if (Number.isSafeInteger(n) && n > 0 && !seen.has(n)) {
        seen.add(n);
        ids.push(n);
      }
    }
    if (ids.length > 0) {
      out.assetTypeIds = ids;
      if (!out.category && ids.length === 1) {
        const inferred = parseToolboxCategoryName(ids[0]);
        if (inferred) out.category = inferred;
      }
    }
  } else if (!out.category) {
    const filterRaw = (qs.get('filter') ?? '').trim();
    if (filterRaw) {
      const m = filterRaw.match(/(?:^|[;&\s,])assetTypes?\s*=\s*([^;&\s]+)/i);
      if (m) {
        const seen = new Set<number>();
        const ids: number[] = [];
        for (const part of m[1].split(',')) {
          const tok = part.trim();
          const asNum = Math.trunc(Number(tok));
          if (/^\d+$/.test(tok) && Number.isSafeInteger(asNum) && asNum > 0 && !seen.has(asNum)) {
            seen.add(asNum);
            ids.push(asNum);
          } else {
            const byName = parseToolboxCategoryName(tok);
            if (byName) {
              const cid = CATEGORY_ASSET_TYPE_ID[byName];
              if (!seen.has(cid)) {
                seen.add(cid);
                ids.push(cid);
              }
            }
          }
        }
        if (ids.length > 0) {
          out.assetTypeIds = ids;
          if (ids.length === 1) {
            const inferred = parseToolboxCategoryName(ids[0]);
            if (inferred) out.category = inferred;
          }
        }
      }
    }
  }

  const kw = (qs.get('keyword') ?? qs.get('q') ?? qs.get('query') ?? '').trim();
  if (kw) out.query = kw;

  const sortRaw = qs.get('sort') ?? qs.get('sortType') ?? qs.get('sortCategory');
  if (sortRaw !== null && sortRaw.trim() !== '') {
    out.sort = parseToolboxSortMode(sortRaw);
  }

  const dirRaw = qs.get('sortOrder') ?? qs.get('sortDirection');
  if (dirRaw !== null && dirRaw.trim() !== '') {
    out.sortDirection = parseToolboxSortDirection(dirRaw);
  }

  if (
    parseBoolParam(qs.get('includeOnlyVerifiedCreators')) ||
    parseBoolParam(qs.get('verifiedCreatorsOnly'))
  ) {
    out.verifiedOnly = true;
  }
  if (parseBoolParam(qs.get('includeOnlyEndorsed')) || parseBoolParam(qs.get('endorsedOnly'))) {
    out.endorsedOnly = true;
  }

  const creatorIdRaw = (qs.get('creatorTargetId') ?? qs.get('creatorId') ?? qs.get('userId') ?? '').trim();
  const creatorNameRaw = (qs.get('creatorName') ?? '').trim();
  if (/^\d+$/.test(creatorIdRaw) && Number(creatorIdRaw) > 0) {
    out.creatorFilter = creatorIdRaw;
  } else if (creatorNameRaw) {
    out.creatorFilter = creatorNameRaw;
  }

  const ctRaw = (qs.get('creatorType') ?? '').trim().toLowerCase();
  if (ctRaw === 'user' || ctRaw === '1') out.creatorType = 'User';
  else if (ctRaw === 'group' || ctRaw === 'community' || ctRaw === 'communities' || ctRaw === '2') {
    out.creatorType = 'Group';
  }

  const tagsRaw = (qs.get('tags') ?? qs.get('tag') ?? '').trim();
  if (tagsRaw) {
    const tags = tagsRaw
      .split(',')
      .map((t) => t.trim())
      .filter(Boolean);
    if (tags.length > 0) out.tags = tags;
  }

  const exclRaw = (qs.get('excludeAssetIds') ?? qs.get('excludedAssetIds') ?? '').trim();
  if (exclRaw) {
    const ids = exclRaw
      .split(',')
      .map((s) => Math.trunc(Number(s.trim())))
      .filter((n) => Number.isSafeInteger(n) && n > 0);
    if (ids.length > 0) out.excludeAssetIds = ids;
  }

  const limRaw = qs.get('limit') ?? qs.get('maxPageSize') ?? qs.get('pageSize');
  if (limRaw !== null && limRaw.trim() !== '') {
    const lim = Math.trunc(Number(limRaw));
    if (Number.isFinite(lim) && lim > 0) {
      out.pageSize = Math.min(100, Math.max(1, lim));
    }
  }

  const cur = (qs.get('cursor') ?? qs.get('pageToken') ?? '').trim();
  if (cur) out.cursor = cur;

  return out;
}

function extractQueryAssetId(q: string): number | null {
  const m = q.match(/^(?:asset:|rbxassetid:\/\/|#)?(\d+)$/i);
  if (!m) return null;
  const n = Number(m[1]);
  return Number.isSafeInteger(n) && n > 0 ? n : null;
}

function normalizeSearchText(s: string): string {
  return s
    .normalize('NFD')
    .replace(/[\u0300-\u036f]/g, '')
    .replace(/[\u2018\u2019]/g, "'")
    .replace(/[\u201c\u201d]/g, '"')
    .toLowerCase();
}

function isWordChar(code: number): boolean {
  return (
    (code >= 48 && code <= 57) || // 0-9
    (code >= 65 && code <= 90) || // A-Z
    (code >= 97 && code <= 122) || // a-z
    code === 95 // _
  );
}

function hasWordBoundaryMatch(haystackLower: string, needleLower: string): boolean {
  if (!needleLower) return false;
  let idx = haystackLower.indexOf(needleLower);
  while (idx !== -1) {
    if (idx === 0 || !isWordChar(haystackLower.charCodeAt(idx - 1))) {
      return true;
    }
    idx = haystackLower.indexOf(needleLower, idx + 1);
  }
  return false;
}

function isPaidEntry(entry: ToolboxCatalogEntry): boolean {
  if (entry.price > 0) return true;
  if (entry.fiatProduct?.purchasable && (entry.fiatProduct.amount ?? 0) > 0) return true;
  return false;
}

function entryTimestampMs(entry: ToolboxCatalogEntry): number {
  const raw = entry.createdUtc || entry.updatedUtc;
  if (!raw) return 0;
  const ts = Date.parse(raw);
  return Number.isFinite(ts) ? ts : 0;
}

function trendingScore(entry: ToolboxCatalogEntry): number {
  const total = entry.voteUp + entry.voteDown;
  const approval = total > 0 ? entry.voteUp / total : 0.5;
  const engagement = Math.log10(entry.voteUp + 10);
  const endorsedBoost = entry.isEndorsed ? 1.5 : 0;
  const verifiedBoost = entry.creatorVerified || entry.isVerifiedCreator ? 0.5 : 0;
  return engagement * approval + endorsedBoost + verifiedBoost;
}

/**
 * Score how well an entry matches a search query (0 = no match, higher = better).
 * Supports exact assetId / catalogId / rbxassetid://<id> / #<id>, phrase matches,
 * word-boundary matches, and multi-token matching across name, tags, creator, and description.
 */
export function scoreToolboxSearchMatch(entry: ToolboxCatalogEntry, rawQuery: string): number {
  const q = normalizeSearchText(rawQuery.trim());
  if (!q) return 1;

  const queryAssetId = extractQueryAssetId(q);
  if (queryAssetId !== null && entry.assetId === queryAssetId) {
    return 1000;
  }

  const nameLower = normalizeSearchText(entry.name);
  const descLower = normalizeSearchText(entry.description);
  const creatorLower = normalizeSearchText(entry.creatorName);
  const subLower = normalizeSearchText(entry.subcategory || '');
  const typeLower = normalizeSearchText(entry.assetType);
  const tagsLower = (entry.tags || []).map((t) => normalizeSearchText(t));
  const assetIdStr = String(entry.assetId);

  const tokens = q.split(/\s+/).filter(Boolean);
  for (const tok of tokens) {
    const tokId = extractQueryAssetId(tok);
    const matchesTok =
      (tokId !== null && entry.assetId === tokId) ||
      nameLower.includes(tok) ||
      descLower.includes(tok) ||
      creatorLower.includes(tok) ||
      subLower.includes(tok) ||
      typeLower.includes(tok) ||
      assetIdStr.includes(tok) ||
      tagsLower.some((t) => t.includes(tok));
    if (!matchesTok) return 0;
  }

  let score = 10;
  if (nameLower === q) {
    score += 500;
  } else if (nameLower.startsWith(q)) {
    score += 300;
  } else if (hasWordBoundaryMatch(nameLower, q)) {
    score += 200;
  } else if (nameLower.includes(q)) {
    score += 120;
  }

  for (const tok of tokens) {
    if (nameLower.startsWith(tok)) score += 60;
    else if (hasWordBoundaryMatch(nameLower, tok)) score += 40;
    else if (nameLower.includes(tok)) score += 25;
    if (tagsLower.some((t) => t === tok)) score += 35;
    else if (tagsLower.some((t) => t.includes(tok))) score += 18;
    if (creatorLower === tok) score += 30;
    else if (creatorLower.includes(tok)) score += 15;
    if (descLower.includes(tok)) score += 8;
  }

  if (entry.isEndorsed) score += 15;
  if (entry.creatorVerified || entry.isVerifiedCreator) score += 10;
  return score;
}

/**
 * Search, filter (category, subcategory, verified creators, creator name/id, free-only,
 * duration range, tags), and sort Toolbox items matching Studio 0.751 behavior.
 */
export function filterAndSortToolboxCatalog(
  entries: readonly ToolboxCatalogEntry[],
  opts: ToolboxFilterOptions = {},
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

  const creatorQuery = normalizeSearchText((opts.creatorFilter || '').trim().replace(/^@+/, ''));
  const creatorQueryId = /^\d+$/.test(creatorQuery) ? Number(creatorQuery) : null;
  const creatorTypeNorm = opts.creatorType ? opts.creatorType.trim().toLowerCase() : '';
  const requiredTags = (opts.tags || [])
    .map((t) => normalizeSearchText(t.trim()))
    .filter(Boolean);
  const excludedIds =
    opts.excludeAssetIds && opts.excludeAssetIds.length > 0
      ? new Set<number>(opts.excludeAssetIds.map((id) => Math.trunc(id)).filter((id) => id > 0))
      : null;
  const allowedTypeIds =
    opts.assetTypeIds && opts.assetTypeIds.length > 0
      ? new Set<number>(opts.assetTypeIds.map((id) => Math.trunc(id)).filter((id) => id > 0))
      : null;

  const scored: Array<{ entry: ToolboxCatalogEntry; score: number }> = [];

  for (const it of entries) {
    if (excludedIds && excludedIds.has(it.assetId)) continue;
    if (allowedTypeIds && !allowedTypeIds.has(it.assetTypeId)) continue;
    if (opts.category && it.category !== opts.category) continue;
    if (opts.verifiedOnly && !(it.creatorVerified || it.isVerifiedCreator)) continue;
    if (opts.endorsedOnly && !it.isEndorsed) continue;
    if (creatorTypeNorm && it.creatorType.toLowerCase() !== creatorTypeNorm) continue;
    if (opts.freeOnly && (it.isOffSale || isPaidEntry(it))) continue;

    if (creatorQuery) {
      const idMatch = creatorQueryId !== null && it.creatorId === creatorQueryId;
      const nameMatch = normalizeSearchText(it.creatorName).includes(creatorQuery);
      if (!idMatch && !nameMatch) continue;
    }

    if (typeof opts.minDurationSeconds === 'number' && Number.isFinite(opts.minDurationSeconds)) {
      if (it.durationSeconds === undefined || it.durationSeconds < opts.minDurationSeconds) continue;
    }
    if (typeof opts.maxDurationSeconds === 'number' && Number.isFinite(opts.maxDurationSeconds)) {
      if (it.durationSeconds === undefined || it.durationSeconds > opts.maxDurationSeconds) continue;
    }

    if (requiredTags.length > 0) {
      const itemTags = (it.tags || []).map((t) => normalizeSearchText(t));
      if (!requiredTags.every((rt) => itemTags.includes(rt))) continue;
    }

    if (subTokens.length > 0) {
      const hay = normalizeSearchText(`${it.name} ${it.description} ${it.subcategory || ''} ${(it.tags || []).join(' ')}`);
      if (!subTokens.some((tok) => hay.includes(tok))) continue;
    }

    const score = q ? scoreToolboxSearchMatch(it, q) : 1;
    if (score <= 0) continue;
    scored.push({ entry: it, score });
  }

  const sort = opts.sort || 'relevance';
  const dir = opts.sortDirection === 'asc' ? -1 : 1;
  if (sort === 'trending') {
    scored.sort(
      (a, b) =>
        dir * (trendingScore(b.entry) - trendingScore(a.entry)) ||
        dir * (b.entry.voteUp - a.entry.voteUp) ||
        dir * (b.entry.assetId - a.entry.assetId),
    );
  } else if (sort === 'popular') {
    scored.sort((a, b) => dir * (b.entry.voteUp - a.entry.voteUp) || dir * (b.entry.assetId - a.entry.assetId));
  } else if (sort === 'votes') {
    scored.sort(
      (a, b) =>
        dir * (b.entry.voteUp - b.entry.voteDown - (a.entry.voteUp - a.entry.voteDown)) ||
        dir * (b.entry.voteUp - a.entry.voteUp) ||
        dir * (b.entry.assetId - a.entry.assetId),
    );
  } else if (sort === 'newest') {
    scored.sort((a, b) => {
      const tsDiff = entryTimestampMs(b.entry) - entryTimestampMs(a.entry);
      if (tsDiff !== 0) return dir * tsDiff;
      return dir * (b.entry.assetId - a.entry.assetId);
    });
  } else if (q) {
    scored.sort(
      (a, b) =>
        b.score - a.score ||
        b.entry.voteUp - b.entry.voteDown - (a.entry.voteUp - a.entry.voteDown) ||
        b.entry.voteUp - a.entry.voteUp ||
        b.entry.assetId - a.entry.assetId,
    );
  }

  return scored.map((s) => s.entry);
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
  let activePreCleanup: (() => void) | null = null;
  let suppressClickTimer: number | null = null;
  let destroyed = false;

  const clearPreDrag = () => {
    if (activePreCleanup) {
      const fn = activePreCleanup;
      activePreCleanup = null;
      fn();
    }
  };

  const clearHighlights = () => {
    opts.viewportEl.classList.remove('is-tb-drop-target');
    if (activeDrag?.highlightedRow) {
      activeDrag.highlightedRow.classList.remove('is-drop-target');
      activeDrag.highlightedRow = null;
    }
  };

  const finishCleanup = () => {
    clearPreDrag();
    if (!activeDrag) return;
    const drag = activeDrag;
    activeDrag = null;
    clearHighlights();
    opts.viewportEl.classList.remove('is-tb-drop-target');
    drag.cleanupListeners();
    drag.ghostEl.remove();
  };

  const cancel = () => {
    clearPreDrag();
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

    const isCardUnavailable = () =>
      cardEl.classList.contains('is-unavailable') || cardEl.getAttribute('aria-disabled') === 'true';

    const onPointerDown = (ev: PointerEvent) => {
      if (destroyed || ev.button !== 0 || ev.isPrimary === false || isCardUnavailable()) return;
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
          if (suppressClickTimer !== null) {
            window.clearTimeout(suppressClickTimer);
          }
          suppressClickTimer = window.setTimeout(() => {
            suppressClickTimer = null;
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
        clearPreDrag();
      };

      clearPreDrag();
      activePreCleanup = () => {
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
      if (!opts.onClickInsert || isCardUnavailable()) return;
      const entry = opts.registry.resolveFromElement(cardEl);
      if (entry) opts.onClickInsert(entry);
    };

    const onCardKeyDown = (ev: KeyboardEvent) => {
      if (destroyed || ev.isComposing || ev.keyCode === 229 || isCardUnavailable()) return;
      if (ev.key !== 'Enter' && ev.key !== ' ') return;
      if (!opts.onClickInsert) return;
      const entry = opts.registry.resolveFromElement(cardEl);
      if (!entry) return;
      ev.preventDefault();
      opts.onClickInsert(entry);
    };

    cardEl.addEventListener('dragstart', onNativeDragStart);
    cardEl.addEventListener('pointerdown', onPointerDown);
    cardEl.addEventListener('click', onClick);
    cardEl.addEventListener('keydown', onCardKeyDown);

    return () => {
      if (activeDrag && activeDrag.entry.catalogId === cardEl.dataset.tbCatalogId) {
        cancel();
      } else {
        clearPreDrag();
      }
      cardEl.removeEventListener('dragstart', onNativeDragStart);
      cardEl.removeEventListener('pointerdown', onPointerDown);
      cardEl.removeEventListener('click', onClick);
      cardEl.removeEventListener('keydown', onCardKeyDown);
    };
  };

  return {
    bindCard,
    cancel,
    isDragging: () => activeDrag !== null,
    destroy: () => {
      destroyed = true;
      if (suppressClickTimer !== null) {
        window.clearTimeout(suppressClickTimer);
        suppressClickTimer = null;
      }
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
  let activePreCleanup: (() => void) | null = null;

  const clearPreDrag = () => {
    if (activePreCleanup) {
      const fn = activePreCleanup;
      activePreCleanup = null;
      fn();
    }
  };

  const stop = () => {
    clearPreDrag();
    if (!active) return;
    const cur = active;
    active = null;
    if (cur.highlightedRow) cur.highlightedRow.classList.remove('is-drop-target');
    opts.viewportEl.classList.remove('is-tb-drop-target');
    cur.cleanup();
    cur.ghost.remove();
  };

  const cancel = () => {
    clearPreDrag();
    if (!active) return;
    const id = active.id;
    stop();
    opts.onCancel?.(id);
  };

  const beginPointerDown = (ev: PointerEvent): boolean => {
    if (ev.button !== 0 || ev.isPrimary === false) return false;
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
      clearPreDrag();
    };

    clearPreDrag();
    activePreCleanup = () => {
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
    opts.anchorEl.setAttribute('aria-expanded', 'false');
    document.removeEventListener('mousedown', onOutsideMouseDown, true);
    document.removeEventListener('keydown', onKeyDown, true);
    window.removeEventListener('blur', close);
    window.removeEventListener('resize', close);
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
      item.setAttribute('aria-posinset', String(i + 1));
      item.setAttribute('aria-setsize', String(cat.subcategories.length));
      const isSelected = cat.id === opts.activeCategory && (opts.activeSubcategory || 'all') === sc.id;
      if (isSelected) {
        item.classList.add('is-selected');
        item.setAttribute('aria-current', 'true');
      }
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
    btn.setAttribute('aria-posinset', String(idx + 1));
    btn.setAttribute('aria-setsize', String(TOOLBOX_CATEGORY_TREE.length));
    btn.setAttribute('aria-haspopup', 'menu');
    btn.setAttribute('aria-expanded', 'false');
    if (cat.id === opts.activeCategory) {
      btn.classList.add('is-selected');
      btn.setAttribute('aria-current', 'true');
    }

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
  opts.anchorEl.setAttribute('aria-expanded', 'true');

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
    if (ev.isComposing || ev.keyCode === 229) return;
    if (ev.key === 'Tab') {
      close();
      return;
    }
    if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      close();
      opts.anchorEl.focus();
      return;
    }
    if (ev.key === 'Home') {
      ev.preventDefault();
      ev.stopPropagation();
      if (submenuEl && subButtons.length > 0) {
        highlightSub(0);
      } else {
        highlightCat(0);
      }
      return;
    }
    if (ev.key === 'End') {
      ev.preventDefault();
      ev.stopPropagation();
      if (submenuEl && subButtons.length > 0) {
        highlightSub(subButtons.length - 1);
      } else {
        highlightCat(catButtons.length - 1);
      }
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
      return;
    }
    if (ev.key.length === 1 && !ev.ctrlKey && !ev.metaKey && !ev.altKey) {
      const ch = ev.key.toLowerCase();
      if (submenuEl && subButtons.length > 0) {
        const start = activeSubIdx >= 0 ? activeSubIdx + 1 : 0;
        for (let step = 0; step < subButtons.length; step++) {
          const idx = (start + step) % subButtons.length;
          if ((subButtons[idx].textContent || '').trim().toLowerCase().startsWith(ch)) {
            ev.preventDefault();
            ev.stopPropagation();
            highlightSub(idx);
            return;
          }
        }
      } else {
        const start = (activeCatIdx + 1) % TOOLBOX_CATEGORY_TREE.length;
        for (let step = 0; step < TOOLBOX_CATEGORY_TREE.length; step++) {
          const idx = (start + step) % TOOLBOX_CATEGORY_TREE.length;
          if (TOOLBOX_CATEGORY_TREE[idx].label.toLowerCase().startsWith(ch)) {
            ev.preventDefault();
            ev.stopPropagation();
            highlightCat(idx);
            return;
          }
        }
      }
    }
  };

  document.addEventListener('mousedown', onOutsideMouseDown, true);
  document.addEventListener('keydown', onKeyDown, true);
  window.addEventListener('blur', close);
  window.addEventListener('resize', close);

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
  const fiat = entry.fiatProduct;
  if (fiat && fiat.purchasable && fiat.amount !== undefined && fiat.amount > 0) {
    const code = (fiat.price?.currencyCode || 'USD').toUpperCase();
    if (code === 'USD') return `$${fiat.amount.toFixed(2)}`;
    if (code === 'EUR') return `€${fiat.amount.toFixed(2)}`;
    if (code === 'GBP') return `£${fiat.amount.toFixed(2)}`;
    if (code === 'JPY') return `¥${Math.round(fiat.amount).toLocaleString()}`;
    return `${code} ${fiat.amount.toFixed(2)}`;
  }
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
  let dismissListenersAttached = false;
  let destroyed = false;

  const onDismissKey = (ev: KeyboardEvent) => {
    if (ev.key === 'Escape') hideNow();
  };

  const detachDismissListeners = () => {
    if (!dismissListenersAttached) return;
    dismissListenersAttached = false;
    window.removeEventListener('scroll', hideNow, true);
    window.removeEventListener('resize', hideNow);
    window.removeEventListener('blur', hideNow);
    document.removeEventListener('keydown', onDismissKey, true);
  };

  const attachDismissListeners = () => {
    if (dismissListenersAttached) return;
    dismissListenersAttached = true;
    window.addEventListener('scroll', hideNow, true);
    window.addEventListener('resize', hideNow);
    window.addEventListener('blur', hideNow);
    document.addEventListener('keydown', onDismissKey, true);
  };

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
    detachDismissListeners();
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
    if (destroyed || !anchorEl.isConnected) return;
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
    const badges = [
      entry.creatorVerified || entry.isVerifiedCreator ? 'Verified' : '',
      entry.isEndorsed ? 'Endorsed' : '',
    ].filter(Boolean);
    const badgeSuffix = badges.length > 0 ? ` (${badges.join(', ')})` : '';
    creatorEl.textContent = `By ${entry.creatorName}${badgeSuffix} | #${entry.assetId}`;
    el.appendChild(creatorEl);

    const costEl = document.createElement('div');
    costEl.className = unavailable ? 'st-tb-tooltip-cost is-unavailable' : 'st-tb-tooltip-cost';
    costEl.textContent = unavailable ? 'Not available: asset cannot be loaded' : `Cost: ${costLabel}`;
    el.appendChild(costEl);

    const durationLabel = formatDurationSeconds(entry.durationSeconds);
    if (durationLabel) {
      const durEl = document.createElement('div');
      durEl.className = 'st-tb-hover-preview-meta';
      durEl.textContent = `Duration: ${durationLabel}`;
      el.appendChild(durEl);
    }

    if (entry.tags && entry.tags.length > 0) {
      const tagsEl = document.createElement('div');
      tagsEl.className = 'st-tb-hover-preview-meta';
      tagsEl.textContent = `Tags: ${entry.tags.slice(0, 4).join(', ')}`;
      el.appendChild(tagsEl);
    }

    if (entry.description.trim()) {
      const descEl = document.createElement('div');
      descEl.className = 'st-tb-hover-preview-desc';
      descEl.textContent = entry.description.trim();
      el.appendChild(descEl);
    }

    const pct = getVoteApprovalPercent(entry);
    if (pct !== null) {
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
    attachDismissListeners();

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
  card.setAttribute(
    'aria-label',
    `${entry.name} by ${entry.creatorName}${opts.unavailable ? ' (Unavailable)' : ''}`,
  );
  if (opts.unavailable) {
    card.setAttribute('aria-disabled', 'true');
  }
  card.tabIndex = 0;
  card.draggable = !opts.unavailable;
  // Strictly keyed by stable catalogId & assetId, NEVER list index (data-tb-idx).
  card.dataset.tbCatalogId = entry.catalogId;
  card.dataset.tbAssetId = String(entry.assetId);
  card.dataset.tbAssetTypeId = String(entry.assetTypeId);
  card.dataset.tbCategory = entry.category;

  const thumbWrap = document.createElement('div');
  thumbWrap.className = 'st-tb-thumb-wrap';
  const img = document.createElement('img');
  const fallbackSrc =
    opts.fallbackSrc || CATEGORY_FALLBACK_ICON[entry.category] || '/studio-icons/ribbon_toolbox_32.png';
  img.src = opts.thumbSrc || fallbackSrc;
  img.alt = '';
  img.draggable = false;
  if (opts.isFallback || !opts.thumbSrc) {
    img.classList.add('is-fallback');
  } else {
    let fellBack = false;
    img.addEventListener('error', () => {
      if (fellBack || img.src.endsWith(fallbackSrc)) return;
      fellBack = true;
      img.src = fallbackSrc;
      img.classList.add('is-fallback');
    });
  }
  thumbWrap.appendChild(img);

  if (entry.isEndorsed) {
    const endorsed = document.createElement('span');
    endorsed.className = 'st-tb-endorsed';
    endorsed.title = 'Roblox Endorsed';
    thumbWrap.appendChild(endorsed);
  }

  const durationText = formatDurationSeconds(entry.durationSeconds);
  if (durationText) {
    const durBadge = document.createElement('span');
    durBadge.className = 'st-tb-duration-badge';
    durBadge.textContent = durationText;
    thumbWrap.appendChild(durBadge);
  }

  if (!opts.unavailable && !entry.isOffSale && isPaidEntry(entry)) {
    const priceBadge = document.createElement('span');
    priceBadge.className = 'st-tb-price-badge';
    priceBadge.textContent = formatToolboxCost(entry, false);
    thumbWrap.appendChild(priceBadge);
  }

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
  if (entry.creatorVerified || entry.isVerifiedCreator) {
    const badge = document.createElement('span');
    badge.className = 'st-tb-verified';
    badge.title = 'Verified Creator';
    creatorRow.appendChild(badge);
  }

  metaWrap.append(titleEl, creatorRow);
  card.append(thumbWrap, metaWrap);
  return card;
}
