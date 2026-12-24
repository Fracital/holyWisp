/**
 * Real roblox.in.net Studio API client.
 *
 * Wired directly to the live C11 endpoints in:
 *   - /home/dev/src/holyWisp/src/apps/roblox_api_compat.c
 *   - /home/dev/src/holyWisp/src/apps/roblox_toolbox.c
 *
 * Zero mocks or fake data. Every request targets real HTTP endpoints.
 */

export interface StudioUser {
  id: number;
  name: string;
  displayName: string;
  email?: string;
  avatarUrl?: string;
  authenticated: boolean;
  source: 'users-api' | 'oauth-userinfo' | 'studio-login' | 'none';
}

export interface StudioOAuthConfig {
  issuer: string;
  authorization_endpoint: string;
  token_endpoint: string;
  userinfo_endpoint: string;
  revocation_endpoint: string;
  jwks_uri: string;
  scopes_supported: string[];
}

export interface StudioGame {
  id: number;
  rootPlaceId: number;
  name: string;
  description: string;
  playing: number;
  visits: number;
  iconUrl: string;
  created?: string;
  updated?: string;
  creatorType: 'User' | 'Group';
  creatorId: number;
  isTemplate?: boolean;
}

export interface StudioGroupRole {
  groupId: number;
  name: string;
  roleName: string;
  rank: number;
}

export interface ToolboxItem {
  id: number;
  assetTypeId: number;
  name: string;
  description: string;
  creatorName: string;
  creatorId: number;
  thumbnailUrl: string;
  priceInRobux: number;
  isFree: boolean;
}

export interface StudioPluginRecord {
  id: string;
  name: string;
  version: string;
  source: 'builtin' | 'ota' | 'cloud' | 'local';
  enabled: boolean;
  description: string;
  securityLevel: number;
}

export interface StudioApiOptions {
  baseUrl?: string;
  credentials?: RequestCredentials;
}

const DEFAULT_BASE_URL =
  typeof window !== 'undefined' && window.location.origin.includes('roblox.in.net')
    ? ''
    : 'https://roblox.in.net';

export class StudioApiClient {
  private baseUrl: string;
  private credentials: RequestCredentials;

  constructor(options: StudioApiOptions = {}) {
    this.baseUrl = (options.baseUrl ?? DEFAULT_BASE_URL).replace(/\/+$/, '');
    this.credentials = options.credentials ?? 'include';
  }

  private url(path: string): string {
    return `${this.baseUrl}${path.startsWith('/') ? path : `/${path}`}`;
  }

  private async requestJson<T>(path: string, init: RequestInit = {}): Promise<T> {
    const headers = new Headers(init.headers ?? {});
    if (!headers.has('Accept')) {
      headers.set('Accept', 'application/json');
    }
    if (init.body && typeof init.body === 'string' && !headers.has('Content-Type')) {
      headers.set('Content-Type', 'application/json');
    }
    const res = await fetch(this.url(path), {
      credentials: this.credentials,
      ...init,
      headers,
    });
    if (!res.ok) {
      let detail = `HTTP ${res.status}`;
      try {
        const body = (await res.json()) as { error?: string; errors?: Array<{ message?: string }> };
        if (body.error) detail = body.error;
        else if (body.errors?.[0]?.message) detail = body.errors[0].message;
      } catch {
        // Ignore JSON decode errors on non-JSON error responses.
      }
      throw new Error(`${path}: ${detail}`);
    }
    return (await res.json()) as T;
  }

  /** GET /v1/users/authenticated with fallback to /oauth/v1/userinfo */
  async getAuthenticatedUser(): Promise<StudioUser> {
    try {
      const data = await this.requestJson<{ id: number; name: string; displayName?: string }>(
        '/v1/users/authenticated',
      );
      if (data && data.id > 0) {
        return {
          id: data.id,
          name: data.name,
          displayName: data.displayName || data.name,
          authenticated: true,
          source: 'users-api',
        };
      }
    } catch {
      // Fall through to OAuth userinfo check.
    }

    try {
      const info = await this.requestJson<{
        sub?: string;
        id?: number;
        name?: string;
        preferred_username?: string;
        email?: string;
      }>('/oauth/v1/userinfo');
      const uid = Number(info.id ?? info.sub ?? 0);
      if (uid > 0) {
        return {
          id: uid,
          name: info.preferred_username || info.name || 'Player',
          displayName: info.name || info.preferred_username || 'Player',
          email: info.email,
          authenticated: true,
          source: 'oauth-userinfo',
        };
      }
    } catch {
      // Unauthenticated.
    }

    return {
      id: 0,
      name: 'Guest',
      displayName: 'Sign In',
      authenticated: false,
      source: 'none',
    };
  }

  /** GET /oauth/.well-known/openid-configuration */
  async getOAuthConfig(): Promise<StudioOAuthConfig> {
    return this.requestJson<StudioOAuthConfig>('/oauth/.well-known/openid-configuration');
  }

  /** Build real /oauth/v1/authorize redirect URL */
  buildOAuthAuthorizeUrl(params: {
    clientId?: string;
    redirectUri?: string;
    state?: string;
    codeChallenge?: string;
    scope?: string;
  }): string {
    const u = new URL(this.url('/oauth/v1/authorize'), window.location.origin);
    u.searchParams.set('response_type', 'code');
    u.searchParams.set('client_id', params.clientId ?? 'roblox-studio-web');
    u.searchParams.set('redirect_uri', params.redirectUri ?? window.location.href.split('#')[0]);
    u.searchParams.set('scope', params.scope ?? 'openid profile');
    if (params.state) u.searchParams.set('state', params.state);
    if (params.codeChallenge) {
      u.searchParams.set('code_challenge', params.codeChallenge);
      u.searchParams.set('code_challenge_method', 'S256');
    }
    return u.toString();
  }

  /** POST /oauth/v1/token */
  async exchangeOAuthCode(code: string, redirectUri: string, codeVerifier?: string): Promise<unknown> {
    const body = new URLSearchParams({
      grant_type: 'authorization_code',
      code,
      redirect_uri: redirectUri,
      client_id: 'roblox-studio-web',
    });
    if (codeVerifier) body.set('code_verifier', codeVerifier);
    return this.requestJson('/oauth/v1/token', {
      method: 'POST',
      headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
      body: body.toString(),
    });
  }

  /** POST /oauth/v1/token/revoke */
  async revokeOAuthToken(token: string): Promise<void> {
    const body = new URLSearchParams({ token });
    await fetch(this.url('/oauth/v1/token/revoke'), {
      method: 'POST',
      credentials: this.credentials,
      headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
      body: body.toString(),
    });
  }

  /** GET /studio-login/v1/login */
  async studioLogin(): Promise<StudioUser> {
    const res = await this.requestJson<{
      user?: { UserId?: number; Username?: string; Email?: { value?: string } };
    }>('/studio-login/v1/login');
    const u = res.user;
    if (!u || !u.UserId) {
      throw new Error('Studio login returned no user');
    }
    return {
      id: u.UserId,
      name: u.Username || 'Player',
      displayName: u.Username || 'Player',
      email: u.Email?.value,
      authenticated: true,
      source: 'studio-login',
    };
  }

  /** GET /v2/users/:id/games */
  async getUserGames(userId: number, limit = 50): Promise<StudioGame[]> {
    if (!userId || userId <= 0) return [];
    const res = await this.requestJson<{
      data?: Array<{
        id: number;
        rootPlace?: { id?: number };
        name: string;
        description?: string;
        placeVisits?: number;
        created?: string;
        updated?: string;
      }>;
    }>(`/v2/users/${userId}/games?limit=${encodeURIComponent(String(limit))}`);
    const list = res.data ?? [];
    return list.map((g) => ({
      id: g.id,
      rootPlaceId: g.rootPlace?.id ?? g.id,
      name: g.name || `Place ${g.id}`,
      description: g.description || '',
      playing: 0,
      visits: g.placeVisits ?? 0,
      iconUrl: '',
      created: g.created,
      updated: g.updated,
      creatorType: 'User',
      creatorId: userId,
    }));
  }

  /** GET /v2/users/:id/groups/roles */
  async getUserGroups(userId: number): Promise<StudioGroupRole[]> {
    if (!userId || userId <= 0) return [];
    const res = await this.requestJson<{
      data?: Array<{
        group?: { id?: number; name?: string };
        role?: { name?: string; rank?: number };
      }>;
    }>(`/v2/users/${userId}/groups/roles`);
    return (res.data ?? [])
      .filter((row) => row.group?.id)
      .map((row) => ({
        groupId: row.group!.id!,
        name: row.group?.name || `Group ${row.group!.id}`,
        roleName: row.role?.name || 'Member',
        rank: row.role?.rank ?? 0,
      }));
  }

  /** GET /v2/groups/:id/games */
  async getGroupGames(groupId: number, limit = 50): Promise<StudioGame[]> {
    if (!groupId || groupId <= 0) return [];
    const res = await this.requestJson<{
      data?: Array<{
        id: number;
        rootPlace?: { id?: number };
        name: string;
        description?: string;
        placeVisits?: number;
        created?: string;
        updated?: string;
      }>;
    }>(`/v2/groups/${groupId}/games?limit=${encodeURIComponent(String(limit))}`);
    return (res.data ?? []).map((g) => ({
      id: g.id,
      rootPlaceId: g.rootPlace?.id ?? g.id,
      name: g.name || `Place ${g.id}`,
      description: g.description || '',
      playing: 0,
      visits: g.placeVisits ?? 0,
      iconUrl: '',
      created: g.created,
      updated: g.updated,
      creatorType: 'Group',
      creatorId: groupId,
    }));
  }

  /** GET /v1/places/gameicons and /v1/games/icons */
  async getGameIcons(universeOrPlaceIds: number[], size = '150x150'): Promise<Map<number, string>> {
    const out = new Map<number, string>();
    const ids = universeOrPlaceIds.filter((id) => Number.isFinite(id) && id > 0);
    if (ids.length === 0) return out;
    const qs = `universeIds=${ids.join(',')}&size=${encodeURIComponent(size)}&format=Png&isCircular=false`;
    try {
      const res = await this.requestJson<{
        data?: Array<{ targetId?: number; imageUrl?: string; state?: string }>;
      }>(`/v1/games/icons?${qs}`);
      for (const item of res.data ?? []) {
        if (item.targetId && item.imageUrl) {
          out.set(item.targetId, item.imageUrl);
        }
      }
    } catch {
      // Fallback to /v1/places/gameicons using placeIds query.
      try {
        const res = await this.requestJson<{
          data?: Array<{ targetId?: number; imageUrl?: string }>;
        }>(`/v1/places/gameicons?placeIds=${ids.join(',')}&size=${encodeURIComponent(size)}&format=Png`);
        for (const item of res.data ?? []) {
          if (item.targetId && item.imageUrl) {
            out.set(item.targetId, item.imageUrl);
          }
        }
      } catch {
        // Leave map empty if thumbnails service is unavailable.
      }
    }
    return out;
  }

  /** GET /v1/users/avatar-headshot */
  async getUserAvatarHeadshot(userId: number, size = '150x150'): Promise<string> {
    if (!userId || userId <= 0) return '';
    try {
      const res = await this.requestJson<{
        data?: Array<{ targetId?: number; imageUrl?: string }>;
      }>(`/v1/users/avatar-headshot?userIds=${userId}&size=${encodeURIComponent(size)}&format=Png&isCircular=true`);
      return res.data?.[0]?.imageUrl ?? '';
    } catch {
      return '';
    }
  }

  /** GET /toolbox-service/v1/marketplace/:assetTypeId */
  async searchToolbox(assetTypeId = 10, keyword = '', limit = 24): Promise<ToolboxItem[]> {
    const params = new URLSearchParams({ limit: String(limit) });
    if (keyword.trim()) params.set('keyword', keyword.trim());
    const path = `/toolbox-service/v1/marketplace/${assetTypeId}?${params.toString()}`;
    const res = await this.requestJson<{
      data?: Array<{
        id?: number;
        assetId?: number;
        asset?: {
          id?: number;
          name?: string;
          description?: string;
          typeId?: number;
        };
        creator?: { id?: number; name?: string };
        thumbnailUrl?: string;
        price?: number;
        name?: string;
        description?: string;
      }>;
    }>(path);

    return (res.data ?? [])
      .map((entry) => {
        const id = entry.asset?.id ?? entry.assetId ?? entry.id ?? 0;
        const price = entry.price ?? 0;
        return {
          id,
          assetTypeId: entry.asset?.typeId ?? assetTypeId,
          name: entry.asset?.name ?? entry.name ?? `Asset ${id}`,
          description: entry.asset?.description ?? entry.description ?? '',
          creatorName: entry.creator?.name ?? 'roblox.in.net',
          creatorId: entry.creator?.id ?? 0,
          thumbnailUrl:
            entry.thumbnailUrl || (id > 0 ? `/asset-thumbnail/image?assetId=${id}&width=150&height=150&format=png` : ''),
          priceInRobux: price,
          isFree: price === 0,
        };
      })
      .filter((item) => item.id > 0);
  }

  /** GET /toolbox-service/v1/items/details?assetIds=... */
  async getToolboxItemDetails(assetIds: number[]): Promise<unknown> {
    const clean = assetIds.filter((n) => Number.isFinite(n) && n > 0);
    if (clean.length === 0) return { data: [] };
    return this.requestJson(`/toolbox-service/v1/items/details?assetIds=${clean.join(',')}`);
  }
}
