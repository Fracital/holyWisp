// Shared Bearer token and GitHub OAuth session helpers for holyWisp CI pages and layout.

export const CI_TOKEN_KEY = 'hw-ci-token';
export const CI_TOKEN_CHANGED_EVENT = 'hw-ci-token-changed';

export interface CiAuthState {
  authenticated: boolean;
  method: 'github' | 'bearer' | 'none';
  login: string;
  githubOAuthConfigured: boolean;
}

export function getSavedApiToken(): string {
  try {
    return (localStorage.getItem(CI_TOKEN_KEY) || '').trim();
  } catch {
    return '';
  }
}

export function setSavedApiToken(token: string): void {
  try {
    const trimmed = token.trim();
    if (trimmed) localStorage.setItem(CI_TOKEN_KEY, trimmed);
    else localStorage.removeItem(CI_TOKEN_KEY);
  } catch {}
  window.dispatchEvent(new Event(CI_TOKEN_CHANGED_EVENT));
}

export function getAuthHeaders(): Record<string, string> {
  const tok = getSavedApiToken();
  return tok ? { Authorization: `Bearer ${tok}` } : {};
}

export function getGitHubLoginUrl(nextPath?: string): string {
  const next = nextPath ?? `${window.location.pathname}${window.location.search}`;
  const safe = next.startsWith('/') && !next.startsWith('//') ? next : '/';
  return `/github/login?next=${encodeURIComponent(safe)}`;
}

export async function fetchAuthState(): Promise<CiAuthState> {
  try {
    const res = await fetch('/api/auth/me', {
      cache: 'no-store',
      credentials: 'same-origin',
      headers: getAuthHeaders(),
    });
    if (!res.ok) {
      return { authenticated: false, method: 'none', login: '', githubOAuthConfigured: false };
    }
    const data = await res.json();
    return {
      authenticated: Boolean(data?.authenticated),
      method: data?.method === 'github' || data?.method === 'bearer' ? data.method : 'none',
      login: typeof data?.login === 'string' ? data.login : '',
      githubOAuthConfigured: Boolean(data?.githubOAuthConfigured),
    };
  } catch {
    return { authenticated: false, method: 'none', login: '', githubOAuthConfigured: false };
  }
}

export async function logoutGitHub(): Promise<void> {
  try {
    await fetch('/api/auth/logout', {
      method: 'POST',
      credentials: 'same-origin',
    });
  } catch {}
  window.dispatchEvent(new Event(CI_TOKEN_CHANGED_EVENT));
}
