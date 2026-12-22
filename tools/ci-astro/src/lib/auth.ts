// Shared Bearer token storage and event helpers for holyWisp CI pages and layout.

export const CI_TOKEN_KEY = 'hw-ci-token';
export const CI_TOKEN_CHANGED_EVENT = 'hw-ci-token-changed';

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
