/**
 * Single-round-trip Omni-Bundle client with memory + sessionStorage SWR cache.
 *
 * Fetches `GET /roblox/omni-bundle` once and hydrates Home, Charts, Game Detail,
 * and the In-Player UniversalApp Navigation Shell instantaneously.
 */

export interface OmniSortRecItem {
  contentType: string;
  contentId: number;
  contentStringId: string;
}

export interface OmniSort {
  topic: string;
  topicId: string;
  sort: string;
  treatmentType: string;
  recommendationList: OmniSortRecItem[];
  nextPageTreatmentType: string | null;
  numberOfRows: number;
}

export interface OmniGameMeta {
  universeId: number;
  rootPlaceId: number;
  placeId: number;
  name: string;
  creator: string;
  creatorUserId: number;
  era: string;
  year: number;
  genre: string;
  description: string;
  playerCount: number;
  visits: number;
  totalUpVotes: number;
  totalDownVotes: number;
  favoritesCount: number;
  maxPlayers: number;
  likeRatio: number | null;
  iconUrl: string;
  thumbnailUrl: string;
  hasUncopylocked: boolean;
  isSponsored: boolean;
}

export interface OmniActiveRoom {
  id: string;
  placeId: number;
  place: string;
  title: string;
  players: number;
  maxPlayers: number;
  isPrivate: boolean;
}

export interface OmniUserSummary {
  accountId: number;
  username: string;
  displayName: string;
  isAuthenticated: boolean;
  isAdmin: boolean;
}

export interface OmniBundleResponse {
  pageType: string;
  requestId: string;
  generatedAt: number;
  sorts: OmniSort[];
  contentMetadata: {
    Game: Record<string, OmniGameMeta>;
  };
  activeRooms: OmniActiveRoom[];
  user: OmniUserSummary | null;
  nextPageToken: string | null;
  isSessionExpired: boolean;
}

interface StoredOmniCache {
  savedAt: number;
  etag: string;
  data: OmniBundleResponse;
}

export interface FetchOmniOptions {
  force?: boolean;
  onUpdate?: (bundle: OmniBundleResponse) => void;
}

const STORAGE_KEY = 'hw_roblox_omni_bundle_v2';
const FRESH_TTL_MS = 30_000;
const STALE_TTL_MS = 5 * 60_000;

let memoryCache: StoredOmniCache | null = null;
let inflight: Promise<OmniBundleResponse | null> | null = null;

function isValidBundle(val: unknown): val is OmniBundleResponse {
  if (!val || typeof val !== 'object') return false;
  const obj = val as Partial<OmniBundleResponse>;
  return (
    Array.isArray(obj.sorts) &&
    !!obj.contentMetadata &&
    typeof obj.contentMetadata === 'object' &&
    !!obj.contentMetadata.Game &&
    typeof obj.contentMetadata.Game === 'object'
  );
}

function readSessionCache(): StoredOmniCache | null {
  try {
    const raw = window.sessionStorage.getItem(STORAGE_KEY);
    if (!raw) return null;
    const parsed = JSON.parse(raw) as Partial<StoredOmniCache>;
    if (typeof parsed.savedAt !== 'number' || !isValidBundle(parsed.data)) {
      return null;
    }
    return {
      savedAt: parsed.savedAt,
      etag: typeof parsed.etag === 'string' ? parsed.etag : '',
      data: parsed.data,
    };
  } catch {
    return null;
  }
}

function writeSessionCache(entry: StoredOmniCache): void {
  memoryCache = entry;
  try {
    window.sessionStorage.setItem(STORAGE_KEY, JSON.stringify(entry));
  } catch {
    // Ignore storage quota or private-mode failures
  }
}

function getCacheEntry(): StoredOmniCache | null {
  if (memoryCache) return memoryCache;
  const fromStorage = readSessionCache();
  if (fromStorage) {
    memoryCache = fromStorage;
    return fromStorage;
  }
  return null;
}

/**
 * Synchronous instant hydration accessor (memory -> sessionStorage).
 * Returns null if no warm cache exists or cache is older than STALE_TTL_MS.
 */
export function getCachedOmniBundle(): OmniBundleResponse | null {
  const entry = getCacheEntry();
  if (!entry) return null;
  if (Date.now() - entry.savedAt > STALE_TTL_MS) return null;
  return entry.data;
}

export function clearOmniBundleCache(): void {
  memoryCache = null;
  try {
    window.sessionStorage.removeItem(STORAGE_KEY);
  } catch {
    // ignore
  }
}

async function fetchFromNetwork(prev: StoredOmniCache | null): Promise<OmniBundleResponse | null> {
  if (inflight) return inflight;

  inflight = (async () => {
    try {
      const headers = new Headers({ Accept: 'application/json' });
      if (prev?.etag) {
        headers.set('If-None-Match', prev.etag);
      }

      const res = await fetch('/roblox/omni-bundle', {
        method: 'GET',
        credentials: 'include',
        headers,
      });

      if (res.status === 304 && prev) {
        const refreshed: StoredOmniCache = {
          savedAt: Date.now(),
          etag: res.headers.get('ETag') || prev.etag,
          data: prev.data,
        };
        writeSessionCache(refreshed);
        return refreshed.data;
      }

      if (!res.ok) {
        return prev ? prev.data : null;
      }

      const parsed: unknown = await res.json();
      if (!isValidBundle(parsed)) {
        return prev ? prev.data : null;
      }

      const next: StoredOmniCache = {
        savedAt: Date.now(),
        etag: res.headers.get('ETag') || '',
        data: parsed,
      };
      writeSessionCache(next);
      return parsed;
    } catch {
      return prev ? prev.data : null;
    } finally {
      inflight = null;
    }
  })();

  return inflight;
}

/**
 * Stale-While-Revalidate fetch for `/roblox/omni-bundle`.
 * - Fresh (<30s): returns cached immediately.
 * - Stale (30s..5m): returns cached immediately and revalidates in the background.
 * - Cold or `force: true`: fetches from network.
 */
export async function fetchOmniBundle(opts: FetchOmniOptions = {}): Promise<OmniBundleResponse | null> {
  const entry = getCacheEntry();
  const age = entry ? Date.now() - entry.savedAt : Number.POSITIVE_INFINITY;

  if (!opts.force && entry && age < FRESH_TTL_MS) {
    return entry.data;
  }

  if (!opts.force && entry && age < STALE_TTL_MS) {
    void fetchFromNetwork(entry).then((updated) => {
      if (updated && opts.onUpdate) {
        opts.onUpdate(updated);
      }
    });
    return entry.data;
  }

  const fresh = await fetchFromNetwork(entry);
  if (fresh && opts.onUpdate) {
    opts.onUpdate(fresh);
  }
  return fresh;
}

export function getOmniSortGames(bundle: OmniBundleResponse, topicId: string): OmniGameMeta[] {
  const sort = bundle.sorts.find((s) => s.topicId === topicId || s.sort === topicId);
  if (!sort) return [];
  const gameMap = bundle.contentMetadata.Game;
  const out: OmniGameMeta[] = [];
  for (const rec of sort.recommendationList) {
    const key = rec.contentStringId || String(rec.contentId);
    const meta = gameMap[key];
    if (meta) out.push(meta);
  }
  return out;
}

export function getAllOmniGames(bundle: OmniBundleResponse): OmniGameMeta[] {
  return Object.values(bundle.contentMetadata.Game);
}

export function findOmniGame(bundle: OmniBundleResponse, placeId: number): OmniGameMeta | null {
  if (!Number.isFinite(placeId) || placeId <= 0) return null;
  const direct = bundle.contentMetadata.Game[String(placeId)];
  if (direct) return direct;
  for (const g of Object.values(bundle.contentMetadata.Game)) {
    if (g.placeId === placeId || g.rootPlaceId === placeId || g.universeId === placeId) {
      return g;
    }
  }
  return null;
}

export function omniRatingPercent(game: OmniGameMeta): number | null {
  if (typeof game.likeRatio === 'number' && Number.isFinite(game.likeRatio) && game.likeRatio > 0) {
    return Math.round(game.likeRatio * 100);
  }
  const total = (game.totalUpVotes || 0) + (game.totalDownVotes || 0);
  if (total <= 0) return null;
  return Math.round(((game.totalUpVotes || 0) / total) * 100);
}
