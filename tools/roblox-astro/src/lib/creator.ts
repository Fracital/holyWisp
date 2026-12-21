import { apiFetch, RccApi } from './api';
import type { RccPlaceEntry } from './api';

export type AvatarAssetType = 'shirt' | 'tshirt' | 'pants' | 'accessory';
export type DevAssetType = 'decal' | 'audio' | 'model' | 'mesh';
export type CreatorAssetType = AvatarAssetType | DevAssetType;

export interface CreatorSummary {
  experienceCount: number;
  totalVisits: number;
  totalFavorites: number;
  totalUpvotes: number;
  assetCount: number;
  avatarItemCount: number;
  devItemCount: number;
  totalSales: number;
  totalRobuxEarned: number;
  balanceUnits: number;
}

export interface CreatorExperience {
  placeId: number;
  slug: string;
  title: string;
  description: string;
  thumbnail: string;
  genre: string;
  maxPlayers: number;
  isPublic: boolean;
  privateServerPrice: number;
  visits: number;
  activePlayers: number;
  upvotes: number;
  downvotes: number;
  favoritesCount: number;
  placeFile: string;
  updatedAt: string;
  createdAt: string;
}

export interface CreatorAsset {
  assetId: number;
  creatorAccountId: number;
  creatorUsername: string;
  name: string;
  description: string;
  assetType: string;
  category: 'avatar' | 'dev';
  mimeType: string;
  fileUrl: string;
  fileSize: number;
  onSale: boolean;
  priceUnits: number;
  listingId: number | null;
  salesCount: number;
  robuxEarned: number;
  status: string;
  createdAt: string;
  updatedAt: string;
}

export interface CreatorSaleRow {
  id: string;
  createdAt: string;
  itemName: string;
  itemType: string;
  priceUnits: number;
  robuxEarned: number;
  unitsSold: number;
  buyer?: string;
}

export interface CreatorPass {
  id: number;
  placeId: number;
  name: string;
  description: string;
  priceUnits: number;
  isForSale: boolean;
  iconUrl: string;
  salesCount: number;
  robuxEarned: number;
  createdAt: string;
}

export interface CreatorDevProduct {
  id: number;
  placeId: number;
  name: string;
  description: string;
  priceUnits: number;
  isForSale: boolean;
  iconUrl: string;
  salesCount: number;
  robuxEarned: number;
  createdAt: string;
}

export interface CreatorBadge {
  id: number;
  placeId: number;
  name: string;
  description: string;
  enabled: boolean;
  iconUrl: string;
  awardedCount: number;
  createdAt: string;
}

export interface CreatorDashboardData {
  authenticated: boolean;
  isGuest: boolean;
  accountId: number;
  username: string;
  summary: CreatorSummary;
  experiences: CreatorExperience[];
  assets: CreatorAsset[];
  recentSales: CreatorSaleRow[];
}

const AVATAR_TYPES = new Set([
  'shirt',
  'tshirt',
  't-shirt',
  't_shirt',
  'pants',
  'accessory',
  'hat',
  'face',
  'gear',
  'bundle',
]);

export function isAvatarAssetType(t: string): boolean {
  return AVATAR_TYPES.has((t || '').trim().toLowerCase());
}

export function assetTypeLabel(t: string): string {
  const k = (t || '').trim().toLowerCase();
  switch (k) {
    case 'shirt':
      return 'Classic Shirt';
    case 'tshirt':
    case 't-shirt':
    case 't_shirt':
      return 'Classic T-Shirt';
    case 'pants':
      return 'Classic Pants';
    case 'accessory':
    case 'hat':
      return 'Accessory';
    case 'decal':
      return 'Decal';
    case 'audio':
      return 'Audio';
    case 'model':
      return 'Model';
    case 'mesh':
      return 'Mesh';
    default:
      return t ? t.charAt(0).toUpperCase() + t.slice(1) : 'Asset';
  }
}

export function normalizeExperience(raw: Record<string, unknown>): CreatorExperience {
  const placeId = Number(raw.placeId ?? raw.place_id ?? raw.id ?? 0);
  const isPub =
    typeof raw.public === 'boolean'
      ? raw.public
      : typeof raw.isPublic === 'boolean'
        ? raw.isPublic
        : typeof raw.isPublished === 'boolean'
          ? raw.isPublished
          : true;
  return {
    placeId,
    slug: String(raw.slug ?? ''),
    title: String(raw.title ?? raw.name ?? `Experience #${placeId}`),
    description: String(raw.description ?? ''),
    thumbnail: String(raw.thumbnailUrl ?? raw.thumbnail ?? raw.iconUrl ?? ''),
    genre: String(raw.genre ?? 'all'),
    maxPlayers: Number(raw.maxPlayers ?? raw.max_players ?? 12) || 12,
    isPublic: isPub,
    privateServerPrice: Number(raw.privateServerPrice ?? raw.private_server_price ?? 0) || 0,
    visits: Number(raw.visits ?? 0) || 0,
    activePlayers: Number(raw.activePlayers ?? raw.active_players ?? raw.playing ?? 0) || 0,
    upvotes: Number(raw.upvotes ?? 0) || 0,
    downvotes: Number(raw.downvotes ?? 0) || 0,
    favoritesCount: Number(raw.favoritesCount ?? raw.favorites_count ?? 0) || 0,
    placeFile: String(raw.placeFile ?? raw.place_file ?? 'baseplate'),
    updatedAt: String(raw.updatedAt ?? raw.updated_at ?? ''),
    createdAt: String(raw.createdAt ?? raw.created_at ?? ''),
  };
}

export function normalizeAsset(raw: Record<string, unknown>): CreatorAsset {
  const assetId = Number(raw.assetId ?? raw.id ?? raw.asset_id ?? 0);
  const assetType = String(raw.assetType ?? raw.asset_type ?? raw.itemType ?? raw.type ?? 'decal').toLowerCase();
  const catRaw = String(raw.category ?? '').toLowerCase();
  const category: 'avatar' | 'dev' =
    catRaw === 'avatar' || catRaw === 'clothing' || catRaw === 'accessories' || isAvatarAssetType(assetType)
      ? 'avatar'
      : 'dev';
  const listingRaw = raw.listingId ?? raw.listing_id;
  const listingId = listingRaw !== undefined && listingRaw !== null && Number(listingRaw) > 0 ? Number(listingRaw) : null;
  return {
    assetId,
    creatorAccountId: Number(raw.creatorAccountId ?? raw.creator_account_id ?? 0) || 0,
    creatorUsername: String(raw.creatorUsername ?? raw.creator_username ?? ''),
    name: String(raw.name ?? raw.title ?? `Asset #${assetId}`),
    description: String(raw.description ?? ''),
    assetType,
    category,
    mimeType: String(raw.mimeType ?? raw.mime_type ?? raw.contentType ?? ''),
    fileUrl: String(raw.fileUrl ?? raw.file_url ?? raw.assetUrl ?? raw.url ?? ''),
    fileSize: Number(raw.fileSize ?? raw.file_size ?? raw.sizeBytes ?? raw.size ?? 0) || 0,
    onSale: Boolean(raw.onSale ?? raw.on_sale ?? false),
    priceUnits: Number(raw.priceUnits ?? raw.price_units ?? raw.price ?? 0) || 0,
    listingId,
    salesCount: Number(raw.salesCount ?? raw.sales_count ?? raw.sales ?? 0) || 0,
    robuxEarned: Number(raw.robuxEarned ?? raw.robux_earned ?? raw.revenue ?? 0) || 0,
    status: String(raw.status ?? 'active'),
    createdAt: String(raw.createdAt ?? raw.created_at ?? ''),
    updatedAt: String(raw.updatedAt ?? raw.updated_at ?? ''),
  };
}

export function normalizePass(raw: Record<string, unknown>, fallbackPlaceId = 0): CreatorPass {
  return {
    id: Number(raw.passId ?? raw.id ?? raw.productId ?? 0),
    placeId: Number(raw.placeId ?? raw.place_id ?? fallbackPlaceId) || fallbackPlaceId,
    name: String(raw.name ?? raw.title ?? 'Game Pass'),
    description: String(raw.description ?? ''),
    priceUnits: Number(raw.priceUnits ?? raw.price ?? 0) || 0,
    isForSale: raw.isForSale !== undefined ? Boolean(raw.isForSale) : raw.onSale !== undefined ? Boolean(raw.onSale) : true,
    iconUrl: String(raw.iconUrl ?? raw.thumbnail ?? ''),
    salesCount: Number(raw.salesCount ?? raw.sales ?? 0) || 0,
    robuxEarned: Number(raw.robuxEarned ?? 0) || 0,
    createdAt: String(raw.createdAt ?? raw.created_at ?? ''),
  };
}

export function normalizeDevProduct(raw: Record<string, unknown>, fallbackPlaceId = 0): CreatorDevProduct {
  return {
    id: Number(raw.productId ?? raw.devProductId ?? raw.id ?? 0),
    placeId: Number(raw.placeId ?? raw.place_id ?? fallbackPlaceId) || fallbackPlaceId,
    name: String(raw.name ?? raw.title ?? 'Developer Product'),
    description: String(raw.description ?? ''),
    priceUnits: Number(raw.priceUnits ?? raw.price ?? 0) || 0,
    isForSale: raw.isForSale !== undefined ? Boolean(raw.isForSale) : raw.onSale !== undefined ? Boolean(raw.onSale) : true,
    iconUrl: String(raw.iconUrl ?? raw.thumbnail ?? ''),
    salesCount: Number(raw.salesCount ?? raw.sales ?? 0) || 0,
    robuxEarned: Number(raw.robuxEarned ?? 0) || 0,
    createdAt: String(raw.createdAt ?? raw.created_at ?? ''),
  };
}

export function normalizeBadge(raw: Record<string, unknown>, fallbackPlaceId = 0): CreatorBadge {
  const stats = raw.statistics && typeof raw.statistics === 'object' ? (raw.statistics as Record<string, unknown>) : null;
  return {
    id: Number(raw.badgeId ?? raw.id ?? 0),
    placeId: Number(raw.placeId ?? raw.place_id ?? fallbackPlaceId) || fallbackPlaceId,
    name: String(raw.name ?? raw.title ?? 'Badge'),
    description: String(raw.description ?? ''),
    enabled: raw.enabled !== undefined ? Boolean(raw.enabled) : true,
    iconUrl: String(raw.iconUrl ?? raw.thumbnail ?? ''),
    awardedCount: Number(raw.awardedCount ?? stats?.awardedCount ?? 0) || 0,
    createdAt: String(raw.createdAt ?? raw.created_at ?? ''),
  };
}

export function normalizeDashboard(raw: Record<string, unknown>): CreatorDashboardData {
  const expList = Array.isArray(raw.experiences)
    ? raw.experiences
    : Array.isArray(raw.places)
      ? raw.places
      : [];
  const assetList = Array.isArray(raw.assets)
    ? raw.assets
    : Array.isArray(raw.items)
      ? raw.items
      : [];
  const salesList = Array.isArray(raw.recentSales)
    ? raw.recentSales
    : Array.isArray(raw.sales)
      ? raw.sales
      : [];

  const experiences = expList
    .filter((x): x is Record<string, unknown> => Boolean(x && typeof x === 'object'))
    .map(normalizeExperience);
  const assets = assetList
    .filter((x): x is Record<string, unknown> => Boolean(x && typeof x === 'object'))
    .map(normalizeAsset);

  const recentSales: CreatorSaleRow[] = salesList
    .filter((x): x is Record<string, unknown> => Boolean(x && typeof x === 'object'))
    .map((s, idx) => ({
      id: String(s.id ?? s.tradeId ?? s.saleId ?? s.ledgerId ?? idx + 1),
      createdAt: String(s.createdAt ?? s.created_at ?? s.date ?? ''),
      itemName: String(s.itemName ?? s.title ?? s.name ?? 'Item'),
      itemType: String(s.itemType ?? s.assetType ?? s.type ?? 'asset'),
      priceUnits: Number(s.priceUnits ?? s.price ?? 0) || 0,
      robuxEarned: Number(s.robuxEarned ?? s.deltaUnits ?? s.amount ?? s.priceUnits ?? 0) || 0,
      unitsSold: Number(s.unitsSold ?? s.quantity ?? 1) || 1,
      buyer: s.buyerUsername ? String(s.buyerUsername) : s.buyer ? String(s.buyer) : undefined,
    }));

  const sumObj = (raw.summary && typeof raw.summary === 'object' ? raw.summary : raw) as Record<string, unknown>;

  const computedVisits = experiences.reduce((acc, e) => acc + e.visits, 0);
  const computedFavs = experiences.reduce((acc, e) => acc + e.favoritesCount, 0);
  const computedUpvotes = experiences.reduce((acc, e) => acc + e.upvotes, 0);
  const computedAvatar = assets.filter((a) => a.category === 'avatar').length;
  const computedDev = assets.filter((a) => a.category === 'dev').length;
  const computedSales = assets.reduce((acc, a) => acc + a.salesCount, 0) || recentSales.reduce((acc, s) => acc + s.unitsSold, 0);
  const computedRobux = assets.reduce((acc, a) => acc + a.robuxEarned, 0) || recentSales.reduce((acc, s) => acc + s.robuxEarned, 0);

  const summary: CreatorSummary = {
    experienceCount: Number(sumObj.experienceCount ?? sumObj.experiencesCount ?? experiences.length) || experiences.length,
    totalVisits: Number(sumObj.totalVisits ?? computedVisits) || computedVisits,
    totalFavorites: Number(sumObj.totalFavorites ?? computedFavs) || computedFavs,
    totalUpvotes: Number(sumObj.totalUpvotes ?? computedUpvotes) || computedUpvotes,
    assetCount: Number(sumObj.assetCount ?? sumObj.assetsCount ?? assets.length) || assets.length,
    avatarItemCount: Number(sumObj.avatarItemCount ?? computedAvatar) || computedAvatar,
    devItemCount: Number(sumObj.devItemCount ?? computedDev) || computedDev,
    totalSales: Number(sumObj.totalSales ?? computedSales) || computedSales,
    totalRobuxEarned: Number(sumObj.totalRobuxEarned ?? sumObj.robuxEarned ?? computedRobux) || computedRobux,
    balanceUnits: Number(sumObj.balanceUnits ?? 0) || 0,
  };

  return {
    authenticated: Boolean(raw.authenticated),
    isGuest: Boolean(raw.isGuest),
    accountId: Number(raw.accountId ?? 0) || 0,
    username: String(raw.username ?? ''),
    summary,
    experiences,
    assets,
    recentSales,
  };
}

export function formatBytes(n?: number): string {
  if (typeof n !== 'number' || !Number.isFinite(n) || n <= 0) return '0 B';
  if (n >= 1024 * 1024) return `${(n / (1024 * 1024)).toFixed(1)} MB`;
  if (n >= 1024) return `${Math.round(n / 1024)} KB`;
  return `${Math.round(n)} B`;
}

export function formatDateShort(raw?: string): string {
  if (!raw) return '—';
  const d = new Date(raw);
  if (Number.isNaN(d.getTime())) return raw.slice(0, 16);
  return d.toLocaleDateString(undefined, { month: 'short', day: 'numeric', year: 'numeric' });
}

export const CreatorApi = {
  async dashboard(): Promise<CreatorDashboardData> {
    const raw = await apiFetch<Record<string, unknown>>('/roblox/creator/dashboard');
    return normalizeDashboard(raw);
  },

  async listAssets(params?: { type?: string; category?: 'avatar' | 'dev'; all?: boolean }): Promise<CreatorAsset[]> {
    const qs = new URLSearchParams();
    if (params?.type) qs.set('type', params.type);
    if (params?.category) qs.set('category', params.category);
    if (params?.all) qs.set('all', '1');
    const q = qs.toString();
    const raw = await apiFetch<Record<string, unknown>>(`/roblox/creator/assets${q ? `?${q}` : ''}`);
    const list = Array.isArray(raw.assets) ? raw.assets : Array.isArray(raw.data) ? raw.data : Array.isArray(raw) ? raw : [];
    return list
      .filter((x): x is Record<string, unknown> => Boolean(x && typeof x === 'object'))
      .map(normalizeAsset);
  },

  async createAsset(payload: {
    name: string;
    description: string;
    assetType: CreatorAssetType;
    onSale: boolean;
    priceUnits: number;
    file: File;
  }): Promise<CreatorAsset> {
    const fd = new FormData();
    fd.append('name', payload.name);
    fd.append('description', payload.description);
    fd.append('assetType', payload.assetType);
    fd.append('onSale', payload.onSale ? 'true' : 'false');
    fd.append('priceUnits', String(payload.onSale ? Math.max(0, Math.round(payload.priceUnits)) : 0));
    fd.append('file', payload.file, payload.file.name);

    const raw = await apiFetch<Record<string, unknown>>('/roblox/creator/assets', {
      method: 'POST',
      body: fd,
    });
    const inner = (raw.asset && typeof raw.asset === 'object' ? raw.asset : raw) as Record<string, unknown>;
    return normalizeAsset(inner);
  },

  async updateAsset(
    id: number,
    payload: {
      name?: string;
      description?: string;
      onSale?: boolean;
      priceUnits?: number;
      status?: string;
    },
  ): Promise<CreatorAsset> {
    const raw = await apiFetch<Record<string, unknown>>(
      `/roblox/creator/assets/${encodeURIComponent(String(id))}`,
      {
        method: 'PATCH',
        body: JSON.stringify(payload),
      },
    );
    const inner = (raw.asset && typeof raw.asset === 'object' ? raw.asset : raw) as Record<string, unknown>;
    return normalizeAsset(inner);
  },

  async createExperience(payload: {
    title: string;
    placeId?: number;
    slug?: string;
    description: string;
    genre: string;
    maxPlayers: number;
    isPublic: boolean;
    privateServerPrice: number;
    placeFile?: string;
    thumbnailUrl?: string;
  }): Promise<CreatorExperience> {
    const body: Record<string, unknown> = {
      title: payload.title,
      description: payload.description,
      genre: payload.genre,
      maxPlayers: payload.maxPlayers,
      isPublished: payload.isPublic,
      public: payload.isPublic,
      privateServerPrice: payload.privateServerPrice,
      placeFile: payload.placeFile || 'baseplate',
    };
    if (payload.placeId && payload.placeId > 0) body.placeId = payload.placeId;
    if (payload.slug) body.slug = payload.slug;
    if (payload.thumbnailUrl) body.thumbnailUrl = payload.thumbnailUrl;

    const raw = await apiFetch<Record<string, unknown>>('/roblox/creator/experiences', {
      method: 'POST',
      body: JSON.stringify(body),
    });
    const inner = (raw.experience && typeof raw.experience === 'object' ? raw.experience : raw) as Record<string, unknown>;
    return normalizeExperience(inner);
  },

  async updateExperience(
    placeId: number,
    payload: {
      title?: string;
      description?: string;
      genre?: string;
      maxPlayers?: number;
      isPublic?: boolean;
      privateServerPrice?: number;
      placeFile?: string;
      thumbnailUrl?: string;
    },
  ): Promise<CreatorExperience> {
    const body: Record<string, unknown> = {};
    if (payload.title !== undefined) body.title = payload.title;
    if (payload.description !== undefined) body.description = payload.description;
    if (payload.genre !== undefined) body.genre = payload.genre;
    if (payload.maxPlayers !== undefined) body.maxPlayers = payload.maxPlayers;
    if (payload.isPublic !== undefined) {
      body.public = payload.isPublic;
      body.isPublished = payload.isPublic;
    }
    if (payload.privateServerPrice !== undefined) body.privateServerPrice = payload.privateServerPrice;
    if (payload.placeFile !== undefined) body.placeFile = payload.placeFile;
    if (payload.thumbnailUrl !== undefined) body.thumbnailUrl = payload.thumbnailUrl;

    const raw = await apiFetch<Record<string, unknown>>(
      `/roblox/creator/experiences/${encodeURIComponent(String(placeId))}`,
      {
        method: 'PATCH',
        body: JSON.stringify(body),
      },
    );
    const inner = (raw.experience && typeof raw.experience === 'object' ? raw.experience : raw) as Record<string, unknown>;
    return normalizeExperience(inner);
  },

  async uploadExperienceFiles(
    placeId: number,
    files: { placeFile?: File | null; thumbnail?: File | null },
  ): Promise<{ experience: CreatorExperience; placeFile?: string; thumbnailUrl?: string }> {
    const fd = new FormData();
    if (files.placeFile) {
      fd.append('place', files.placeFile, files.placeFile.name);
    }
    if (files.thumbnail) {
      fd.append('thumbnail', files.thumbnail, files.thumbnail.name);
    }
    const raw = await apiFetch<Record<string, unknown>>(
      `/roblox/creator/experiences/${encodeURIComponent(String(placeId))}/upload`,
      {
        method: 'POST',
        body: fd,
      },
    );
    const inner = (raw.experience && typeof raw.experience === 'object' ? raw.experience : raw) as Record<string, unknown>;
    return {
      experience: normalizeExperience(inner),
      placeFile: typeof raw.placeFile === 'string' ? raw.placeFile : undefined,
      thumbnailUrl: typeof raw.thumbnailUrl === 'string' ? raw.thumbnailUrl : undefined,
    };
  },

  async listPasses(placeId: number): Promise<CreatorPass[]> {
    const raw = await apiFetch<Record<string, unknown>>(
      `/roblox/creator/experiences/${encodeURIComponent(String(placeId))}/passes`,
    );
    const list = Array.isArray(raw.passes) ? raw.passes : Array.isArray(raw.data) ? raw.data : [];
    return list
      .filter((x): x is Record<string, unknown> => Boolean(x && typeof x === 'object'))
      .map((x) => normalizePass(x, placeId));
  },

  async createPass(
    placeId: number,
    payload: { name: string; description?: string; priceUnits: number; isForSale?: boolean },
  ): Promise<CreatorPass> {
    const raw = await apiFetch<Record<string, unknown>>(
      `/roblox/creator/experiences/${encodeURIComponent(String(placeId))}/passes`,
      {
        method: 'POST',
        body: JSON.stringify(payload),
      },
    );
    const inner = (raw.pass && typeof raw.pass === 'object' ? raw.pass : raw) as Record<string, unknown>;
    return normalizePass(inner, placeId);
  },

  async updatePass(
    placeId: number,
    passId: number,
    payload: { name?: string; description?: string; priceUnits?: number; isForSale?: boolean },
  ): Promise<CreatorPass> {
    const raw = await apiFetch<Record<string, unknown>>(
      `/roblox/creator/experiences/${encodeURIComponent(String(placeId))}/passes/${encodeURIComponent(String(passId))}`,
      {
        method: 'PATCH',
        body: JSON.stringify(payload),
      },
    );
    const inner = (raw.pass && typeof raw.pass === 'object' ? raw.pass : raw) as Record<string, unknown>;
    return normalizePass(inner, placeId);
  },

  async deletePass(placeId: number, passId: number): Promise<void> {
    await apiFetch<Record<string, unknown>>(
      `/roblox/creator/experiences/${encodeURIComponent(String(placeId))}/passes/${encodeURIComponent(String(passId))}`,
      { method: 'DELETE' },
    );
  },

  async listDevProducts(placeId: number): Promise<CreatorDevProduct[]> {
    const raw = await apiFetch<Record<string, unknown>>(
      `/roblox/creator/experiences/${encodeURIComponent(String(placeId))}/dev-products`,
    );
    const list = Array.isArray(raw.products)
      ? raw.products
      : Array.isArray(raw.devProducts)
        ? raw.devProducts
        : Array.isArray(raw.data)
          ? raw.data
          : [];
    return list
      .filter((x): x is Record<string, unknown> => Boolean(x && typeof x === 'object'))
      .map((x) => normalizeDevProduct(x, placeId));
  },

  async createDevProduct(
    placeId: number,
    payload: { name: string; description?: string; priceUnits: number; isForSale?: boolean },
  ): Promise<CreatorDevProduct> {
    const raw = await apiFetch<Record<string, unknown>>(
      `/roblox/creator/experiences/${encodeURIComponent(String(placeId))}/dev-products`,
      {
        method: 'POST',
        body: JSON.stringify(payload),
      },
    );
    const inner = (raw.product && typeof raw.product === 'object'
      ? raw.product
      : raw.devProduct && typeof raw.devProduct === 'object'
        ? raw.devProduct
        : raw) as Record<string, unknown>;
    return normalizeDevProduct(inner, placeId);
  },

  async updateDevProduct(
    placeId: number,
    productId: number,
    payload: { name?: string; description?: string; priceUnits?: number; isForSale?: boolean },
  ): Promise<CreatorDevProduct> {
    const raw = await apiFetch<Record<string, unknown>>(
      `/roblox/creator/experiences/${encodeURIComponent(String(placeId))}/dev-products/${encodeURIComponent(String(productId))}`,
      {
        method: 'PATCH',
        body: JSON.stringify(payload),
      },
    );
    const inner = (raw.product && typeof raw.product === 'object'
      ? raw.product
      : raw.devProduct && typeof raw.devProduct === 'object'
        ? raw.devProduct
        : raw) as Record<string, unknown>;
    return normalizeDevProduct(inner, placeId);
  },

  async deleteDevProduct(placeId: number, productId: number): Promise<void> {
    await apiFetch<Record<string, unknown>>(
      `/roblox/creator/experiences/${encodeURIComponent(String(placeId))}/dev-products/${encodeURIComponent(String(productId))}`,
      { method: 'DELETE' },
    );
  },

  async listBadges(placeId: number): Promise<CreatorBadge[]> {
    const raw = await apiFetch<Record<string, unknown>>(
      `/roblox/creator/experiences/${encodeURIComponent(String(placeId))}/badges`,
    );
    const list = Array.isArray(raw.badges) ? raw.badges : Array.isArray(raw.data) ? raw.data : [];
    return list
      .filter((x): x is Record<string, unknown> => Boolean(x && typeof x === 'object'))
      .map((x) => normalizeBadge(x, placeId));
  },

  async createBadge(
    placeId: number,
    payload: { name: string; description?: string; enabled?: boolean },
  ): Promise<CreatorBadge> {
    const raw = await apiFetch<Record<string, unknown>>(
      `/roblox/creator/experiences/${encodeURIComponent(String(placeId))}/badges`,
      {
        method: 'POST',
        body: JSON.stringify(payload),
      },
    );
    const inner = (raw.badge && typeof raw.badge === 'object' ? raw.badge : raw) as Record<string, unknown>;
    return normalizeBadge(inner, placeId);
  },

  async updateBadge(
    placeId: number,
    badgeId: number,
    payload: { name?: string; description?: string; enabled?: boolean },
  ): Promise<CreatorBadge> {
    const raw = await apiFetch<Record<string, unknown>>(
      `/roblox/creator/experiences/${encodeURIComponent(String(placeId))}/badges/${encodeURIComponent(String(badgeId))}`,
      {
        method: 'PATCH',
        body: JSON.stringify(payload),
      },
    );
    const inner = (raw.badge && typeof raw.badge === 'object' ? raw.badge : raw) as Record<string, unknown>;
    return normalizeBadge(inner, placeId);
  },

  async deleteBadge(placeId: number, badgeId: number): Promise<void> {
    await apiFetch<Record<string, unknown>>(
      `/roblox/creator/experiences/${encodeURIComponent(String(placeId))}/badges/${encodeURIComponent(String(badgeId))}`,
      { method: 'DELETE' },
    );
  },

  async listMonetization(placeId: number): Promise<{
    passes: CreatorPass[];
    devProducts: CreatorDevProduct[];
    badges: CreatorBadge[];
  }> {
    const [passesRes, devRes, badgesRes] = await Promise.allSettled([
      CreatorApi.listPasses(placeId),
      CreatorApi.listDevProducts(placeId),
      CreatorApi.listBadges(placeId),
    ]);
    return {
      passes: passesRes.status === 'fulfilled' ? passesRes.value : [],
      devProducts: devRes.status === 'fulfilled' ? devRes.value : [],
      badges: badgesRes.status === 'fulfilled' ? badgesRes.value : [],
    };
  },

  listRccPlaces: async (): Promise<Array<{ name: string; file: string; size?: number }>> => {
    const res = await RccApi.listPlaces();
    return (res.places || []).map((p: string | RccPlaceEntry) => {
      if (typeof p === 'string') return { name: p, file: p };
      const name = String(p.name || p.file || 'baseplate');
      const file = String(p.file || p.name || name);
      return { name, file, size: typeof p.size === 'number' ? p.size : undefined };
    });
  },
};
