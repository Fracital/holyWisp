/**
 * Persistent In-Player UniversalApp Navigation Shell inside `#rbx-play-overlay`.
 *
 * Provides:
 *  - Authentic Roblox top-left menu icon + `Esc` toggle
 *  - Live slide-over navigation across Home, Charts, Catalog, Avatar 3D, Friends, Communities
 *  - Instant game cards hydrated from `omni_bundle.ts`
 *  - Minimize-to-PiP corner viewport while browsing the full site
 *  - 1-click Instant Game Switch without tearing down the player shell
 */

import { MarketApi, SocialApi, apiFetch, escapeHtml, formatCompact } from './api';
import type { FriendEntry, MarketListing } from './api';
import {
  fetchOmniBundle,
  getAllOmniGames,
  getCachedOmniBundle,
  getOmniSortGames,
  omniRatingPercent,
} from './omni_bundle';
import type { OmniBundleResponse, OmniGameMeta } from './omni_bundle';
import { isSafeSameOriginImg } from './render';
import { getGuestState, isGuestSession, onGuestStateChange } from './guest';
import { renderRobloxIcon } from './icons';

export type UniversalAppTab = 'home' | 'charts' | 'catalog' | 'avatar' | 'friends' | 'communities';

export interface UniversalAppShellOptions {
  overlayEl: HTMLElement;
  topbarMetaEl: HTMLElement | null;
  topbarActionsEl: HTMLElement | null;
  stageEl: HTMLElement | null;
  onSwitchGame: (game: OmniGameMeta) => Promise<void> | void;
  onLeave: () => void;
}

export interface UniversalAppShellController {
  openMenu: (tab?: UniversalAppTab) => void;
  closeMenu: () => void;
  toggleMenu: () => void;
  setMinimized: (minimized: boolean) => void;
  isMenuOpen: () => boolean;
  isMinimized: () => boolean;
  setCurrentExperience: (title: string, placeId: number) => void;
  refreshData: () => Promise<void>;
  refreshGuestBadge: () => void;
}

interface CommunityItem {
  id: number;
  name: string;
  description?: string;
  memberCount?: number;
  hasVerifiedBadge?: boolean;
}

interface CommunitiesResponse {
  data?: CommunityItem[];
}

const ROBLOX_TILT_SVG = renderRobloxIcon('roblox-tilt', 18);
const PIP_MIN_SVG = renderRobloxIcon('pip', 15);
const PIP_EXPAND_SVG = renderRobloxIcon('expand', 15);
const CLOSE_SVG = renderRobloxIcon('close', 15);
const MINIMIZE_SVG = renderRobloxIcon('minimize', 15);
const PLAY_SVG = renderRobloxIcon('play', 14);
const THUMB_UP_SVG = renderRobloxIcon('thumb-up-filled', 13);
const PLAYING_SVG = renderRobloxIcon('playing', 13);
const ROBUX_SVG = renderRobloxIcon('robux', 13);
const VERIFIED_SVG = renderRobloxIcon('verified', 13, '', 'Verified');

const UAPP_STYLE_ID = 'rbx-uapp-shell-styles';

function ensureStylesInjected(): void {
  if (document.getElementById(UAPP_STYLE_ID)) return;
  const style = document.createElement('style');
  style.id = UAPP_STYLE_ID;
  style.textContent = `
    .rbx-uapp-menu-btn {
      display: inline-flex;
      align-items: center;
      justify-content: center;
      gap: 6px;
      height: 30px;
      padding: 0 10px;
      border-radius: 6px;
      border: 1px solid rgba(255,255,255,0.14);
      background: rgba(255,255,255,0.08);
      color: #f8fafc;
      font-size: 12px;
      font-weight: 700;
      cursor: pointer;
      transition: background 140ms ease, border-color 140ms ease;
    }
    .rbx-uapp-menu-btn:hover,
    .rbx-uapp-menu-btn[aria-expanded="true"] {
      background: rgba(51, 95, 255, 0.28);
      border-color: rgba(96, 165, 250, 0.6);
    }
    .rbx-uapp-pip-btn {
      display: inline-flex;
      align-items: center;
      gap: 6px;
    }
    .rbx-play-overlay.rbx-uapp-pip {
      inset: auto 18px 18px auto !important;
      width: 368px;
      height: 238px;
      border-radius: 12px;
      overflow: hidden;
      border: 1px solid rgba(255,255,255,0.18);
      box-shadow: 0 18px 48px rgba(0, 0, 0, 0.65);
    }
    .rbx-play-overlay.rbx-uapp-pip .rbx-play-topbar {
      padding: 6px 10px;
      gap: 6px;
    }
    .rbx-play-overlay.rbx-uapp-pip #play-room-id,
    .rbx-play-overlay.rbx-uapp-pip #play-player-count,
    .rbx-play-overlay.rbx-uapp-pip #uapp-guest-bar {
      display: none;
    }
    .rbx-uapp-guest-bar {
      display: inline-flex;
      align-items: center;
      gap: 6px;
      padding: 2px 4px 2px 10px;
      border-radius: 999px;
      background: rgba(255, 255, 255, 0.08);
      border: 1px solid rgba(255, 255, 255, 0.14);
      font-size: 12px;
      color: #e2e8f0;
    }
    .rbx-uapp-guest-bar[hidden] {
      display: none !important;
    }
    .rbx-uapp-guest-name {
      font-weight: 700;
      color: #f8fafc;
      white-space: nowrap;
    }
    .rbx-uapp-claim-btn {
      height: 24px;
      padding: 0 9px;
      border-radius: 999px;
      border: 0;
      background: rgba(0, 176, 111, 0.22);
      color: #6ee7b7;
      font-size: 11px;
      font-weight: 700;
      cursor: pointer;
      transition: background 120ms ease, color 120ms ease;
      white-space: nowrap;
    }
    .rbx-uapp-claim-btn:hover {
      background: #00b06f;
      color: #ffffff;
    }
    .rbx-play-overlay.rbx-uapp-pip .rbx-uapp-drawer {
      display: none !important;
    }
    .rbx-uapp-drawer {
      position: absolute;
      inset: 0;
      z-index: 40;
      display: flex;
      background: rgba(13, 16, 22, 0.92);
      backdrop-filter: blur(18px);
      -webkit-backdrop-filter: blur(18px);
      color: #f3f4f6;
      animation: rbxUappFadeIn 150ms ease;
    }
    .rbx-uapp-drawer[hidden] {
      display: none !important;
    }
    @keyframes rbxUappFadeIn {
      from { opacity: 0; transform: translateY(6px); }
      to { opacity: 1; transform: translateY(0); }
    }
    .rbx-uapp-rail {
      width: 212px;
      flex: 0 0 auto;
      display: flex;
      flex-direction: column;
      justify-content: space-between;
      padding: 16px 12px;
      background: rgba(20, 24, 33, 0.96);
      border-right: 1px solid rgba(255,255,255,0.09);
      gap: 12px;
    }
    .rbx-uapp-brand {
      display: flex;
      align-items: center;
      gap: 10px;
      padding: 4px 8px 12px;
      border-bottom: 1px solid rgba(255,255,255,0.08);
      font-weight: 800;
      font-size: 16px;
      letter-spacing: -0.01em;
    }
    .rbx-uapp-nav {
      display: flex;
      flex-direction: column;
      gap: 4px;
    }
    .rbx-uapp-nav-item {
      display: flex;
      align-items: center;
      justify-content: space-between;
      width: 100%;
      padding: 9px 12px;
      border-radius: 8px;
      border: 0;
      background: transparent;
      color: #cbd5e1;
      font-size: 14px;
      font-weight: 600;
      text-align: left;
      cursor: pointer;
      transition: background 120ms ease, color 120ms ease;
    }
    .rbx-uapp-nav-item:hover {
      background: rgba(255,255,255,0.08);
      color: #ffffff;
    }
    .rbx-uapp-nav-item[aria-selected="true"] {
      background: #335fff;
      color: #ffffff;
    }
    .rbx-uapp-rail-footer {
      display: flex;
      flex-direction: column;
      gap: 8px;
      padding-top: 12px;
      border-top: 1px solid rgba(255,255,255,0.08);
    }
    .rbx-uapp-current-box {
      font-size: 12px;
      color: #94a3b8;
      padding: 0 4px;
      overflow: hidden;
      text-overflow: ellipsis;
      white-space: nowrap;
    }
    .rbx-uapp-main {
      flex: 1 1 auto;
      min-width: 0;
      display: flex;
      flex-direction: column;
      overflow: hidden;
    }
    .rbx-uapp-header {
      display: flex;
      align-items: center;
      justify-content: space-between;
      gap: 12px;
      padding: 14px 20px;
      border-bottom: 1px solid rgba(255,255,255,0.08);
      flex: 0 0 auto;
    }
    .rbx-uapp-header-title {
      margin: 0;
      font-size: 18px;
      font-weight: 700;
    }
    .rbx-uapp-search {
      width: 240px;
      max-width: 100%;
      padding: 7px 12px;
      border-radius: 8px;
      border: 1px solid rgba(255,255,255,0.14);
      background: rgba(255,255,255,0.07);
      color: #f8fafc;
      font-size: 13px;
    }
    .rbx-uapp-body {
      flex: 1 1 auto;
      overflow-y: auto;
      padding: 18px 20px 24px;
    }
    .rbx-uapp-pills {
      display: flex;
      flex-wrap: wrap;
      gap: 8px;
      margin-bottom: 14px;
    }
    .rbx-uapp-pill {
      padding: 6px 12px;
      border-radius: 999px;
      border: 1px solid rgba(255,255,255,0.14);
      background: rgba(255,255,255,0.06);
      color: #cbd5e1;
      font-size: 12px;
      font-weight: 600;
      cursor: pointer;
    }
    .rbx-uapp-pill[aria-pressed="true"] {
      background: #f8fafc;
      color: #0f172a;
      border-color: #f8fafc;
    }
    .rbx-uapp-grid {
      display: grid;
      grid-template-columns: repeat(auto-fill, minmax(168px, 1fr));
      gap: 14px;
    }
    .rbx-uapp-card {
      display: flex;
      flex-direction: column;
      background: rgba(30, 35, 46, 0.92);
      border: 1px solid rgba(255,255,255,0.08);
      border-radius: 10px;
      overflow: hidden;
      transition: transform 120ms ease, border-color 120ms ease;
    }
    .rbx-uapp-card:hover {
      transform: translateY(-2px);
      border-color: rgba(96, 165, 250, 0.55);
    }
    .rbx-uapp-thumb {
      aspect-ratio: 1 / 1;
      width: 100%;
      background: linear-gradient(135deg, #1e293b 0%, #334155 100%);
      display: flex;
      align-items: center;
      justify-content: center;
      overflow: hidden;
      font-size: 24px;
      font-weight: 800;
      color: #e2e8f0;
    }
    .rbx-uapp-thumb img {
      width: 100%;
      height: 100%;
      object-fit: cover;
      display: block;
    }
    .rbx-uapp-card-body {
      padding: 10px;
      display: flex;
      flex-direction: column;
      gap: 6px;
      flex: 1 1 auto;
    }
    .rbx-uapp-card-title {
      font-size: 13px;
      font-weight: 700;
      color: #f8fafc;
      overflow: hidden;
      text-overflow: ellipsis;
      white-space: nowrap;
    }
    .rbx-uapp-card-meta {
      display: flex;
      align-items: center;
      justify-content: space-between;
      font-size: 11px;
      color: #94a3b8;
    }
    .rbx-uapp-switch-btn {
      margin-top: auto;
      width: 100%;
      padding: 6px 10px;
      border-radius: 6px;
      border: 0;
      background: #00b06f;
      color: #ffffff;
      font-size: 12px;
      font-weight: 700;
      cursor: pointer;
    }
    .rbx-uapp-switch-btn:hover {
      background: #00c47c;
    }
    .rbx-uapp-switch-btn:disabled {
      opacity: 0.6;
      cursor: wait;
    }
    .rbx-uapp-avatar-frame {
      width: 100%;
      height: 520px;
      border: 1px solid rgba(255,255,255,0.1);
      border-radius: 10px;
      background: #111317;
    }
    .rbx-uapp-list {
      display: grid;
      grid-template-columns: repeat(auto-fill, minmax(240px, 1fr));
      gap: 12px;
    }
    .rbx-uapp-list-card {
      display: flex;
      align-items: center;
      justify-content: space-between;
      gap: 10px;
      padding: 12px;
      border-radius: 10px;
      background: rgba(30, 35, 46, 0.92);
      border: 1px solid rgba(255,255,255,0.08);
    }
    @media (max-width: 720px) {
      .rbx-uapp-drawer { flex-direction: column; }
      .rbx-uapp-rail { width: 100%; border-right: 0; border-bottom: 1px solid rgba(255,255,255,0.09); }
      .rbx-uapp-nav { flex-direction: row; overflow-x: auto; }
      .rbx-uapp-nav-item { width: auto; white-space: nowrap; }
      .rbx-play-overlay.rbx-uapp-pip { width: 280px; height: 190px; }
    }
  `;
  document.head.appendChild(style);
}

export function mountUniversalAppShell(options: UniversalAppShellOptions): UniversalAppShellController {
  ensureStylesInjected();

  const { overlayEl, topbarMetaEl, topbarActionsEl, stageEl, onSwitchGame, onLeave } = options;

  let activeTab: UniversalAppTab = 'home';
  let activeChartTopic = 'top_playing';
  let searchQuery = '';
  let menuOpen = false;
  let minimized = false;
  let currentExpTitle = 'Experience';
  let currentPlaceId = 0;
  let omniData: OmniBundleResponse | null = getCachedOmniBundle();
  let switchingPlaceId: number | null = null;

  // 1. Top-left Roblox Menu button
  const menuBtn = document.createElement('button');
  menuBtn.type = 'button';
  menuBtn.id = 'uapp-menu-toggle-btn';
  menuBtn.className = 'rbx-uapp-menu-btn';
  menuBtn.setAttribute('aria-expanded', 'false');
  menuBtn.setAttribute('aria-label', 'Open Roblox Menu');
  menuBtn.title = 'Roblox Menu (Esc)';
  menuBtn.innerHTML = `${ROBLOX_TILT_SVG}<span>Menu</span>`;
  if (topbarMetaEl) {
    topbarMetaEl.insertBefore(menuBtn, topbarMetaEl.firstChild);
  }

  // 2. Guest identity pill + subtle Claim Account button in topbar actions
  const guestBar = document.createElement('div');
  guestBar.id = 'uapp-guest-bar';
  guestBar.className = 'rbx-uapp-guest-bar';
  guestBar.hidden = true;
  guestBar.innerHTML = `
    <span id="uapp-guest-name" class="rbx-uapp-guest-name">Guest</span>
    <button type="button" id="uapp-claim-account-btn" class="rbx-uapp-claim-btn" title="Sign up to keep your Guest account">
      Claim Account
    </button>
  `;
  const guestNameEl = guestBar.querySelector<HTMLElement>('#uapp-guest-name');
  const guestClaimBtn = guestBar.querySelector<HTMLButtonElement>('#uapp-claim-account-btn');
  guestClaimBtn?.addEventListener('click', () => {
    window.rbxOpenClaimModal?.({
      reason: 'save your progress, trade items, and use the Marketplace',
    });
  });

  function refreshGuestBadge(): void {
    const st = getGuestState();
    if (st.isGuest && !st.authenticated && st.guest) {
      if (guestNameEl) guestNameEl.textContent = st.guest.username;
      guestBar.hidden = false;
    } else {
      guestBar.hidden = true;
    }
  }

  onGuestStateChange(() => {
    refreshGuestBadge();
  });
  refreshGuestBadge();

  // 3. Minimize-to-PiP button in topbar actions
  const pipBtn = document.createElement('button');
  pipBtn.type = 'button';
  pipBtn.id = 'uapp-pip-toggle-btn';
  pipBtn.className = 'rbx-btn rbx-btn-sm rbx-uapp-pip-btn';
  pipBtn.title = 'Minimize to corner viewport';
  pipBtn.innerHTML = `${PIP_MIN_SVG}<span>Minimize</span>`;
  if (topbarActionsEl) {
    topbarActionsEl.insertBefore(pipBtn, topbarActionsEl.firstChild);
    topbarActionsEl.insertBefore(guestBar, pipBtn);
  }

  // 3. Slide-over UniversalApp Drawer inside stage
  const drawerEl = document.createElement('div');
  drawerEl.id = 'rbx-uapp-drawer';
  drawerEl.className = 'rbx-uapp-drawer';
  drawerEl.setAttribute('role', 'region');
  drawerEl.setAttribute('aria-label', 'Roblox Navigation');
  drawerEl.hidden = true;
  drawerEl.innerHTML = `
    <aside class="rbx-uapp-rail">
      <div>
        <div class="rbx-uapp-brand">${ROBLOX_TILT_SVG}<span>Roblox</span></div>
        <nav class="rbx-uapp-nav" role="tablist" aria-label="In-Player Navigation">
          <button type="button" class="rbx-uapp-nav-item" data-uapp-tab="home" role="tab" aria-selected="true"><span style="display:inline-flex;align-items:center;gap:8px">${renderRobloxIcon('home', 17)}<span>Home</span></span></button>
          <button type="button" class="rbx-uapp-nav-item" data-uapp-tab="charts" role="tab" aria-selected="false"><span style="display:inline-flex;align-items:center;gap:8px">${renderRobloxIcon('charts', 17)}<span>Charts</span></span></button>
          <button type="button" class="rbx-uapp-nav-item" data-uapp-tab="catalog" role="tab" aria-selected="false"><span style="display:inline-flex;align-items:center;gap:8px">${renderRobloxIcon('marketplace', 17)}<span>Catalog</span></span></button>
          <button type="button" class="rbx-uapp-nav-item" data-uapp-tab="avatar" role="tab" aria-selected="false"><span style="display:inline-flex;align-items:center;gap:8px">${renderRobloxIcon('avatar', 17)}<span>Avatar 3D</span></span></button>
          <button type="button" class="rbx-uapp-nav-item" data-uapp-tab="friends" role="tab" aria-selected="false"><span style="display:inline-flex;align-items:center;gap:8px">${renderRobloxIcon('friends', 17)}<span>Friends</span></span></button>
          <button type="button" class="rbx-uapp-nav-item" data-uapp-tab="communities" role="tab" aria-selected="false"><span style="display:inline-flex;align-items:center;gap:8px">${renderRobloxIcon('groups', 17)}<span>Communities</span></span></button>
        </nav>
      </div>
      <div class="rbx-uapp-rail-footer">
        <div id="uapp-current-exp" class="rbx-uapp-current-box">Playing: Experience</div>
        <button type="button" id="uapp-resume-btn" class="rbx-btn rbx-btn-primary rbx-btn-sm" style="display:inline-flex;align-items:center;justify-content:center;gap:6px">${PLAY_SVG}<span>Resume</span></button>
        <button type="button" id="uapp-drawer-pip-btn" class="rbx-btn rbx-btn-sm" style="display:inline-flex;align-items:center;justify-content:center;gap:6px">${MINIMIZE_SVG}<span>Minimize to Corner</span></button>
        <button type="button" id="uapp-leave-btn" class="rbx-btn rbx-btn-danger rbx-btn-sm" style="display:inline-flex;align-items:center;justify-content:center;gap:6px">${CLOSE_SVG}<span>Leave Experience</span></button>
      </div>
    </aside>
    <div class="rbx-uapp-main">
      <div class="rbx-uapp-header">
        <h2 id="uapp-panel-title" class="rbx-uapp-header-title">Home</h2>
        <div style="display:flex;align-items:center;gap:8px">
          <input id="uapp-search-input" type="search" class="rbx-uapp-search" placeholder="Search experiences..." aria-label="Search experiences" />
          <button type="button" id="uapp-close-drawer-btn" class="rbx-btn rbx-btn-sm" style="display:inline-flex;align-items:center;gap:4px">${CLOSE_SVG}<span>Close</span></button>
        </div>
      </div>
      <div id="uapp-panel-body" class="rbx-uapp-body"></div>
    </div>
  `;
  if (stageEl) {
    stageEl.appendChild(drawerEl);
  } else {
    overlayEl.appendChild(drawerEl);
  }

  const panelTitleEl = drawerEl.querySelector<HTMLElement>('#uapp-panel-title');
  const panelBodyEl = drawerEl.querySelector<HTMLElement>('#uapp-panel-body');
  const searchInputEl = drawerEl.querySelector<HTMLInputElement>('#uapp-search-input');
  const currentExpEl = drawerEl.querySelector<HTMLElement>('#uapp-current-exp');

  function renderGameCard(game: OmniGameMeta): string {
    const imgSrc = isSafeSameOriginImg(game.iconUrl)
      ? game.iconUrl
      : isSafeSameOriginImg(game.thumbnailUrl)
        ? game.thumbnailUrl
        : '';
    const thumb = imgSrc
      ? `<img src="${escapeHtml(imgSrc)}" alt="${escapeHtml(game.name)}" loading="lazy" />`
      : escapeHtml((game.name || 'EX').slice(0, 2).toUpperCase());
    const pct = omniRatingPercent(game);
    const isCurrent = game.placeId === currentPlaceId;
    const isSwitching = switchingPlaceId === game.placeId;
    const btnLabel = isSwitching ? 'Switching...' : isCurrent ? 'Rejoin' : 'Play';

    return `
      <div class="rbx-uapp-card">
        <div class="rbx-uapp-thumb">${thumb}</div>
        <div class="rbx-uapp-card-body">
          <div class="rbx-uapp-card-title" title="${escapeHtml(game.name)}">${escapeHtml(game.name)}</div>
          <div class="rbx-uapp-card-meta">
            <span style="display:inline-flex;align-items:center;gap:3px">${THUMB_UP_SVG}${pct !== null ? `${pct}%` : '--'}</span>
            <span style="display:inline-flex;align-items:center;gap:3px">${PLAYING_SVG}${game.playerCount > 0 ? `${formatCompact(game.playerCount)} playing` : formatCompact(game.visits)}</span>
          </div>
          <button type="button" class="rbx-uapp-switch-btn" data-uapp-switch="${game.placeId}" ${isSwitching ? 'disabled' : ''}>
            ${escapeHtml(btnLabel)}
          </button>
        </div>
      </div>
    `;
  }

  function wireSwitchButtons(container: HTMLElement): void {
    container.querySelectorAll<HTMLButtonElement>('[data-uapp-switch]').forEach((btn) => {
      btn.addEventListener('click', async () => {
        const pid = Number(btn.dataset.uappSwitch);
        if (!Number.isFinite(pid) || !omniData) return;
        const game = omniData.contentMetadata.Game[String(pid)];
        if (!game) return;
        switchingPlaceId = pid;
        btn.disabled = true;
        btn.textContent = 'Switching...';
        try {
          await onSwitchGame(game);
          currentPlaceId = game.placeId;
          currentExpTitle = game.name;
          updateCurrentExpLabel();
          closeMenu();
        } finally {
          switchingPlaceId = null;
          if (menuOpen) renderActiveTab();
        }
      });
    });
  }

  function filterBySearch(games: OmniGameMeta[]): OmniGameMeta[] {
    const q = searchQuery.trim().toLowerCase();
    if (!q) return games;
    return games.filter(
      (g) =>
        g.name.toLowerCase().includes(q) ||
        g.creator.toLowerCase().includes(q) ||
        g.genre.toLowerCase().includes(q),
    );
  }

  function renderHomeTab(): void {
    if (!panelBodyEl) return;
    if (!omniData) {
      panelBodyEl.innerHTML = '<div style="color:#94a3b8;font-size:14px">Loading experiences...</div>';
      return;
    }
    const q = searchQuery.trim();
    if (q) {
      const matches = filterBySearch(getAllOmniGames(omniData)).slice(0, 24);
      panelBodyEl.innerHTML = matches.length
        ? `<div class="rbx-uapp-grid">${matches.map(renderGameCard).join('')}</div>`
        : `<div style="color:#94a3b8;font-size:14px">No experiences match "${escapeHtml(q)}".</div>`;
      wireSwitchButtons(panelBodyEl);
      return;
    }
    const cont = getOmniSortGames(omniData, 'continue').slice(0, 8);
    const rec = getOmniSortGames(omniData, 'recommended').slice(0, 8);
    panelBodyEl.innerHTML = `
      <h3 style="margin:0 0 10px;font-size:15px">Continue</h3>
      <div class="rbx-uapp-grid" style="margin-bottom:22px">${cont.map(renderGameCard).join('')}</div>
      <h3 style="margin:0 0 10px;font-size:15px">Recommended For You</h3>
      <div class="rbx-uapp-grid">${rec.map(renderGameCard).join('')}</div>
    `;
    wireSwitchButtons(panelBodyEl);
  }

  function renderChartsTab(): void {
    if (!panelBodyEl) return;
    if (!omniData) {
      panelBodyEl.innerHTML = '<div style="color:#94a3b8;font-size:14px">Loading charts...</div>';
      return;
    }
    const pills: ReadonlyArray<{ id: string; label: string }> = [
      { id: 'top_playing', label: 'Top Playing Now' },
      { id: 'top_rated', label: 'Top Rated' },
      { id: 'classic_2006_2010', label: 'Classic 2006–2010' },
      { id: 'classic_2011_2014', label: 'Classic 2011–2014' },
      { id: 'up_and_coming', label: 'Up-and-Coming' },
    ];
    const games = filterBySearch(getOmniSortGames(omniData, activeChartTopic)).slice(0, 18);
    panelBodyEl.innerHTML = `
      <div class="rbx-uapp-pills">
        ${pills
          .map(
            (p) =>
              `<button type="button" class="rbx-uapp-pill" data-chart-topic="${p.id}" aria-pressed="${
                p.id === activeChartTopic ? 'true' : 'false'
              }">${escapeHtml(p.label)}</button>`,
          )
          .join('')}
      </div>
      <div class="rbx-uapp-grid">${games.map(renderGameCard).join('')}</div>
    `;
    panelBodyEl.querySelectorAll<HTMLButtonElement>('[data-chart-topic]').forEach((btn) => {
      btn.addEventListener('click', () => {
        activeChartTopic = btn.dataset.chartTopic || 'top_playing';
        renderChartsTab();
      });
    });
    wireSwitchButtons(panelBodyEl);
  }

  async function renderCatalogTab(): Promise<void> {
    if (!panelBodyEl) return;
    panelBodyEl.innerHTML = '<div style="color:#94a3b8;font-size:14px">Loading catalog...</div>';
    try {
      const res = await MarketApi.listListings({ limit: 16 });
      const items: MarketListing[] = res.listings || [];
      if (activeTab !== 'catalog') return;
      if (!items.length) {
        panelBodyEl.innerHTML = `
          <div style="padding:18px;border-radius:10px;background:rgba(30,35,46,0.8);border:1px solid rgba(255,255,255,0.08)">
            <p style="margin:0 0 10px;font-size:14px;color:#cbd5e1">Browse avatar items, accessories, and bundles in the Marketplace.</p>
            <a href="/catalog" class="rbx-btn rbx-btn-primary rbx-btn-sm">Open Marketplace</a>
          </div>`;
        return;
      }
      panelBodyEl.innerHTML = `
        <div style="display:flex;justify-content:flex-end;margin-bottom:12px">
          <a href="/catalog" class="rbx-btn rbx-btn-sm">Open Full Marketplace</a>
        </div>
        <div class="rbx-uapp-list">
          ${items
            .map(
              (it) => `
            <div class="rbx-uapp-list-card">
              <div style="min-width:0">
                <div style="font-size:13px;font-weight:700;overflow:hidden;text-overflow:ellipsis;white-space:nowrap">${escapeHtml(it.title)}</div>
                <div style="font-size:12px;color:#94a3b8;display:inline-flex;align-items:center;gap:4px">${escapeHtml(it.category || it.itemType)} · ${ROBUX_SVG}${it.priceUnits}</div>
              </div>
              <a href="/catalog/${it.listingId}" class="rbx-btn rbx-btn-primary rbx-btn-sm">View</a>
            </div>`,
            )
            .join('')}
        </div>`;
    } catch {
      if (activeTab !== 'catalog') return;
      panelBodyEl.innerHTML = `
        <div style="color:#94a3b8;font-size:14px">
          Catalog is temporarily unavailable. <a href="/catalog" style="color:#60a5fa">Open Marketplace</a>
        </div>`;
    }
  }

  function renderAvatarTab(): void {
    if (!panelBodyEl) return;
    panelBodyEl.innerHTML = `
      <div style="display:flex;align-items:center;justify-content:space-between;margin-bottom:12px">
        <span style="font-size:13px;color:#94a3b8">Customize your 3D avatar while staying in your experience.</span>
        <a href="/my/avatar" class="rbx-btn rbx-btn-sm">Open Full Editor</a>
      </div>
      <iframe src="/my/avatar" title="Avatar 3D Editor" class="rbx-uapp-avatar-frame"></iframe>
    `;
  }

  async function renderFriendsTab(): Promise<void> {
    if (!panelBodyEl) return;
    panelBodyEl.innerHTML = '<div style="color:#94a3b8;font-size:14px">Loading friends...</div>';
    try {
      const res = await SocialApi.friends();
      const list: FriendEntry[] = res.data || [];
      if (activeTab !== 'friends') return;
      if (!list.length) {
        panelBodyEl.innerHTML = `
          <div style="padding:18px;border-radius:10px;background:rgba(30,35,46,0.8);border:1px solid rgba(255,255,255,0.08)">
            <p style="margin:0 0 10px;font-size:14px;color:#cbd5e1">No friends online yet. Find players to join their servers.</p>
            <a href="/users/friends" class="rbx-btn rbx-btn-primary rbx-btn-sm">Open Friends</a>
          </div>`;
        return;
      }
      panelBodyEl.innerHTML = `
        <div class="rbx-uapp-list">
          ${list
            .map((f) => {
              const label = f.displayName || f.name;
              const status = f.isOnline ? (f.lastLocation || 'Online') : 'Offline';
              return `
                <div class="rbx-uapp-list-card">
                  <div style="min-width:0">
                    <div style="font-size:13px;font-weight:700">${escapeHtml(label)}</div>
                    <div style="font-size:12px;color:${f.isOnline ? '#4ade80' : '#94a3b8'}">${escapeHtml(status)}</div>
                  </div>
                  <a href="/users/${f.id}/profile" class="rbx-btn rbx-btn-sm">Profile</a>
                </div>`;
            })
            .join('')}
        </div>`;
    } catch {
      if (activeTab !== 'friends') return;
      if (isGuestSession()) {
        panelBodyEl.innerHTML = `
          <div style="padding:18px;border-radius:10px;background:rgba(30,35,46,0.8);border:1px solid rgba(255,255,255,0.08)">
            <p style="margin:0 0 10px;font-size:14px;color:#cbd5e1">Claim your Guest account to add friends and join their active experiences.</p>
            <button type="button" id="uapp-friends-claim-btn" class="rbx-btn rbx-btn-primary rbx-btn-sm">Claim Account</button>
          </div>`;
        panelBodyEl.querySelector('#uapp-friends-claim-btn')?.addEventListener('click', () => {
          window.rbxOpenClaimModal?.({ reason: 'add friends and join their servers' });
        });
      } else {
        panelBodyEl.innerHTML = `
          <div style="padding:18px;border-radius:10px;background:rgba(30,35,46,0.8);border:1px solid rgba(255,255,255,0.08)">
            <p style="margin:0 0 10px;font-size:14px;color:#cbd5e1">Sign in to view your friends and join their active experiences.</p>
            <a href="/login" class="rbx-btn rbx-btn-primary rbx-btn-sm">Log In</a>
          </div>`;
      }
    }
  }

  async function renderCommunitiesTab(): Promise<void> {
    if (!panelBodyEl) return;
    panelBodyEl.innerHTML = '<div style="color:#94a3b8;font-size:14px">Loading communities...</div>';
    try {
      const res = await apiFetch<CommunitiesResponse>('/v1/groups/search?keyword=&limit=12');
      const groups = res.data || [];
      if (activeTab !== 'communities') return;
      if (!groups.length) {
        panelBodyEl.innerHTML = `
          <div style="padding:18px;border-radius:10px;background:rgba(30,35,46,0.8);border:1px solid rgba(255,255,255,0.08)">
            <p style="margin:0 0 10px;font-size:14px;color:#cbd5e1">Discover creator communities and fan clubs.</p>
            <a href="/communities" class="rbx-btn rbx-btn-primary rbx-btn-sm">Browse Communities</a>
          </div>`;
        return;
      }
      panelBodyEl.innerHTML = `
        <div style="display:flex;justify-content:flex-end;margin-bottom:12px">
          <a href="/communities" class="rbx-btn rbx-btn-sm">All Communities</a>
        </div>
        <div class="rbx-uapp-list">
          ${groups
            .map(
              (g) => `
            <div class="rbx-uapp-list-card">
              <div style="min-width:0">
                <div style="font-size:13px;font-weight:700;display:inline-flex;align-items:center;gap:4px">${escapeHtml(g.name)}${g.hasVerifiedBadge ? VERIFIED_SVG : ''}</div>
                <div style="font-size:12px;color:#94a3b8">${formatCompact(g.memberCount || 0)} members</div>
              </div>
              <a href="/groups/${g.id}" class="rbx-btn rbx-btn-sm">Open</a>
            </div>`,
            )
            .join('')}
        </div>`;
    } catch {
      if (activeTab !== 'communities') return;
      panelBodyEl.innerHTML = `
        <div style="color:#94a3b8;font-size:14px">
          <a href="/communities" class="rbx-btn rbx-btn-primary rbx-btn-sm">Browse Communities</a>
        </div>`;
    }
  }

  function renderActiveTab(): void {
    const titles: Record<UniversalAppTab, string> = {
      home: 'Home',
      charts: 'Charts',
      catalog: 'Catalog',
      avatar: 'Avatar 3D',
      friends: 'Friends',
      communities: 'Communities',
    };
    if (panelTitleEl) panelTitleEl.textContent = titles[activeTab];
    if (searchInputEl) {
      searchInputEl.hidden = activeTab !== 'home' && activeTab !== 'charts';
    }
    drawerEl.querySelectorAll<HTMLButtonElement>('[data-uapp-tab]').forEach((btn) => {
      btn.setAttribute('aria-selected', btn.dataset.uappTab === activeTab ? 'true' : 'false');
    });

    if (activeTab === 'home') {
      renderHomeTab();
    } else if (activeTab === 'charts') {
      renderChartsTab();
    } else if (activeTab === 'catalog') {
      void renderCatalogTab();
    } else if (activeTab === 'avatar') {
      renderAvatarTab();
    } else if (activeTab === 'friends') {
      void renderFriendsTab();
    } else {
      void renderCommunitiesTab();
    }
  }

  function updateCurrentExpLabel(): void {
    if (currentExpEl) {
      currentExpEl.textContent = `Playing: ${currentExpTitle}`;
      currentExpEl.title = currentExpTitle;
    }
  }

  async function refreshData(): Promise<void> {
    const bundle = await fetchOmniBundle({
      onUpdate: (fresh) => {
        omniData = fresh;
        if (menuOpen && (activeTab === 'home' || activeTab === 'charts')) {
          renderActiveTab();
        }
      },
    });
    if (bundle) {
      omniData = bundle;
      if (menuOpen && (activeTab === 'home' || activeTab === 'charts')) {
        renderActiveTab();
      }
    }
  }

  function setMinimized(next: boolean): void {
    minimized = next;
    overlayEl.classList.toggle('rbx-uapp-pip', minimized);
    if (minimized) {
      menuOpen = false;
      drawerEl.hidden = true;
      menuBtn.setAttribute('aria-expanded', 'false');
      pipBtn.innerHTML = `${PIP_EXPAND_SVG}<span>Expand</span>`;
      pipBtn.title = 'Expand experience viewport';
    } else {
      pipBtn.innerHTML = `${PIP_MIN_SVG}<span>Minimize</span>`;
      pipBtn.title = 'Minimize to corner viewport';
    }
  }

  function openMenu(tab?: UniversalAppTab): void {
    if (tab) activeTab = tab;
    if (minimized) setMinimized(false);
    menuOpen = true;
    drawerEl.hidden = false;
    menuBtn.setAttribute('aria-expanded', 'true');
    renderActiveTab();
    if (!omniData) {
      void refreshData();
    }
  }

  function closeMenu(): void {
    menuOpen = false;
    drawerEl.hidden = true;
    menuBtn.setAttribute('aria-expanded', 'false');
  }

  function toggleMenu(): void {
    if (menuOpen) {
      closeMenu();
    } else {
      openMenu();
    }
  }

  // Event wiring
  menuBtn.addEventListener('click', toggleMenu);
  pipBtn.addEventListener('click', () => setMinimized(!minimized));
  drawerEl.querySelector('#uapp-resume-btn')?.addEventListener('click', closeMenu);
  drawerEl.querySelector('#uapp-close-drawer-btn')?.addEventListener('click', closeMenu);
  drawerEl.querySelector('#uapp-drawer-pip-btn')?.addEventListener('click', () => setMinimized(true));
  drawerEl.querySelector('#uapp-leave-btn')?.addEventListener('click', () => {
    closeMenu();
    setMinimized(false);
    onLeave();
  });

  drawerEl.querySelectorAll<HTMLButtonElement>('[data-uapp-tab]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const next = btn.dataset.uappTab as UniversalAppTab | undefined;
      if (!next) return;
      activeTab = next;
      renderActiveTab();
    });
  });

  searchInputEl?.addEventListener('input', () => {
    searchQuery = searchInputEl.value;
    if (activeTab === 'home' || activeTab === 'charts') {
      renderActiveTab();
    }
  });

  // Escape MUST pass straight through to #canvas (the Roblox WASM engine's own Escape menu).
  // Do not hijack Escape when #rbx-play-overlay is open.

  return {
    openMenu,
    closeMenu,
    toggleMenu,
    setMinimized,
    isMenuOpen: () => menuOpen,
    isMinimized: () => minimized,
    setCurrentExperience: (title: string, placeId: number) => {
      currentExpTitle = title;
      currentPlaceId = placeId;
      updateCurrentExpLabel();
    },
    refreshData,
    refreshGuestBadge,
  };
}
