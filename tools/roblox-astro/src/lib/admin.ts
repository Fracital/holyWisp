/**
 * Typed client for the Roblox CS / Moderation Admin Panel backend (`src/apps/roblox_admin.c`).
 * Every mutating request sends `X-Requested-With: XMLHttpRequest` alongside same-origin cookies
 * (and optional operator `X-Admin-Token`) to satisfy strict server-side CSRF/RBAC guards.
 */

import { apiFetch, escapeHtml } from './api';

export type ModerationAction =
  | 'warn'
  | 'ban_1d'
  | 'ban_3d'
  | 'ban_7d'
  | 'ban_14d'
  | 'poison'
  | 'unban'
  | 'mod_note'
  | 'force_logout'
  | 'grant_admin'
  | 'revoke_admin';

export type EconomyCurrency = 'robux' | 'tix';

export type AssetDecision = 'approve' | 'reject' | 'delete';
export type BannerLevel = 'none' | 'info' | 'warning' | 'critical';

export interface AdminIdentity {
  actor: string;
  method: 'session' | 'token';
  accountId: number;
  csrfToken: string;
}

export interface SiteState {
  bannerText: string;
  bannerLevel: BannerLevel;
  signups_enabled: boolean;
  uploads_enabled: boolean;
  market_enabled: boolean;
  play_enabled: boolean;
  updatedAt: number;
  updatedBy: string;
}

export interface AdminOverview {
  users: number;
  bannedUsers: number;
  poisonedUsers: number;
  adminUsers?: number;
  guestUsers?: number;
  activeSessions?: number;
  robuxCirculation?: number;
  tixCirculation?: number;
  activeGiveaways?: number;
  activeVipServers?: number;
  pendingAssets: number;
  activeRooms: number;
  activePlayers: number;
  auditCount: number;
  pgBacked?: boolean;
  site: SiteState;
}

export interface AdminUserSummary {
  userId: number;
  username: string;
  displayName: string;
  email: string;
  emailVerified?: boolean;
  isAdmin?: boolean;
  isGuest?: boolean;
  email2faEnabled?: boolean;
  totpEnabled?: boolean;
  fracitalLinked?: boolean;
  discordLinked?: boolean;
  status: 'active' | 'warned' | 'banned' | 'terminated';
  poisoned: boolean;
  banExpiresAt: number;
  createdAt: number;
  lastSeenAt: number;
  robuxBalance: number;
  tixBalance?: number;
  lastIp: string;
  noteCount: number;
  historyCount: number;
}

export interface AdminModNote {
  ts: number;
  author: string;
  text: string;
}

export interface AdminModEvent {
  ts: number;
  action: string;
  actor: string;
  reason: string;
  expiresAt: number;
}

export interface AdminUserDetail {
  user: AdminUserSummary;
  notes: AdminModNote[];
  history: AdminModEvent[];
  activeSessions?: number;
}

export interface AdminAsset {
  assetId: number;
  title: string;
  assetType: string;
  creatorId: number;
  creatorName: string;
  status: 'pending' | 'flagged' | 'approved' | 'rejected' | 'deleted';
  reportCount: number;
  submittedAt: number;
  modNote: string;
  reviewedBy: string;
  reviewedAt: number;
  fileUrl?: string;
}

export interface AdminRoomPlayer {
  userId: number;
  username: string;
  ip: string;
  joinedAt: number;
}

export interface AdminRoom {
  roomId: string;
  placeId: number;
  placeTitle: string;
  region: string;
  status: 'active' | 'shutdown';
  createdAt: number;
  playerCount: number;
  players: AdminRoomPlayer[];
}

export interface AdminLedgerEntry {
  entryId: number;
  ts: number;
  userId: number;
  username: string;
  delta: number;
  balanceAfter: number;
  currency?: string;
  actor: string;
  reason: string;
}

export interface AdminGiveaway {
  id: number;
  title: string;
  rewardType: string;
  rewardAmount: number;
  rewardItemName: string;
  status: string;
  winnerUsername: string;
  requireDiscordGuild: boolean;
  endsAt: number;
  entryCount: number;
}

export interface AdminVipServer {
  id: number;
  placeId: number;
  ownerId: number;
  ownerName: string;
  name: string;
  active: boolean;
  friendsAllowed: boolean;
  subscriptionPrice: number;
  expirationAt: number;
}

export interface AdminAuditEntry {
  seq: number;
  ts: number;
  actor: string;
  action: string;
  target: string;
  reason: string;
  ip: string;
  detail: string;
}

export const MOD_NOTE_TEMPLATES: readonly string[] = [
  'Harassment / Abusive Behavior in chat or comments',
  'Exploiting / Unauthorized Third-Party Software',
  'Scamming / Compromised Account Activity',
  'Inappropriate Asset / Content Violation',
  'Chargeback / Payment Fraud (Poison Ban)',
  'Appeal Reviewed - Moderation Lifted',
];

const TOKEN_STORAGE_KEY = 'hw_rbx_admin_token';

export function getStoredAdminToken(): string {
  try {
    return sessionStorage.getItem(TOKEN_STORAGE_KEY) || '';
  } catch {
    return '';
  }
}

export function setStoredAdminToken(token: string): void {
  try {
    const trimmed = token.trim();
    if (trimmed) {
      sessionStorage.setItem(TOKEN_STORAGE_KEY, trimmed);
    } else {
      sessionStorage.removeItem(TOKEN_STORAGE_KEY);
    }
  } catch {
    // sessionStorage may be unavailable in strict private browsing modes.
  }
}

function adminHeaders(isMutation: boolean): Record<string, string> {
  const headers: Record<string, string> = {};
  const tok = getStoredAdminToken();
  if (tok) {
    headers['X-Admin-Token'] = tok;
  }
  if (isMutation) {
    headers['X-Requested-With'] = 'XMLHttpRequest';
  }
  return headers;
}

export function formatUnixTs(ts: number): string {
  if (!ts || ts <= 0) return '-';
  try {
    return new Date(ts * 1000).toISOString().replace('T', ' ').slice(0, 19) + ' UTC';
  } catch {
    return String(ts);
  }
}

export function formatRobux(amount: number): string {
  return `R$ ${Number(amount || 0).toLocaleString('en-US')}`;
}

export function statusBadgeHtml(status: string, poisoned = false): string {
  const safe = escapeHtml(status);
  if (poisoned) {
    return `<span class="cs-badge cs-badge--poison">${safe} · POISON</span>`;
  }
  return `<span class="cs-badge cs-badge--${safe.toLowerCase()}">${safe}</span>`;
}

export const AdminApi = {
  me(): Promise<AdminIdentity> {
    return apiFetch<AdminIdentity>('/roblox/admin/me', { headers: adminHeaders(false) });
  },

  overview(): Promise<AdminOverview> {
    return apiFetch<AdminOverview>('/roblox/admin/overview', { headers: adminHeaders(false) });
  },

  searchUsers(q = ''): Promise<{ users: AdminUserSummary[] }> {
    const qs = q.trim() ? `?q=${encodeURIComponent(q.trim())}` : '';
    return apiFetch<{ users: AdminUserSummary[] }>(`/roblox/admin/users${qs}`, {
      headers: adminHeaders(false),
    });
  },

  getUser(userId: number): Promise<AdminUserDetail> {
    return apiFetch<AdminUserDetail>(`/roblox/admin/users/${encodeURIComponent(String(userId))}`, {
      headers: adminHeaders(false),
    });
  },

  moderateUser(
    userId: number,
    payload: { action: ModerationAction; reason?: string; note?: string },
  ): Promise<AdminUserDetail> {
    return apiFetch<AdminUserDetail>(`/roblox/admin/users/${encodeURIComponent(String(userId))}/moderate`, {
      method: 'POST',
      headers: adminHeaders(true),
      body: JSON.stringify(payload),
    });
  },

  listAssets(status = 'queue'): Promise<{ assets: AdminAsset[] }> {
    return apiFetch<{ assets: AdminAsset[] }>(`/roblox/admin/assets?status=${encodeURIComponent(status)}`, {
      headers: adminHeaders(false),
    });
  },

  reviewAsset(
    assetId: number,
    payload: { decision: AssetDecision; note: string },
  ): Promise<{ asset: AdminAsset }> {
    return apiFetch<{ asset: AdminAsset }>(`/roblox/admin/assets/${encodeURIComponent(String(assetId))}/review`, {
      method: 'POST',
      headers: adminHeaders(true),
      body: JSON.stringify(payload),
    });
  },

  listRooms(): Promise<{ rooms: AdminRoom[] }> {
    return apiFetch<{ rooms: AdminRoom[] }>('/roblox/admin/rooms', { headers: adminHeaders(false) });
  },

  kickPlayer(
    roomId: string,
    payload: { userId: number; reason: string },
  ): Promise<{ ok: boolean; roomId: string; kickedUserId: number }> {
    return apiFetch<{ ok: boolean; roomId: string; kickedUserId: number }>(
      `/roblox/admin/rooms/${encodeURIComponent(roomId)}/kick`,
      {
        method: 'POST',
        headers: adminHeaders(true),
        body: JSON.stringify(payload),
      },
    );
  },

  shutdownRoom(
    roomId: string,
    reason: string,
  ): Promise<{ ok: boolean; roomId: string; status: string; evictedPlayers: number }> {
    return apiFetch<{ ok: boolean; roomId: string; status: string; evictedPlayers: number }>(
      `/roblox/admin/rooms/${encodeURIComponent(roomId)}/shutdown`,
      {
        method: 'POST',
        headers: adminHeaders(true),
        body: JSON.stringify({ reason }),
      },
    );
  },

  adjustEconomy(payload: {
    userId: number;
    delta: number;
    currency?: EconomyCurrency;
    reason: string;
  }): Promise<{
    ok: boolean;
    entryId: number;
    userId: number;
    currency?: string;
    delta: number;
    balanceAfter: number;
  }> {
    return apiFetch<{
      ok: boolean;
      entryId: number;
      userId: number;
      currency?: string;
      delta: number;
      balanceAfter: number;
    }>('/roblox/admin/economy/adjust', {
      method: 'POST',
      headers: adminHeaders(true),
      body: JSON.stringify(payload),
    });
  },

  listGiveaways(): Promise<{ giveaways: AdminGiveaway[] }> {
    return apiFetch<{ giveaways: AdminGiveaway[] }>('/roblox/admin/giveaways', {
      headers: adminHeaders(false),
    });
  },

  listVipServers(): Promise<{ servers: AdminVipServer[] }> {
    return apiFetch<{ servers: AdminVipServer[] }>('/roblox/admin/vip-servers', {
      headers: adminHeaders(false),
    });
  },

  economyLedger(userId?: number): Promise<{ entries: AdminLedgerEntry[] }> {
    const qs = userId && userId > 0 ? `?userId=${encodeURIComponent(String(userId))}` : '';
    return apiFetch<{ entries: AdminLedgerEntry[] }>(`/roblox/admin/economy/ledger${qs}`, {
      headers: adminHeaders(false),
    });
  },

  getSite(): Promise<SiteState> {
    return apiFetch<SiteState>('/roblox/admin/site', { headers: adminHeaders(false) });
  },

  updateBanner(payload: { text: string; level: BannerLevel; reason: string }): Promise<SiteState> {
    return apiFetch<SiteState>('/roblox/admin/site/banner', {
      method: 'POST',
      headers: adminHeaders(true),
      body: JSON.stringify(payload),
    });
  },

  updateFlags(payload: {
    signups_enabled?: boolean;
    uploads_enabled?: boolean;
    market_enabled?: boolean;
    play_enabled?: boolean;
    reason: string;
  }): Promise<SiteState> {
    return apiFetch<SiteState>('/roblox/admin/site/flags', {
      method: 'POST',
      headers: adminHeaders(true),
      body: JSON.stringify(payload),
    });
  },

  getAudit(params?: { limit?: number; action?: string; actor?: string }): Promise<{
    entries: AdminAuditEntry[];
    immutable: boolean;
  }> {
    const q = new URLSearchParams();
    if (params?.limit) q.set('limit', String(params.limit));
    if (params?.action) q.set('action', params.action);
    if (params?.actor) q.set('actor', params.actor);
    const qs = q.toString() ? `?${q.toString()}` : '';
    return apiFetch<{ entries: AdminAuditEntry[]; immutable: boolean }>(`/roblox/admin/audit${qs}`, {
      headers: adminHeaders(false),
    });
  },
};
