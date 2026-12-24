import { AccountApi, ApiError, apiFetch } from './api';
import type { AccountSession } from './api';

export type GuestGender = 'classic' | 'boy' | 'girl';

export interface GuestIdentity {
  id: number;
  username: string;
  gender: GuestGender;
}

export interface GuestAccountMeResponse {
  authenticated?: boolean;
  isGuest?: boolean;
  guest?: {
    id?: number;
    username?: string;
    gender?: string | number;
  };
  canTransact?: boolean;
  userId?: string | number;
  accountId?: number;
  id?: number;
  username?: string;
  displayName?: string;
  thumbnail?: string;
  sessionId?: string;
}

export interface GuestState {
  loaded: boolean;
  authenticated: boolean;
  isGuest: boolean;
  guest: GuestIdentity | null;
  canTransact: boolean;
}

export interface GuestPickerOptions {
  experienceTitle?: string;
}

export interface ClaimModalOptions {
  reason?: string;
  onClaimed?: (session: AccountSession) => void;
}

declare global {
  interface Window {
    __RBX_GUEST_STATE__?: GuestState;
    rbxOpenGuestPicker?: (opts?: GuestPickerOptions) => Promise<GuestIdentity | null>;
    rbxOpenClaimModal?: (opts?: ClaimModalOptions | string) => void;
    rbxEnsureGuestForPlay?: (opts?: GuestPickerOptions) => Promise<boolean>;
  }
}

const GENDER_STORAGE_KEY = 'rbx-guest-gender';
const GUEST_EVENT = 'rbx:guest-changed';

let currentState: GuestState = {
  loaded: false,
  authenticated: false,
  isGuest: false,
  guest: null,
  canTransact: false,
};

let inflightMe: Promise<GuestState> | null = null;

export function normalizeGuestGender(raw: unknown): GuestGender {
  if (raw === 1 || raw === '1') return 'boy';
  if (raw === 2 || raw === '2') return 'girl';
  if (typeof raw === 'string') {
    const s = raw.trim().toLowerCase();
    if (s === 'boy' || s === 'male') return 'boy';
    if (s === 'girl' || s === 'female') return 'girl';
  }
  return 'classic';
}

export function getPreferredGuestGender(): GuestGender {
  try {
    const saved = localStorage.getItem(GENDER_STORAGE_KEY);
    if (saved === 'classic' || saved === 'boy' || saved === 'girl') return saved;
  } catch {
    // ignore storage errors
  }
  return 'classic';
}

export function setPreferredGuestGender(gender: GuestGender): void {
  try {
    localStorage.setItem(GENDER_STORAGE_KEY, gender);
  } catch {
    // ignore storage errors
  }
}

function setGuestState(next: GuestState): GuestState {
  currentState = next;
  if (typeof window !== 'undefined') {
    window.__RBX_GUEST_STATE__ = next;
    window.dispatchEvent(new CustomEvent<GuestState>(GUEST_EVENT, { detail: next }));
  }
  return next;
}

export function getGuestState(): GuestState {
  return currentState;
}

export function isGuestSession(): boolean {
  return currentState.isGuest && !currentState.authenticated;
}

export function isAuthenticatedUser(): boolean {
  return currentState.authenticated && !currentState.isGuest;
}

export function onGuestStateChange(cb: (state: GuestState) => void): () => void {
  const handler = (ev: Event) => {
    const detail = (ev as CustomEvent<GuestState>).detail;
    cb(detail ?? currentState);
  };
  window.addEventListener(GUEST_EVENT, handler);
  return () => window.removeEventListener(GUEST_EVENT, handler);
}

function parseMeResponse(data: GuestAccountMeResponse | null): GuestState {
  if (!data || typeof data !== 'object') {
    return { loaded: true, authenticated: false, isGuest: false, guest: null, canTransact: false };
  }

  if (data.isGuest === true || (data.authenticated === false && data.guest)) {
    const g = data.guest;
    const id = Number(g?.id ?? data.accountId ?? data.id ?? 0);
    const username =
      typeof g?.username === 'string' && g.username.trim()
        ? g.username.trim()
        : typeof data.username === 'string' && data.username.trim()
          ? data.username.trim()
          : `Guest ${Math.floor(1000 + Math.random() * 9000)}`;
    const gender = normalizeGuestGender(g?.gender ?? getPreferredGuestGender());
    setPreferredGuestGender(gender);
    return {
      loaded: true,
      authenticated: false,
      isGuest: true,
      guest: { id, username, gender },
      canTransact: false,
    };
  }

  const hasAccountIdentity = Boolean(data.userId || data.username || data.accountId || data.id);
  if (data.authenticated === true || (data.authenticated !== false && hasAccountIdentity)) {
    return {
      loaded: true,
      authenticated: true,
      isGuest: false,
      guest: null,
      canTransact: data.canTransact !== false,
    };
  }

  return { loaded: true, authenticated: false, isGuest: false, guest: null, canTransact: false };
}

export async function fetchAccountMe(force = false): Promise<GuestState> {
  if (currentState.loaded && !force) {
    return currentState;
  }
  if (inflightMe && !force) {
    return inflightMe;
  }

  inflightMe = (async () => {
    try {
      const res = await fetch('/roblox/account/me', {
        credentials: 'include',
        headers: { Accept: 'application/json' },
      });
      if (res.status === 401) {
        return setGuestState({
          loaded: true,
          authenticated: false,
          isGuest: false,
          guest: null,
          canTransact: false,
        });
      }
      if (!res.ok) {
        // Keep previous state on transient 5xx/restart blips so we never mint a guest cookie over a real login.
        return currentState;
      }
      const data = (await res.json()) as GuestAccountMeResponse;
      return setGuestState(parseMeResponse(data));
    } catch {
      return currentState;
    } finally {
      inflightMe = null;
    }
  })();

  return inflightMe;
}

export async function createOrUpdateGuest(gender: GuestGender = getPreferredGuestGender()): Promise<GuestIdentity> {
  setPreferredGuestGender(gender);
  const res = await apiFetch<GuestAccountMeResponse>('/roblox/account/guest', {
    method: 'POST',
    body: JSON.stringify({ gender }),
  });
  const parsed = parseMeResponse({ ...res, isGuest: true, authenticated: false });
  setGuestState(parsed);
  if (parsed.guest) {
    return parsed.guest;
  }
  const fallback: GuestIdentity = {
    id: 0,
    username: `Guest ${Math.floor(1000 + Math.random() * 9000)}`,
    gender,
  };
  setGuestState({
    loaded: true,
    authenticated: false,
    isGuest: true,
    guest: fallback,
    canTransact: false,
  });
  return fallback;
}

export async function claimGuestAccount(payload: {
  username: string;
  password: string;
  displayName?: string;
}): Promise<AccountSession> {
  const username = payload.username.trim();
  const displayName = (payload.displayName || '').trim() || username;
  const password = payload.password;

  let session: AccountSession;
  if (isGuestSession()) {
    session = await apiFetch<AccountSession>('/roblox/account/claim', {
      method: 'POST',
      body: JSON.stringify({
        username,
        account: username,
        displayName,
        password,
        credential: password,
      }),
    });
  } else {
    session = await AccountApi.signup(username, displayName, password);
  }

  setGuestState({
    loaded: true,
    authenticated: true,
    isGuest: false,
    guest: null,
    canTransact: true,
  });

  window.dispatchEvent(new CustomEvent<AccountSession>('rbx:account-claimed', { detail: session }));
  return session;
}

export function isClaimRequiredError(err: unknown): boolean {
  if (!(err instanceof ApiError)) return false;
  if (err.status === 403) {
    const body = err.body as Record<string, unknown> | null;
    if (
      err.message === 'claim_required' ||
      body?.error === 'claim_required' ||
      body?.code === 'GUEST_ACCOUNT_UNCLAIMED'
    ) {
      return true;
    }
  }
  if (err.status === 401 && isGuestSession()) {
    return true;
  }
  return false;
}

export function handleTransactionError(err: unknown, contextLabel?: string): boolean {
  if (isClaimRequiredError(err)) {
    window.rbxOpenClaimModal?.(contextLabel ? { reason: contextLabel } : undefined);
    return true;
  }
  if (err instanceof ApiError && (err.status === 401 || err.status === 403) && !isAuthenticatedUser()) {
    if (isGuestSession()) {
      window.rbxOpenClaimModal?.(contextLabel ? { reason: contextLabel } : undefined);
    } else {
      window.rbxOpenAuthModal?.('signup');
    }
    return true;
  }
  return false;
}

export function requireTransactAccount(contextLabel?: string): boolean {
  if (isAuthenticatedUser()) return true;
  if (isGuestSession()) {
    window.rbxOpenClaimModal?.(contextLabel ? { reason: contextLabel } : undefined);
    return false;
  }
  return true;
}

export async function ensureGuestForPlay(opts?: GuestPickerOptions): Promise<boolean> {
  const state = await fetchAccountMe();
  if (state.authenticated && !state.isGuest) {
    return true;
  }
  if (state.isGuest && state.guest) {
    return true;
  }
  if (typeof window.rbxOpenGuestPicker === 'function') {
    const picked = await window.rbxOpenGuestPicker(opts);
    return picked !== null;
  }
  // Fallback if modal is not mounted on a standalone page
  try {
    await createOrUpdateGuest(getPreferredGuestGender());
    return true;
  } catch {
    return true;
  }
}

export function getGuestAvatarUrl(gender: GuestGender): string {
  if (gender === 'boy') return '/thumbs/guest-boy.png';
  if (gender === 'girl') return '/thumbs/guest-girl.png';
  return '/thumbs/guest-classic.png';
}

export function getGuestAvatarAlt(gender: GuestGender): string {
  if (gender === 'boy') return 'Boy Guest avatar';
  if (gender === 'girl') return 'Girl Guest avatar';
  return 'Classic Guest avatar';
}

export function getGuestAvatarSvg(gender: GuestGender, size = 84): string {
  const src = getGuestAvatarUrl(gender);
  const alt = getGuestAvatarAlt(gender);
  return `<img class="rbx-guest-avatar-img" src="${src}" alt="${alt}" width="${size}" height="${size}" decoding="async" />`;
}

let guestModalsInitialized = false;

export function initGuestModals(): void {
  if (guestModalsInitialized) return;
  guestModalsInitialized = true;

  const pickerModal = document.getElementById('rbx-guest-picker-modal');
  const pickerSubtitle = document.getElementById('rbx-guest-picker-subtitle');
  const pickerPlayBtn = document.getElementById('rbx-guest-picker-play-btn') as HTMLButtonElement | null;
  const pickerErrEl = document.getElementById('rbx-guest-picker-error');
  const genderCards = Array.from(document.querySelectorAll<HTMLButtonElement>('[data-guest-gender]'));

  const claimModal = document.getElementById('rbx-guest-claim-modal');
  const claimAvatarEl = document.getElementById('rbx-guest-claim-avatar');
  const claimNameEl = document.getElementById('rbx-guest-claim-name');
  const claimReasonEl = document.getElementById('rbx-guest-claim-reason');
  const claimForm = document.getElementById('rbx-guest-claim-form') as HTMLFormElement | null;
  const claimSubmitBtn = document.getElementById('rbx-guest-claim-submit') as HTMLButtonElement | null;
  const claimErrEl = document.getElementById('rbx-guest-claim-error');

  let selectedGender: GuestGender = getPreferredGuestGender();
  let pendingPickerResolve: ((guest: GuestIdentity | null) => void) | null = null;
  let pendingClaimCallback: ((sess: AccountSession) => void) | null = null;

  function syncGenderCards(): void {
    genderCards.forEach((card) => {
      const g = normalizeGuestGender(card.dataset.guestGender);
      const active = g === selectedGender;
      card.setAttribute('aria-checked', active ? 'true' : 'false');
      card.dataset.selected = active ? 'true' : 'false';
    });
  }

  function closePicker(result: GuestIdentity | null): void {
    if (pickerModal) pickerModal.hidden = true;
    const resolve = pendingPickerResolve;
    pendingPickerResolve = null;
    resolve?.(result);
  }

  function closeClaimModal(): void {
    if (claimModal) claimModal.hidden = true;
    pendingClaimCallback = null;
  }

  genderCards.forEach((card) => {
    card.addEventListener('click', () => {
      selectedGender = normalizeGuestGender(card.dataset.guestGender);
      setPreferredGuestGender(selectedGender);
      syncGenderCards();
    });
  });

  syncGenderCards();

  document.getElementById('rbx-guest-picker-close')?.addEventListener('click', () => closePicker(null));
  pickerModal?.addEventListener('click', (e) => {
    if (e.target === pickerModal) closePicker(null);
  });

  pickerModal?.querySelectorAll<HTMLButtonElement>('[data-guest-open-auth]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const tab = btn.dataset.guestOpenAuth === 'signin' ? 'signin' : 'signup';
      closePicker(null);
      window.rbxOpenAuthModal?.(tab);
    });
  });

  pickerPlayBtn?.addEventListener('click', async () => {
    if (pickerErrEl) pickerErrEl.hidden = true;
    pickerPlayBtn.disabled = true;
    const origHtml = pickerPlayBtn.innerHTML;
    pickerPlayBtn.textContent = 'Joining as Guest...';
    try {
      const guest = await createOrUpdateGuest(selectedGender);
      closePicker(guest);
    } catch (err) {
      if (pickerErrEl) {
        pickerErrEl.textContent = err instanceof Error ? err.message : 'Unable to start Guest session';
        pickerErrEl.hidden = false;
      }
    } finally {
      pickerPlayBtn.disabled = false;
      pickerPlayBtn.innerHTML = origHtml;
    }
  });

  document.getElementById('rbx-guest-claim-close')?.addEventListener('click', closeClaimModal);
  claimModal?.addEventListener('click', (e) => {
    if (e.target === claimModal) closeClaimModal();
  });

  claimModal?.querySelectorAll<HTMLButtonElement>('[data-claim-open-auth]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const tab = btn.dataset.claimOpenAuth === 'signin' ? 'signin' : 'signup';
      closeClaimModal();
      window.rbxOpenAuthModal?.(tab);
    });
  });

  claimForm?.addEventListener('submit', async (e) => {
    e.preventDefault();
    if (claimErrEl) claimErrEl.hidden = true;
    const fd = new FormData(claimForm);
    const username = String(fd.get('username') || '').trim();
    const displayName = String(fd.get('displayName') || '').trim();
    const password = String(fd.get('password') || '');

    if (username.length < 3) {
      if (claimErrEl) {
        claimErrEl.textContent = 'Username must be at least 3 characters.';
        claimErrEl.hidden = false;
      }
      return;
    }
    if (password.length < 8) {
      if (claimErrEl) {
        claimErrEl.textContent = 'Password must be at least 8 characters.';
        claimErrEl.hidden = false;
      }
      return;
    }

    if (claimSubmitBtn) {
      claimSubmitBtn.disabled = true;
      claimSubmitBtn.textContent = 'Claiming Account...';
    }
    try {
      const session = await claimGuestAccount({ username, displayName, password });
      const cb = pendingClaimCallback;
      claimForm.reset();
      closeClaimModal();
      cb?.(session);
    } catch (err) {
      if (claimErrEl) {
        claimErrEl.textContent = err instanceof Error ? err.message : 'Unable to claim account';
        claimErrEl.hidden = false;
      }
    } finally {
      if (claimSubmitBtn) {
        claimSubmitBtn.disabled = false;
        claimSubmitBtn.textContent = 'Claim Account & Sign Up';
      }
    }
  });

  document.addEventListener('keydown', (e) => {
    if (e.key !== 'Escape') return;
    if (claimModal && !claimModal.hidden) {
      e.stopPropagation();
      closeClaimModal();
      return;
    }
    if (pickerModal && !pickerModal.hidden) {
      e.stopPropagation();
      closePicker(null);
    }
  });

  window.rbxOpenGuestPicker = (opts?: GuestPickerOptions): Promise<GuestIdentity | null> => {
    if (!pickerModal) {
      return createOrUpdateGuest(getPreferredGuestGender());
    }
    if (pendingPickerResolve) {
      pendingPickerResolve(null);
      pendingPickerResolve = null;
    }
    selectedGender = currentState.guest?.gender ?? getPreferredGuestGender();
    syncGenderCards();
    if (pickerErrEl) pickerErrEl.hidden = true;
    if (pickerSubtitle) {
      pickerSubtitle.textContent = opts?.experienceTitle
        ? `Pick a Guest avatar to jump straight into ${opts.experienceTitle}.`
        : 'Pick a classic Guest avatar to jump straight into the experience.';
    }
    pickerModal.hidden = false;
    pickerPlayBtn?.focus();
    return new Promise<GuestIdentity | null>((resolve) => {
      pendingPickerResolve = resolve;
    });
  };

  window.rbxOpenClaimModal = (opts?: ClaimModalOptions | string): void => {
    if (!claimModal) {
      window.rbxOpenAuthModal?.('signup');
      return;
    }
    const normalized: ClaimModalOptions = typeof opts === 'string' ? { reason: opts } : (opts ?? {});
    pendingClaimCallback = normalized.onClaimed ?? null;
    if (claimErrEl) claimErrEl.hidden = true;

    const guest = currentState.guest;
    const gender = guest?.gender ?? getPreferredGuestGender();
    const guestLabel = guest?.username || 'Guest';

    if (claimAvatarEl) {
      claimAvatarEl.innerHTML = getGuestAvatarSvg(gender, 54);
    }
    if (claimNameEl) {
      claimNameEl.textContent = guestLabel;
    }
    if (claimReasonEl) {
      claimReasonEl.textContent = normalized.reason
        ? `Claim your ${guestLabel} account by signing up to ${normalized.reason}.`
        : `Sign up now to claim ${guestLabel} and unlock Marketplace purchases, Trading, Robux, and Creator uploads.`;
    }

    claimModal.hidden = false;
    const usernameInput = claimForm?.querySelector<HTMLInputElement>('input[name="username"]');
    usernameInput?.focus();
  };

  window.rbxEnsureGuestForPlay = ensureGuestForPlay;
}
