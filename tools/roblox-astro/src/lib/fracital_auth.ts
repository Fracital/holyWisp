// Fracital OAuth / SSO integration for roblox.int.eli.gift.
// Drives fracit.al auth endpoints through the same Stomp origin bridge pattern used by src/lib/ads.ts,
// and supports Fracital's built-in PKCE /browser-auth flow so signed-in Fracital users can auto-link
// or sign in with Google, Discord, GitHub, Microsoft, or their Fracital account.

export type FracitalProvider = 'google' | 'discord' | 'github' | 'microsoft' | 'fracital';

export interface FracitalSsoResult {
  ok: boolean;
  authenticated?: boolean;
  userId?: number;
  username?: string;
  displayName?: string;
  error?: string;
}

const FRACITAL_ORIGIN = 'https://fracit.al';
export const FRACITAL_CLIENT_ID = 'roblox-in-net';
const WISP_URL = 'wss://holywisp.fracit.al/';
const PKCE_VERIFIER_KEY = 'rbx-fracital-pkce-verifier';
const PKCE_STATE_KEY = 'rbx-fracital-pkce-state';
const PKCE_PROVIDER_KEY = 'rbx-fracital-pkce-provider';

function randomUrlSafe(bytes = 32): string {
  const arr = new Uint8Array(bytes);
  crypto.getRandomValues(arr);
  let bin = '';
  for (let i = 0; i < arr.length; i++) bin += String.fromCharCode(arr[i]);
  return btoa(bin).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
}

async function sha256Base64Url(input: string): Promise<string> {
  const enc = new TextEncoder().encode(input);
  const digest = await crypto.subtle.digest('SHA-256', enc);
  const bytes = new Uint8Array(digest);
  let bin = '';
  for (let i = 0; i < bytes.length; i++) bin += String.fromCharCode(bytes[i]);
  return btoa(bin).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
}

export function getFracitalSsoCallbackUrl(): string {
  return `${window.location.origin}/login?fracital_sso=1`;
}

// Start a Fracital PKCE browser-auth handoff for any supported provider (or auto-link if already signed in on fracit.al).
export async function startFracitalSignIn(provider: FracitalProvider = 'fracital'): Promise<void> {
  const verifier = randomUrlSafe(32);
  const challenge = await sha256Base64Url(verifier);
  const state = randomUrlSafe(16);

  try {
    sessionStorage.setItem(PKCE_VERIFIER_KEY, verifier);
    sessionStorage.setItem(PKCE_STATE_KEY, state);
    sessionStorage.setItem(PKCE_PROVIDER_KEY, provider);
  } catch {
    // sessionStorage unavailable
  }

  const redirectUri = getFracitalSsoCallbackUrl();
  const params = new URLSearchParams({
    client_id: FRACITAL_CLIENT_ID,
    redirect_uri: redirectUri,
    response_type: 'code',
    code_challenge: challenge,
    code_challenge_method: 'S256',
    state,
    scope: 'profile email',
  });
  if (provider !== 'fracital') {
    params.set('provider', provider);
  }

  // Prefer opening Fracital's real /browser-auth PKCE flow; the user signs in with Google/Discord/GitHub/Microsoft/Fracital
  // on the fracit.al origin, which returns ?code=...&state=... back to /login?fracital_sso=1.
  window.location.href = `${FRACITAL_ORIGIN}/browser-auth?${params.toString()}`;
}

// Probe fracit.al session over the Stomp bridge (same origin-bridge technique as ads.ts) when a user arrives from Fracital.
export async function probeFracitalSessionViaStomp(): Promise<{ signedIn: boolean; token?: string }> {
  try {
    const win = window as unknown as {
      __rbxStompBridge?: { fetch?: (url: string, init?: RequestInit) => Promise<Response> };
      stomp?: { fetch?: (url: string, init?: RequestInit) => Promise<Response> };
    };
    const stompFetch = win.__rbxStompBridge?.fetch || win.stomp?.fetch;
    if (typeof stompFetch === 'function') {
      const r = await stompFetch(`${FRACITAL_ORIGIN}/api/auth/get-session`, {
        method: 'GET',
        credentials: 'include',
        headers: { 'X-Fracital-Wisp': WISP_URL },
      });
      if (r.ok) {
        const data = (await r.json().catch(() => null)) as {
          session?: { token?: string };
          token?: string;
        } | null;
        const token = data?.session?.token || data?.token;
        if (token) return { signedIn: true, token };
      }
    }
  } catch {
    // Stomp bridge unavailable or signed out on fracit.al
  }
  return { signedIn: false };
}

// Exchange a Fracital PKCE code or Bearer token with our server-side SSO endpoint to auto-create/link roblox_accounts.
export async function completeFracitalSsoCallback(): Promise<FracitalSsoResult | null> {
  const url = new URL(window.location.href);
  const oauthErr = url.searchParams.get('error');
  const oauthErrDesc = url.searchParams.get('error_description');
  const code = url.searchParams.get('code');
  const state = url.searchParams.get('state');
  const token = url.searchParams.get('fracital_token');

  if (!oauthErr && !code && !token && url.searchParams.get('fracital_sso') !== '1') {
    return null;
  }

  let verifier = '';
  let expectedState = '';
  try {
    verifier = sessionStorage.getItem(PKCE_VERIFIER_KEY) || '';
    expectedState = sessionStorage.getItem(PKCE_STATE_KEY) || '';
    sessionStorage.removeItem(PKCE_VERIFIER_KEY);
    sessionStorage.removeItem(PKCE_STATE_KEY);
    sessionStorage.removeItem(PKCE_PROVIDER_KEY);
  } catch {
    // ignore
  }

  if (oauthErr) {
    return { ok: false, error: oauthErrDesc || `Fracital sign-in cancelled (${oauthErr}).` };
  }

  if (expectedState && state && expectedState !== state) {
    return { ok: false, error: 'Fracital sign-in state mismatch. Please try again.' };
  }

  const body: Record<string, string> = {
    clientId: FRACITAL_CLIENT_ID,
    redirectUri: getFracitalSsoCallbackUrl(),
  };
  if (code) {
    body.code = code;
    if (verifier) body.codeVerifier = verifier;
  } else if (token) {
    body.token = token;
  } else {
    return null;
  }

  const res = await fetch('/roblox/account/fracital/sso', {
    method: 'POST',
    credentials: 'include',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(body),
  });
  const data = (await res.json().catch(() => ({}))) as FracitalSsoResult;
  if (!res.ok) {
    return { ok: false, error: data.error || `Fracital sign-in failed (${res.status})` };
  }
  return { ...data, ok: true };
}
