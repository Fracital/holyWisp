/**
 * Typed client for holyWisp's real C backend endpoints:
 *  - src/apps/roblox_accounts.c (/roblox/account/*, /roblox/social/*)
 *  - src/apps/roblox_catalog.c  (/roblox/catalog/*)
 *  - src/apps/roblox_market.c   (/roblox/market/*)
 *  - src/apps/rcc_rooms.c       (/rcc/rooms*, /rcc/places*)
 */

export class ApiError extends Error {
  status: number;
  body: unknown;

  constructor(status: number, message: string, body?: unknown) {
    super(message);
    this.name = 'ApiError';
    this.status = status;
    this.body = body;
  }
}

export async function apiFetch<T>(
  path: string,
  init: RequestInit = {},
): Promise<T> {
  const headers = new Headers(init.headers ?? {});
  if (init.body && typeof init.body === 'string' && !headers.has('Content-Type')) {
    headers.set('Content-Type', 'application/json');
  }
  if (!headers.has('Accept')) {
    headers.set('Accept', 'application/json');
  }

  const res = await fetch(path, {
    credentials: 'include',
    ...init,
    headers,
  });

  const text = await res.text();
  let parsed: unknown = null;
  if (text) {
    try {
      parsed = JSON.parse(text);
    } catch {
      parsed = { raw: text };
    }
  }

  if (!res.ok) {
    const errMsg =
      parsed && typeof parsed === 'object' && 'error' in parsed && typeof (parsed as { error?: unknown }).error === 'string'
        ? (parsed as { error: string }).error
        : `HTTP ${res.status}`;
    throw new ApiError(res.status, errMsg, parsed);
  }

  return parsed as T;
}

/* ---- Account & Social Types (roblox_accounts.c) ---- */

export interface AccountSession {
  userId: string;
  username: string;
  displayName: string;
  thumbnail: string;
  sessionId: string;
  accountId?: number;
  expiresAt?: number;
}

export interface PublicProfile {
  id: number;
  name: string;
  displayName: string;
  description: string;
  bio: string;
  thumbnail: string;
  theme?: string;
  createdAt?: number;
}

export interface ActiveSessionRow {
  sessionId: string;
  clientIp: string;
  createdAt?: number;
  expiresAt?: number;
}

export interface FriendEntry {
  id: number;
  name: string;
  displayName: string;
  thumbnail: string;
  presence: string;
  roomId: string;
  lastLocation: string;
  isOnline: boolean;
  userPresenceType: number;
  placeId: number;
}

export interface FriendRequestEntry {
  id: number;
  name: string;
  displayName: string;
  thumbnail: string;
  sentAt: number;
}

/* ---- Catalog Types (roblox_catalog.c) ---- */

export interface CatalogEntry {
  placeId: number;
  slug: string;
  placeFile: string;
  title: string;
  description: string;
  thumbnail: string;
  genre: string;
  tags: string[];
  author: {
    accountId: number;
    username: string;
  };
  curatedRank: number;
  popularityScore: number;
  upvotes: number;
  downvotes: number;
  favoritesCount: number;
  followersCount?: number;
  visits: number;
  localVisits?: number;
  localUpvotes?: number;
  localDownvotes?: number;
  localFavorites?: number;
  localFollowers?: number;
  maxPlayers: number;
  isPublished: boolean;
  activePlayers: number;
  activeRooms: number;
  roomJoinPath: string;
  updatedAt: string;
  createdAt: string;
}

export interface CatalogEntriesResponse {
  sort: string;
  limit: number;
  entries: CatalogEntry[];
  hasMore: boolean;
  nextCursor: string | null;
}

export interface CatalogSearchResponse {
  limit: number;
  offset: number;
  entries: CatalogEntry[];
  hasMore: boolean;
}

/* ---- Market Types (roblox_market.c) ---- */

export interface MarketListing {
  listingId: number;
  sellerAccountId: number;
  itemType: string;
  placeId: number;
  itemKey: string;
  title: string;
  category: string;
  subcategory: string;
  description: string;
  thumbnail: string;
  isLimited: boolean;
  priceUnits: number;
  quantityTotal: number;
  quantityRemaining: number;
  status: string;
  createdAt: string;
  updatedAt: string;
}

export interface MarketListingsResponse {
  sort: string;
  limit: number;
  listings: MarketListing[];
  hasMore: boolean;
  nextCursor: string | null;
}

export interface MarketLedgerRow {
  ledgerId: number;
  tradeId: number | null;
  offerId?: number | null;
  entryType: string;
  deltaUnits: number;
  balanceAfterUnits: number;
  idempotencyKey: string;
  createdAt: string;
}

export interface MarketBalanceResponse {
  accountId: number;
  balanceUnits: number;
  updatedAt: string;
  ledger: MarketLedgerRow[];
}

export interface MarketOwnedItem {
  itemType: string;
  placeId: number;
  itemKey: string;
  quantity: number;
  lastTradeId: number | null;
  updatedAt: string;
}

export interface MarketOwnershipResponse {
  accountId: number;
  items: MarketOwnedItem[];
}

export interface TradeOfferLeg {
  itemType: string;
  placeId: number;
  itemKey: string;
  quantity: number;
  robuxUnits: number;
}

export interface MarketTradeOffer {
  offerId: number;
  proposerAccountId: number;
  recipientAccountId: number;
  offer: TradeOfferLeg;
  request: TradeOfferLeg;
  parentOfferId: number | null;
  status: string;
  createdAt: string;
  updatedAt: string;
}

export interface MarketTransactionsResponse {
  accountId: number;
  type: string;
  summary: {
    incomingUnits: number;
    outgoingUnits: number;
    pendingUnits: number;
  };
  transactions: MarketLedgerRow[];
  hasMore: boolean;
  nextCursor: string | null;
}

export interface MarketRapResponse {
  itemKey: string;
  rapUnits: number;
  sampleCount: number;
  minPriceUnits: number;
  maxPriceUnits: number;
}

/* ---- Tix Types (roblox_tix.c) ---- */

export interface TixConfigResponse {
  dailyGrantTix: number;
  tixPerRobux: number;
  minExchangeTix: number;
}

export interface TixBalanceResponse {
  accountId: number;
  tixUnits: number;
  tix: number;
  robuxUnits: number;
  dailyAvailable: boolean;
  nextClaimUtc: string;
  rate: {
    tixPerRobux: number;
  };
}

export interface TixExchangeResponse {
  tixUnits: number;
  robuxUnits: number;
  creditedRobuxUnits: number;
}

export interface TixTransactionRow {
  ledgerId: number;
  entryType: string;
  deltaUnits: number;
  balanceAfterUnits: number;
  createdAt: string;
}

export interface TixTransactionsResponse {
  rows: TixTransactionRow[];
  nextClaimUtc: string;
}

/* ---- RCC Rooms Types (rcc_rooms.c) ---- */

export interface RccRoom {
  id: string;
  place: string;
  title: string;
  state: 'empty' | 'starting' | 'live';
  players: number;
  maxPlayers: number;
  isPrivate: boolean;
  ownerAccountId?: number;
  accessCode?: string;
  inviteUrl?: string;
  join: string;
  ws: string;
}

export interface RccJoinResponse {
  roomId: string;
  placeId: string;
  joinUrl: string;
  ws: string;
  ticket: string;
  players: number;
  maxPlayers: number;
  instanceCount: number;
  servicePropCount: number;
  replayEvents: number;
}

/* ---- Endpoint Wrappers ---- */

export const AccountApi = {
  getSession: () => apiFetch<AccountSession>('/roblox/account/session'),
  login: (account: string, credential: string) =>
    apiFetch<AccountSession>('/roblox/account/login', {
      method: 'POST',
      body: JSON.stringify({ account, credential }),
    }),
  signup: (account: string, displayName: string, credential: string) =>
    apiFetch<AccountSession>('/roblox/account/signup', {
      method: 'POST',
      body: JSON.stringify({ account, displayName, credential }),
    }),
  logout: () => apiFetch<{ ok?: boolean }>('/roblox/account/logout', { method: 'POST' }),
  patchMe: (payload: { displayName?: string; bio?: string; theme?: 'light' | 'dark' }) =>
    apiFetch<Record<string, unknown>>('/roblox/account/me', {
      method: 'PATCH',
      body: JSON.stringify(payload),
    }),
  changePassword: (currentCredential: string, newCredential: string) =>
    apiFetch<{ ok: boolean }>('/roblox/account/password', {
      method: 'POST',
      body: JSON.stringify({ currentCredential, newCredential }),
    }),
  listSessions: () => apiFetch<{ sessions?: ActiveSessionRow[]; data?: ActiveSessionRow[] }>('/roblox/account/sessions'),
  revokeSession: (sessionId: string) =>
    apiFetch<{ ok?: boolean }>(`/roblox/account/sessions/${encodeURIComponent(sessionId)}`, {
      method: 'DELETE',
    }),
  getPublicProfile: (id: string | number) =>
    apiFetch<PublicProfile>(`/roblox/account/users/${encodeURIComponent(String(id))}`),
};

export const SocialApi = {
  friends: () => apiFetch<{ data: FriendEntry[] }>('/roblox/social/friends'),
  onlineFriends: () => apiFetch<{ data: FriendEntry[] }>('/roblox/social/friends/online'),
  friendsCount: () => apiFetch<{ count: number }>('/roblox/social/friends/count'),
  friendRequests: () => apiFetch<{ data: FriendRequestEntry[] }>('/roblox/social/friends/requests'),
  sendFriendRequest: (targetUserId: number) =>
    apiFetch<Record<string, unknown>>('/roblox/social/friends/request', {
      method: 'POST',
      body: JSON.stringify({ targetUserId }),
    }),
  acceptFriend: (id: number) =>
    apiFetch<Record<string, unknown>>(`/roblox/social/friends/${id}/accept`, { method: 'POST' }),
  declineFriend: (id: number) =>
    apiFetch<Record<string, unknown>>(`/roblox/social/friends/${id}/decline`, { method: 'POST' }),
  unfriend: (id: number) =>
    apiFetch<Record<string, unknown>>(`/roblox/social/friends/${id}`, { method: 'DELETE' }),
  follow: (id: number) =>
    apiFetch<Record<string, unknown>>(`/roblox/social/follow/${id}`, { method: 'POST' }),
  unreadNotifications: () => apiFetch<{ count: number }>('/roblox/social/notifications/unread-count'),
  unreadMessages: () => apiFetch<{ count: number }>('/roblox/social/messages/unread-count'),
};

export const CatalogApi = {
  listEntries: (params: { sort?: string; limit?: number; cursor?: string; tag?: string; group_id?: number } = {}) => {
    const qs = new URLSearchParams();
    if (params.sort) qs.set('sort', params.sort);
    if (params.limit) qs.set('limit', String(params.limit));
    if (params.cursor) qs.set('cursor', params.cursor);
    if (params.tag) qs.set('tag', params.tag);
    if (params.group_id) qs.set('group_id', String(params.group_id));
    const q = qs.toString();
    return apiFetch<CatalogEntriesResponse>(`/roblox/catalog/entries${q ? `?${q}` : ''}`);
  },
  search: (params: { q?: string; tag?: string; sort?: string; limit?: number; offset?: number }) => {
    const qs = new URLSearchParams();
    if (params.q) qs.set('q', params.q);
    if (params.tag) qs.set('tag', params.tag);
    if (params.sort) qs.set('sort', params.sort);
    if (params.limit) qs.set('limit', String(params.limit));
    if (params.offset) qs.set('offset', String(params.offset));
    return apiFetch<CatalogSearchResponse>(`/roblox/catalog/search?${qs.toString()}`);
  },
  getEntry: (placeId: string | number) =>
    apiFetch<CatalogEntry>(`/roblox/catalog/entries/${encodeURIComponent(String(placeId))}`),
  upsertEntry: (payload: {
    placeId?: number;
    slug: string;
    placeFile: string;
    title: string;
    description?: string;
    thumbnail?: string;
    genre?: string;
    maxPlayers?: number;
  }) =>
    apiFetch<CatalogEntry>('/roblox/catalog/entries', {
      method: 'POST',
      body: JSON.stringify(payload),
    }),
  vote: (placeId: string | number, vote: -1 | 0 | 1) =>
    apiFetch<{
      placeId: number;
      vote: number;
      myVote?: number;
      upvotes: number;
      downvotes: number;
      localUpvotes?: number;
      localDownvotes?: number;
    }>(
      `/roblox/catalog/entries/${encodeURIComponent(String(placeId))}/vote`,
      { method: 'PUT', body: JSON.stringify({ vote }) },
    ),
  favorite: (placeId: string | number, add: boolean) =>
    apiFetch<{ placeId: number; favorited: boolean; favoritesCount: number; localFavorites?: number }>(
      `/roblox/catalog/entries/${encodeURIComponent(String(placeId))}/favorite`,
      { method: add ? 'POST' : 'DELETE' },
    ),
  myFavorites: (limit = 24) =>
    apiFetch<{ entries: CatalogEntry[] }>(`/roblox/catalog/favorites/me?limit=${limit}`),
  recordVisit: (placeId: string | number) =>
    apiFetch<Record<string, unknown>>(
      `/roblox/catalog/entries/${encodeURIComponent(String(placeId))}/visit`,
      { method: 'POST' },
    ),
};

export const MarketApi = {
  listListings: (params: {
    place_id?: number;
    group_id?: number;
    item_type?: string;
    category?: string;
    q?: string;
    min_price?: number;
    max_price?: number;
    limited?: boolean;
    sort?: string;
    limit?: number;
    cursor?: string;
  } = {}) => {
    const qs = new URLSearchParams();
    if (params.place_id) qs.set('place_id', String(params.place_id));
    if (params.group_id) qs.set('group_id', String(params.group_id));
    if (params.item_type) qs.set('item_type', params.item_type);
    if (params.category) qs.set('category', params.category);
    if (params.q) qs.set('q', params.q);
    if (params.min_price !== undefined) qs.set('min_price', String(params.min_price));
    if (params.max_price !== undefined) qs.set('max_price', String(params.max_price));
    if (params.limited) qs.set('limited', 'true');
    if (params.sort) qs.set('sort', params.sort);
    if (params.limit) qs.set('limit', String(params.limit));
    if (params.cursor) qs.set('cursor', params.cursor);
    const q = qs.toString();
    return apiFetch<MarketListingsResponse>(`/roblox/market/listings${q ? `?${q}` : ''}`);
  },
  buyListing: (listingId: number, quantity = 1) =>
    apiFetch<Record<string, unknown>>('/roblox/market/trades', {
      method: 'POST',
      headers: {
        'Idempotency-Key': `buy-${listingId}-${Date.now()}-${Math.random().toString(36).slice(2, 8)}`,
      },
      body: JSON.stringify({ listingId, quantity }),
    }),
  balanceMe: (limit = 20) =>
    apiFetch<MarketBalanceResponse>(`/roblox/market/balances/me?limit=${limit}`),
  ownershipMe: (limit = 50) =>
    apiFetch<MarketOwnershipResponse>(`/roblox/market/ownership/me?limit=${limit}`),
  listTradeOffers: (tab: 'inbound' | 'outbound' | 'completed' = 'inbound', limit = 30) =>
    apiFetch<{ tab: string; offers: MarketTradeOffer[] }>(
      `/roblox/market/trade-offers?tab=${tab}&limit=${limit}`,
    ),
  inboundTradeCount: () =>
    apiFetch<{ count: number }>('/roblox/market/trade-offers/inbound/count'),
  createTradeOffer: (payload: Record<string, unknown>) =>
    apiFetch<MarketTradeOffer>('/roblox/market/trade-offers', {
      method: 'POST',
      body: JSON.stringify(payload),
    }),
  respondTradeOffer: (offerId: number, action: 'accept' | 'decline' | 'cancel') =>
    apiFetch<Record<string, unknown>>(`/roblox/market/trade-offers/${offerId}/${action}`, {
      method: 'POST',
    }),
  transactions: (type = 'all', limit = 30, cursor?: string) => {
    const qs = new URLSearchParams({ type, limit: String(limit) });
    if (cursor) qs.set('cursor', cursor);
    return apiFetch<MarketTransactionsResponse>(`/roblox/market/transactions?${qs.toString()}`);
  },
  getRap: (itemKey: string) =>
    apiFetch<MarketRapResponse>(`/roblox/market/items/${encodeURIComponent(itemKey)}/rap`),
};

export const TixApi = {
  config: () => apiFetch<TixConfigResponse>('/roblox/tix/config'),
  balance: () => apiFetch<TixBalanceResponse>('/roblox/tix/balance'),
  claimDaily: () => apiFetch<TixBalanceResponse>('/roblox/tix/daily', { method: 'POST' }),
  exchange: (tixUnits: number) =>
    apiFetch<TixExchangeResponse>('/roblox/tix/exchange', {
      method: 'POST',
      body: JSON.stringify({ tixUnits }),
    }),
  transactions: (limit = 30) =>
    apiFetch<TixTransactionsResponse>(`/roblox/tix/transactions?limit=${limit}`),
};

export interface RccPlaceEntry {
  name: string;
  file?: string;
  size?: number;
  mtime?: number;
}

export const RccApi = {
  listPlaces: () => apiFetch<{ places: Array<string | RccPlaceEntry> }>('/rcc/places'),
  uploadPlace: async (name: string, file: File | Blob) => {
    const res = await fetch(`/rcc/places/${encodeURIComponent(name)}`, {
      method: 'POST',
      credentials: 'include',
      headers: {
        'Content-Type': 'application/octet-stream',
        'X-Place-Name': name,
        Accept: 'application/json',
      },
      body: file,
    });
    const text = await res.text();
    let parsed: unknown = null;
    if (text) {
      try {
        parsed = JSON.parse(text);
      } catch {
        parsed = { raw: text };
      }
    }
    if (!res.ok) {
      const errMsg =
        parsed && typeof parsed === 'object' && 'error' in parsed && typeof (parsed as { error?: unknown }).error === 'string'
          ? (parsed as { error: string }).error
          : `HTTP ${res.status}`;
      throw new ApiError(res.status, errMsg, parsed);
    }
    return parsed as { name?: string; file?: string; size?: number; ok?: boolean };
  },
  listRooms: (params: { place?: string; excludeFullGames?: boolean; sortOrder?: 'Asc' | 'Desc' } = {}) => {
    const qs = new URLSearchParams();
    if (params.place) qs.set('place', params.place);
    if (params.excludeFullGames) qs.set('excludeFullGames', 'true');
    if (params.sortOrder) qs.set('sortOrder', params.sortOrder);
    const q = qs.toString();
    return apiFetch<{ rooms: RccRoom[] }>(`/rcc/rooms${q ? `?${q}` : ''}`);
  },
  createRoom: (payload: { place: string; title?: string; maxPlayers?: number; isPrivate?: boolean }) =>
    apiFetch<RccRoom>('/rcc/rooms', {
      method: 'POST',
      body: JSON.stringify(payload),
    }),
  joinRoom: (roomId: string, accessCode?: string) =>
    apiFetch<RccJoinResponse>(`/rcc/rooms/${encodeURIComponent(roomId)}/join`, {
      method: 'POST',
      body: JSON.stringify(accessCode ? { accessCode } : {}),
    }),
};

/* ---- Wave-2 Types & Endpoint Wrappers (W2-ACCT-1..3, W2-CAT-1, W2-MKT-1) ---- */

export interface AvatarState {
  accountId?: number;
  playerAvatarType?: 'R6' | 'R15';
  rigType?: 'R6' | 'R15';
  bodyColors?: Record<string, string | number>;
  scales?: Record<string, number>;
  assets?: Array<{ id?: number; itemKey?: string; name?: string } | string>;
  wearing?: Array<{ id?: number; itemKey?: string; name?: string } | string>;
}

export interface AvatarOutfit {
  id: number;
  name: string;
  rigType: 'R6' | 'R15';
  bodyColors: Record<string, string | number>;
  scales: Record<string, number>;
  wearing: Array<unknown>;
  createdAt: number;
}

export interface GroupSummary {
  id: number;
  name: string;
  description: string;
  emblemUrl: string;
  shout?: { body: string; updated?: number };
  owner: { userId: number; username: string };
  memberCount: number;
  publicEntryAllowed: boolean;
  createdAt?: number;
}

export interface GroupRole {
  id: number;
  name: string;
  rank: number;
  memberCount?: number;
}

export interface GroupWallPost {
  id: number;
  body: string;
  poster?: { userId: number; username: string };
  createdAt?: number;
}

export interface ChatConversation {
  id: number;
  title: string;
  type: string;
  lastMessage: string;
  updatedAt: number;
}

export interface ChatMessage {
  id: number;
  senderUserId: number;
  senderName: string;
  content: string;
  createdAt: number;
}

export interface CatalogPass {
  passId?: number;
  id?: number;
  name: string;
  description: string;
  priceUnits?: number;
  price?: number;
  isForSale?: boolean;
}

export interface CatalogBadge {
  badgeId?: number;
  id?: number;
  name: string;
  description: string;
  awardedCount?: number;
  statistics?: { awardedCount?: number };
}

export const AvatarApi = {
  rules: () => apiFetch<Record<string, unknown>>('/roblox/avatar/rules'),
  getMe: () => apiFetch<AvatarState>('/roblox/avatar/me'),
  getUser: (id: string | number) =>
    apiFetch<AvatarState>(`/roblox/avatar/users/${encodeURIComponent(String(id))}`),
  updateMe: (payload: {
    rigType?: 'R6' | 'R15';
    bodyColors?: Record<string, string | number>;
    scales?: Record<string, number>;
    wearing?: unknown[];
  }) =>
    apiFetch<AvatarState>('/roblox/avatar/me', {
      method: 'PUT',
      body: JSON.stringify(payload),
    }),
  listOutfits: () => apiFetch<{ data: AvatarOutfit[] }>('/roblox/avatar/outfits'),
  saveOutfit: (name: string) =>
    apiFetch<Record<string, unknown>>('/roblox/avatar/outfits', {
      method: 'POST',
      body: JSON.stringify({ name }),
    }),
  wearOutfit: (id: number) =>
    apiFetch<AvatarState>(`/roblox/avatar/outfits/${id}/wear`, { method: 'POST' }),
  deleteOutfit: (id: number) =>
    apiFetch<Record<string, unknown>>(`/roblox/avatar/outfits/${id}`, { method: 'DELETE' }),
};

export const GroupsApi = {
  list: (q?: string) =>
    apiFetch<{ data: GroupSummary[] }>(`/roblox/groups${q ? `?q=${encodeURIComponent(q)}` : ''}`),
  create: (name: string, description: string) =>
    apiFetch<{ id: number; ok: boolean }>('/roblox/groups', {
      method: 'POST',
      body: JSON.stringify({ name, description }),
    }),
  detail: (id: string | number) =>
    apiFetch<GroupSummary>(`/roblox/groups/${encodeURIComponent(String(id))}`),
  join: (id: string | number) =>
    apiFetch<Record<string, unknown>>(`/roblox/groups/${encodeURIComponent(String(id))}/join`, {
      method: 'POST',
    }),
  leave: (id: string | number) =>
    apiFetch<Record<string, unknown>>(`/roblox/groups/${encodeURIComponent(String(id))}/leave`, {
      method: 'POST',
    }),
  roles: (id: string | number) =>
    apiFetch<{ roles?: GroupRole[]; data?: GroupRole[] }>(
      `/roblox/groups/${encodeURIComponent(String(id))}/roles`,
    ),
  wall: (id: string | number) =>
    apiFetch<{ data?: GroupWallPost[]; posts?: GroupWallPost[] }>(
      `/roblox/groups/${encodeURIComponent(String(id))}/wall`,
    ),
  postWall: (id: string | number, body: string) =>
    apiFetch<Record<string, unknown>>(`/roblox/groups/${encodeURIComponent(String(id))}/wall`, {
      method: 'POST',
      body: JSON.stringify({ body }),
    }),
  setShout: (id: string | number, message: string) =>
    apiFetch<Record<string, unknown>>(`/roblox/groups/${encodeURIComponent(String(id))}/shout`, {
      method: 'PATCH',
      body: JSON.stringify({ message }),
    }),
};

export const ChatApi = {
  conversations: () => apiFetch<{ conversations: ChatConversation[] }>('/roblox/chat/conversations'),
  startConversation: (participantUserId: number, title?: string) =>
    apiFetch<{ id: number; ok: boolean }>('/roblox/chat/conversations', {
      method: 'POST',
      body: JSON.stringify({ participantUserId, title: title || '' }),
    }),
  messages: (convId: number) =>
    apiFetch<{ messages: ChatMessage[] }>(`/roblox/chat/conversations/${convId}/messages`),
  sendMessage: (convId: number, content: string) =>
    apiFetch<Record<string, unknown>>(`/roblox/chat/conversations/${convId}/messages`, {
      method: 'POST',
      body: JSON.stringify({ content }),
    }),
};

export const Wave2CatalogApi = {
  passes: (placeId: string | number) =>
    apiFetch<{ data?: CatalogPass[]; passes?: CatalogPass[] }>(
      `/roblox/catalog/entries/${encodeURIComponent(String(placeId))}/passes`,
    ),
  devProducts: (placeId: string | number) =>
    apiFetch<{ data?: CatalogPass[]; products?: CatalogPass[] }>(
      `/roblox/catalog/entries/${encodeURIComponent(String(placeId))}/dev-products`,
    ),
  badges: (placeId: string | number) =>
    apiFetch<{ data?: CatalogBadge[]; badges?: CatalogBadge[] }>(
      `/roblox/catalog/entries/${encodeURIComponent(String(placeId))}/badges`,
    ),
  recommendations: (placeId: string | number, limit = 6) =>
    apiFetch<{ entries?: CatalogEntry[]; data?: CatalogEntry[] }>(
      `/roblox/catalog/entries/${encodeURIComponent(String(placeId))}/recommendations?limit=${limit}`,
    ),
};

export const Wave2MarketApi = {
  resellers: (itemKey: string, limit = 20) =>
    apiFetch<{ listings?: MarketListing[]; resellers?: MarketListing[] }>(
      `/roblox/market/items/${encodeURIComponent(itemKey)}/resellers?limit=${limit}`,
    ),
  publishAsset: (payload: {
    itemType: string;
    itemKey: string;
    title: string;
    placeId?: number;
    category: string;
    priceUnits: number;
    quantity?: number;
    quantityTotal?: number;
    description?: string;
    isLimited?: boolean;
  }) =>
    apiFetch<MarketListing>('/roblox/market/assets', {
      method: 'POST',
      body: JSON.stringify(payload),
    }),
};

/* ---- Wave-3 Parity Closure Endpoints (88.8% -> 100%) ---- */

export interface NotificationItem {
  id: number;
  title?: string;
  body?: string;
  message?: string;
  isRead?: boolean;
  read?: boolean;
  createdAt?: number | string;
}

export interface GroupMemberRow {
  userId?: number;
  accountId?: number;
  username?: string;
  name?: string;
  roleId?: number;
  roleName?: string;
  rank?: number;
}

export const Wave3Api = {
  /* Notifications */
  listNotifications: () =>
    apiFetch<{ data?: NotificationItem[]; notifications?: NotificationItem[] }>(
      '/roblox/social/notifications',
    ),
  markNotificationRead: (id: number) =>
    apiFetch<Record<string, unknown>>(`/roblox/social/notifications/${id}/read`, {
      method: 'POST',
    }),

  /* Followers / Following & Batch Users */
  followers: (id: string | number) =>
    apiFetch<{ data?: Array<{ id: number; name: string; displayName?: string }>; count?: number }>(
      `/roblox/social/followers/${encodeURIComponent(String(id))}`,
    ),
  following: (id: string | number) =>
    apiFetch<{ data?: Array<{ id: number; name: string; displayName?: string }>; count?: number }>(
      `/roblox/social/following/${encodeURIComponent(String(id))}`,
    ),
  batchUsers: (userIds: number[]) =>
    apiFetch<{ data?: PublicProfile[] }>('/roblox/account/users/batch', {
      method: 'POST',
      body: JSON.stringify({ userIds }),
    }),

  /* Group Members & Wall Moderation */
  groupMembers: (groupId: string | number) =>
    apiFetch<{ data?: GroupMemberRow[]; members?: GroupMemberRow[] }>(
      `/roblox/groups/${encodeURIComponent(String(groupId))}/members`,
    ),
  updateGroupMemberRole: (groupId: string | number, userId: number, roleId: number) =>
    apiFetch<Record<string, unknown>>(
      `/roblox/groups/${encodeURIComponent(String(groupId))}/members`,
      {
        method: 'PATCH',
        body: JSON.stringify({ userId, roleId }),
      },
    ),
  deleteGroupWallPost: (groupId: string | number, postId: number) =>
    apiFetch<Record<string, unknown>>(
      `/roblox/groups/${encodeURIComponent(String(groupId))}/wall/${postId}`,
      { method: 'DELETE' },
    ),

  /* Catalog Omni-Home, Edit/Unpublish & Creator Passes/Products/Badges */
  catalogHome: () =>
    apiFetch<{
      sorts?: Array<{ title?: string; sort?: string; entries?: CatalogEntry[] }>;
      entries?: CatalogEntry[];
    }>('/roblox/catalog/home'),
  patchCatalogEntry: (
    placeId: string | number,
    payload: { title?: string; description?: string; genre?: string; maxPlayers?: number },
  ) =>
    apiFetch<CatalogEntry>(`/roblox/catalog/entries/${encodeURIComponent(String(placeId))}`, {
      method: 'PATCH',
      body: JSON.stringify(payload),
    }),
  unpublishCatalogEntry: (placeId: string | number) =>
    apiFetch<Record<string, unknown>>(
      `/roblox/catalog/entries/${encodeURIComponent(String(placeId))}/unpublish`,
      { method: 'POST' },
    ),
  createPass: (placeId: string | number, payload: { name: string; description?: string; priceUnits: number }) =>
    apiFetch<CatalogPass>(`/roblox/catalog/entries/${encodeURIComponent(String(placeId))}/passes`, {
      method: 'POST',
      body: JSON.stringify(payload),
    }),
  createDevProduct: (
    placeId: string | number,
    payload: { name: string; description?: string; priceUnits: number },
  ) =>
    apiFetch<CatalogPass>(
      `/roblox/catalog/entries/${encodeURIComponent(String(placeId))}/dev-products`,
      {
        method: 'POST',
        body: JSON.stringify(payload),
      },
    ),
  createBadge: (placeId: string | number, payload: { name: string; description?: string }) =>
    apiFetch<CatalogBadge>(
      `/roblox/catalog/entries/${encodeURIComponent(String(placeId))}/badges`,
      {
        method: 'POST',
        body: JSON.stringify(payload),
      },
    ),

  /* Market Batch Details & Try On */
  tryOnItem: (itemKey: string) =>
    apiFetch<{ itemKey?: string; previewUrl?: string; title?: string; category?: string }>(
      `/roblox/market/items/${encodeURIComponent(itemKey)}/try-on`,
    ),

  /* Wave-4: Experience Follow & Virtual Events */
  followExperience: (placeId: string | number, follow: boolean) =>
    apiFetch<{ following?: boolean; followersCount?: number; localFollowers?: number }>(
      `/roblox/catalog/entries/${encodeURIComponent(String(placeId))}/follow`,
      { method: follow ? 'POST' : 'DELETE' },
    ),
  listEvents: (placeId: string | number) =>
    apiFetch<{ data?: Array<{ id?: number; title: string; description?: string; startsAt?: string }> }>(
      `/roblox/catalog/entries/${encodeURIComponent(String(placeId))}/events`,
    ),
};

/* ---- Historical Trending API (GET /roblox/trending) ---- */

export type TrendingEra = 'all' | '2006-2010' | '2011-2014' | '2015-2018' | '2019-2022' | '2023-2026';
export type TrendingSort = 'trending' | 'top_visits' | 'most_playing' | 'top_rated' | 'up_and_coming';

export interface TrendingEntry {
  rank: number;
  placeId: number;
  universeId?: number | null;
  canonicalId?: string;
  title: string;
  creator?: string | null;
  creatorUserId?: number | null;
  era: string;
  year?: number | null;
  genre?: string | null;
  description?: string | null;
  visits?: number | null;
  playing?: number | null;
  upvotes?: number | null;
  downvotes?: number | null;
  likeRatio?: number | null;
  favoritesCount?: number | null;
  maxPlayers?: number | null;
  iconUrl?: string | null;
  thumbnailUrl?: string | null;
  variantCount?: number;
  hasUncopylocked?: boolean;
  source?: string;
}

export interface TrendingResponse {
  era: TrendingEra;
  sort: TrendingSort;
  page: number;
  limit: number;
  total: number;
  hasMore: boolean;
  generatedAt?: string;
  entries: TrendingEntry[];
}

export const TrendingApi = {
  query: (params: { era?: TrendingEra; sort?: TrendingSort; page?: number; limit?: number } = {}) => {
    const qs = new URLSearchParams();
    if (params.era) qs.set('era', params.era);
    if (params.sort) qs.set('sort', params.sort);
    if (params.page) qs.set('page', String(params.page));
    if (params.limit) qs.set('limit', String(params.limit));
    const q = qs.toString();
    return apiFetch<TrendingResponse>(`/roblox/trending${q ? `?${q}` : ''}`);
  },
};

/* ---- Formatting Helpers ---- */

export function formatCompact(n: number): string {
  if (!Number.isFinite(n)) return '0';
  if (n >= 1_000_000_000) return `${(n / 1_000_000_000).toFixed(1)}B`;
  if (n >= 1_000_000) return `${(n / 1_000_000).toFixed(1)}M`;
  if (n >= 1_000) return `${(n / 1_000).toFixed(1)}K`;
  return String(Math.round(n));
}

export function votePercent(up: number, down: number): number {
  const total = up + down;
  if (total <= 0) return 0;
  return Math.round((up / total) * 100);
}

export function escapeHtml(str: string): string {
  return String(str)
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&#39;');
}
