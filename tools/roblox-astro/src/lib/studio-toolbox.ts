/* Roblox Studio 0.751 Toolbox Component
 * Grounded in BuiltInPlugins/Toolbox/Src/Util/Constants.luac.s and StudioContent/textures/StudioToolbox/.
 * Pure TypeScript + scoped CSS using --st-* theme variables from studio-ui-shell.css.
 */

export type ToolboxTab = 'marketplace' | 'inventory' | 'recent' | 'creations';
export type ToolboxCategory = 'models' | 'decals' | 'audio' | 'meshes' | 'plugins' | 'accessories';
export type ToolboxSort = 'relevance' | 'popular' | 'newest' | 'votes';

export interface ToolboxItem {
  assetId: number;
  assetTypeId?: number;
  assetType?: string;
  name: string;
  description?: string;
  creatorId?: number;
  creatorName?: string;
  creatorType?: string;
  creatorVerified?: boolean;
  isEndorsed?: boolean;
  voteUp?: number;
  voteDown?: number;
  userVote?: boolean | null;
  thumbnailUrl?: string;
  category?: ToolboxCategory;
  /** Optional explicit audio duration in seconds (falls back to parsing description text). */
  durationSeconds?: number;
  createdUtc?: string;
  updatedUtc?: string;
  price?: number;
}

export interface StudioToolboxState {
  tab: ToolboxTab;
  category: ToolboxCategory;
  sort: ToolboxSort;
  query: string;
  verifiedOnly: boolean;
  endorsedOnly: boolean;
  creatorFilter: string;
  itemCount: number;
  source: 'live' | 'local' | 'recent' | '';
}

export interface StudioToolboxOptions {
  /** Container element where the Toolbox UI (tabs, header, grid/list) is mounted. */
  container: HTMLElement;
  /** Called when the user clicks an asset to insert it into the place. */
  onInsert: (item: ToolboxItem, dropX?: number, dropY?: number, dropZ?: number) => void | Promise<void>;
  /** Optional callback when an asset starts being dragged (in addition to setting application/x-roblox-toolbox). */
  onDragStart?: (item: ToolboxItem, ev: DragEvent) => void;
  /** Optional smooth pointer-based drag handler (replaces native HTML5 ghost drag on cards). */
  onPointerDrag?: (item: ToolboxItem, ev: PointerEvent, el: HTMLElement) => void;
  /** Optional callback when active tab, category, or search query changes. */
  onChange?: (state: StudioToolboxState) => void;
  /** Initial active tab (default: 'marketplace'). */
  initialTab?: ToolboxTab;
  /** Initial category (default: 'models'). */
  initialCategory?: ToolboxCategory;
  /** Initial sort order (default: 'relevance'). */
  initialSort?: ToolboxSort;
  /** Optional live search endpoint override (default: '/toolbox-service/v1/search/items/details'). */
  searchEndpoint?: string;
  /** Optional marketplace category fallback endpoint base (default: '/toolbox-service/v1/marketplace'). */
  marketplaceEndpoint?: string;
  /** Optional item details endpoint override (default: '/toolbox-service/v1/items/details'). */
  detailsEndpoint?: string;
  /** Optional Creator Store asset endpoint base override (default: '/creator-store-api/v1/assets'). */
  creatorStoreEndpoint?: string;
  /** Optional Creations endpoint base override (default: '/toolbox-service/v1/creations'). */
  creationsEndpoint?: string;
  /** Optional Inventory endpoint base override (default: '/toolbox-service/v1/inventory/user'). */
  inventoryEndpoint?: string;
  /** Optional Recent endpoint base override (default: '/toolbox-service/v1/recent/user'). */
  recentEndpoint?: string;
  /** Optional signed-in userId for live Inventory/Recent endpoints (default: 1). */
  userId?: number;
  /** Optional Voting endpoint base override (default: '/toolbox-service/v1/voting/assets'). */
  votingEndpoint?: string;
}

export interface StudioToolboxController {
  /** Reload current tab/category dataset. */
  refresh(): Promise<void>;
  /** Record an inserted item into the Recent tab (also called on click-insert). */
  recordRecent(item: ToolboxItem): void;
  /** Programmatically switch tab. */
  setTab(tab: ToolboxTab): void;
  /** Programmatically switch category. */
  setCategory(cat: ToolboxCategory): void;
  /** Programmatically switch sort order. */
  setSort(sort: ToolboxSort): void;
  /** Programmatically set search query. */
  setQuery(query: string): void;
  /** Programmatically toggle Verified Creators filter. */
  setVerifiedOnly(enabled: boolean): void;
  /** Programmatically toggle Endorsed-only filter. */
  setEndorsedOnly(enabled: boolean): void;
  /** Programmatically filter by creator name (empty string clears). */
  setCreatorFilter(creatorName: string): void;
  /** Focus the search input. */
  focusSearch(): void;
  /** Read current state snapshot. */
  getState(): StudioToolboxState;
  /** Tear down DOM, audio preview, timers, and listeners. */
  destroy(): void;
}

const TOOLBOX_RECENT_KEY = 'rbx-studio-toolbox-recent';
const TOOLBOX_CREATIONS_KEY = 'rbx-studio-toolbox-creations';
const TOOLBOX_AUDIO_VOL_KEY = 'rbx-studio-toolbox-audio-vol';
const SCOPED_STYLE_ID = 'st-toolbox-scoped-css';

const CATEGORY_ORDER: ToolboxCategory[] = ['models', 'decals', 'meshes', 'audio', 'plugins', 'accessories'];

const ACCESSORY_ASSET_TYPE_IDS: readonly number[] = [8, 41, 42, 43, 44, 45, 46, 47];

const ACCESSORY_ASSET_TYPE_SET = new Set<number>(ACCESSORY_ASSET_TYPE_IDS);

export function isAccessoryAssetTypeId(assetTypeId: number | undefined): boolean {
  return typeof assetTypeId === 'number' && ACCESSORY_ASSET_TYPE_SET.has(assetTypeId);
}

const SORT_ORDER: ToolboxSort[] = ['relevance', 'popular', 'newest', 'votes'];

const SORT_LABELS: Record<ToolboxSort, string> = {
  relevance: 'Relevance',
  popular: 'Popular',
  newest: 'Newest',
  votes: 'Votes',
};

const CATEGORY_LABELS: Record<ToolboxCategory, string> = {
  models: 'Models',
  decals: 'Images',
  meshes: 'Meshes',
  audio: 'Audio',
  plugins: 'Plugins',
  accessories: 'Accessories',
};

const CATEGORY_ASSET_TYPE_ID: Record<ToolboxCategory, number> = {
  models: 10,
  decals: 13,
  meshes: 40,
  audio: 3,
  plugins: 38,
  accessories: 8,
};

const TAB_DEFS: ReadonlyArray<{ id: ToolboxTab; label: string; iconKey: keyof typeof STUDIO_ICONS }> = [
  { id: 'marketplace', label: 'Marketplace', iconKey: 'shop' },
  { id: 'inventory', label: 'Inventory', iconKey: 'inventory' },
  { id: 'recent', label: 'Recent', iconKey: 'recent' },
  { id: 'creations', label: 'Creations', iconKey: 'creations' },
];

// Authentic Roblox Studio 0.578 monochrome PNG masks from
// StudioContent/textures/StudioToolbox/{Tabs,Voting,AudioPreview}/*.png
const STUDIO_ICONS = {
  shop: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABAAAAAQCAQAAAC1+jfqAAAACXBIWXMAAAsSAAALEgHS3X78AAAAbUlEQVR42n3O0Q3AIAgEUEboSIzAKI7kSIzgCG5wjbmkEJUePwYeBoF8ZRhYGbDo5nGOnWBtOwwGBzB28HAv/rqCeJ9AcnMHPyFwVHGCXoJO0ErQCLQESiAlEILqTCeoz+wB7AqMgKWYyJlQTl5wgpR8D3FtowAAAABJRU5ErkJggg==',
  inventory: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABAAAAAQCAQAAAC1+jfqAAAACXBIWXMAAAsSAAALEgHS3X78AAAAL0lEQVR42mP4z/B/wX8oALIY0PlAASDDACxhAGRh8EEMZIDCHzwKCEDCCkZGQAEAB4OVAIg4EjEAAAAASUVORK5CYII=',
  recent: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABAAAAAQCAQAAAC1+jfqAAAACXBIWXMAAAsSAAALEgHS3X78AAAAeklEQVR42o2RUQ3EQAgFkXASkHISTgJSKuUkVAISkFAJ62DapiUkzXbb4YNA5oPwBDnLcBLHcn80JbgSaApKI/lvlTT0EIJin4vYBYNbAUzwoeACQ4Ge0EbChKD4vQAzH4SpBOfKwpdfHWmMsHxUn6hX92jom7Ce4l4BjhW87ItLURMAAAAASUVORK5CYII=',
  creations: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABAAAAAQCAQAAAC1+jfqAAAAVElEQVR42p3QwQ3AMAhDUUbISBktGzBaRvEIv+oBqcAhat7ZMsIWGCzESyzr2Hxty1gUpQVRKQfojoGfJ5zKT29WDEQQwzo81XdMwrRLaYErqE/0ACXk07ySpqmUAAAAAElFTkSuQmCC',
  search: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABgAAAAYCAQAAABKfvVzAAAACXBIWXMAABJ0AAASdAHeZh94AAAA3ElEQVR42p2TwQ2EIBBFaWB62LtlWYFH+/BqG969W4KxAPdkAhgk5K8EVpIFjOzzNs4bZ2RgX0Cm2QbF4VF8G0wDYmlAckICOSUVvPa3T1hEp1vdik4uLrKveEXVXbqcUYNCFLWcvUKJZvYRxOJSY9SYaXx1Ss/mvmKaK7QNsNQsA2qcbMMVUNyOCsoKZMdX/MrAiejYDaKDpQoCdHsn6PZPobil4qGLf2v5wZWvRgiv+eWz6B70u95rbr2D8vAC6T5S7q8oKKkEDZV7wstIyZNSGCtU2FNARw8c6gMFGrdvcUaqCwAAAABJRU5ErkJggg==',
  clear: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABgAAAAYCAQAAABKfvVzAAAACXBIWXMAABJ0AAASdAHeZh94AAAA/UlEQVR42p1UuxGDMAzVBBqFBVkAusACyRykp8oMSZEFfBS2sQsFWfjCL9wpr7Kk90DWx7AEoa9NHwPNiMH0viaEIxC6ahzoAOPgKsI9/SHh4Exn21jG0ramC068UxTX9Fcie9vkQI7YJvgkeRJuvu7ehD+Sfa/+4qol/VRSJYOvGjyhhKiQ09oi5MQmJoKvWWsbcceRKF4zaTpRHMWyDfN8DabnysyUgp0iSXRBIXKumOmB22Q6SBCSSL6nnKK5cyshJdQCbCVLusC27IHkLgH2kkzPiOVfAnVK6kury5obdzls3G3fOPVoKIdPPd77BbqcL5B+RfWPgPqZ+QAa3Wf63FCJrAAAAABJRU5ErkJggg==',
  verified: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAA0AAAANCAQAAADY4iz3AAAACXBIWXMAAAsTAAALEwEAmpwYAAAAmElEQVR42mMgCOYLzKyf/375/Zn10xWQhKc7zNi/8f/T/yBw4//G/zPmzzKASq3+/+M/Mvj0f+l7qNQmJOHn/7cByY3/MaQ+/0/8H4ostQbImQhUD5F4jiy1YP+P/7lAQYgECCw4D3Nhwxm4DhC49H9mPNz5C86/BkpCJN5A9cD0KSw4fwmiAygB8zRCOmH5/fn3ZxYwEAMANCGfFNHVQgMAAAAASUVORK5CYII=',
  thumbUp: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABQAAAAXCAQAAAChFKcoAAAACXBIWXMAABYlAAAWJQFJUiTwAAAArklEQVR42p2TUQ3DIBRFKwEJSEACEupgk4CDTcIcbBJwUAlIqAQknDUlL6xvBJqe/jWHcLkPpksQgMQ8FhMF19cswrMvzgihL34Q/CihYM4lTFMP7ghxkHB4ZgyOB5WAK//x+2eL5sho3lIWtS5WFKUeFioZM/FP3rc90BaXTfR6qRIlES9+iW3RqYSlsFMJfUuMqhqZ/TChzL6ZMOn6N/RcGotv8qCOWHXmtdzOLwgzBhFBNvrtAAAAAElFTkSuQmCC',
  play: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABgAAAAYCAQAAABKfvVzAAACBklEQVR42n1UMWhUQRCdXC4YYnFESCM2kQgGLMJhEQhCAsFOIXAgXmHhNVYWIfN2/xHIItqcTTCFCZaSK85Ci3QJXIpoGSxCmkMCQUkRhBSeFxBvnd3zftw9k/f5f5mZ92ZnZpdPIfR1Nc+baKCJE+zjPT9ORug8LI7yOrfZhg9aqOhh6gU/RMuF+S0KeswMqRzGUcKGT3GEyZhedtmEfI0ilCewLZFTPRdkZ4tfeEL/Ra1fLUu8yfm0dldMSI/Bq8I4eHWpY6y7YtJQHZ9xOxasDWCXrVrwg+Q2Wme1s/XlPVsbiAY+K5FjkyU138kfCH7Lu1u+FUqwJ94Z4k1ZCqGA7+CLmwxUrZ9SqBfCrBAabPVYKCB6eRmvvfQT30h3KIhdIzTZmqFI4KHv8nd3aGaQPJIpsXYIJ2xVrlegcnjj96jbvr8Jpp1F2GeL8Vig7vFX30VismkPRWFWiT/IUgoFqPrvx+RmMKUV8S0RSrJshAJ5fuCpyfxLNxk+FH+ekhG0uF2e6AbEsthaHKUI6pH4Gx1KhS22uxPHfX5APTBXXH5V9IYe5iMxlulcmCy23Jl050WY5FNxrKb3J8ru6PiGq3QGPcc/3f3RsxE5I7UfOrp0GYLzOPDD3MNzFJIpPa2KWHFkV4zPHsMMqgU+7vkJNFTR9l3U3gwqeMc7XEcVS5yPGX8AZ65CAmcF+EEAAAAASUVORK5CYII=',
  pause: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABgAAAAYCAQAAABKfvVzAAABBElEQVR42pWUQcqDMBCFcwD/HkBcteBxPIDQbTdCd++lQim5QpfFG7jo0rt4jboTJf8QMFCptDOzkA/nJS/JJOY9mNmKHXsOkj07ocxsBVM2mOBXObFh+qm84AseI1pb1rlLXFLntkSLEZ4vFuvyM2d4PK8Hs4rrAU94zjy/jz5LYtMswv8ieqeYieUbkmAsDcAGYsZ8iWCsCRuJCePi/bLHze2WIrfD7bKPaxkxMTO2gkcbp77D8xjpKHRfCC28rQw7+ZSx5AHPU6ST0GMhWwp1hj18nf8iqHOh3nCAd8kvApcIDQoB/4JAa0m9aPW2qg9O2Rrq5tO2t/4C6a+o/hFQPzP/DPonO9u0EYcAAAAASUVORK5CYII=',
} as const;

const SCOPED_CSS = `
.st-tb-root {
  --tb-bg: #FFFFFF;
  --tb-surface: #EEEFF1;
  --tb-elevated: #E6E7EA;
  --tb-accent: #335FFF;
  --tb-accent-hover: #528BFF;
  --tb-fg: #121215;
  --tb-muted: #5C5F6A;
  --tb-border: #E6E7EA;
  --tb-control-border: #D5D7DD;
  --tb-popover-border: #D5D7DD;
  display: flex;
  flex-direction: column;
  flex: 1 1 auto;
  min-width: 0;
  min-height: 0;
  width: 100%;
  height: 100%;
  container-type: inline-size;
  background: var(--st-dock-bg, var(--tb-bg));
  color: var(--st-fg, var(--tb-fg));
  font-family: 'Builder Sans', var(--st-font, 'Source Sans Pro', 'Segoe UI', Arial, sans-serif);
  font-size: 12px;
  overflow: hidden;
}

html[data-studio-theme="dark"] .st-tb-root {
  --tb-bg: #191A1F;
  --tb-surface: #202227;
  --tb-elevated: #272930;
  --tb-accent: #335FFF;
  --tb-accent-hover: #528BFF;
  --tb-fg: #F7F7F8;
  --tb-muted: #9FA3B0;
  --tb-border: #272930;
  --tb-control-border: #383B45;
  --tb-popover-border: #3A3D47;
  color-scheme: dark;
}

.st-tb-root .st-tb-tabbar {
  flex: 0 0 36px;
  height: 36px;
  display: grid;
  grid-template-columns: repeat(4, minmax(0, 1fr));
  background: var(--tb-surface);
  border-bottom: 1px solid var(--tb-border);
  padding: 0 4px;
  gap: 2px;
}

.st-tb-root .st-tb-tabbtn {
  position: relative;
  box-sizing: border-box;
  min-width: 0;
  border: 0;
  border-radius: 6px 6px 0 0;
  background: transparent;
  box-shadow: inset 0 -2px 0 transparent;
  color: var(--tb-muted);
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 3px;
  padding: 0 8px;
  margin: 0;
  font-family: inherit;
  font-size: 11.5px;
  font-weight: 500;
  line-height: 1;
  white-space: nowrap;
  overflow: hidden;
  cursor: pointer;
  transition: background 0.12s ease, color 0.12s ease, box-shadow 0.12s ease;
}

.st-tb-root .st-tb-tablabel {
  overflow: hidden;
  text-overflow: ellipsis;
}

@container (max-width: 340px) {
  .st-tb-root .st-tb-tablabel {
    display: none;
  }
}

.st-tb-root .st-tb-tabbtn:hover {
  background: var(--tb-elevated);
  color: var(--tb-fg);
}

.st-tb-root .st-tb-tabbtn.is-active {
  background: var(--tb-bg);
  color: var(--tb-fg);
  box-shadow: inset 0 -2px 0 var(--tb-accent);
  font-weight: 600;
}

html[data-studio-theme="dark"] .st-tb-root .st-tb-tabbtn.is-active {
  color: #F7F7F8;
  box-shadow: inset 0 -2px 0 #335FFF;
}

.st-tb-root .st-tb-tabbtn:focus-visible,
.st-tb-root .st-tb-clear-btn:focus-visible,
.st-tb-root .st-tb-audio-play:focus-visible,
.st-tb-root .st-tb-audio-insert:focus-visible {
  outline: 1px solid var(--tb-accent);
  outline-offset: -1px;
}

.st-tb-root .st-tb-icon {
  display: inline-block;
  width: 16px;
  height: 16px;
  background-color: currentColor;
  -webkit-mask-repeat: no-repeat;
  mask-repeat: no-repeat;
  -webkit-mask-position: center;
  mask-position: center;
  -webkit-mask-size: contain;
  mask-size: contain;
  flex-shrink: 0;
}

.st-tb-root .st-tb-header {
  flex: 0 0 43px;
  height: 43px;
  padding: 0 8px;
  display: flex;
  align-items: center;
  gap: 6px;
  background: var(--tb-bg);
  border-bottom: 1px solid var(--tb-border);
  box-sizing: border-box;
}

.st-tb-root .st-tb-cat {
  flex: 0 0 auto;
  box-sizing: border-box;
  min-width: 80px;
  max-width: 125px;
  height: 25px;
  padding: 0 8px;
  border: 1px solid var(--tb-control-border);
  border-radius: 6px;
  background: var(--tb-surface);
  color: var(--tb-fg);
  color-scheme: light;
  font-family: inherit;
  font-size: 11.5px;
  line-height: normal;
  outline: none;
  cursor: pointer;
  transition: border-color 0.12s ease, background 0.12s ease;
}

html[data-studio-theme="dark"] .st-tb-root .st-tb-cat,
html[data-studio-theme="dark"] .st-tb-root .st-tb-sort {
  color-scheme: dark;
  background: #272930;
  border-color: var(--tb-control-border);
  color: #F7F7F8;
}

.st-tb-root .st-tb-cat option {
  background: var(--tb-surface);
  color: var(--tb-fg);
}

.st-tb-root .st-tb-cat:hover,
.st-tb-root .st-tb-sort:hover {
  border-color: var(--tb-accent-hover);
}

.st-tb-root .st-tb-cat:focus {
  border-color: var(--tb-accent);
}

.st-tb-root .st-tb-cat[hidden] {
  display: none;
}

.st-tb-root .st-tb-searchbox {
  position: relative;
  box-sizing: border-box;
  flex: 1 1 auto;
  min-width: 0;
  height: 25px;
  display: flex;
  align-items: center;
  border: 1px solid var(--tb-control-border);
  border-radius: 6px;
  background: var(--tb-surface);
  transition: border-color 0.12s ease, background 0.12s ease;
}

html[data-studio-theme="dark"] .st-tb-root .st-tb-searchbox {
  background: #272930;
  border-color: var(--tb-control-border);
}

.st-tb-root .st-tb-searchbox:focus-within {
  border-color: var(--tb-accent);
}

.st-tb-root .st-tb-search-input {
  flex: 1 1 auto;
  min-width: 0;
  width: 100%;
  height: 100%;
  padding: 0 4px 0 9px;
  border: 0;
  background: transparent;
  color: var(--tb-fg);
  font-family: inherit;
  font-size: 11.5px;
  outline: none;
}

.st-tb-root .st-tb-search-input::placeholder {
  color: var(--tb-muted);
}

.st-tb-root .st-tb-clear-btn {
  flex: 0 0 20px;
  width: 20px;
  height: 20px;
  margin-right: 1px;
  border: 0;
  background: transparent;
  color: var(--tb-muted);
  display: inline-flex;
  align-items: center;
  justify-content: center;
  padding: 0;
  cursor: pointer;
  border-radius: 5px;
}

.st-tb-root .st-tb-clear-btn .st-tb-icon {
  width: 12px;
  height: 12px;
}

.st-tb-root .st-tb-clear-btn:hover {
  color: var(--tb-fg);
  background: var(--tb-elevated);
}

.st-tb-root .st-tb-clear-btn[hidden] {
  display: none;
}

.st-tb-root .st-tb-search-glyph {
  flex: 0 0 24px;
  width: 24px;
  height: 100%;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  color: var(--tb-muted);
  pointer-events: none;
}

.st-tb-root .st-tb-search-glyph .st-tb-icon {
  width: 14px;
  height: 14px;
}

.st-tb-root .st-tb-subheader {
  flex: 0 0 28px;
  height: 28px;
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 6px;
  padding: 0 8px;
  font-size: 10.5px;
  color: var(--tb-muted);
  border-bottom: 1px solid var(--tb-border);
  background: var(--tb-bg);
}

.st-tb-root .st-tb-subheader-left {
  display: flex;
  align-items: center;
  gap: 5px;
  min-width: 0;
  overflow: hidden;
  white-space: nowrap;
}

.st-tb-root .st-tb-subheader-left [data-tb-status] {
  overflow: hidden;
  text-overflow: ellipsis;
}

.st-tb-root .st-tb-count {
  font-size: 10px;
  color: var(--tb-muted);
  opacity: 0.9;
  flex-shrink: 0;
}

.st-tb-root .st-tb-subheader-right {
  display: flex;
  align-items: center;
  gap: 4px;
  flex-shrink: 0;
}

.st-tb-root .st-tb-sort-label {
  font-size: 10px;
  color: var(--tb-muted);
  line-height: 1;
  display: inline-flex;
  align-items: center;
}

.st-tb-root .st-tb-sort {
  box-sizing: border-box;
  height: 22px;
  padding: 0 6px;
  border: 1px solid var(--tb-control-border);
  border-radius: 6px;
  background: var(--tb-surface);
  color: var(--tb-fg);
  color-scheme: light;
  font-family: inherit;
  font-size: 10.5px;
  line-height: normal;
  outline: none;
  cursor: pointer;
}

.st-tb-root .st-tb-sort option {
  background: var(--tb-surface);
  color: var(--tb-fg);
}

.st-tb-root .st-tb-sort:focus {
  border-color: var(--tb-accent);
}

.st-tb-root .st-tb-sort[hidden],
.st-tb-root .st-tb-sort-label[hidden],
.st-tb-root .st-tb-verified-toggle[hidden],
.st-tb-root .st-tb-endorsed-toggle[hidden],
.st-tb-root .st-tb-creator-chip[hidden] {
  display: none;
}

.st-tb-root .st-tb-verified-toggle,
.st-tb-root .st-tb-endorsed-toggle {
  box-sizing: border-box;
  height: 22px;
  padding: 0 6px;
  border: 1px solid var(--tb-control-border);
  border-radius: 6px;
  background: var(--tb-surface);
  color: var(--tb-muted);
  display: inline-flex;
  align-items: center;
  gap: 3px;
  font-family: inherit;
  font-size: 10px;
  font-weight: 500;
  line-height: 1;
  cursor: pointer;
  transition: border-color 0.12s ease, background 0.12s ease, color 0.12s ease;
}

.st-tb-root .st-tb-verified-toggle .st-tb-icon {
  width: 11px;
  height: 11px;
}

.st-tb-root .st-tb-verified-toggle:hover,
.st-tb-root .st-tb-endorsed-toggle:hover {
  border-color: var(--tb-accent-hover);
  color: var(--tb-fg);
}

.st-tb-root .st-tb-verified-toggle.is-active,
.st-tb-root .st-tb-endorsed-toggle.is-active {
  background: var(--tb-accent);
  border-color: var(--tb-accent);
  color: #FFFFFF;
}

.st-tb-root .st-tb-verified-toggle:focus-visible,
.st-tb-root .st-tb-endorsed-toggle:focus-visible,
.st-tb-root .st-tb-creator-chip:focus-visible {
  outline: 1px solid var(--tb-accent);
  outline-offset: -1px;
}

.st-tb-root .st-tb-creator-chip {
  box-sizing: border-box;
  height: 19px;
  max-width: 120px;
  padding: 0 6px;
  border: 1px solid var(--tb-accent);
  border-radius: 10px;
  background: rgba(51, 95, 255, 0.14);
  color: var(--tb-fg);
  font-family: inherit;
  font-size: 9.5px;
  font-weight: 500;
  display: inline-flex;
  align-items: center;
  gap: 3px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  cursor: pointer;
  flex-shrink: 0;
}

.st-tb-root .st-tb-creator-chip:hover {
  background: rgba(51, 95, 255, 0.24);
}

.st-tb-root .st-tb-scroll {
  flex: 1 1 auto;
  min-height: 0;
  overflow-y: auto;
  overflow-x: hidden;
  padding: 6px;
  container-type: inline-size;
  scrollbar-width: thin;
  scrollbar-color: rgba(128, 128, 128, 0.38) transparent;
}

.st-tb-root .st-tb-scroll::-webkit-scrollbar {
  width: 8px;
  height: 8px;
}

.st-tb-root .st-tb-scroll::-webkit-scrollbar-track {
  background: transparent;
}

.st-tb-root .st-tb-scroll::-webkit-scrollbar-thumb {
  background: rgba(128, 128, 128, 0.38);
  border-radius: 6px;
}

.st-tb-root .st-tb-scroll::-webkit-scrollbar-thumb:hover {
  background: rgba(128, 128, 128, 0.62);
}

.st-tb-root .st-tb-grid {
  display: grid;
  grid-template-columns: repeat(auto-fill, minmax(68px, 1fr));
  column-gap: 6px;
  row-gap: 14px;
}

.st-tb-root .st-tb-card {
  position: relative;
  display: flex;
  flex-direction: column;
  gap: 4px;
  padding: 4px;
  border: 1px solid transparent;
  border-radius: 5px;
  background: transparent;
  color: var(--tb-fg);
  text-align: left;
  cursor: pointer;
  outline: none;
  user-select: none;
  -webkit-user-drag: none;
  touch-action: none;
  transition: background 0.12s ease, border-color 0.12s ease, box-shadow 0.12s ease;
}

.st-tb-root .st-tb-card.is-unavailable {
  opacity: 0.62;
}

.st-tb-root .st-tb-card:hover,
.st-tb-root .st-tb-card:focus-visible {
  background: var(--tb-surface);
  border-color: var(--tb-accent-hover);
  box-shadow: 0 0 0 1px var(--tb-accent), 0 4px 12px rgba(0, 0, 0, 0.1);
}

html[data-studio-theme="dark"] .st-tb-root .st-tb-card.is-unavailable {
  opacity: 0.62;
}

.st-tb-root .st-tb-card:hover,
html[data-studio-theme="dark"] .st-tb-root .st-tb-card:focus-visible {
  background: #202227;
  border-color: #528BFF;
  box-shadow: 0 0 0 1px #335FFF, 0 4px 14px rgba(0, 0, 0, 0.45);
}

.st-tb-root .st-tb-thumb-wrap {
  position: relative;
  width: 100%;
  aspect-ratio: 1 / 1;
  border-radius: 6px;
  background: var(--tb-surface);
  border: 1px solid var(--tb-border);
  overflow: hidden;
  display: flex;
  align-items: center;
  justify-content: center;
}

html[data-studio-theme="dark"] .st-tb-root .st-tb-thumb-wrap {
  background: #272930;
  border-color: var(--tb-control-border);
}

.st-tb-root .st-tb-thumb-wrap img {
  width: 100%;
  height: 100%;
  object-fit: cover;
  display: block;
}

.st-tb-root .st-tb-thumb-wrap img.is-fallback {
  width: 32px;
  height: 32px;
  object-fit: contain;
  opacity: 0.72;
}

html[data-studio-theme="dark"] .st-tb-root .st-tb-thumb-wrap img.is-fallback,
html[data-studio-theme="dark"] .st-tb-drag-ghost-img.is-fallback,
html[data-studio-theme="dark"] .st-tb-hover-preview-img.is-fallback {
  opacity: 0.9;
  filter: brightness(1.08);
}

.st-tb-root .st-tb-title {
  font-size: 11px;
  font-weight: 500;
  line-height: 1.25;
  color: var(--tb-fg);
  display: -webkit-box;
  -webkit-line-clamp: 2;
  -webkit-box-orient: vertical;
  overflow: hidden;
  word-break: break-word;
  min-height: 2.5em;
}

.st-tb-root .st-tb-creator-row {
  display: flex;
  align-items: center;
  gap: 3px;
  min-width: 0;
  height: 14px;
  line-height: 14px;
  font-size: 10px;
  color: var(--tb-muted);
}

.st-tb-root .st-tb-creator-name {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  min-width: 0;
}

.st-tb-root .st-tb-verified-img {
  flex: 0 0 12px;
  width: 12px;
  height: 12px;
  display: block;
  align-self: center;
  object-fit: contain;
}

.st-tb-root .st-tb-endorsed {
  position: absolute;
  top: 4px;
  right: 4px;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 20px;
  height: 20px;
  border-radius: 50%;
  background: rgba(24, 25, 30, 0.72);
  border: 0;
  box-shadow: 0 1px 2px rgba(0, 0, 0, 0.28);
  pointer-events: none;
  z-index: 2;
}

.st-tb-root .st-tb-endorsed img {
  width: 13px;
  height: 13px;
  display: block;
  object-fit: contain;
}

.st-tb-root .st-tb-endorsed-inline {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  flex: 0 0 14px;
  width: 14px;
  height: 14px;
  border-radius: 50%;
  background: rgba(24, 25, 30, 0.72);
  margin-left: 2px;
}

.st-tb-root .st-tb-endorsed-inline img {
  width: 10px;
  height: 10px;
  display: block;
  object-fit: contain;
}

.st-tb-root .st-tb-pagination {
  display: flex;
  align-items: center;
  justify-content: center;
  padding: 10px 4px 6px;
}

.st-tb-root .st-tb-load-more {
  height: 28px;
  padding: 0 14px;
  border: 1px solid var(--tb-border);
  border-radius: 6px;
  background: var(--tb-surface);
  color: var(--tb-fg);
  font-family: inherit;
  font-size: 11px;
  font-weight: 500;
  cursor: pointer;
  transition: border-color 0.12s ease, background 0.12s ease;
}

.st-tb-root .st-tb-load-more:hover:not(:disabled) {
  border-color: var(--tb-accent);
  background: var(--tb-elevated);
}

.st-tb-root .st-tb-load-more:focus-visible {
  outline: 1px solid var(--tb-accent);
  outline-offset: -1px;
}

.st-tb-root .st-tb-load-more:disabled {
  opacity: 0.6;
  cursor: default;
}

.st-tb-root .st-tb-vote-wrap {
  display: flex;
  flex-direction: column;
  gap: 2px;
  margin-top: 1px;
  min-height: 16px;
}

.st-tb-root .st-tb-vote-wrap.is-empty {
  visibility: hidden;
}

.st-tb-root .st-tb-vote-bar {
  width: 100%;
  height: 5px;
  border-radius: 2px;
  background: #ce645b;
  overflow: hidden;
}

html[data-studio-theme="dark"] .st-tb-root .st-tb-vote-bar {
  background: #ce645b;
}

.st-tb-root .st-tb-vote-fill {
  height: 100%;
  background: #52a846;
  border-radius: 2px 0 0 2px;
}

.st-tb-root .st-tb-vote-meta {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 4px;
  font-size: 9.5px;
  color: var(--tb-muted);
  line-height: 1.1;
}

.st-tb-root .st-tb-vote-pct {
  display: inline-flex;
  align-items: center;
  gap: 3px;
  line-height: 1;
}

.st-tb-root .st-tb-vote-total {
  opacity: 0.85;
  line-height: 1;
}

.st-tb-root .st-tb-thumb-glyph {
  width: 11px;
  height: 11px;
  display: block;
  background-color: currentColor;
  -webkit-mask-repeat: no-repeat;
  mask-repeat: no-repeat;
  -webkit-mask-position: center;
  mask-position: center;
  -webkit-mask-size: contain;
  mask-size: contain;
  flex-shrink: 0;
}

/* Audio row list view (Foundation 0.751 Audio layout) */
.st-tb-root .st-tb-audio-list {
  display: flex;
  flex-direction: column;
  gap: 5px;
}

.st-tb-root .st-tb-audio-row {
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 6px 8px;
  border: 1px solid var(--tb-border);
  border-radius: 8px;
  background: var(--tb-bg);
  color: var(--tb-fg);
  cursor: pointer;
  transition: border-color 0.12s ease, background 0.12s ease;
}

.st-tb-root .st-tb-audio-row:hover,
.st-tb-root .st-tb-audio-row:focus-visible {
  border-color: var(--tb-accent);
  background: var(--tb-surface);
  outline: none;
}

.st-tb-root .st-tb-audio-play {
  flex: 0 0 28px;
  box-sizing: border-box;
  width: 28px;
  height: 28px;
  border-radius: 50%;
  border: 1px solid var(--tb-control-border);
  background: var(--tb-surface);
  color: var(--tb-fg);
  display: inline-flex;
  align-items: center;
  justify-content: center;
  padding: 0;
  cursor: pointer;
}

.st-tb-root .st-tb-audio-play .st-tb-icon {
  width: 12px;
  height: 12px;
}

.st-tb-root .st-tb-audio-play:hover:not(:disabled),
.st-tb-root .st-tb-audio-play.is-playing {
  background: var(--tb-accent);
  border-color: var(--tb-accent);
  color: #FFFFFF;
}

.st-tb-root .st-tb-audio-play:disabled {
  opacity: 0.42;
  cursor: not-allowed;
}

.st-tb-root .st-tb-audio-info {
  flex: 1 1 auto;
  min-width: 0;
  display: flex;
  flex-direction: column;
  gap: 2px;
}

.st-tb-root .st-tb-audio-name {
  font-size: 11.5px;
  font-weight: 500;
  color: var(--tb-fg);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.st-tb-root .st-tb-audio-insert {
  flex: 0 0 auto;
  box-sizing: border-box;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  height: 24px;
  padding: 0 9px;
  border: 1px solid var(--tb-control-border);
  border-radius: 6px;
  background: var(--tb-surface);
  color: var(--tb-fg);
  font-family: inherit;
  font-size: 10.5px;
  line-height: 1;
  cursor: pointer;
}

.st-tb-root .st-tb-audio-insert:hover {
  border-color: var(--tb-accent);
  background: var(--tb-accent);
  color: #FFFFFF;
}

.st-tb-root .st-tb-audio-bar {
  flex: 0 0 auto;
  display: flex;
  flex-direction: column;
  gap: 4px;
  padding: 6px 8px;
  border-top: 1px solid var(--tb-border);
  background: var(--tb-surface);
  color: var(--tb-fg);
}

.st-tb-root .st-tb-audio-bar[hidden] {
  display: none;
}

.st-tb-root .st-tb-audio-bar-top {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 6px;
  min-width: 0;
}

.st-tb-root .st-tb-audio-bar-title {
  font-size: 10.5px;
  font-weight: 600;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  min-width: 0;
}

.st-tb-root .st-tb-audio-bar-time {
  font-size: 9.5px;
  color: var(--tb-muted);
  font-variant-numeric: tabular-nums;
  flex-shrink: 0;
}

.st-tb-root .st-tb-audio-bar-controls {
  display: flex;
  align-items: center;
  gap: 6px;
}

.st-tb-root .st-tb-audio-scrub {
  flex: 1 1 auto;
  min-width: 0;
  height: 4px;
  accent-color: var(--tb-accent);
  cursor: pointer;
}

.st-tb-root .st-tb-audio-vol {
  flex: 0 0 54px;
  width: 54px;
  height: 4px;
  accent-color: var(--tb-accent);
  cursor: pointer;
}

.st-tb-root .st-tb-audio-stop {
  flex: 0 0 20px;
  width: 20px;
  height: 20px;
  border: 0;
  border-radius: 4px;
  background: transparent;
  color: var(--tb-muted);
  display: inline-flex;
  align-items: center;
  justify-content: center;
  padding: 0;
  cursor: pointer;
}

.st-tb-root .st-tb-audio-stop:hover {
  background: var(--tb-elevated);
  color: var(--tb-fg);
}

.st-tb-root .st-tb-audio-stop:focus-visible,
.st-tb-root .st-tb-audio-bar-toggle:focus-visible {
  outline: 1px solid var(--tb-accent);
  outline-offset: -1px;
}

.st-tb-root .st-tb-audio-bar-toggle {
  flex: 0 0 22px;
  width: 22px;
  height: 22px;
  border: 1px solid var(--tb-control-border);
  border-radius: 50%;
  background: var(--tb-bg);
  color: var(--tb-fg);
  display: inline-flex;
  align-items: center;
  justify-content: center;
  padding: 0;
  cursor: pointer;
}

.st-tb-root .st-tb-audio-bar-toggle:hover {
  border-color: var(--tb-accent);
  background: var(--tb-accent);
  color: #FFFFFF;
}

.st-tb-root .st-tb-audio-bar-toggle .st-tb-icon {
  width: 10px;
  height: 10px;
}

.st-tb-root .st-tb-audio-stop .st-tb-icon {
  width: 11px;
  height: 11px;
}

.st-tb-root .st-tb-empty {
  padding: 28px 16px;
  text-align: center;
  font-size: 11.5px;
  color: var(--tb-muted);
  line-height: 1.45;
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 8px;
}

/* Drag ghost element attached briefly to document.body for setDragImage() */
.st-tb-drag-ghost {
  position: fixed;
  display: flex;
  align-items: center;
  gap: 7px;
  max-width: 204px;
  padding: 5px 9px 5px 5px;
  border-radius: 8px;
  border: 1px solid #335FFF;
  background: #FFFFFF;
  color: #121215;
  box-shadow: 0 4px 12px rgba(0, 0, 0, 0.22);
  font-family: 'Builder Sans', var(--st-font, 'Source Sans Pro', 'Segoe UI', Arial, sans-serif);
  pointer-events: none;
  will-change: transform;
  z-index: 2147483647;
}

.st-tb-drag-ghost.is-native-ghost {
  left: -9999px;
  top: -9999px;
}

html[data-studio-theme="dark"] .st-tb-drag-ghost {
  background: #202227;
  color: #F7F7F8;
  border-color: #528BFF;
  box-shadow: 0 6px 18px rgba(0, 0, 0, 0.5);
}

.st-tb-drag-ghost-img {
  flex: 0 0 32px;
  width: 32px;
  height: 32px;
  border-radius: 6px;
  object-fit: cover;
  background: #EEEFF1;
}

html[data-studio-theme="dark"] .st-tb-drag-ghost-img {
  background: #272930;
}

.st-tb-drag-ghost-img.is-fallback {
  object-fit: contain;
  padding: 4px;
  opacity: 0.85;
}

.st-tb-drag-ghost-meta {
  min-width: 0;
  display: flex;
  flex-direction: column;
  gap: 1px;
}

.st-tb-drag-ghost-name {
  font-size: 11.5px;
  font-weight: 600;
  line-height: 1.2;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.st-tb-drag-ghost-sub {
  font-size: 10px;
  line-height: 1.2;
  color: #5C5F6A;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

html[data-studio-theme="dark"] .st-tb-drag-ghost-sub {
  color: #9FA3B0;
}

/* Lightweight hover preview popover for non-audio Toolbox cards */
.st-tb-hover-preview {
  position: fixed;
  z-index: 40;
  width: 216px;
  padding: 8px;
  border-radius: 8px;
  border: 1px solid #D5D7DD;
  background: #FFFFFF;
  color: #121215;
  box-shadow: 0 8px 24px rgba(0, 0, 0, 0.22);
  font-family: 'Builder Sans', var(--st-font, 'Source Sans Pro', 'Segoe UI', Arial, sans-serif);
  pointer-events: none;
  display: none;
  flex-direction: column;
  gap: 6px;
}

.st-tb-hover-preview.is-open {
  display: flex;
}

html[data-studio-theme="dark"] .st-tb-hover-preview {
  background: #202227;
  color: #F7F7F8;
  border-color: #3A3D47;
  box-shadow: 0 10px 28px rgba(0, 0, 0, 0.52);
}

.st-tb-hover-preview-img-wrap {
  width: 100%;
  aspect-ratio: 1 / 1;
  border-radius: 6px;
  overflow: hidden;
  background: #EEEFF1;
  display: flex;
  align-items: center;
  justify-content: center;
}

html[data-studio-theme="dark"] .st-tb-hover-preview-img-wrap {
  background: #272930;
}

.st-tb-hover-preview-img {
  width: 100%;
  height: 100%;
  object-fit: cover;
  display: block;
}

.st-tb-hover-preview-img.is-fallback {
  width: 48px;
  height: 48px;
  object-fit: contain;
  opacity: 0.78;
}

.st-tb-hover-preview-title {
  font-size: 12px;
  font-weight: 600;
  line-height: 1.28;
  word-break: break-word;
}

.st-tb-hover-preview-meta {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 3px;
  font-size: 10.5px;
  color: #5C5F6A;
  line-height: 1.3;
  word-break: break-word;
}

.st-tb-hover-preview-meta .st-tb-verified-img {
  width: 12px;
  height: 12px;
  flex: 0 0 12px;
  display: block;
  object-fit: contain;
}

html[data-studio-theme="dark"] .st-tb-hover-preview-meta {
  color: #9FA3B0;
}

.st-tb-hover-preview-desc {
  font-size: 10.5px;
  color: #121215;
  opacity: 0.86;
  line-height: 1.32;
  display: -webkit-box;
  -webkit-line-clamp: 3;
  -webkit-box-orient: vertical;
  overflow: hidden;
  word-break: break-word;
}

html[data-studio-theme="dark"] .st-tb-hover-preview .st-tb-hover-preview-desc {
  color: #F7F7F8;
}

.st-tb-tooltip-cost {
  font-size: 10.5px;
  font-weight: 600;
  color: #121215;
}

html[data-studio-theme="dark"] .st-tb-tooltip-cost {
  color: #F7F7F8;
}

.st-tb-tooltip-cost.is-unavailable {
  color: #c62828;
}

html[data-studio-theme="dark"] .st-tb-tooltip-cost.is-unavailable {
  color: #ff7b7b;
}

.st-tb-hover-preview-votes {
  font-size: 10px;
  color: #5C5F6A;
  line-height: 1.2;
}

html[data-studio-theme="dark"] .st-tb-hover-preview-votes {
  color: #9FA3B0;
}

.st-tb-hover-preview-hint {
  font-size: 9.5px;
  color: #5C5F6A;
  border-top: 1px solid #E6E7EA;
  padding-top: 4px;
}

html[data-studio-theme="dark"] .st-tb-hover-preview-hint {
  color: #9FA3B0;
  border-top-color: #3A3D47;
}
`;

function ensureScopedStyles(doc?: Document): void {
  const targetDoc = doc || (typeof document !== 'undefined' ? document : null);
  if (!targetDoc || !targetDoc.head) return;
  if (targetDoc.getElementById(SCOPED_STYLE_ID)) return;
  const style = targetDoc.createElement('style');
  style.id = SCOPED_STYLE_ID;
  style.textContent = SCOPED_CSS;
  targetDoc.head.appendChild(style);
}

function escapeHtml(s: string): string {
  return String(s || '')
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&#39;');
}

function getCaseInsensitiveParam(params: URLSearchParams, ...names: string[]): string | null {
  for (const name of names) {
    const direct = params.get(name);
    if (direct !== null) return direct;
  }
  const lowerNames = new Set(names.map((n) => n.toLowerCase()));
  for (const [k, v] of params.entries()) {
    if (lowerNames.has(k.toLowerCase())) return v;
  }
  return null;
}

function extractAssetPathInfo(pathname: string): { id?: string; hash?: string } {
  const pathId = pathname.match(
    /^\/(?:assetdelivery\/)?v[12]\/(?:assets?|assetId)\/(\d+)(?:\/|$)/i,
  );
  if (pathId) return { id: pathId[1] };
  const pathHash = pathname.match(
    /^\/(?:assetdelivery\/)?v[12]\/assets?\/by-hash\/([0-9a-f]{32})(?:\/|$)/i,
  );
  if (pathHash) return { hash: pathHash[1].toLowerCase() };
  return {};
}

function extractRbxThumbAssetId(raw: string): string | null {
  if (!/^rbxthumb:\/\//i.test(raw)) return null;
  const queryPart = raw.slice('rbxthumb://'.length);
  const params = new URLSearchParams(queryPart);
  const type = getCaseInsensitiveParam(params, 'type');
  const id = getCaseInsensitiveParam(params, 'id');
  if (type && type.toLowerCase() === 'asset' && id && DIGITS_RE.test(id) && Number(id) > 0) {
    return id;
  }
  return null;
}

export function rewriteToolboxThumbUrl(raw: string | undefined): string {
  const s = String(raw || '').trim();
  if (!s) return '';
  if (/^(?:javascript|vbscript|file):/i.test(s)) return '';
  if (s.startsWith('/') && !s.startsWith('//')) return s;
  const rbxAsset = s.match(/^rbxassetid:\/\/(\d+)$/i);
  if (rbxAsset && Number(rbxAsset[1]) > 0) {
    return `/v1/asset/?id=${encodeURIComponent(rbxAsset[1])}`;
  }
  const rbxThumbId = extractRbxThumbAssetId(s);
  if (rbxThumbId) {
    return `/v1/asset/?id=${encodeURIComponent(rbxThumbId)}`;
  }
  const candidate = s.startsWith('//') ? `https:${s}` : s;
  try {
    const u = new URL(candidate);
    if (u.protocol !== 'https:' && u.protocol !== 'http:') return s;
    const host = u.hostname.toLowerCase();
    if (host === 'tr.rbxcdn.com' || /^t\d+\.rbxcdn\.com$/.test(host)) {
      return `/stomp/up/tr${u.pathname}${u.search}${u.hash}`;
    }
    if (host === 'thumbnails.rbxcdn.com') {
      return `/stomp/up/thumb${u.pathname}${u.search}${u.hash}`;
    }
    if (
      host === 'assetdelivery.roblox.com' ||
      ((host === 'www.roblox.com' || host === 'roblox.com' || host === 'assetgame.roblox.com') &&
        (/^\/(?:v1\/)?asset\/?$/i.test(u.pathname) || /^\/thumbs\/asset\.ashx$/i.test(u.pathname)))
    ) {
      const id = getCaseInsensitiveParam(u.searchParams, 'id', 'assetId');
      const hash = getCaseInsensitiveParam(u.searchParams, 'hash');
      if (id && /^\d+$/.test(id) && Number(id) > 0) return `/v1/asset/?id=${encodeURIComponent(id)}`;
      if (hash && /^[0-9a-f]{32}$/i.test(hash)) return `/v1/asset/?hash=${encodeURIComponent(hash.toLowerCase())}`;
      const fromPath = extractAssetPathInfo(u.pathname);
      if (fromPath.id && Number(fromPath.id) > 0) {
        return `/v1/asset/?id=${encodeURIComponent(fromPath.id)}`;
      }
      if (fromPath.hash) {
        return `/v1/asset/?hash=${encodeURIComponent(fromPath.hash)}`;
      }
      return u.search ? `/v1/asset/${u.search}` : s;
    }
  } catch {
    // leave malformed URLs untouched so fallback icon can handle them
  }
  return s;
}

const NEGATIVE_CACHE_STATUSES = new Set<number>([401, 403, 404]);
const HEX32_RE = /^[0-9a-f]{32}$/i;
const DIGITS_RE = /^\d+$/;

export interface ToolboxAssetFetchMeta {
  name?: string;
  category?: string;
  hash?: string;
}

export interface ToolboxAssetFetchResult {
  ok: boolean;
  status: number;
  bytes?: Uint8Array;
  error?: string;
  cached: boolean;
  /** True at most once per asset key per page session so Output logs one line per id, not per attempt. */
  shouldLogFailure: boolean;
  /** Formatted Output-panel message when ok is false. */
  logMessage?: string;
}

interface AssetKeyInfo {
  key: string;
  url: string;
  displayId: string;
}

/**
 * Resolve an asset id, 32-hex MD5 hash, rbxassetid:// ref, or Roblox assetdelivery URL
 * to the site's same-origin proxied `/v1/asset/` path (never direct cross-origin assetdelivery.roblox.com).
 */
export function buildToolboxAssetUrl(
  assetIdOrRef: number | string,
  opts?: { hash?: string },
): string {
  return resolveAssetKeyInfo(assetIdOrRef, opts?.hash)?.url ?? '';
}

function resolveAssetKeyInfo(
  assetIdOrRef: number | string,
  explicitHash?: string,
): AssetKeyInfo | null {
  const hashClean = String(explicitHash || '').trim();
  if (hashClean && HEX32_RE.test(hashClean)) {
    const h = hashClean.toLowerCase();
    return { key: `hash:${h}`, url: `/v1/asset/?hash=${encodeURIComponent(h)}`, displayId: h };
  }
  if (typeof assetIdOrRef === 'number') {
    if (!Number.isFinite(assetIdOrRef) || assetIdOrRef <= 0) return null;
    const id = String(Math.trunc(assetIdOrRef));
    return { key: `id:${id}`, url: `/v1/asset/?id=${encodeURIComponent(id)}`, displayId: id };
  }
  const raw = String(assetIdOrRef || '').trim();
  if (!raw) return null;
  if (DIGITS_RE.test(raw) && Number(raw) > 0) {
    return { key: `id:${raw}`, url: `/v1/asset/?id=${encodeURIComponent(raw)}`, displayId: raw };
  }
  if (HEX32_RE.test(raw)) {
    const h = raw.toLowerCase();
    return { key: `hash:${h}`, url: `/v1/asset/?hash=${encodeURIComponent(h)}`, displayId: h };
  }
  const rbxId = raw.match(/^rbxassetid:\/\/(\d+)$/i);
  if (rbxId && Number(rbxId[1]) > 0) {
    return { key: `id:${rbxId[1]}`, url: `/v1/asset/?id=${encodeURIComponent(rbxId[1])}`, displayId: rbxId[1] };
  }
  const rbxThumbId = extractRbxThumbAssetId(raw);
  if (rbxThumbId) {
    return { key: `id:${rbxThumbId}`, url: `/v1/asset/?id=${encodeURIComponent(rbxThumbId)}`, displayId: rbxThumbId };
  }
  try {
    const u = new URL(raw, 'https://roblox.int.eli.gift');
    const id = getCaseInsensitiveParam(u.searchParams, 'id', 'assetId');
    const hash = getCaseInsensitiveParam(u.searchParams, 'hash');
    if (id && DIGITS_RE.test(id) && Number(id) > 0) {
      return { key: `id:${id}`, url: `/v1/asset/?id=${encodeURIComponent(id)}`, displayId: id };
    }
    if (hash && HEX32_RE.test(hash)) {
      const h = hash.toLowerCase();
      return { key: `hash:${h}`, url: `/v1/asset/?hash=${encodeURIComponent(h)}`, displayId: h };
    }
    const fromPath = extractAssetPathInfo(u.pathname);
    if (fromPath.id && Number(fromPath.id) > 0) {
      return {
        key: `id:${fromPath.id}`,
        url: `/v1/asset/?id=${encodeURIComponent(fromPath.id)}`,
        displayId: fromPath.id,
      };
    }
    if (fromPath.hash) {
      return {
        key: `hash:${fromPath.hash}`,
        url: `/v1/asset/?hash=${encodeURIComponent(fromPath.hash)}`,
        displayId: fromPath.hash,
      };
    }
  } catch {
    // ignore unparseable refs
  }
  return null;
}

function formatAssetFailureLog(
  displayId: string,
  status: number,
  error: string,
  meta?: ToolboxAssetFetchMeta,
): string {
  const label = (meta?.name || '').trim().slice(0, 44) || meta?.category || 'asset';
  if (status === 401) {
    return `Asset ${displayId} (${label}) requires a Roblox .ROBLOSECURITY cookie on assetdelivery.roblox.com (HTTP 401)`;
  }
  if (status > 0) {
    return `Failed to fetch asset ${displayId} (${label}): HTTP ${status}`;
  }
  return `Failed to fetch asset ${displayId} (${label}): ${error}`;
}

// Session-scoped asset & thumbnail caches (survive Toolbox remounts for the page lifetime)
const MAX_ASSET_BYTES_CACHE_ENTRIES = 64;
const ASSET_FETCH_TIMEOUT_MS = 20000;
const assetBytesCache = new Map<string, Uint8Array>();
const assetInFlight = new Map<string, Promise<ToolboxAssetFetchResult>>();
const assetNegativeCache = new Map<string, { status: number; error: string }>();
const assetLoggedFailureKeys = new Set<string>();
const failedThumbUrls = new Set<string>();
const itemDetailsCache = new Map<number, ToolboxItem>();
const itemDetailsInFlight = new Map<number, Promise<ToolboxItem | null>>();

/**
 * Fetch batch asset metadata via `/toolbox-service/v1/items/details?assetIds=...`.
 * Returns a Map keyed by assetId; results are cached for the page session.
 */
export async function fetchToolboxItemDetails(
  assetIds: readonly number[],
  opts?: { endpoint?: string; signal?: AbortSignal; fallbackCategory?: ToolboxCategory },
): Promise<Map<number, ToolboxItem>> {
  const endpoint = opts?.endpoint || '/toolbox-service/v1/items/details';
  const fallbackCat = opts?.fallbackCategory || 'models';
  const out = new Map<number, ToolboxItem>();
  const missing: number[] = [];
  for (const rawId of assetIds) {
    const id = Number.isFinite(rawId) && rawId > 0 ? Math.trunc(rawId) : 0;
    if (!id) continue;
    const cached = itemDetailsCache.get(id);
    if (cached) {
      out.set(id, cached);
    } else if (!missing.includes(id)) {
      missing.push(id);
    }
  }
  if (missing.length === 0) return out;
  for (let i = 0; i < missing.length; i += 50) {
    if (opts?.signal?.aborted) break;
    const chunk = missing.slice(i, i + 50);
    try {
      const qs = new URLSearchParams({ assetIds: chunk.join(',') });
      const resp = await fetch(`${endpoint}?${qs.toString()}`, {
        credentials: 'same-origin',
        ...(opts?.signal ? { signal: opts.signal } : {}),
      });
      if (!resp.ok) continue;
      const json = await resp.json();
      const rows = Array.isArray(json)
        ? json
        : Array.isArray(json?.data)
          ? json.data
          : Array.isArray(json?.creatorStoreAssets)
            ? json.creatorStoreAssets
            : [];
      for (const r of rows) {
        const normalized = normalizeToolboxRow(r, fallbackCat, true);
        if (normalized.assetId > 0) {
          itemDetailsCache.set(normalized.assetId, normalized);
          out.set(normalized.assetId, normalized);
        }
      }
    } catch {
      // ignore network errors; callers fall back to existing item metadata
    }
  }
  return out;
}

/**
 * Fetch single Creator Store asset details via `/creator-store-api/v1/assets/{id}`,
 * falling back to `/toolbox-service/v1/items/details?assetIds={id}` if unavailable.
 */
export async function fetchCreatorStoreAsset(
  assetId: number,
  opts?: {
    creatorStoreEndpoint?: string;
    detailsEndpoint?: string;
    signal?: AbortSignal;
    fallbackCategory?: ToolboxCategory;
  },
): Promise<ToolboxItem | null> {
  const id = Number.isFinite(assetId) && assetId > 0 ? Math.trunc(assetId) : 0;
  if (!id) return null;
  const cached = itemDetailsCache.get(id);
  if (cached) return cached;
  const existing = itemDetailsInFlight.get(id);
  if (existing) return existing;

  const base = (opts?.creatorStoreEndpoint || '/creator-store-api/v1/assets').replace(/\/+$/, '');
  const fallbackCat = opts?.fallbackCategory || 'models';
  const promise = (async (): Promise<ToolboxItem | null> => {
    try {
      const resp = await fetch(`${base}/${id}`, {
        credentials: 'same-origin',
        ...(opts?.signal ? { signal: opts.signal } : {}),
      });
      if (resp.ok) {
        const json = await resp.json();
        const normalized = normalizeToolboxRow(json, fallbackCat, true);
        if (normalized.assetId > 0) {
          itemDetailsCache.set(normalized.assetId, normalized);
          return normalized;
        }
      }
    } catch {
      // fall through to batch details endpoint
    }
    const batch = await fetchToolboxItemDetails([id], {
      endpoint: opts?.detailsEndpoint,
      signal: opts?.signal,
      fallbackCategory: fallbackCat,
    });
    return batch.get(id) ?? null;
  })().finally(() => {
    itemDetailsInFlight.delete(id);
  });

  itemDetailsInFlight.set(id, promise);
  return promise;
}

function putAssetBytesCache(key: string, bytes: Uint8Array): void {
  if (assetBytesCache.has(key)) {
    assetBytesCache.delete(key);
  } else if (assetBytesCache.size >= MAX_ASSET_BYTES_CACHE_ENTRIES) {
    const oldestKey = assetBytesCache.keys().next().value;
    if (oldestKey !== undefined) assetBytesCache.delete(oldestKey);
  }
  assetBytesCache.set(key, bytes);
}

/** Synchronous check for whether an asset id/hash already failed with 401/403/404 in this session. */
export function isToolboxAssetUnavailable(
  assetIdOrRef: number | string,
  opts?: { hash?: string },
): boolean {
  const info = resolveAssetKeyInfo(assetIdOrRef, opts?.hash);
  return info ? assetNegativeCache.has(info.key) : false;
}

/**
 * Fetch a Toolbox asset at most once per page session:
 * - Positive cache for resolved payloads
 * - In-flight promise dedupe (one HTTP request per id/hash)
 * - Negative cache for HTTP 401/403/404 (never retried in the same session)
 * - `shouldLogFailure` is true at most once per asset id/hash per session
 */
export async function fetchToolboxAsset(
  assetIdOrRef: number | string,
  meta?: ToolboxAssetFetchMeta,
): Promise<ToolboxAssetFetchResult> {
  const info = resolveAssetKeyInfo(assetIdOrRef, meta?.hash);
  if (!info) {
    return {
      ok: false,
      status: 0,
      error: 'invalid asset id',
      cached: false,
      shouldLogFailure: true,
      logMessage: `Toolbox error: invalid assetId for "${(meta?.name || 'asset').trim().slice(0, 44)}"`,
    };
  }

  const cachedBytes = assetBytesCache.get(info.key);
  if (cachedBytes) {
    // Refresh LRU order on cache hit
    assetBytesCache.delete(info.key);
    assetBytesCache.set(info.key, cachedBytes);
    return {
      ok: true,
      status: 200,
      bytes: cachedBytes,
      cached: true,
      shouldLogFailure: false,
    };
  }

  const neg = assetNegativeCache.get(info.key);
  if (neg) {
    return {
      ok: false,
      status: neg.status,
      error: neg.error,
      cached: true,
      shouldLogFailure: false,
      logMessage: formatAssetFailureLog(info.displayId, neg.status, neg.error, meta),
    };
  }

  const existing = assetInFlight.get(info.key);
  if (existing) {
    const res = await existing;
    return { ...res, cached: true, shouldLogFailure: false };
  }

  const promise = (async (): Promise<ToolboxAssetFetchResult> => {
    const ac = typeof AbortController !== 'undefined' ? new AbortController() : null;
    const timeoutId = ac
      ? setTimeout(() => {
          ac.abort();
        }, ASSET_FETCH_TIMEOUT_MS)
      : null;
    try {
      const resp = await fetch(info.url, {
        credentials: 'same-origin',
        referrerPolicy: 'strict-origin-when-cross-origin',
        ...(ac ? { signal: ac.signal } : {}),
      });
      if (!resp.ok) {
        const status = resp.status;
        const error = `HTTP ${status}`;
        if (NEGATIVE_CACHE_STATUSES.has(status)) {
          assetNegativeCache.set(info.key, { status, error });
        }
        const firstLog = !assetLoggedFailureKeys.has(info.key);
        if (firstLog) assetLoggedFailureKeys.add(info.key);
        return {
          ok: false,
          status,
          error,
          cached: false,
          shouldLogFailure: firstLog,
          logMessage: formatAssetFailureLog(info.displayId, status, error, meta),
        };
      }
      const ab = await resp.arrayBuffer();
      if (!ab || ab.byteLength === 0) {
        const firstLog = !assetLoggedFailureKeys.has(info.key);
        if (firstLog) assetLoggedFailureKeys.add(info.key);
        return {
          ok: false,
          status: resp.status,
          error: 'empty response',
          cached: false,
          shouldLogFailure: firstLog,
          logMessage: `Asset ${info.displayId} (${(meta?.name || '').trim().slice(0, 44) || meta?.category || 'asset'}) returned empty response`,
        };
      }
      const bytes = new Uint8Array(ab);
      putAssetBytesCache(info.key, bytes);
      return {
        ok: true,
        status: resp.status,
        bytes,
        cached: false,
        shouldLogFailure: false,
      };
    } catch (err) {
      const error =
        ac?.signal.aborted
          ? `timeout after ${Math.round(ASSET_FETCH_TIMEOUT_MS / 1000)}s`
          : err instanceof Error
            ? err.message
            : String(err);
      const firstLog = !assetLoggedFailureKeys.has(info.key);
      if (firstLog) assetLoggedFailureKeys.add(info.key);
      return {
        ok: false,
        status: 0,
        error,
        cached: false,
        shouldLogFailure: firstLog,
        logMessage: formatAssetFailureLog(info.displayId, 0, error, meta),
      };
    } finally {
      if (timeoutId !== null) clearTimeout(timeoutId);
      assetInFlight.delete(info.key);
    }
  })();

  assetInFlight.set(info.key, promise);
  return promise;
}

/**
 * Fetch fresh vote counts and current user vote via
 * `GET /toolbox-service/v1/voting/assets/:id/votes`.
 */
export async function fetchToolboxAssetVotes(
  assetId: number,
  opts?: { endpoint?: string; signal?: AbortSignal },
): Promise<{ ok: boolean; voteUp?: number; voteDown?: number; userVote?: boolean | null }> {
  const id = Number.isFinite(assetId) && assetId > 0 ? Math.trunc(assetId) : 0;
  if (!id) return { ok: false };
  const base = (opts?.endpoint || '/toolbox-service/v1/voting/assets').replace(/\/+$/, '');
  try {
    const resp = await fetch(`${base}/${id}/votes`, {
      credentials: 'same-origin',
      ...(opts?.signal ? { signal: opts.signal } : {}),
    });
    if (!resp.ok) return { ok: false };
    const json = await resp.json();
    const rawUp = Number(json?.upVotes ?? json?.voteUp ?? json?.voting?.upVotes);
    const rawDown = Number(json?.downVotes ?? json?.voteDown ?? json?.voting?.downVotes);
    const voteUp = Number.isFinite(rawUp) && rawUp >= 0 ? Math.trunc(rawUp) : undefined;
    const voteDown = Number.isFinite(rawDown) && rawDown >= 0 ? Math.trunc(rawDown) : undefined;
    const rawUserVote = json?.userVote ?? json?.voting?.userVote;
    const userVote: boolean | null | undefined =
      typeof rawUserVote === 'boolean' ? rawUserVote : rawUserVote === null ? null : undefined;
    const cached = itemDetailsCache.get(id);
    if (cached) {
      if (voteUp !== undefined) cached.voteUp = voteUp;
      if (voteDown !== undefined) cached.voteDown = voteDown;
      if (userVote !== undefined) cached.userVote = userVote;
    }
    return { ok: true, voteUp, voteDown, userVote };
  } catch {
    return { ok: false };
  }
}

/**
 * Vote up/down (or unvote with `vote = null`) on a Toolbox asset via
 * `POST/DELETE /toolbox-service/v1/voting/assets/:id/vote`.
 */
export async function voteToolboxAsset(
  assetId: number,
  vote: boolean | null,
  opts?: { endpoint?: string; signal?: AbortSignal },
): Promise<{ ok: boolean; status: number; voteUp?: number; voteDown?: number; userVote?: boolean | null }> {
  const id = Number.isFinite(assetId) && assetId > 0 ? Math.trunc(assetId) : 0;
  if (!id) return { ok: false, status: 0 };
  const base = (opts?.endpoint || '/toolbox-service/v1/voting/assets').replace(/\/+$/, '');
  try {
    const isDelete = vote === null;
    const resp = await fetch(`${base}/${id}/vote`, {
      method: isDelete ? 'DELETE' : 'POST',
      credentials: 'same-origin',
      ...(isDelete
        ? {}
        : {
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ vote: Boolean(vote) }),
          }),
      ...(opts?.signal ? { signal: opts.signal } : {}),
    });
    if (!resp.ok) return { ok: false, status: resp.status };
    let json: any = null;
    try {
      json = await resp.json();
    } catch {
      json = null;
    }
    const rawUp = Number(json?.upVotes ?? json?.voteUp ?? json?.voting?.upVotes);
    const rawDown = Number(json?.downVotes ?? json?.voteDown ?? json?.voting?.downVotes);
    const voteUp = Number.isFinite(rawUp) && rawUp >= 0 ? Math.trunc(rawUp) : undefined;
    const voteDown = Number.isFinite(rawDown) && rawDown >= 0 ? Math.trunc(rawDown) : undefined;
    const userVote: boolean | null =
      typeof json?.userVote === 'boolean'
        ? json.userVote
        : json?.userVote === null
          ? null
          : vote;
    const cached = itemDetailsCache.get(id);
    if (cached) {
      if (voteUp !== undefined) cached.voteUp = voteUp;
      if (voteDown !== undefined) cached.voteDown = voteDown;
      cached.userVote = userVote;
    }
    return { ok: true, status: resp.status, voteUp, voteDown, userVote };
  } catch {
    return { ok: false, status: 0 };
  }
}

/** Reset session asset & thumbnail caches (intended for tests). */
export function clearToolboxAssetCaches(): void {
  assetBytesCache.clear();
  assetInFlight.clear();
  assetNegativeCache.clear();
  assetLoggedFailureKeys.clear();
  failedThumbUrls.clear();
  itemDetailsCache.clear();
  itemDetailsInFlight.clear();
}

function currentToolboxTheme(doc?: Document): 'light' | 'dark' {
  const targetDoc = doc || (typeof document !== 'undefined' ? document : null);
  if (targetDoc && targetDoc.documentElement?.dataset?.studioTheme === 'dark') {
    return 'dark';
  }
  return 'light';
}

function inlineFallbackDataUri(theme: 'light' | 'dark'): string {
  const stroke = theme === 'dark' ? '%23D5D7DD' : '%23494D5A';
  return `data:image/svg+xml;utf8,<svg xmlns='http://www.w3.org/2000/svg' width='32' height='32' viewBox='0 0 24 24' fill='none' stroke='${stroke}' stroke-width='1.7' stroke-linecap='round' stroke-linejoin='round'><path d='M21 8.5l-9-5-9 5 9 5 9-5z'/><path d='M3 8.5v7l9 5 9-5v-7'/><path d='M12 13.5v7'/></svg>`;
}

function applyThumbFallback(imgEl: HTMLImageElement, fallbackSrc?: string): void {
  const origUrl = imgEl.dataset.tbThumbUrl;
  if (origUrl) failedThumbUrls.add(origUrl);
  const fb = imgEl.dataset.tbFallback || fallbackSrc || '';
  if (fb && !imgEl.dataset.tbTriedFallback) {
    imgEl.dataset.tbTriedFallback = '1';
    imgEl.src = fb;
    imgEl.classList.add('is-fallback');
    imgEl.dataset.tbFallbackKind = 'cat';
    return;
  }
  const dataUri = inlineFallbackDataUri(currentToolboxTheme(imgEl.ownerDocument));
  if (imgEl.dataset.tbFallbackKind !== 'inline') {
    imgEl.dataset.tbFallbackKind = 'inline';
    imgEl.src = dataUri;
    imgEl.classList.add('is-fallback');
  }
}

function fallbackIconForCategory(cat: ToolboxCategory): string {
  if (cat === 'audio') return '/studio-icons/shared_audio.png';
  if (cat === 'plugins') return '/studio-icons/ribbon_manageplugins_32.png';
  if (cat === 'decals') return '/studio-icons/ribbon_imagelabel_32.png';
  if (cat === 'meshes') return '/studio-icons/ribbon_part_32.png';
  if (cat === 'accessories') return '/studio-icons/ribbon_character_32.png';
  return '/studio-icons/ribbon_toolbox_32.png';
}

function categoryForAssetTypeId(
  assetTypeId: number | undefined,
  fallback: ToolboxCategory,
): ToolboxCategory {
  if (typeof assetTypeId !== 'number' || !Number.isFinite(assetTypeId) || assetTypeId <= 0) {
    return fallback;
  }
  if (isAccessoryAssetTypeId(assetTypeId)) return 'accessories';
  for (const cat of CATEGORY_ORDER) {
    if (CATEGORY_ASSET_TYPE_ID[cat] === assetTypeId) return cat;
  }
  return fallback;
}

function normalizeCreatorType(raw: unknown): string {
  if (raw === 1 || raw === '1') return 'User';
  if (raw === 2 || raw === '2') return 'Group';
  const s = String(raw || '').trim();
  return s || 'User';
}

function normalizeFiatPrice(r: any): number | undefined {
  const rawPrice = Number(r?.price);
  if (Number.isFinite(rawPrice) && rawPrice >= 0) return rawPrice;
  const qty = r?.fiatProduct?.price?.quantity;
  if (qty && typeof qty === 'object') {
    const sig = Number(qty.significand);
    const exp = Number(qty.exponent ?? 0);
    if (Number.isFinite(sig) && Number.isFinite(exp)) {
      const val = sig * Math.pow(10, exp);
      if (Number.isFinite(val) && val >= 0) return val;
    }
  }
  return undefined;
}

function sanitizeToolboxText(raw: unknown, maxLen = 2000): string {
  const s = String(raw ?? '')
    .replace(/\r\n?/g, '\n')
    .replace(/[\u0000-\u0008\u000B\u000C\u000E-\u001F\u007F]/g, '')
    .trim();
  return s.length > maxLen ? `${s.slice(0, maxLen - 1).trimEnd()}...` : s;
}

function normalizeToolboxRow(r: any, cat: ToolboxCategory, preserveMissingType = false): ToolboxItem {
  const rawAssetId = Number(r?.assetId ?? r?.id ?? r?.asset?.id ?? 0);
  const assetId = Number.isFinite(rawAssetId) && rawAssetId > 0 ? Math.trunc(rawAssetId) : 0;
  const rawTypeId = Number(r?.assetTypeId ?? r?.asset?.assetTypeId ?? r?.asset?.typeId ?? 0);
  const assetTypeId =
    Number.isFinite(rawTypeId) && rawTypeId > 0
      ? Math.trunc(rawTypeId)
      : preserveMissingType
        ? undefined
        : CATEGORY_ASSET_TYPE_ID[cat];
  const rawCreatorId = Number(r?.creatorId ?? r?.creator?.id ?? 0);
  const voteUp = Math.max(0, Math.trunc(Number(r?.voteUp ?? r?.upVotes ?? r?.voting?.upVotes ?? 0) || 0));
  const voteDown = Math.max(
    0,
    Math.trunc(Number(r?.voteDown ?? r?.downVotes ?? r?.voting?.downVotes ?? 0) || 0),
  );
  const rawUserVote = r?.userVote ?? r?.voting?.userVote;
  const userVote = typeof rawUserVote === 'boolean' ? rawUserVote : rawUserVote === null ? null : undefined;
  const rawDur = Number(
    r?.durationSeconds ?? r?.audioDurationSeconds ?? r?.duration ?? r?.asset?.durationSeconds,
  );
  const durationSeconds =
    Number.isFinite(rawDur) && rawDur > 0 ? Math.round(rawDur) : undefined;
  const createdUtc = String(r?.createdUtc ?? r?.asset?.createdUtc ?? '').trim() || undefined;
  const updatedUtc = String(r?.updatedUtc ?? r?.asset?.updatedUtc ?? '').trim() || undefined;
  const price = normalizeFiatPrice(r);
  const cleanName = sanitizeToolboxText(r?.name ?? r?.asset?.name ?? '', 180) || 'Untitled';
  const cleanDesc = sanitizeToolboxText(r?.description ?? r?.asset?.description ?? '', 2000);
  const cleanCreator = sanitizeToolboxText(r?.creatorName ?? r?.creator?.name ?? '', 120) || 'Roblox';
  return {
    assetId,
    assetTypeId,
    assetType: String(r?.assetType ?? r?.asset?.typeName ?? ''),
    name: cleanName,
    description: cleanDesc,
    creatorId: Number.isFinite(rawCreatorId) && rawCreatorId > 0 ? Math.trunc(rawCreatorId) : undefined,
    creatorName: cleanCreator,
    creatorType: normalizeCreatorType(r?.creatorType ?? r?.creator?.type),
    creatorVerified: Boolean(
      r?.creatorVerified ??
        r?.creatorHasVerifiedBadge ??
        r?.creator?.hasVerifiedBadge ??
        r?.creator?.isVerifiedCreator,
    ),
    isEndorsed: Boolean(r?.isEndorsed ?? r?.asset?.isEndorsed ?? r?.endorsed),
    voteUp,
    voteDown,
    ...(userVote !== undefined ? { userVote } : {}),
    thumbnailUrl: rewriteToolboxThumbUrl(r?.thumbnailUrl ?? r?.thumbUrl),
    category: preserveMissingType ? categoryForAssetTypeId(assetTypeId, cat) : cat,
    ...(durationSeconds !== undefined ? { durationSeconds } : {}),
    ...(createdUtc ? { createdUtc } : {}),
    ...(updatedUtc ? { updatedUtc } : {}),
    ...(price !== undefined ? { price } : {}),
  };
}

function formatAudioDurationLabel(desc: string | undefined, explicitSeconds?: number): string {
  if (typeof explicitSeconds === 'number' && Number.isFinite(explicitSeconds) && explicitSeconds > 0) {
    const secs = Math.round(explicitSeconds);
    const mins = Math.floor(secs / 60);
    const rem = secs % 60;
    return `${mins}:${rem < 10 ? '0' : ''}${rem}`;
  }
  if (!desc) return '';
  const m = desc.match(/\bDuration:\s*(\d+)\s*s(?:ec(?:ond)?s?)?\b/i);
  if (!m) return '';
  const secs = Number(m[1]);
  if (!Number.isFinite(secs) || secs <= 0) return '';
  const mins = Math.floor(secs / 60);
  const rem = secs % 60;
  return `${mins}:${rem < 10 ? '0' : ''}${rem}`;
}

function itemMatchesCategory(item: ToolboxItem, cat: ToolboxCategory): boolean {
  if (item.category) return item.category === cat;
  if (cat === 'accessories') return isAccessoryAssetTypeId(item.assetTypeId);
  return !item.assetTypeId || item.assetTypeId === CATEGORY_ASSET_TYPE_ID[cat];
}

function readStoredItems(key: string): ToolboxItem[] {
  try {
    const raw = globalThis.localStorage?.getItem(key);
    if (!raw) return [];
    const parsed = JSON.parse(raw);
    if (!Array.isArray(parsed)) return [];
    const out: ToolboxItem[] = [];
    for (const r of parsed) {
      if (!r || typeof r !== 'object') continue;
      const assetId = Number((r as ToolboxItem).assetId || 0);
      if (!Number.isFinite(assetId) || assetId <= 0) continue;
      const catCandidate = (r as ToolboxItem).category;
      const validCat =
        catCandidate && CATEGORY_ORDER.includes(catCandidate)
          ? catCandidate
          : categoryForAssetTypeId(Number((r as ToolboxItem).assetTypeId || 0) || undefined, 'models');
      out.push({
        ...(r as ToolboxItem),
        assetId: Math.trunc(assetId),
        name: String((r as ToolboxItem).name || 'Untitled'),
        thumbnailUrl: rewriteToolboxThumbUrl((r as ToolboxItem).thumbnailUrl),
        category: validCat,
      });
      if (out.length >= 40) break;
    }
    return out;
  } catch {
    return [];
  }
}

function writeStoredItems(key: string, items: ToolboxItem[]): void {
  try {
    globalThis.localStorage?.setItem(key, JSON.stringify(items.slice(0, 40)));
  } catch {
    // ignore storage quota errors
  }
}

function asElement(target: EventTarget | null): HTMLElement | null {
  if (!target || typeof target !== 'object') return null;
  const node = target as Node;
  if (node.nodeType === 1) return node as HTMLElement;
  if (node.nodeType === 3) return node.parentElement;
  return null;
}

function isImgElement(target: EventTarget | null): target is HTMLImageElement {
  const el = asElement(target);
  return Boolean(el && el.tagName === 'IMG');
}

function readStoredAudioVolume(): number {
  try {
    const raw = globalThis.localStorage?.getItem(TOOLBOX_AUDIO_VOL_KEY) ?? null;
    if (raw === null) return 0.8;
    const v = Number(raw);
    return Number.isFinite(v) ? Math.max(0, Math.min(1, v)) : 0.8;
  } catch {
    return 0.8;
  }
}

function writeStoredAudioVolume(vol: number): void {
  try {
    globalThis.localStorage?.setItem(TOOLBOX_AUDIO_VOL_KEY, String(Math.max(0, Math.min(1, vol))));
  } catch {
    // ignore storage errors
  }
}

function formatCompactCount(n: number): string {
  const v = Math.max(0, Math.trunc(Number(n) || 0));
  if (v >= 999950) return `${(v / 1000000).toFixed(1).replace(/\.0$/, '')}M`;
  if (v >= 1000) return `${(v / 1000).toFixed(1).replace(/\.0$/, '')}K`;
  return String(v);
}

function normalizeSearchText(raw: string | undefined): string {
  return String(raw || '')
    .normalize('NFD')
    .replace(/[\u0300-\u036f]/g, '')
    .replace(/[\u2018\u2019]/g, "'")
    .replace(/[\u201C\u201D]/g, '"')
    .toLowerCase();
}

function sortItems(list: ToolboxItem[], sort: ToolboxSort, query = ''): ToolboxItem[] {
  if (list.length <= 1) return list;
  const q = normalizeSearchText(query).trim();
  if (sort === 'relevance') {
    if (!q) return list;
    const score = (it: ToolboxItem): number => {
      const idStr = String(it.assetId);
      const name = normalizeSearchText(it.name);
      const creator = normalizeSearchText(it.creatorName);
      if (idStr === q || q === `rbxassetid://${idStr}` || q === `#${idStr}`) return 100;
      if (name === q) return 90;
      if (name.startsWith(q)) return 75;
      if (name.includes(q)) return 60;
      if (creator.includes(q)) return 40;
      return 10;
    };
    return list.slice().sort((a, b) => score(b) - score(a));
  }
  const copy = list.slice();
  if (sort === 'popular') {
    copy.sort((a, b) => {
      const ua = Math.max(0, Number(a.voteUp || 0));
      const da = Math.max(0, Number(a.voteDown || 0));
      const ub = Math.max(0, Number(b.voteUp || 0));
      const db = Math.max(0, Number(b.voteDown || 0));
      const totalDiff = ub + db - (ua + da);
      if (totalDiff !== 0) return totalDiff;
      if (ub !== ua) return ub - ua;
      return Number(b.assetId || 0) - Number(a.assetId || 0);
    });
  } else if (sort === 'newest') {
    copy.sort((a, b) => {
      const ta = Date.parse(a.updatedUtc || a.createdUtc || '');
      const tb = Date.parse(b.updatedUtc || b.createdUtc || '');
      if (Number.isFinite(ta) && Number.isFinite(tb) && tb !== ta) {
        return tb - ta;
      }
      return Number(b.assetId || 0) - Number(a.assetId || 0);
    });
  } else if (sort === 'votes') {
    copy.sort((a, b) => {
      const ua = Math.max(0, Number(a.voteUp || 0));
      const da = Math.max(0, Number(a.voteDown || 0));
      const ub = Math.max(0, Number(b.voteUp || 0));
      const db = Math.max(0, Number(b.voteDown || 0));
      const pa = ua + da > 0 ? ua / (ua + da) : 0;
      const pb = ub + db > 0 ? ub / (ub + db) : 0;
      if (pb !== pa) return pb - pa;
      if (ub !== ua) return ub - ua;
      return Number(b.assetId || 0) - Number(a.assetId || 0);
    });
  }
  return copy;
}

function copyTextToClipboard(text: string): void {
  if (typeof navigator !== 'undefined' && navigator.clipboard?.writeText) {
    void navigator.clipboard.writeText(text).catch(() => {
      fallbackCopyText(text);
    });
    return;
  }
  fallbackCopyText(text);
}

function fallbackCopyText(text: string): void {
  if (typeof document === 'undefined') return;
  try {
    const ta = document.createElement('textarea');
    ta.value = text;
    ta.style.position = 'fixed';
    ta.style.left = '-9999px';
    ta.style.top = '0';
    document.body.appendChild(ta);
    ta.focus();
    ta.select();
    document.execCommand('copy');
    ta.remove();
  } catch {
    // ignore clipboard failures in restricted environments
  }
}

interface ToolboxCtxEntry {
  id: string;
  label: string;
  icon: string | null;
  shortcut?: string;
  separator?: boolean;
  disabled?: boolean;
  action?: () => void;
}

function filterItems(
  items: ToolboxItem[],
  query: string,
  opts?: { verifiedOnly?: boolean; endorsedOnly?: boolean; creatorFilter?: string },
): ToolboxItem[] {
  let list = items;
  if (opts?.verifiedOnly) {
    list = list.filter((it) => Boolean(it.creatorVerified));
  }
  if (opts?.endorsedOnly) {
    list = list.filter((it) => Boolean(it.isEndorsed));
  }
  const creatorNeedle = normalizeSearchText(opts?.creatorFilter).trim().replace(/^@+/, '');
  if (creatorNeedle) {
    list = list.filter(
      (it) =>
        normalizeSearchText(it.creatorName).trim() === creatorNeedle ||
        (it.creatorId !== undefined && String(it.creatorId) === creatorNeedle),
    );
  }
  const q = normalizeSearchText(query).trim();
  if (!q) return list;
  const tokens = q
    .split(/\s+/)
    .map((t) => t.replace(/^rbxassetid:\/\//i, '').replace(/^#(?=\d+$)/, ''))
    .filter(Boolean);
  if (tokens.length === 0) return list;
  return list.filter((it) => {
    const name = normalizeSearchText(it.name);
    const desc = normalizeSearchText(it.description);
    const creator = normalizeSearchText(it.creatorName);
    const type = normalizeSearchText(it.assetType);
    const idStr = String(it.assetId);
    return tokens.every(
      (tok) =>
        name.includes(tok) ||
        desc.includes(tok) ||
        creator.includes(tok) ||
        type.includes(tok) ||
        idStr.includes(tok),
    );
  });
}

function maskStyle(dataUri: string): string {
  return `-webkit-mask-image:url('${dataUri}');mask-image:url('${dataUri}');`;
}

// Verified public Roblox models returning HTTP 200 OK with real .rbxm payloads
// from assetdelivery.roblox.com/v1/asset/?id=<id> without authentication.
const VERIFIED_PUBLIC_MODEL_IDS = new Set<number>([
  10100805,
  47433,
  53326,
  17274156146,
  591067775,
  47532,
]);

// Module-level caches shared across remounts in the same page session
const localDatasetCache = new Map<ToolboxCategory, ToolboxItem[]>();
const localDatasetInFlight = new Map<ToolboxCategory, Promise<ToolboxItem[]>>();
let featuredFallbackCache: ToolboxItem[] | null = null;
let featuredFallbackInFlight: Promise<ToolboxItem[]> | null = null;

async function loadLocalCategoryDataset(cat: ToolboxCategory): Promise<ToolboxItem[]> {
  const cached = localDatasetCache.get(cat);
  if (cached && cached.length > 0) return cached;

  const existing = localDatasetInFlight.get(cat);
  if (existing) return existing;

  const promise = (async (): Promise<ToolboxItem[]> => {
    if (cat === 'accessories') {
      const featured = await loadFeaturedFallback(cat);
      const filtered = featured.filter((r) => isAccessoryAssetTypeId(r.assetTypeId));
      if (filtered.length > 0) {
        localDatasetCache.set(cat, filtered);
        return filtered;
      }
      return [];
    }

    try {
      const resp = await fetch(`/data/toolbox/${cat}.json`);
      if (resp.ok) {
        const json = await resp.json();
        const rows = Array.isArray(json) ? json : Array.isArray(json?.data) ? json.data : [];
        const normalized = rows
          .map((r: any) => normalizeToolboxRow(r, cat))
          .filter((r: ToolboxItem) => r.assetId > 0);
        if (normalized.length > 0) {
          localDatasetCache.set(cat, normalized);
          return normalized;
        }
      }
    } catch {
      // fall through to marketplace-featured fallback
    }

    return loadFeaturedFallback(cat);
  })().finally(() => {
    localDatasetInFlight.delete(cat);
  });

  localDatasetInFlight.set(cat, promise);
  return promise;
}

async function loadFeaturedFallback(cat: ToolboxCategory): Promise<ToolboxItem[]> {
  const matchesCat = (r: ToolboxItem): boolean => {
    if (cat === 'accessories') return isAccessoryAssetTypeId(r.assetTypeId);
    return !r.assetTypeId || r.assetTypeId === CATEGORY_ASSET_TYPE_ID[cat];
  };
  const projectForCat = (rows: ToolboxItem[]): ToolboxItem[] =>
    rows
      .filter(matchesCat)
      .map((r) => ({
        ...r,
        assetTypeId: r.assetTypeId || CATEGORY_ASSET_TYPE_ID[cat],
        category: cat,
      }));
  if (featuredFallbackCache && featuredFallbackCache.length > 0) {
    return projectForCat(featuredFallbackCache);
  }
  if (!featuredFallbackInFlight) {
    featuredFallbackInFlight = (async (): Promise<ToolboxItem[]> => {
      try {
        const resp = await fetch('/data/marketplace-featured.json');
        if (resp.ok) {
          const json = await resp.json();
          const rows = Array.isArray(json) ? json : Array.isArray(json?.data) ? json.data : [];
          const normalized = rows
            .map((r: any) => normalizeToolboxRow(r, 'models', true))
            .filter((r: ToolboxItem) => r.assetId > 0);
          featuredFallbackCache = normalized;
          return normalized;
        }
      } catch {
        // ignore
      }
      return [];
    })().finally(() => {
      featuredFallbackInFlight = null;
    });
  }
  const all = await featuredFallbackInFlight;
  return projectForCat(all);
}

export function mountStudioToolbox(opts: StudioToolboxOptions): StudioToolboxController {
  const doc = opts.container.ownerDocument || document;
  const win = doc.defaultView || window;
  ensureScopedStyles(doc);

  const searchEndpoint = opts.searchEndpoint || '/toolbox-service/v1/search/items/details';
  const marketplaceEndpoint = (opts.marketplaceEndpoint || '/toolbox-service/v1/marketplace').replace(/\/+$/, '');
  const detailsEndpoint = opts.detailsEndpoint || '/toolbox-service/v1/items/details';
  const creatorStoreEndpoint = opts.creatorStoreEndpoint || '/creator-store-api/v1/assets';
  const creationsEndpoint = (opts.creationsEndpoint || '/toolbox-service/v1/creations').replace(/\/+$/, '');
  const inventoryEndpoint = (opts.inventoryEndpoint || '/toolbox-service/v1/inventory/user').replace(/\/+$/, '');
  const recentEndpoint = (opts.recentEndpoint || '/toolbox-service/v1/recent/user').replace(/\/+$/, '');
  const activeUserId =
    typeof opts.userId === 'number' && Number.isFinite(opts.userId) && opts.userId > 0
      ? Math.trunc(opts.userId)
      : 1;
  const votingEndpoint = (opts.votingEndpoint || '/toolbox-service/v1/voting/assets').replace(/\/+$/, '');
  let activeTab: ToolboxTab =
    opts.initialTab && TAB_DEFS.some((t) => t.id === opts.initialTab) ? opts.initialTab : 'marketplace';
  let activeCategory: ToolboxCategory =
    opts.initialCategory && CATEGORY_ORDER.includes(opts.initialCategory)
      ? opts.initialCategory
      : 'models';
  let activeSort: ToolboxSort =
    opts.initialSort && SORT_ORDER.includes(opts.initialSort) ? opts.initialSort : 'relevance';
  let searchQuery = '';
  let verifiedOnly = false;
  let endorsedOnly = false;
  let creatorFilter = '';
  let items: ToolboxItem[] = [];
  let source: 'live' | 'local' | 'recent' | '' = '';
  let loading = false;
  let loadingMore = false;
  let loadMoreFailed = false;
  let nextPageCursor: string | null = null;
  let liveTotalResults: number | null = null;
  let loadSeq = 0;
  let debounceTimer: number | null = null;
  let liveAbort: AbortController | null = null;
  let loadMoreAbort: AbortController | null = null;
  let cleanupActivePointerDrag: (() => void) | null = null;
  let recentItems: ToolboxItem[] = readStoredItems(TOOLBOX_RECENT_KEY);
  let destroyed = false;

  // Hover preview state (non-audio cards only; real metadata + thumbnail, no fake 3D)
  let hoverTimer: number | null = null;
  let hoverPreviewEl: HTMLElement | null = null;
  let hoverPreviewAssetId: number | null = null;
  let activeGhostEl: HTMLElement | null = null;
  let activeCtxMenuEl: HTMLElement | null = null;

  function closeToolboxContextMenu(): void {
    if (!activeCtxMenuEl) return;
    win.removeEventListener('pointerdown', onCtxOutside, true);
    win.removeEventListener('keydown', onCtxKeyDown, true);
    win.removeEventListener('resize', closeToolboxContextMenu);
    win.removeEventListener('blur', closeToolboxContextMenu);
    win.removeEventListener('wheel', closeToolboxContextMenu);
    activeCtxMenuEl.remove();
    activeCtxMenuEl = null;
  }

  function onCtxOutside(pe: PointerEvent): void {
    if (activeCtxMenuEl && !activeCtxMenuEl.contains(pe.target as Node)) {
      closeToolboxContextMenu();
    }
  }

  function onCtxKeyDown(ke: KeyboardEvent): void {
    if (!activeCtxMenuEl || !ke.key) return;
    if (ke.key === 'Escape') {
      ke.preventDefault();
      closeToolboxContextMenu();
      return;
    }
    if (
      ke.key === 'ArrowDown' ||
      ke.key === 'ArrowUp' ||
      ke.key === 'Home' ||
      ke.key === 'End'
    ) {
      const buttons = Array.from(
        activeCtxMenuEl.querySelectorAll<HTMLButtonElement>('.st-ctx-item:not(:disabled)'),
      );
      if (buttons.length === 0) return;
      ke.preventDefault();
      const curIdx = buttons.indexOf(doc.activeElement as HTMLButtonElement);
      let nextIdx = 0;
      if (ke.key === 'ArrowDown') {
        nextIdx = curIdx >= 0 ? (curIdx + 1) % buttons.length : 0;
      } else if (ke.key === 'ArrowUp') {
        nextIdx = curIdx >= 0 ? (curIdx - 1 + buttons.length) % buttons.length : buttons.length - 1;
      } else if (ke.key === 'Home') {
        nextIdx = 0;
      } else if (ke.key === 'End') {
        nextIdx = buttons.length - 1;
      }
      buttons[nextIdx]?.focus();
    }
  }

  function openToolboxContextMenu(clientX: number, clientY: number, entries: ToolboxCtxEntry[], ariaLabel: string): void {
    closeToolboxContextMenu();
    hideHoverPreview();
    const menu = doc.createElement('div');
    menu.className = 'st-ctx-menu';
    menu.setAttribute('role', 'menu');
    menu.setAttribute('aria-label', ariaLabel);
    menu.dataset.tbCtx = '1';

    for (const entry of entries) {
      if (entry.separator) {
        const sep = doc.createElement('div');
        sep.className = 'st-ctx-sep';
        sep.setAttribute('role', 'separator');
        menu.appendChild(sep);
        continue;
      }
      const btn = doc.createElement('button');
      btn.type = 'button';
      btn.className = 'st-ctx-item';
      btn.setAttribute('role', 'menuitem');
      if (entry.disabled) {
        btn.disabled = true;
        btn.setAttribute('aria-disabled', 'true');
      }
      const ico = doc.createElement('span');
      ico.className = 'st-ctx-icon';
      if (entry.icon) {
        const img = doc.createElement('img');
        img.src = entry.icon;
        img.alt = '';
        img.width = 16;
        img.height = 16;
        img.draggable = false;
        ico.appendChild(img);
      }
      const label = doc.createElement('span');
      label.className = 'st-ctx-label';
      label.textContent = entry.label;
      btn.appendChild(ico);
      btn.appendChild(label);
      if (entry.shortcut) {
        const sc = doc.createElement('span');
        sc.className = 'st-ctx-shortcut';
        sc.textContent = entry.shortcut;
        btn.appendChild(sc);
      }
      btn.addEventListener('click', (ce) => {
        ce.stopPropagation();
        if (entry.disabled) return;
        closeToolboxContextMenu();
        entry.action?.();
      });
      menu.appendChild(btn);
    }

    menu.addEventListener('contextmenu', (ce) => {
      ce.preventDefault();
      ce.stopPropagation();
    });

    doc.body.appendChild(menu);
    activeCtxMenuEl = menu;
    const rect = menu.getBoundingClientRect();
    const maxX = Math.max(4, win.innerWidth - rect.width - 4);
    const maxY = Math.max(4, win.innerHeight - rect.height - 4);
    menu.style.left = `${Math.min(Math.max(4, clientX), maxX)}px`;
    menu.style.top = `${Math.min(Math.max(4, clientY), maxY)}px`;

    win.addEventListener('pointerdown', onCtxOutside, true);
    win.addEventListener('keydown', onCtxKeyDown, true);
    win.addEventListener('resize', closeToolboxContextMenu);
    win.addEventListener('blur', closeToolboxContextMenu);
    win.addEventListener('wheel', closeToolboxContextMenu, { passive: true });
    menu.querySelector<HTMLButtonElement>('.st-ctx-item:not(:disabled)')?.focus();
  }

  function hideHoverPreview(): void {
    if (hoverTimer !== null) {
      win.clearTimeout(hoverTimer);
      hoverTimer = null;
    }
    hoverPreviewAssetId = null;
    if (hoverPreviewEl) {
      hoverPreviewEl.classList.remove('is-open');
      hoverPreviewEl.setAttribute('aria-hidden', 'true');
    }
  }

  function ensureHoverPreviewEl(): HTMLElement {
    if (hoverPreviewEl) return hoverPreviewEl;
    const el = doc.createElement('div');
    el.className = 'st-tb-hover-preview';
    el.setAttribute('role', 'tooltip');
    el.setAttribute('aria-hidden', 'true');
    doc.body.appendChild(el);
    hoverPreviewEl = el;
    return el;
  }

  function showHoverPreview(item: ToolboxItem, anchorEl: HTMLElement): void {
    if (destroyed) return;
    const el = ensureHoverPreviewEl();
    const existingImg = anchorEl.querySelector<HTMLImageElement>('.st-tb-thumb-wrap img');
    const rawThumb = rewriteToolboxThumbUrl(item.thumbnailUrl);
    const usableThumb = rawThumb && !failedThumbUrls.has(rawThumb) ? rawThumb : '';
    const fallbackSrc = fallbackIconForCategory(item.category || activeCategory);
    const imgSrc =
      (existingImg && existingImg.complete && existingImg.naturalWidth > 0
        ? existingImg.currentSrc || existingImg.src
        : '') ||
      usableThumb ||
      fallbackSrc;
    const isFallback = Boolean(existingImg?.classList.contains('is-fallback')) || imgSrc === fallbackSrc;
    const up = Math.max(0, Number(item.voteUp || 0));
    const down = Math.max(0, Number(item.voteDown || 0));
    const total = up + down;
    const catLabel = CATEGORY_LABELS[item.category || activeCategory] || 'Asset';
    const desc = (item.description || '').trim();

    el.innerHTML = '';
    const imgWrap = doc.createElement('div');
    imgWrap.className = 'st-tb-hover-preview-img-wrap';
    const img = doc.createElement('img');
    img.className = isFallback ? 'st-tb-hover-preview-img is-fallback' : 'st-tb-hover-preview-img';
    img.src = imgSrc;
    img.alt = '';
    img.dataset.tbFallback = fallbackSrc;
    if (usableThumb && !isFallback) {
      img.dataset.tbThumbUrl = usableThumb;
    } else if (isFallback) {
      img.dataset.tbTriedFallback = '1';
      img.dataset.tbFallbackKind = 'cat';
    }
    img.addEventListener('error', () => {
      applyThumbFallback(img, fallbackSrc);
    });
    imgWrap.appendChild(img);
    el.appendChild(imgWrap);

    const titleEl = doc.createElement('div');
    titleEl.className = 'st-tb-hover-preview-title';
    titleEl.textContent = item.name || 'Untitled';
    el.appendChild(titleEl);

    const metaEl = doc.createElement('div');
    metaEl.className = 'st-tb-hover-preview-meta';
    const creatorLabel = item.creatorName || 'Roblox';
    const creatorSpan = doc.createElement('span');
    creatorSpan.textContent = creatorLabel;
    metaEl.appendChild(creatorSpan);
    if (item.creatorVerified) {
      const badge = doc.createElement('img');
      badge.className = 'st-tb-verified-img';
      badge.src = '/studio-icons/nextgen/toolbox/verified-badge-sm-2x.png';
      badge.alt = 'Verified';
      badge.title = 'Verified Creator';
      badge.width = 12;
      badge.height = 12;
      badge.addEventListener('error', () => {
        badge.hidden = true;
      });
      metaEl.appendChild(badge);
    }
    const detailSpan = doc.createElement('span');
    detailSpan.textContent = item.isEndorsed
      ? `| Endorsed | ${catLabel} | #${item.assetId}`
      : `| ${catLabel} | #${item.assetId}`;
    metaEl.appendChild(detailSpan);
    el.appendChild(metaEl);

    if (desc) {
      const descEl = doc.createElement('div');
      descEl.className = 'st-tb-hover-preview-desc';
      descEl.textContent = desc;
      el.appendChild(descEl);
    }

    if (total > 0) {
      const pct = Math.round((up / total) * 100);
      const votesEl = doc.createElement('div');
      votesEl.className = 'st-tb-hover-preview-votes';
      votesEl.textContent = `${pct}% positive (${up.toLocaleString()} up, ${down.toLocaleString()} down)`;
      el.appendChild(votesEl);
    }

    const unavailable = isToolboxAssetUnavailable(item.assetId);
    if (unavailable || activeTab === 'marketplace' || item.price !== undefined) {
      const costEl = doc.createElement('div');
      costEl.className = unavailable ? 'st-tb-tooltip-cost is-unavailable' : 'st-tb-tooltip-cost';
      costEl.textContent = unavailable
        ? 'Unavailable (requires Roblox auth)'
        : typeof item.price === 'number' && item.price > 0
          ? `R$ ${item.price.toLocaleString()}`
          : 'Free';
      el.appendChild(costEl);
    }

    if (item.updatedUtc) {
      const dateMatch = item.updatedUtc.match(/^\d{4}-\d{2}-\d{2}/);
      if (dateMatch) {
        const updEl = doc.createElement('div');
        updEl.className = 'st-tb-hover-preview-votes';
        updEl.textContent = `Updated ${dateMatch[0]}`;
        el.appendChild(updEl);
      }
    }

    const hintEl = doc.createElement('div');
    hintEl.className = 'st-tb-hover-preview-hint';
    hintEl.textContent = 'Click or drag into viewport to insert';
    el.appendChild(hintEl);

    el.classList.add('is-open');
    el.setAttribute('aria-hidden', 'false');
    hoverPreviewAssetId = item.assetId;

    // Position next to the hovered card, clamped cleanly inside the viewport.
    const rect = anchorEl.getBoundingClientRect();
    const pvRect = el.getBoundingClientRect();
    const margin = 8;
    let left = rect.left - pvRect.width - margin;
    if (left < margin) {
      left = rect.right + margin;
    }
    if (left + pvRect.width > win.innerWidth - margin) {
      left = Math.max(margin, win.innerWidth - pvRect.width - margin);
    }
    let top = Math.max(margin, rect.top);
    if (top + pvRect.height > win.innerHeight - margin) {
      top = Math.max(margin, win.innerHeight - pvRect.height - margin);
    }
    el.style.left = `${Math.round(left)}px`;
    el.style.top = `${Math.round(top)}px`;

    // Lazily enrich missing description/metadata via Creator Store / Toolbox details endpoint
    if (item.assetId > 0 && !item.updatedUtc && !itemDetailsCache.has(item.assetId)) {
      const targetId = item.assetId;
      void fetchCreatorStoreAsset(targetId, {
        creatorStoreEndpoint,
        detailsEndpoint,
        fallbackCategory: item.category || activeCategory,
      }).then((details) => {
        if (destroyed || !details) return;
        if (!item.description && details.description) item.description = details.description;
        if (details.updatedUtc) item.updatedUtc = details.updatedUtc;
        if (details.createdUtc) item.createdUtc = details.createdUtc;
        if (details.price !== undefined && item.price === undefined) item.price = details.price;
        if (hoverPreviewAssetId === targetId && el.classList.contains('is-open') && anchorEl.isConnected) {
          showHoverPreview(item, anchorEl);
        }
      });
    }
  }

  function createDragGhost(item: ToolboxItem, sourceEl: HTMLElement): HTMLElement {
    const ghost = doc.createElement('div');
    ghost.className = 'st-tb-drag-ghost is-native-ghost';
    const existingImg = sourceEl.querySelector<HTMLImageElement>('.st-tb-thumb-wrap img');
    const rawThumb = rewriteToolboxThumbUrl(item.thumbnailUrl);
    const usableThumb = rawThumb && !failedThumbUrls.has(rawThumb) ? rawThumb : '';
    const fallbackSrc = fallbackIconForCategory(item.category || activeCategory);
    const imgSrc =
      (existingImg && existingImg.complete && existingImg.naturalWidth > 0
        ? existingImg.currentSrc || existingImg.src
        : '') ||
      usableThumb ||
      fallbackSrc;
    const thumbIsFallback = Boolean(existingImg?.classList.contains('is-fallback')) || imgSrc === fallbackSrc;
    const thumb = doc.createElement('img');
    thumb.className = thumbIsFallback ? 'st-tb-drag-ghost-img is-fallback' : 'st-tb-drag-ghost-img';
    thumb.src = imgSrc;
    thumb.alt = '';
    thumb.dataset.tbFallback = fallbackSrc;
    if (usableThumb && !thumbIsFallback) {
      thumb.dataset.tbThumbUrl = usableThumb;
    } else if (thumbIsFallback) {
      thumb.dataset.tbTriedFallback = '1';
      thumb.dataset.tbFallbackKind = 'cat';
    }
    thumb.addEventListener('error', () => {
      applyThumbFallback(thumb, fallbackSrc);
    });
    const meta = doc.createElement('div');
    meta.className = 'st-tb-drag-ghost-meta';
    const nameEl = doc.createElement('div');
    nameEl.className = 'st-tb-drag-ghost-name';
    nameEl.textContent = item.name || 'Untitled';
    const subEl = doc.createElement('div');
    subEl.className = 'st-tb-drag-ghost-sub';
    const catLabel = CATEGORY_LABELS[item.category || activeCategory] || 'Asset';
    subEl.textContent = `${item.creatorName || 'Roblox'} | ${catLabel}`;
    meta.appendChild(nameEl);
    meta.appendChild(subEl);
    ghost.appendChild(thumb);
    ghost.appendChild(meta);
    return ghost;
  }

  // Audio preview state
  let playingAssetId: number | null = null;
  let playingAssetName = '';
  let audioEl: HTMLAudioElement | null = null;
  let audioObjectUrl: string | null = null;
  let audioVolume = readStoredAudioVolume();
  let audioScrubbing = false;

  function formatPlaybackClock(secs: number): string {
    if (!Number.isFinite(secs) || secs < 0) return '0:00';
    const whole = Math.floor(secs);
    const m = Math.floor(whole / 60);
    const s = whole % 60;
    return `${m}:${s < 10 ? '0' : ''}${s}`;
  }

  function syncAudioBarUi(): void {
    if (!audioBarEl) return;
    if (playingAssetId === null) {
      audioBarEl.hidden = true;
      audioBarTitleEl.textContent = '';
      audioBarTimeEl.textContent = '0:00 / 0:00';
      audioScrubEl.value = '0';
      return;
    }
    audioBarEl.hidden = false;
    audioBarTitleEl.textContent = playingAssetName || `Audio #${playingAssetId}`;
    const cur = audioEl && Number.isFinite(audioEl.currentTime) ? audioEl.currentTime : 0;
    const dur = audioEl && Number.isFinite(audioEl.duration) && audioEl.duration > 0 ? audioEl.duration : 0;
    audioBarTimeEl.textContent = `${formatPlaybackClock(cur)} / ${formatPlaybackClock(dur)}`;
    if (!audioScrubbing) {
      audioScrubEl.value = dur > 0 ? String(Math.round((cur / dur) * 1000)) : '0';
    }
    const volPct = Math.round(audioVolume * 100);
    audioVolEl.value = String(volPct);
    audioVolEl.title = `Preview volume: ${volPct}%`;
    const isPaused = Boolean(audioEl && audioEl.paused);
    audioBarToggleEl.title = isPaused ? 'Resume preview' : 'Pause preview';
    audioBarToggleEl.setAttribute('aria-label', isPaused ? 'Resume preview' : 'Pause preview');
    const toggleIcon = audioBarToggleEl.querySelector<HTMLElement>('.st-tb-icon');
    if (toggleIcon) {
      const uri = isPaused ? STUDIO_ICONS.play : STUDIO_ICONS.pause;
      toggleIcon.style.webkitMaskImage = `url('${uri}')`;
      toggleIcon.style.maskImage = `url('${uri}')`;
    }
  }

  function stopAudioPreview(): void {
    if (audioEl) {
      try {
        audioEl.pause();
        audioEl.src = '';
      } catch {
        // ignore
      }
      audioEl = null;
    }
    if (audioObjectUrl) {
      try {
        URL.revokeObjectURL(audioObjectUrl);
      } catch {
        // ignore
      }
      audioObjectUrl = null;
    }
    audioScrubbing = false;
    if (playingAssetId !== null) {
      playingAssetId = null;
      playingAssetName = '';
      updateAudioButtons();
    }
    syncAudioBarUi();
  }

  function detectAudioMimeType(bytes: Uint8Array): string {
    if (bytes.length >= 4) {
      if (bytes[0] === 0x4f && bytes[1] === 0x67 && bytes[2] === 0x67 && bytes[3] === 0x53) {
        return 'audio/ogg';
      }
      if (bytes[0] === 0x52 && bytes[1] === 0x49 && bytes[2] === 0x46 && bytes[3] === 0x46) {
        return 'audio/wav';
      }
      if (bytes[0] === 0x66 && bytes[1] === 0x4c && bytes[2] === 0x61 && bytes[3] === 0x43) {
        return 'audio/flac';
      }
      if (
        (bytes[0] === 0x49 && bytes[1] === 0x44 && bytes[2] === 0x33) ||
        (bytes[0] === 0xff && (bytes[1] & 0xe0) === 0xe0)
      ) {
        return 'audio/mpeg';
      }
    }
    return '';
  }

  function updateAudioButtons(): void {
    root.querySelectorAll<HTMLButtonElement>('[data-tb-audio-play]').forEach((btn) => {
      const id = Number(btn.dataset.tbAudioPlay || 0);
      const unavailable = id > 0 && isToolboxAssetUnavailable(id);
      const isPlaying =
        !unavailable && id > 0 && id === playingAssetId && !(audioEl && audioEl.paused);
      btn.disabled = unavailable;
      if (unavailable) {
        btn.setAttribute('aria-disabled', 'true');
      } else {
        btn.removeAttribute('aria-disabled');
      }
      btn.classList.toggle('is-playing', isPlaying);
      const label = unavailable
        ? 'Audio preview unavailable'
        : isPlaying
          ? 'Stop preview'
          : id === playingAssetId
            ? 'Resume preview'
            : 'Preview audio';
      btn.title = label;
      btn.setAttribute('aria-label', label);
      const icon = btn.querySelector<HTMLElement>('.st-tb-icon');
      if (icon) {
        const uri = isPlaying ? STUDIO_ICONS.pause : STUDIO_ICONS.play;
        icon.style.webkitMaskImage = `url('${uri}')`;
        icon.style.maskImage = `url('${uri}')`;
      }
    });
  }

  function toggleAudioPreview(assetId: number, assetName?: string): void {
    if (playingAssetId === assetId) {
      if (audioEl && audioEl.paused) {
        void audioEl.play().catch(() => {
          stopAudioPreview();
        });
        updateAudioButtons();
        syncAudioBarUi();
        return;
      }
      stopAudioPreview();
      return;
    }
    stopAudioPreview();
    if (isToolboxAssetUnavailable(assetId)) {
      updateAudioButtons();
      return;
    }
    playingAssetId = assetId;
    playingAssetName = (assetName || '').trim();
    updateAudioButtons();
    syncAudioBarUi();
    void fetchToolboxAsset(assetId, { name: assetName, category: 'audio' }).then((res) => {
      if (destroyed || playingAssetId !== assetId) return;
      if (!res.ok || !res.bytes) {
        stopAudioPreview();
        updateAudioButtons();
        return;
      }
      const mime = detectAudioMimeType(res.bytes);
      const blob = mime ? new Blob([res.bytes], { type: mime }) : new Blob([res.bytes]);
      const objUrl = URL.createObjectURL(blob);
      audioObjectUrl = objUrl;
      const el = new Audio(objUrl);
      el.volume = audioVolume;
      audioEl = el;
      el.addEventListener('loadedmetadata', () => {
        if (playingAssetId === assetId) syncAudioBarUi();
      });
      el.addEventListener('timeupdate', () => {
        if (playingAssetId === assetId) syncAudioBarUi();
      });
      el.addEventListener('play', () => {
        if (playingAssetId === assetId) {
          updateAudioButtons();
          syncAudioBarUi();
        }
      });
      el.addEventListener('pause', () => {
        if (playingAssetId === assetId) {
          updateAudioButtons();
          syncAudioBarUi();
        }
      });
      el.addEventListener('ended', () => {
        if (playingAssetId === assetId) stopAudioPreview();
      });
      el.addEventListener('error', () => {
        if (playingAssetId === assetId) stopAudioPreview();
      });
      void el.play().catch(() => {
        if (playingAssetId === assetId) stopAudioPreview();
      });
    });
  }

  // Build root DOM inside opts.container
  const root = doc.createElement('div');
  root.className = 'st-tb-root';
  root.innerHTML = `
    <div class="st-tb-tabbar" role="tablist" aria-label="Toolbox Tabs">
      ${TAB_DEFS.map(
        (t) =>
          `<button type="button" class="st-tb-tabbtn${t.id === activeTab ? ' is-active' : ''}" role="tab" tabindex="${t.id === activeTab ? '0' : '-1'}" aria-selected="${t.id === activeTab ? 'true' : 'false'}" data-tb-tab="${t.id}" title="${escapeHtml(t.label)}" aria-label="${escapeHtml(t.label)}"><span class="st-tb-icon" style="${maskStyle(STUDIO_ICONS[t.iconKey])}"></span><span class="st-tb-tablabel">${escapeHtml(t.label)}</span></button>`,
      ).join('')}
    </div>
    <div class="st-tb-header">
      <select class="st-tb-cat" aria-label="Toolbox Category">
        ${CATEGORY_ORDER.map(
          (c) => `<option value="${c}"${c === activeCategory ? ' selected' : ''}>${escapeHtml(CATEGORY_LABELS[c])}</option>`,
        ).join('')}
      </select>
      <div class="st-tb-searchbox">
        <input type="text" class="st-tb-search-input" placeholder="Search" autocomplete="off" spellcheck="false" aria-label="Search Toolbox" />
        <button type="button" class="st-tb-clear-btn" title="Clear search" aria-label="Clear search" hidden>
          <span class="st-tb-icon" style="${maskStyle(STUDIO_ICONS.clear)}"></span>
        </button>
        <span class="st-tb-search-glyph" aria-hidden="true">
          <span class="st-tb-icon" style="${maskStyle(STUDIO_ICONS.search)}"></span>
        </span>
      </div>
    </div>
    <div class="st-tb-subheader">
      <div class="st-tb-subheader-left" aria-live="polite">
        <span data-tb-status>Marketplace</span>
        <span class="st-tb-count" data-tb-count></span>
        <button type="button" class="st-tb-creator-chip" data-tb-creator-chip title="Clear creator filter" hidden></button>
      </div>
      <div class="st-tb-subheader-right">
        <button type="button" class="st-tb-verified-toggle" data-tb-verified-toggle aria-pressed="false" title="Show only Verified Creators">
          <span class="st-tb-icon" style="${maskStyle(STUDIO_ICONS.verified)}"></span>
          <span>Verified</span>
        </button>
        <button type="button" class="st-tb-endorsed-toggle" data-tb-endorsed-toggle aria-pressed="false" title="Show only Endorsed items">
          <span>Endorsed</span>
        </button>
        <span class="st-tb-sort-label" data-tb-sort-label>Sort:</span>
        <select class="st-tb-sort" aria-label="Sort Toolbox items">
          ${SORT_ORDER.map(
            (s) => `<option value="${s}"${s === activeSort ? ' selected' : ''}>${escapeHtml(SORT_LABELS[s])}</option>`,
          ).join('')}
        </select>
      </div>
    </div>
    <div class="st-tb-scroll" data-tb-scroll></div>
    <div class="st-tb-audio-bar" data-tb-audio-bar hidden>
      <div class="st-tb-audio-bar-top">
        <span class="st-tb-audio-bar-title" data-tb-audio-bar-title></span>
        <span class="st-tb-audio-bar-time" data-tb-audio-bar-time>0:00 / 0:00</span>
      </div>
      <div class="st-tb-audio-bar-controls">
        <button type="button" class="st-tb-audio-bar-toggle" data-tb-audio-bar-toggle title="Pause preview" aria-label="Pause preview">
          <span class="st-tb-icon" style="${maskStyle(STUDIO_ICONS.pause)}"></span>
        </button>
        <input type="range" class="st-tb-audio-scrub" data-tb-audio-scrub min="0" max="1000" value="0" aria-label="Seek audio preview" />
        <input type="range" class="st-tb-audio-vol" data-tb-audio-vol min="0" max="100" value="80" title="Preview volume" aria-label="Audio preview volume" />
        <button type="button" class="st-tb-audio-stop" data-tb-audio-stop title="Stop preview" aria-label="Stop audio preview">
          <span class="st-tb-icon" style="${maskStyle(STUDIO_ICONS.clear)}"></span>
        </button>
      </div>
    </div>
  `;

  opts.container.innerHTML = '';
  opts.container.appendChild(root);

  const tabBarEl = root.querySelector<HTMLElement>('.st-tb-tabbar')!;
  const catSelectEl = root.querySelector<HTMLSelectElement>('.st-tb-cat')!;
  const searchInputEl = root.querySelector<HTMLInputElement>('.st-tb-search-input')!;
  const clearBtnEl = root.querySelector<HTMLButtonElement>('.st-tb-clear-btn')!;
  const statusEl = root.querySelector<HTMLElement>('[data-tb-status]')!;
  const countEl = root.querySelector<HTMLElement>('[data-tb-count]')!;
  const creatorChipEl = root.querySelector<HTMLButtonElement>('[data-tb-creator-chip]')!;
  const verifiedToggleEl = root.querySelector<HTMLButtonElement>('[data-tb-verified-toggle]')!;
  const endorsedToggleEl = root.querySelector<HTMLButtonElement>('[data-tb-endorsed-toggle]')!;
  const sortLabelEl = root.querySelector<HTMLElement>('[data-tb-sort-label]')!;
  const sortSelectEl = root.querySelector<HTMLSelectElement>('.st-tb-sort')!;
  const scrollEl = root.querySelector<HTMLElement>('[data-tb-scroll]')!;
  const audioBarEl = root.querySelector<HTMLElement>('[data-tb-audio-bar]')!;
  const audioBarTitleEl = root.querySelector<HTMLElement>('[data-tb-audio-bar-title]')!;
  const audioBarTimeEl = root.querySelector<HTMLElement>('[data-tb-audio-bar-time]')!;
  const audioBarToggleEl = root.querySelector<HTMLButtonElement>('[data-tb-audio-bar-toggle]')!;
  const audioScrubEl = root.querySelector<HTMLInputElement>('[data-tb-audio-scrub]')!;
  const audioVolEl = root.querySelector<HTMLInputElement>('[data-tb-audio-vol]')!;
  const audioStopEl = root.querySelector<HTMLButtonElement>('[data-tb-audio-stop]')!;

  function emitChange(): void {
    opts.onChange?.({
      tab: activeTab,
      category: activeCategory,
      sort: activeSort,
      query: searchQuery,
      verifiedOnly,
      endorsedOnly,
      creatorFilter,
      itemCount: items.length,
      source,
    });
  }

  function recordRecent(item: ToolboxItem): void {
    const id = Number(item?.assetId || 0);
    if (!Number.isFinite(id) || id <= 0) return;
    const entry: ToolboxItem = { ...item, assetId: Math.trunc(id), category: item.category || activeCategory };
    recentItems = [entry, ...recentItems.filter((r) => r.assetId !== entry.assetId)].slice(0, 40);
    writeStoredItems(TOOLBOX_RECENT_KEY, recentItems);
    if (activeTab === 'recent') {
      items = filterItems(recentItems, searchQuery, { verifiedOnly, endorsedOnly, creatorFilter });
      source = 'recent';
      renderItems();
      emitChange();
    }
  }

  function removeRecent(assetId: number): void {
    recentItems = recentItems.filter((r) => r.assetId !== assetId);
    writeStoredItems(TOOLBOX_RECENT_KEY, recentItems);
    if (activeTab === 'recent') {
      items = filterItems(recentItems, searchQuery, { verifiedOnly, endorsedOnly, creatorFilter });
      source = 'recent';
      renderItems();
      emitChange();
    }
  }

  function clearRecent(): void {
    recentItems = [];
    writeStoredItems(TOOLBOX_RECENT_KEY, recentItems);
    if (activeTab === 'recent') {
      items = [];
      source = 'recent';
      renderItems();
      emitChange();
    }
  }

  function syncAssetAvailabilityUi(assetId: number): void {
    if (destroyed || !isToolboxAssetUnavailable(assetId)) return;
    scrollEl
      .querySelectorAll<HTMLElement>(`[data-tb-asset-id="${assetId}"]`)
      .forEach((el) => {
        if (el.classList.contains('st-tb-card')) {
          el.classList.add('is-unavailable');
        }
      });
    updateAudioButtons();
  }

  function triggerInsert(item: ToolboxItem): void {
    const entry: ToolboxItem = { ...item, category: item.category || activeCategory };
    recordRecent(entry);
    void Promise.resolve(opts.onInsert(entry, 0, 0, 0))
      .catch(() => {
        // caller handles insert errors; avoid unhandled promise rejections
      })
      .finally(() => {
        syncAssetAvailabilityUi(entry.assetId);
      });
  }

  function updateHeaderUi(): void {
    tabBarEl.querySelectorAll<HTMLButtonElement>('[data-tb-tab]').forEach((btn) => {
      const isAct = btn.dataset.tbTab === activeTab;
      btn.classList.toggle('is-active', isAct);
      btn.setAttribute('aria-selected', isAct ? 'true' : 'false');
      btn.tabIndex = isAct ? 0 : -1;
    });
    catSelectEl.value = activeCategory;
    catSelectEl.hidden = activeTab === 'recent';
    sortSelectEl.value = activeSort;
    sortSelectEl.hidden = activeTab === 'recent';
    sortLabelEl.hidden = activeTab === 'recent';
    verifiedToggleEl.hidden = false;
    verifiedToggleEl.classList.toggle('is-active', verifiedOnly);
    verifiedToggleEl.setAttribute('aria-pressed', verifiedOnly ? 'true' : 'false');
    verifiedToggleEl.title = verifiedOnly
      ? 'Showing Verified Creators only (click to show all)'
      : 'Show only Verified Creators';
    endorsedToggleEl.hidden = false;
    endorsedToggleEl.classList.toggle('is-active', endorsedOnly);
    endorsedToggleEl.setAttribute('aria-pressed', endorsedOnly ? 'true' : 'false');
    endorsedToggleEl.title = endorsedOnly
      ? 'Showing Endorsed items only (click to show all)'
      : 'Show only Endorsed items';
    creatorChipEl.hidden = creatorFilter.length === 0;
    if (creatorFilter.length > 0) {
      creatorChipEl.textContent = `By: ${creatorFilter} ×`;
      creatorChipEl.title = `Clear creator filter (${creatorFilter})`;
    }
    if (doc.activeElement !== searchInputEl) {
      searchInputEl.value = searchQuery;
    }
    clearBtnEl.hidden = searchQuery.length === 0;
  }

  function renderVoteBarHtml(it: ToolboxItem): string {
    const up = Math.max(0, Number(it.voteUp || 0));
    const down = Math.max(0, Number(it.voteDown || 0));
    const total = up + down;
    if (total <= 0) return '<div class="st-tb-vote-wrap is-empty" aria-hidden="true"></div>';
    const pct = Math.round((up / total) * 100);
    return `
      <div class="st-tb-vote-wrap" title="${pct}% positive (${up.toLocaleString()} up, ${down.toLocaleString()} down)">
        <div class="st-tb-vote-bar"><div class="st-tb-vote-fill" style="width:${pct}%"></div></div>
        <div class="st-tb-vote-meta">
          <span class="st-tb-vote-pct"><span class="st-tb-thumb-glyph" style="${maskStyle(STUDIO_ICONS.thumbUp)}"></span><span>${pct}%</span></span>
          <span class="st-tb-vote-total">${formatCompactCount(total)}</span>
        </div>
      </div>
    `;
  }

  function renderItems(): void {
    if (destroyed) return;
    if (cleanupActivePointerDrag) {
      cleanupActivePointerDrag();
      cleanupActivePointerDrag = null;
    }
    hideHoverPreview();
    updateHeaderUi();

    const tabLabel = TAB_DEFS.find((t) => t.id === activeTab)?.label || 'Marketplace';
    if (activeTab === 'recent') {
      statusEl.textContent = 'Recent insertions';
    } else if (loading && items.length === 0) {
      statusEl.textContent = `Loading ${CATEGORY_LABELS[activeCategory]}...`;
    } else {
      statusEl.textContent = `${tabLabel} / ${CATEGORY_LABELS[activeCategory]}`;
    }
    if (items.length > 0) {
      countEl.textContent =
        liveTotalResults !== null && liveTotalResults > items.length
          ? `${items.length} / ${liveTotalResults}`
          : `${items.length}`;
    } else {
      countEl.textContent = '';
    }

    if (loading && items.length === 0) {
      scrollEl.innerHTML = `<div class="st-tb-empty" role="status">Loading ${escapeHtml(CATEGORY_LABELS[activeCategory])}...</div>`;
      return;
    }

    if (items.length === 0) {
      const hasFilters = Boolean(searchQuery.trim() || verifiedOnly || endorsedOnly || creatorFilter);
      const msg =
        activeTab === 'recent'
          ? hasFilters
            ? 'No recent insertions matching active filters.'
            : 'No recently inserted assets yet. Click or drag any item in Marketplace to insert it.'
          : searchQuery.trim()
            ? `No ${CATEGORY_LABELS[activeCategory].toLowerCase()} matching "${escapeHtml(searchQuery.trim())}".`
            : hasFilters
              ? `No ${escapeHtml(CATEGORY_LABELS[activeCategory].toLowerCase())} matching active filters.`
              : `No ${escapeHtml(CATEGORY_LABELS[activeCategory].toLowerCase())} available.`;
      scrollEl.innerHTML = `<div class="st-tb-empty" role="status"><span>${msg}</span>${hasFilters ? '<button type="button" class="st-tb-load-more" data-tb-reset-filters="1">Reset Filters</button>' : ''}</div>`;
      const resetBtn = scrollEl.querySelector<HTMLButtonElement>('[data-tb-reset-filters]');
      if (resetBtn) {
        resetBtn.addEventListener('click', () => {
          searchQuery = '';
          searchInputEl.value = '';
          clearBtnEl.hidden = true;
          verifiedOnly = false;
          endorsedOnly = false;
          creatorFilter = '';
          void loadTabItems();
        });
      }
      return;
    }

    const isAudioView = activeCategory === 'audio' && activeTab !== 'recent';
    if (isAudioView) {
      scrollEl.innerHTML = `<div class="st-tb-audio-list">${items
        .map((it, idx) => {
          const creator = it.creatorName || 'Roblox';
          const up = Math.max(0, Number(it.voteUp || 0));
          const down = Math.max(0, Number(it.voteDown || 0));
          const total = up + down;
          const pctLabel = total > 0 ? ` - ${Math.round((up / total) * 100)}%` : '';
          const durLabel = formatAudioDurationLabel(it.description, it.durationSeconds);
          const durSuffix = durLabel ? ` - ${durLabel}` : '';
          const unavailable = isToolboxAssetUnavailable(it.assetId);
          const isPlaying = !unavailable && playingAssetId === it.assetId;
          const playUri = isPlaying ? STUDIO_ICONS.pause : STUDIO_ICONS.play;
          const playLabel = unavailable
            ? 'Audio preview unavailable'
            : isPlaying
              ? 'Stop preview'
              : 'Preview audio';
          return `
            <div class="st-tb-audio-row" role="button" tabindex="0" draggable="true" data-tb-idx="${idx}" data-tb-asset-id="${it.assetId}" title="${escapeHtml(it.name)} by ${escapeHtml(creator)}">
              <button type="button" class="st-tb-audio-play${isPlaying ? ' is-playing' : ''}" data-tb-audio-play="${it.assetId}"${unavailable ? ' disabled aria-disabled="true"' : ''} title="${playLabel}" aria-label="${playLabel}">
                <span class="st-tb-icon" style="${maskStyle(playUri)}"></span>
              </button>
              <div class="st-tb-audio-info">
                <div class="st-tb-audio-name">${escapeHtml(it.name)}</div>
                <div class="st-tb-creator-row">
                  <span class="st-tb-creator-name">${escapeHtml(creator)}${pctLabel}${durSuffix}</span>
                  ${it.creatorVerified ? `<img class="st-tb-verified-img" src="/studio-icons/nextgen/toolbox/verified-badge-sm-2x.png" alt="Verified" title="Verified Creator" width="12" height="12" data-tb-hide-on-error="1" />` : ''}
                  ${it.isEndorsed ? `<span class="st-tb-endorsed-inline" data-tb-endorsed="1" title="Endorsed" aria-label="Endorsed"><img src="/studio-icons/nextgen/toolbox/ico_favorite@2x.png" alt="" width="10" height="10" data-tb-hide-on-error="1" /></span>` : ''}
                </div>
              </div>
              <button type="button" class="st-tb-audio-insert" data-tb-audio-insert="${idx}" aria-label="Insert ${escapeHtml(it.name)}">Insert</button>
            </div>
          `;
        })
        .join('')}</div>`;
    } else {
      const fallbackSrc = fallbackIconForCategory(activeCategory);
      scrollEl.innerHTML = `<div class="st-tb-grid">${items
        .map((it, idx) => {
          const creator = it.creatorName || 'Roblox';
          const rawThumbUrl = rewriteToolboxThumbUrl(it.thumbnailUrl);
          const thumbUrl = rawThumbUrl && !failedThumbUrls.has(rawThumbUrl) ? rawThumbUrl : '';
          const itemFallback = fallbackIconForCategory(it.category || activeCategory);
          const thumbHtml = thumbUrl
            ? `<img src="${escapeHtml(thumbUrl)}" alt="" loading="eager" decoding="sync" draggable="false" data-tb-thumb-url="${escapeHtml(thumbUrl)}" data-tb-fallback="${escapeHtml(itemFallback)}" />`
            : `<img src="${escapeHtml(itemFallback || fallbackSrc)}" alt="" loading="eager" decoding="sync" draggable="false" class="is-fallback" data-tb-fallback="${escapeHtml(itemFallback || fallbackSrc)}" data-tb-tried-fallback="1" data-tb-fallback-kind="cat" />`;
          const endorsedHtml = it.isEndorsed
            ? `<span class="st-tb-endorsed" data-tb-endorsed="1" title="Endorsed" aria-label="Endorsed"><img src="/studio-icons/nextgen/toolbox/ico_favorite@2x.png" alt="" width="13" height="13" data-tb-hide-on-error="1" /></span>`
            : '';
          const unavailable = isToolboxAssetUnavailable(it.assetId);
          return `
            <div class="st-tb-card${unavailable ? ' is-unavailable' : ''}" role="button" tabindex="0" draggable="${opts.onPointerDrag && !isAudioView ? 'false' : 'true'}" data-tb-idx="${idx}" data-tb-asset-id="${it.assetId}" title="${escapeHtml(it.name)} by ${escapeHtml(creator)}${unavailable ? ' (Unavailable)' : ' - Click or drag into viewport to insert'}">
              <div class="st-tb-thumb-wrap">${thumbHtml}${endorsedHtml}</div>
              <div class="st-tb-title">${escapeHtml(it.name)}</div>
              <div class="st-tb-creator-row">
                <span class="st-tb-creator-name">${escapeHtml(creator)}</span>
                ${it.creatorVerified ? `<img class="st-tb-verified-img" src="/studio-icons/nextgen/toolbox/verified-badge-sm-2x.png" alt="Verified" title="Verified Creator" width="12" height="12" data-tb-hide-on-error="1" />` : ''}
              </div>
              ${renderVoteBarHtml(it)}
            </div>
          `;
        })
        .join('')}</div>`;

      scrollEl.querySelectorAll<HTMLImageElement>('img[data-tb-fallback]').forEach((imgEl) => {
        if (imgEl.complete && imgEl.naturalWidth === 0) {
          applyThumbFallback(imgEl, fallbackSrc);
        }
      });
      queueMicrotask(() => {
        if (destroyed) return;
        scrollEl.querySelectorAll<HTMLImageElement>('img[data-tb-fallback]').forEach((imgEl) => {
          if (imgEl.complete && imgEl.naturalWidth === 0) {
            applyThumbFallback(imgEl, fallbackSrc);
          }
        });
      });
    }

    if (activeTab === 'marketplace' && nextPageCursor) {
      const pag = doc.createElement('div');
      pag.className = 'st-tb-pagination';
      const moreBtn = doc.createElement('button');
      moreBtn.type = 'button';
      moreBtn.className = 'st-tb-load-more';
      moreBtn.dataset.tbLoadMore = '1';
      moreBtn.disabled = loadingMore;
      const remaining =
        liveTotalResults !== null && liveTotalResults > items.length
          ? liveTotalResults - items.length
          : 0;
      moreBtn.textContent = loadingMore
        ? 'Loading...'
        : loadMoreFailed
          ? 'Retry Load More'
          : remaining > 0
            ? `Load More (${remaining} remaining)`
            : 'Load More';
      moreBtn.addEventListener('click', () => {
        void loadMoreItems();
      });
      pag.appendChild(moreBtn);
      scrollEl.appendChild(pag);
    }

    // Bind click, keyboard, audio preview, and drag-to-insert handlers
    scrollEl.querySelectorAll<HTMLElement>('[data-tb-idx]').forEach((el) => {
      const idx = Number(el.dataset.tbIdx || 0);
      const item = items[idx];
      if (!item) return;

      let suppressClickAfterDrag = false;
      if (opts.onPointerDrag && !isAudioView) {
        el.addEventListener('dragstart', (ev) => {
          ev.preventDefault();
        });
        el.addEventListener('pointerdown', (ev) => {
          const pe = ev as PointerEvent;
          if (pe.button !== 0) return;
          const target = asElement(pe.target);
          if (target?.closest('[data-tb-audio-play]')) return;
          pe.preventDefault();
          const startX = pe.clientX;
          const startY = pe.clientY;
          let started = false;
          const clearSuppressLater = () => {
            win.setTimeout(() => {
              suppressClickAfterDrag = false;
            }, 80);
          };
          const removeWindowDragListeners = () => {
            win.removeEventListener('pointermove', onMove, true);
            win.removeEventListener('pointerup', onUp, true);
            win.removeEventListener('pointercancel', onUp, true);
            win.removeEventListener('blur', onUp);
            if (cleanupActivePointerDrag === removeWindowDragListeners) {
              cleanupActivePointerDrag = null;
            }
          };
          const onMove = (me: PointerEvent) => {
            if (!started && Math.hypot(me.clientX - startX, me.clientY - startY) >= 5) {
              started = true;
              suppressClickAfterDrag = true;
              hideHoverPreview();
              removeWindowDragListeners();
              // Always clear suppressClickAfterDrag after the drag finishes so later clicks work.
              win.addEventListener('pointerup', clearSuppressLater, { capture: true, once: true });
              win.addEventListener('pointercancel', clearSuppressLater, { capture: true, once: true });
              win.setTimeout(clearSuppressLater, 500);
              opts.onPointerDrag?.({ ...item, category: item.category || activeCategory }, me, el);
            }
          };
          const onUp = () => {
            removeWindowDragListeners();
            if (started) {
              clearSuppressLater();
            }
          };
          if (cleanupActivePointerDrag) {
            cleanupActivePointerDrag();
          }
          cleanupActivePointerDrag = removeWindowDragListeners;
          win.addEventListener('pointermove', onMove, true);
          win.addEventListener('pointerup', onUp, true);
          win.addEventListener('pointercancel', onUp, true);
          win.addEventListener('blur', onUp);
        });
      }

      el.addEventListener('dragstart', (ev) => {
        if (opts.onPointerDrag && !isAudioView) {
          ev.preventDefault();
          return;
        }
        hideHoverPreview();
        const de = ev as DragEvent;
        if (!de.dataTransfer) return;
        const payload: ToolboxItem = { ...item, category: item.category || activeCategory };
        de.dataTransfer.setData('application/x-roblox-toolbox', JSON.stringify(payload));
        de.dataTransfer.setData('text/plain', `rbxassetid://${payload.assetId}`);
        de.dataTransfer.effectAllowed = 'copy';
        if (typeof de.dataTransfer.setDragImage === 'function') {
          if (activeGhostEl) {
            activeGhostEl.remove();
            activeGhostEl = null;
          }
          const ghost = createDragGhost(payload, el);
          activeGhostEl = ghost;
          doc.body.appendChild(ghost);
          try {
            const gx = Math.round((ghost.offsetWidth || 44) / 2);
            const gy = Math.round((ghost.offsetHeight || 44) / 2);
            de.dataTransfer.setDragImage(ghost, gx, gy);
          } catch {
            // ignore synthetic DragEvent environments that reject setDragImage
          }
          win.setTimeout(() => {
            ghost.remove();
            if (activeGhostEl === ghost) activeGhostEl = null;
          }, 0);
        }
        opts.onDragStart?.(payload, de);
      });

      if (!isAudioView) {
        el.addEventListener('pointerenter', () => {
          if (hoverTimer !== null) win.clearTimeout(hoverTimer);
          hoverTimer = win.setTimeout(() => {
            hoverTimer = null;
            showHoverPreview(item, el);
          }, 400);
        });
        el.addEventListener('pointerleave', () => {
          hideHoverPreview();
        });
      }

      el.addEventListener('click', (ev) => {
        if (suppressClickAfterDrag) {
          ev.preventDefault();
          ev.stopPropagation();
          return;
        }
        const target = asElement(ev.target);
        if (target?.closest('[data-tb-audio-play]')) return;
        triggerInsert(item);
      });

      el.addEventListener('keydown', (ev) => {
        if (ev.key === 'Enter' || ev.key === ' ') {
          const target = asElement(ev.target);
          if (target && target !== el && target.closest('button, a, input, select')) {
            return;
          }
          ev.preventDefault();
          triggerInsert(item);
        }
      });
    });

    scrollEl.querySelectorAll<HTMLButtonElement>('[data-tb-audio-play]').forEach((btn) => {
      btn.addEventListener('click', (ev) => {
        ev.stopPropagation();
        const id = Number(btn.dataset.tbAudioPlay || 0);
        const item = items.find((it) => it.assetId === id);
        if (id > 0) toggleAudioPreview(id, item?.name);
      });
    });
  }

  async function fetchLiveSearch(
    cat: ToolboxCategory,
    kw: string,
    sort: ToolboxSort,
    signal: AbortSignal,
    cursor?: string | null,
    filter?: { verifiedOnly?: boolean; endorsedOnly?: boolean; creatorFilter?: string },
  ): Promise<{ items: ToolboxItem[]; nextPageCursor: string | null; totalResults: number | null } | null> {
    const parseSearchPayload = (
      json: any,
    ): { items: ToolboxItem[]; nextPageCursor: string | null; totalResults: number | null } | null => {
      const rows = Array.isArray(json)
        ? json
        : Array.isArray(json?.data)
          ? json.data
          : Array.isArray(json?.creatorStoreAssets)
            ? json.creatorStoreAssets
            : null;
      if (!rows) return null;
      if (rows.length === 0) {
        return { items: [], nextPageCursor: null, totalResults: 0 };
      }
      const normalized = rows
        .filter((r: any) => {
          const rawTypeId = Number(r?.assetTypeId ?? r?.asset?.assetTypeId ?? r?.asset?.typeId ?? 0);
          if (!rawTypeId) return cat === 'models';
          if (cat === 'accessories') return isAccessoryAssetTypeId(rawTypeId);
          return rawTypeId === CATEGORY_ASSET_TYPE_ID[cat];
        })
        .map((r: any) => normalizeToolboxRow(r, cat))
        .filter((r: ToolboxItem) => r.assetId > 0);
      const rawCursor =
        typeof json?.nextPageCursor === 'string' && json.nextPageCursor.trim().length > 0
          ? json.nextPageCursor.trim()
          : typeof json?.nextPageToken === 'string' && json.nextPageToken.trim().length > 0
            ? json.nextPageToken.trim()
            : null;
      const rawTotal = Number(json?.totalResults);
      const totalResults =
        Number.isFinite(rawTotal) && rawTotal >= normalized.length ? Math.trunc(rawTotal) : null;
      return { items: normalized, nextPageCursor: rawCursor, totalResults };
    };

    try {
      const qs = new URLSearchParams({
        assetTypeId: String(CATEGORY_ASSET_TYPE_ID[cat]),
        keyword: kw,
        sort,
      });
      if (cat === 'accessories') {
        qs.set('assetTypeIds', ACCESSORY_ASSET_TYPE_IDS.join(','));
      }
      if (filter?.verifiedOnly) {
        qs.set('includeOnlyVerifiedCreators', 'true');
      }
      if (filter?.endorsedOnly) {
        qs.set('includeOnlyEndorsed', 'true');
      }
      if (filter?.creatorFilter) {
        qs.set('creatorName', filter.creatorFilter);
      }
      if (cursor) {
        qs.set('cursor', cursor);
        qs.set('pageToken', cursor);
      }
      const resp = await fetch(`${searchEndpoint}?${qs.toString()}`, {
        credentials: 'same-origin',
        signal,
      });
      if (resp.ok) {
        const parsed = parseSearchPayload(await resp.json());
        if (parsed) return parsed;
      }
      // Fallback to `/toolbox-service/v1/marketplace/:assetTypeId` when search endpoint returns non-OK
      if (!signal.aborted && !kw) {
        const mktResp = await fetch(`${marketplaceEndpoint}/${CATEGORY_ASSET_TYPE_ID[cat]}?${qs.toString()}`, {
          credentials: 'same-origin',
          signal,
        });
        if (mktResp.ok) {
          return parseSearchPayload(await mktResp.json());
        }
      }
      return null;
    } catch {
      return null;
    }
  }

  async function loadMoreItems(): Promise<void> {
    if (destroyed || loadingMore || !nextPageCursor || activeTab !== 'marketplace') return;
    const seq = loadSeq;
    const cursor = nextPageCursor;
    const cat = activeCategory;
    const sort = activeSort;
    const kw = searchQuery.trim();
    loadingMore = true;
    loadMoreFailed = false;
    const existingMoreBtn = scrollEl.querySelector<HTMLButtonElement>('[data-tb-load-more]');
    if (existingMoreBtn) {
      existingMoreBtn.disabled = true;
      existingMoreBtn.textContent = 'Loading...';
    } else {
      renderItems();
    }
    if (loadMoreAbort) {
      loadMoreAbort.abort();
      loadMoreAbort = null;
    }
    const ac = new AbortController();
    loadMoreAbort = ac;
    const timeoutId = win.setTimeout(() => ac.abort(), 5000);
    try {
      const page = await fetchLiveSearch(cat, kw, sort, ac.signal, cursor, {
        verifiedOnly,
        endorsedOnly,
        creatorFilter,
      });
      if (destroyed || seq !== loadSeq) return;
      if (page === null) {
        loadMoreFailed = true;
      } else if (page.items.length > 0) {
        const filteredRows = filterItems(page.items, '', {
          verifiedOnly,
          endorsedOnly,
          creatorFilter,
        });
        const seen = new Set(items.map((it) => it.assetId));
        const nextItems = [...items];
        for (const row of filteredRows) {
          if (!seen.has(row.assetId)) {
            seen.add(row.assetId);
            nextItems.push(row);
          }
        }
        items = nextItems;
        nextPageCursor = page.nextPageCursor;
        if (page.totalResults !== null) {
          liveTotalResults = Math.max(page.totalResults, nextItems.length);
        }
        source = 'live';
      } else {
        nextPageCursor = null;
      }
    } finally {
      win.clearTimeout(timeoutId);
      if (loadMoreAbort === ac) loadMoreAbort = null;
      if (seq === loadSeq) {
        loadingMore = false;
        const prevScrollTop = scrollEl.scrollTop;
        renderItems();
        scrollEl.scrollTop = prevScrollTop;
        emitChange();
      }
    }
  }

  async function loadTabItems(): Promise<void> {
    if (destroyed) return;
    stopAudioPreview();

    if (debounceTimer !== null) {
      win.clearTimeout(debounceTimer);
      debounceTimer = null;
    }
    if (liveAbort) {
      liveAbort.abort();
      liveAbort = null;
    }
    if (loadMoreAbort) {
      loadMoreAbort.abort();
      loadMoreAbort = null;
    }

    const seq = ++loadSeq;
    nextPageCursor = null;
    liveTotalResults = null;
    loadingMore = false;
    loadMoreFailed = false;
    scrollEl.scrollTop = 0;
    const tab = activeTab;
    const cat = activeCategory;
    const sort = activeSort;
    const kw = searchQuery.trim();

    if (tab === 'recent') {
      loading = false;
      recentItems = readStoredItems(TOOLBOX_RECENT_KEY);
      items = filterItems(recentItems, kw, { verifiedOnly, endorsedOnly, creatorFilter });
      source = 'recent';
      renderItems();
      emitChange();

      // Best-effort hydrate additional server-side recent insertions
      const ac = new AbortController();
      liveAbort = ac;
      const timeoutId = win.setTimeout(() => ac.abort(), 3000);
      try {
        const rqs = new URLSearchParams({ keyword: kw });
        if (creatorFilter) rqs.set('creatorName', creatorFilter);
        if (verifiedOnly) rqs.set('includeOnlyVerifiedCreators', 'true');
        if (endorsedOnly) rqs.set('includeOnlyEndorsed', 'true');
        const resp = await fetch(
          `${recentEndpoint}/${activeUserId}/${CATEGORY_ASSET_TYPE_ID[cat]}?${rqs.toString()}`,
          { credentials: 'same-origin', signal: ac.signal },
        );
        if (destroyed || seq !== loadSeq) return;
        if (resp.ok) {
          const json = await resp.json();
          const rows = Array.isArray(json)
            ? json
            : Array.isArray(json?.data)
              ? json.data
              : Array.isArray(json?.creatorStoreAssets)
                ? json.creatorStoreAssets
                : [];
          const liveRecent = rows
            .map((r: any) => normalizeToolboxRow(r, cat, true))
            .filter((r: ToolboxItem) => r.assetId > 0);
          if (liveRecent.length > 0) {
            const seen = new Set(recentItems.map((r) => r.assetId));
            const merged = [...recentItems];
            for (const row of liveRecent) {
              if (!seen.has(row.assetId)) {
                seen.add(row.assetId);
                merged.push(row);
              }
            }
            items = filterItems(merged, kw, { verifiedOnly, endorsedOnly, creatorFilter });
            renderItems();
            emitChange();
          }
        }
      } catch {
        // keep local recent items on network error
      } finally {
        win.clearTimeout(timeoutId);
        if (liveAbort === ac) liveAbort = null;
      }
      return;
    }

    loading = true;
    renderItems();

    // 1. Immediately populate from local dataset so Toolbox is never empty or blocked by network latency
    let localRows = await loadLocalCategoryDataset(cat);
    if (destroyed || seq !== loadSeq) return;

    if (tab === 'inventory' && localRows.length === 0) {
      const featured = await loadFeaturedFallback(cat);
      if (destroyed || seq !== loadSeq) return;
      localRows = featured;
    } else if (tab === 'creations') {
      const userCreations = readStoredItems(TOOLBOX_CREATIONS_KEY).filter((c) =>
        itemMatchesCategory(c, cat),
      );
      const seen = new Set(userCreations.map((c) => c.assetId));
      const merged = [...userCreations];
      for (const r of localRows) {
        if (!seen.has(r.assetId)) {
          seen.add(r.assetId);
          merged.push(r);
        }
      }
      localRows = merged;
    }

    const filterOpts = { verifiedOnly, endorsedOnly, creatorFilter };
    const filteredLocal = sortItems(filterItems(localRows, kw, filterOpts), sort, kw);
    items = filteredLocal;
    source = 'local';
    loading = false;
    renderItems();
    emitChange();

    // 2. For Marketplace, Inventory, or Creations, optionally upgrade results from live endpoints
    if (tab === 'inventory') {
      const ac = new AbortController();
      liveAbort = ac;
      const timeoutId = win.setTimeout(() => ac.abort(), 3500);
      try {
        const iqs = new URLSearchParams({ keyword: kw, sort });
        if (cat === 'accessories') {
          iqs.set('assetTypeIds', ACCESSORY_ASSET_TYPE_IDS.join(','));
        }
        if (verifiedOnly) iqs.set('includeOnlyVerifiedCreators', 'true');
        if (endorsedOnly) iqs.set('includeOnlyEndorsed', 'true');
        if (creatorFilter) iqs.set('creatorName', creatorFilter);
        const resp = await fetch(
          `${inventoryEndpoint}/${activeUserId}/${CATEGORY_ASSET_TYPE_ID[cat]}?${iqs.toString()}`,
          { credentials: 'same-origin', signal: ac.signal },
        );
        if (destroyed || seq !== loadSeq) return;
        if (resp.ok) {
          const json = await resp.json();
          const rows = Array.isArray(json)
            ? json
            : Array.isArray(json?.data)
              ? json.data
              : Array.isArray(json?.creatorStoreAssets)
                ? json.creatorStoreAssets
                : [];
          const liveInv = rows
            .map((r: any) => normalizeToolboxRow(r, cat))
            .filter((r: ToolboxItem) => r.assetId > 0);
          if (liveInv.length > 0) {
            const seen = new Set(liveInv.map((r: ToolboxItem) => r.assetId));
            const merged = [...liveInv];
            for (const r of localRows) {
              if (!seen.has(r.assetId)) {
                seen.add(r.assetId);
                merged.push(r);
              }
            }
            items = sortItems(filterItems(merged, kw, filterOpts), sort, kw);
            source = 'live';
            renderItems();
            emitChange();
          }
        }
      } catch {
        // keep local inventory on network error
      } finally {
        win.clearTimeout(timeoutId);
        if (liveAbort === ac) liveAbort = null;
      }
    } else if (tab === 'creations') {
      const ac = new AbortController();
      liveAbort = ac;
      const timeoutId = win.setTimeout(() => ac.abort(), 3500);
      try {
        const cqs = new URLSearchParams({ keyword: kw, sort });
        if (cat === 'accessories') {
          cqs.set('assetTypeIds', ACCESSORY_ASSET_TYPE_IDS.join(','));
        }
        if (verifiedOnly) {
          cqs.set('includeOnlyVerifiedCreators', 'true');
        }
        if (endorsedOnly) {
          cqs.set('includeOnlyEndorsed', 'true');
        }
        if (creatorFilter) {
          cqs.set('creatorName', creatorFilter);
        }
        const resp = await fetch(`${creationsEndpoint}/${CATEGORY_ASSET_TYPE_ID[cat]}?${cqs.toString()}`, {
          credentials: 'same-origin',
          signal: ac.signal,
        });
        if (destroyed || seq !== loadSeq) return;
        if (resp.ok) {
          const json = await resp.json();
          const rows = Array.isArray(json)
            ? json
            : Array.isArray(json?.data)
              ? json.data
              : Array.isArray(json?.creatorStoreAssets)
                ? json.creatorStoreAssets
                : [];
          const liveCreations = rows
            .map((r: any) => normalizeToolboxRow(r, cat))
            .filter((r: ToolboxItem) => r.assetId > 0);
          if (liveCreations.length > 0) {
            const seen = new Set(liveCreations.map((r: ToolboxItem) => r.assetId));
            const merged = [...liveCreations];
            for (const r of localRows) {
              if (!seen.has(r.assetId)) {
                seen.add(r.assetId);
                merged.push(r);
              }
            }
            items = sortItems(filterItems(merged, kw, filterOpts), sort, kw);
            source = 'live';
            renderItems();
            emitChange();
          }
        }
      } catch {
        // keep local creations on network error
      } finally {
        win.clearTimeout(timeoutId);
        if (liveAbort === ac) liveAbort = null;
      }
    } else if (tab === 'marketplace') {
      const ac = new AbortController();
      liveAbort = ac;
      const timeoutId = win.setTimeout(() => ac.abort(), 3500);
      try {
        const livePage = await fetchLiveSearch(cat, kw, sort, ac.signal, null, filterOpts);
        if (destroyed || seq !== loadSeq) return;
        if (livePage && livePage.items.length > 0) {
          const liveRows = filterItems(livePage.items, '', filterOpts);
          nextPageCursor = livePage.nextPageCursor;
          if (cat === 'models' && !kw && sort === 'relevance' && !verifiedOnly && !endorsedOnly && !creatorFilter) {
            const verifiedLocal = filteredLocal.filter((it) => VERIFIED_PUBLIC_MODEL_IDS.has(it.assetId));
            const seen = new Set(verifiedLocal.map((it) => it.assetId));
            const merged = [...verifiedLocal];
            for (const row of liveRows) {
              if (!seen.has(row.assetId)) {
                seen.add(row.assetId);
                merged.push(row);
              }
            }
            items = merged;
          } else if (liveRows.length > 0 || verifiedOnly || endorsedOnly || creatorFilter) {
            items = liveRows;
          }
          liveTotalResults =
            livePage.totalResults !== null ? Math.max(livePage.totalResults, items.length) : null;
          source = 'live';
          renderItems();
          emitChange();
        }
      } finally {
        win.clearTimeout(timeoutId);
        if (liveAbort === ac) liveAbort = null;
      }
    }
  }

  // Event listeners
  const onTabClick = (ev: MouseEvent): void => {
    const btn = asElement(ev.target)?.closest<HTMLButtonElement>('[data-tb-tab]');
    if (!btn) return;
    const next = btn.dataset.tbTab as ToolboxTab | undefined;
    if (!next || next === activeTab) return;
    activeTab = next;
    items = [];
    void loadTabItems();
  };

  const onCatChange = (): void => {
    const next = catSelectEl.value as ToolboxCategory;
    if (!CATEGORY_ORDER.includes(next)) return;
    activeCategory = next;
    items = [];
    void loadTabItems();
  };

  const onSortChange = (): void => {
    const next = sortSelectEl.value as ToolboxSort;
    if (!SORT_ORDER.includes(next)) return;
    activeSort = next;
    void loadTabItems();
  };

  const onScroll = (): void => {
    hideHoverPreview();
    closeToolboxContextMenu();
    if (
      activeTab === 'marketplace' &&
      nextPageCursor &&
      !loadingMore &&
      !loadMoreFailed &&
      scrollEl.scrollTop + scrollEl.clientHeight >= scrollEl.scrollHeight - 120
    ) {
      void loadMoreItems();
    }
  };

  function applyItemVote(item: ToolboxItem, desiredVote: boolean): void {
    const nextVote: boolean | null = item.userVote === desiredVote ? null : desiredVote;
    const prevVote = item.userVote ?? null;
    const prevUp = Math.max(0, Number(item.voteUp || 0));
    const prevDown = Math.max(0, Number(item.voteDown || 0));
    // Optimistically update counts so UI responds immediately
    let nextUp = prevUp;
    let nextDown = prevDown;
    if (prevVote === true) nextUp = Math.max(0, nextUp - 1);
    else if (prevVote === false) nextDown = Math.max(0, nextDown - 1);
    if (nextVote === true) nextUp += 1;
    else if (nextVote === false) nextDown += 1;
    item.userVote = nextVote;
    item.voteUp = nextUp;
    item.voteDown = nextDown;
    const prevScroll = scrollEl.scrollTop;
    renderItems();
    scrollEl.scrollTop = prevScroll;

    void voteToolboxAsset(item.assetId, nextVote, { endpoint: votingEndpoint }).then((res) => {
      if (destroyed) return;
      if (res.ok) {
        if (res.voteUp !== undefined) item.voteUp = res.voteUp;
        if (res.voteDown !== undefined) item.voteDown = res.voteDown;
        if (res.userVote !== undefined) item.userVote = res.userVote;
      } else {
        item.userVote = prevVote;
        item.voteUp = prevUp;
        item.voteDown = prevDown;
      }
      const curScroll = scrollEl.scrollTop;
      renderItems();
      scrollEl.scrollTop = curScroll;
    });
  }

  function openItemContextMenu(item: ToolboxItem, cardEl: HTMLElement, clientX: number, clientY: number): void {
    const isAudioItem = (item.category || activeCategory) === 'audio' || item.assetTypeId === 3;
    const isActivelyPlaying = playingAssetId === item.assetId && !(audioEl && audioEl.paused);
    const isPausedHere = playingAssetId === item.assetId && Boolean(audioEl && audioEl.paused);
    const itemEntries: ToolboxCtxEntry[] = [
      {
        id: 'insert',
        label: 'Insert',
        icon: '/studio-icons/ribbon_insertobject_16.png',
        action: () => triggerInsert(item),
      },
    ];
    if (isAudioItem) {
      const audioUnavailable = isToolboxAssetUnavailable(item.assetId);
      itemEntries.push({
        id: 'audio-preview',
        label: isActivelyPlaying
          ? 'Stop Audio Preview'
          : isPausedHere
            ? 'Resume Audio Preview'
            : 'Preview Audio',
        icon: '/studio-icons/shared_audio.png',
        disabled: audioUnavailable,
        action: () => toggleAudioPreview(item.assetId, item.name),
      });
    }
    itemEntries.push(
      {
        id: 'details',
        label: 'View Asset Details',
        icon: '/studio-icons/shared_alert_info@2x.png',
        action: () => showHoverPreview(item, cardEl),
      },
      { id: 'sep-1', label: '', icon: null, separator: true },
      {
        id: 'copy-id',
        label: 'Copy Asset ID',
        icon: '/studio-icons/ribbon_copy_16.png',
        action: () => copyTextToClipboard(String(item.assetId)),
      },
      {
        id: 'copy-uri',
        label: 'Copy Asset URI',
        icon: '/studio-icons/ribbon_copy_16.png',
        action: () => copyTextToClipboard(`rbxassetid://${item.assetId}`),
      },
      { id: 'sep-vote', label: '', icon: null, separator: true },
      {
        id: 'vote-up',
        label: item.userVote === true ? 'Remove Upvote' : 'Upvote Asset',
        icon: null,
        action: () => applyItemVote(item, true),
      },
      {
        id: 'vote-down',
        label: item.userVote === false ? 'Remove Downvote' : 'Downvote Asset',
        icon: null,
        action: () => applyItemVote(item, false),
      },
    );
    if (item.creatorName) {
      const cName = item.creatorName.trim();
      const sameCreator = creatorFilter.toLowerCase() === cName.toLowerCase();
      itemEntries.push({
        id: 'filter-creator',
        label: sameCreator ? `Clear Creator Filter (${cName})` : `Filter by ${cName}`,
        icon: '/studio-icons/ctx_find.png',
        action: () => {
          creatorFilter = sameCreator ? '' : cName;
          void loadTabItems();
        },
      });
    }
    if (activeTab === 'recent') {
      itemEntries.push(
        { id: 'sep-2', label: '', icon: null, separator: true },
        {
          id: 'remove-recent',
          label: 'Remove from Recent',
          icon: '/studio-icons/ctx_clear.png',
          action: () => removeRecent(item.assetId),
        },
      );
    }
    openToolboxContextMenu(clientX, clientY, itemEntries, `${item.name} actions`);
  }

  const onContextMenu = (ev: MouseEvent): void => {
    const target = asElement(ev.target);
    // Let text inputs keep standard editing behavior only if explicitly needed,
    // otherwise prevent native browser menu from ever leaking inside Toolbox.
    ev.preventDefault();
    ev.stopPropagation();

    const cardEl = target?.closest<HTMLElement>('[data-tb-idx]');
    if (cardEl) {
      const assetId = Number(cardEl.dataset.tbAssetId || 0);
      const idx = Number(cardEl.dataset.tbIdx || -1);
      const item =
        (assetId > 0 ? items.find((it) => it.assetId === assetId) : undefined) ||
        (idx >= 0 ? items[idx] : undefined);
      if (item) {
        openItemContextMenu(item, cardEl, ev.clientX, ev.clientY);
        return;
      }
    }

    const bgEntries: ToolboxCtxEntry[] = [
      {
        id: 'refresh',
        label: 'Refresh',
        icon: '/studio-icons/ctx_refresh.png',
        shortcut: 'F5',
        action: () => void loadTabItems(),
      },
      { id: 'sep-1', label: '', icon: null, separator: true },
      {
        id: 'clear-search',
        label: 'Clear Search',
        icon: '/studio-icons/ctx_clear.png',
        disabled: searchQuery.length === 0,
        action: () => onClearClick(),
      },
      {
        id: 'reset-filters',
        label: 'Reset All Filters',
        icon: '/studio-icons/ctx_clear.png',
        disabled: searchQuery.length === 0 && !verifiedOnly && !endorsedOnly && creatorFilter.length === 0,
        action: () => {
          searchQuery = '';
          searchInputEl.value = '';
          clearBtnEl.hidden = true;
          verifiedOnly = false;
          endorsedOnly = false;
          creatorFilter = '';
          void loadTabItems();
        },
      },
      {
        id: 'focus-search',
        label: 'Focus Search',
        icon: '/studio-icons/ctx_find.png',
        action: () => searchInputEl.focus(),
      },
    ];
    if (activeTab === 'recent') {
      bgEntries.push(
        { id: 'sep-2', label: '', icon: null, separator: true },
        {
          id: 'clear-recent',
          label: 'Clear Recent History',
          icon: '/studio-icons/ctx_clear.png',
          disabled: recentItems.length === 0,
          action: () => clearRecent(),
        },
      );
    }
    openToolboxContextMenu(ev.clientX, ev.clientY, bgEntries, 'Toolbox actions');
  };

  const onSearchInput = (): void => {
    searchQuery = searchInputEl.value;
    clearBtnEl.hidden = searchQuery.length === 0;
    if (activeTab === 'recent') {
      items = filterItems(recentItems, searchQuery, { verifiedOnly, endorsedOnly, creatorFilter });
      renderItems();
      emitChange();
      return;
    }
    if (debounceTimer !== null) win.clearTimeout(debounceTimer);
    debounceTimer = win.setTimeout(() => {
      debounceTimer = null;
      void loadTabItems();
    }, 150);
  };

  const onClearClick = (): void => {
    searchQuery = '';
    searchInputEl.value = '';
    clearBtnEl.hidden = true;
    searchInputEl.focus();
    if (debounceTimer !== null) {
      win.clearTimeout(debounceTimer);
      debounceTimer = null;
    }
    void loadTabItems();
  };

  const onThumbError = (ev: Event): void => {
    const target = ev.target;
    if (!isImgElement(target)) return;
    if (target.hasAttribute('data-tb-hide-on-error')) {
      const endorsedParent = target.closest<HTMLElement>('[data-tb-endorsed]');
      if (endorsedParent) {
        endorsedParent.hidden = true;
      } else {
        target.hidden = true;
      }
      return;
    }
    if (!target.hasAttribute('data-tb-fallback')) return;
    applyThumbFallback(target, fallbackIconForCategory(activeCategory));
  };

  const themeObserver =
    typeof MutationObserver !== 'undefined' && doc.documentElement
      ? new MutationObserver(() => {
          if (destroyed) return;
          const nextUri = inlineFallbackDataUri(currentToolboxTheme(doc));
          scrollEl.querySelectorAll<HTMLImageElement>('img[data-tb-fallback]').forEach((imgEl) => {
            if (imgEl.dataset.tbFallbackKind === 'inline') {
              imgEl.src = nextUri;
            } else if (imgEl.complete && imgEl.naturalWidth === 0) {
              applyThumbFallback(imgEl, fallbackIconForCategory(activeCategory));
            }
          });
        })
      : null;
  if (doc.documentElement) {
    themeObserver?.observe(doc.documentElement, {
      attributes: true,
      attributeFilter: ['data-studio-theme'],
    });
  }

  const onTabKeyDown = (ev: KeyboardEvent): void => {
    if (
      !ev.key ||
      (ev.key !== 'ArrowLeft' &&
        ev.key !== 'ArrowRight' &&
        ev.key !== 'Home' &&
        ev.key !== 'End')
    ) {
      return;
    }
    const tabs = Array.from(tabBarEl.querySelectorAll<HTMLButtonElement>('[data-tb-tab]'));
    if (tabs.length === 0) return;
    const curIdx = tabs.findIndex((b) => b === doc.activeElement || b.dataset.tbTab === activeTab);
    let nextIdx = curIdx >= 0 ? curIdx : 0;
    if (ev.key === 'ArrowRight') nextIdx = (nextIdx + 1) % tabs.length;
    else if (ev.key === 'ArrowLeft') nextIdx = (nextIdx - 1 + tabs.length) % tabs.length;
    else if (ev.key === 'Home') nextIdx = 0;
    else if (ev.key === 'End') nextIdx = tabs.length - 1;
    ev.preventDefault();
    const nextBtn = tabs[nextIdx];
    const nextTab = nextBtn?.dataset.tbTab as ToolboxTab | undefined;
    nextBtn?.focus();
    if (nextTab && nextTab !== activeTab) {
      activeTab = nextTab;
      items = [];
      void loadTabItems();
    }
  };

  const onSearchKeyDown = (ev: KeyboardEvent): void => {
    if (!ev.key || ev.isComposing || ev.keyCode === 229) return;
    if (ev.key === 'Escape' && searchQuery.length > 0) {
      ev.preventDefault();
      ev.stopPropagation();
      onClearClick();
      return;
    }
    if (ev.key === 'ArrowDown') {
      const firstItem = scrollEl.querySelector<HTMLElement>('[data-tb-idx]');
      if (firstItem) {
        ev.preventDefault();
        firstItem.focus();
      }
      return;
    }
    if (ev.key === 'Enter') {
      ev.preventDefault();
      if (debounceTimer !== null) {
        win.clearTimeout(debounceTimer);
        debounceTimer = null;
      }
      searchQuery = searchInputEl.value;
      clearBtnEl.hidden = searchQuery.length === 0;
      void loadTabItems();
    }
  };

  const onRootKeyDown = (ev: KeyboardEvent): void => {
    if (!ev.key) return;
    if (ev.key === 'F5' && !ev.ctrlKey && !ev.metaKey && !ev.altKey && !ev.shiftKey) {
      ev.preventDefault();
      ev.stopPropagation();
      void loadTabItems();
      return;
    }
    if ((ev.ctrlKey || ev.metaKey) && !ev.altKey && !ev.shiftKey && ev.key.toLowerCase() === 'f') {
      ev.preventDefault();
      ev.stopPropagation();
      searchInputEl.focus();
      searchInputEl.select();
    }
  };

  const onScrollKeyDown = (ev: KeyboardEvent): void => {
    if (!ev.key) return;
    const target = asElement(ev.target);
    const activeEl = target?.closest<HTMLElement>('[data-tb-idx]');
    if (!activeEl || target !== activeEl) return;

    if (ev.key === 'ContextMenu' || (ev.key === 'F10' && ev.shiftKey)) {
      const assetId = Number(activeEl.dataset.tbAssetId || 0);
      const idx = Number(activeEl.dataset.tbIdx || -1);
      const item =
        (assetId > 0 ? items.find((it) => it.assetId === assetId) : undefined) ||
        (idx >= 0 ? items[idx] : undefined);
      if (item) {
        ev.preventDefault();
        ev.stopPropagation();
        const rect = activeEl.getBoundingClientRect();
        openItemContextMenu(
          item,
          activeEl,
          Math.round(rect.left + Math.min(rect.width * 0.5, 48)),
          Math.round(rect.top + Math.min(rect.height * 0.5, 24)),
        );
      }
      return;
    }

    if (
      ev.key !== 'ArrowRight' &&
      ev.key !== 'ArrowLeft' &&
      ev.key !== 'ArrowDown' &&
      ev.key !== 'ArrowUp' &&
      ev.key !== 'Home' &&
      ev.key !== 'End'
    ) {
      return;
    }
    const cards = Array.from(scrollEl.querySelectorAll<HTMLElement>('[data-tb-idx]'));
    const curIdx = cards.indexOf(activeEl);
    if (curIdx < 0 || cards.length <= 1) return;

    const isList = activeEl.classList.contains('st-tb-audio-row');
    let cols = 1;
    if (!isList && cards.length > 1) {
      const top0 = cards[0].offsetTop;
      cols = 1;
      while (cols < cards.length && Math.abs(cards[cols].offsetTop - top0) <= 4) {
        cols++;
      }
    }

    let nextIdx = curIdx;
    if (ev.key === 'ArrowRight') nextIdx = Math.min(cards.length - 1, curIdx + 1);
    else if (ev.key === 'ArrowLeft') nextIdx = Math.max(0, curIdx - 1);
    else if (ev.key === 'ArrowDown') nextIdx = Math.min(cards.length - 1, curIdx + cols);
    else if (ev.key === 'ArrowUp') nextIdx = Math.max(0, curIdx - cols);
    else if (ev.key === 'Home') nextIdx = 0;
    else if (ev.key === 'End') nextIdx = cards.length - 1;

    if (nextIdx !== curIdx) {
      ev.preventDefault();
      cards[nextIdx]?.focus();
    }
  };

  const onHoverDismissKeyDown = (ev: KeyboardEvent): void => {
    if (ev.key === 'Escape') hideHoverPreview();
  };

  const onStorageSync = (ev: StorageEvent): void => {
    if (destroyed) return;
    if (ev.key === TOOLBOX_RECENT_KEY) {
      recentItems = readStoredItems(TOOLBOX_RECENT_KEY);
      if (activeTab === 'recent') {
        items = filterItems(recentItems, searchQuery, { verifiedOnly, endorsedOnly, creatorFilter });
        source = 'recent';
        renderItems();
        emitChange();
      }
    } else if (ev.key === TOOLBOX_CREATIONS_KEY && activeTab === 'creations') {
      void loadTabItems();
    } else if (ev.key === TOOLBOX_AUDIO_VOL_KEY) {
      audioVolume = readStoredAudioVolume();
      if (audioEl) audioEl.volume = audioVolume;
      syncAudioBarUi();
    }
  };

  const onVerifiedToggleClick = (): void => {
    verifiedOnly = !verifiedOnly;
    void loadTabItems();
  };

  const onEndorsedToggleClick = (): void => {
    endorsedOnly = !endorsedOnly;
    void loadTabItems();
  };

  const onCreatorChipClick = (): void => {
    if (!creatorFilter) return;
    creatorFilter = '';
    void loadTabItems();
  };

  const onAudioScrubStart = (): void => {
    audioScrubbing = true;
  };

  const onAudioScrubEnd = (): void => {
    audioScrubbing = false;
  };

  const onAudioScrubInput = (): void => {
    if (!audioEl || !Number.isFinite(audioEl.duration) || audioEl.duration <= 0) return;
    const ratio = Math.max(0, Math.min(1, Number(audioScrubEl.value) / 1000));
    audioEl.currentTime = ratio * audioEl.duration;
    audioBarTimeEl.textContent = `${formatPlaybackClock(audioEl.currentTime)} / ${formatPlaybackClock(audioEl.duration)}`;
  };

  const onAudioVolInput = (): void => {
    const nextVol = Math.max(0, Math.min(1, Number(audioVolEl.value) / 100));
    audioVolume = nextVol;
    audioVolEl.title = `Preview volume: ${Math.round(nextVol * 100)}%`;
    if (audioEl) audioEl.volume = nextVol;
  };

  const onAudioVolChange = (): void => {
    writeStoredAudioVolume(audioVolume);
  };

  const onAudioBarToggleClick = (): void => {
    if (!audioEl || playingAssetId === null) return;
    if (audioEl.paused) {
      void audioEl.play().catch(() => {
        stopAudioPreview();
      });
    } else {
      audioEl.pause();
    }
    syncAudioBarUi();
  };

  const onAudioStopClick = (): void => {
    stopAudioPreview();
  };

  const onAudioBarKeyDown = (ev: KeyboardEvent): void => {
    if (ev.key === 'Escape' && playingAssetId !== null) {
      ev.preventDefault();
      ev.stopPropagation();
      stopAudioPreview();
    }
  };

  scrollEl.addEventListener('error', onThumbError, true);
  scrollEl.addEventListener('mouseleave', hideHoverPreview);
  scrollEl.addEventListener('pointerdown', hideHoverPreview);
  scrollEl.addEventListener('mousedown', hideHoverPreview);
  scrollEl.addEventListener('keydown', onScrollKeyDown);
  root.addEventListener('contextmenu', onContextMenu);
  root.addEventListener('mouseleave', hideHoverPreview);
  root.addEventListener('keydown', onRootKeyDown);
  tabBarEl.addEventListener('click', onTabClick);
  tabBarEl.addEventListener('keydown', onTabKeyDown);
  catSelectEl.addEventListener('change', onCatChange);
  sortSelectEl.addEventListener('change', onSortChange);
  verifiedToggleEl.addEventListener('click', onVerifiedToggleClick);
  endorsedToggleEl.addEventListener('click', onEndorsedToggleClick);
  creatorChipEl.addEventListener('click', onCreatorChipClick);
  audioBarToggleEl.addEventListener('click', onAudioBarToggleClick);
  audioScrubEl.addEventListener('pointerdown', onAudioScrubStart);
  audioScrubEl.addEventListener('pointerup', onAudioScrubEnd);
  audioScrubEl.addEventListener('pointercancel', onAudioScrubEnd);
  audioScrubEl.addEventListener('change', onAudioScrubEnd);
  audioScrubEl.addEventListener('input', onAudioScrubInput);
  audioVolEl.addEventListener('input', onAudioVolInput);
  audioVolEl.addEventListener('change', onAudioVolChange);
  audioStopEl.addEventListener('click', onAudioStopClick);
  audioBarEl.addEventListener('keydown', onAudioBarKeyDown);
  scrollEl.addEventListener('scroll', onScroll, { passive: true });
  searchInputEl.addEventListener('input', onSearchInput);
  searchInputEl.addEventListener('keydown', onSearchKeyDown);
  clearBtnEl.addEventListener('click', onClearClick);
  win.addEventListener('pointerdown', hideHoverPreview, true);
  win.addEventListener('mousedown', hideHoverPreview, true);
  win.addEventListener('keydown', onHoverDismissKeyDown, true);
  win.addEventListener('blur', hideHoverPreview);
  win.addEventListener('resize', hideHoverPreview);
  win.addEventListener('storage', onStorageSync);

  // Auto-load immediately on mount so Toolbox is populated right away
  void loadTabItems();

  return {
    refresh: () => loadTabItems(),
    recordRecent,
    setTab(tab: ToolboxTab) {
      if (destroyed || tab === activeTab) return;
      activeTab = tab;
      items = [];
      void loadTabItems();
    },
    setCategory(cat: ToolboxCategory) {
      if (destroyed || !CATEGORY_ORDER.includes(cat) || cat === activeCategory) return;
      activeCategory = cat;
      items = [];
      void loadTabItems();
    },
    setSort(sort: ToolboxSort) {
      if (destroyed || !SORT_ORDER.includes(sort) || sort === activeSort) return;
      activeSort = sort;
      void loadTabItems();
    },
    setQuery(query: string) {
      if (destroyed) return;
      searchQuery = query;
      searchInputEl.value = query;
      clearBtnEl.hidden = query.length === 0;
      void loadTabItems();
    },
    setVerifiedOnly(enabled: boolean) {
      if (destroyed || verifiedOnly === Boolean(enabled)) return;
      verifiedOnly = Boolean(enabled);
      void loadTabItems();
    },
    setEndorsedOnly(enabled: boolean) {
      if (destroyed || endorsedOnly === Boolean(enabled)) return;
      endorsedOnly = Boolean(enabled);
      void loadTabItems();
    },
    setCreatorFilter(name: string) {
      if (destroyed) return;
      const clean = String(name || '').trim();
      if (creatorFilter === clean) return;
      creatorFilter = clean;
      void loadTabItems();
    },
    focusSearch() {
      if (destroyed) return;
      searchInputEl.focus();
    },
    getState(): StudioToolboxState {
      return {
        tab: activeTab,
        category: activeCategory,
        sort: activeSort,
        query: searchQuery,
        verifiedOnly,
        endorsedOnly,
        creatorFilter,
        itemCount: items.length,
        source,
      };
    },
    destroy() {
      destroyed = true;
      stopAudioPreview();
      hideHoverPreview();
      closeToolboxContextMenu();
      if (hoverPreviewEl) {
        hoverPreviewEl.remove();
        hoverPreviewEl = null;
      }
      if (activeGhostEl) {
        activeGhostEl.remove();
        activeGhostEl = null;
      }
      if (cleanupActivePointerDrag) {
        cleanupActivePointerDrag();
        cleanupActivePointerDrag = null;
      }
      if (debounceTimer !== null) win.clearTimeout(debounceTimer);
      if (liveAbort) liveAbort.abort();
      if (loadMoreAbort) loadMoreAbort.abort();
      themeObserver?.disconnect();
      scrollEl.removeEventListener('error', onThumbError, true);
      scrollEl.removeEventListener('mouseleave', hideHoverPreview);
      scrollEl.removeEventListener('pointerdown', hideHoverPreview);
      scrollEl.removeEventListener('mousedown', hideHoverPreview);
      scrollEl.removeEventListener('keydown', onScrollKeyDown);
      root.removeEventListener('contextmenu', onContextMenu);
      root.removeEventListener('mouseleave', hideHoverPreview);
      root.removeEventListener('keydown', onRootKeyDown);
      tabBarEl.removeEventListener('click', onTabClick);
      tabBarEl.removeEventListener('keydown', onTabKeyDown);
      catSelectEl.removeEventListener('change', onCatChange);
      sortSelectEl.removeEventListener('change', onSortChange);
      verifiedToggleEl.removeEventListener('click', onVerifiedToggleClick);
      endorsedToggleEl.removeEventListener('click', onEndorsedToggleClick);
      creatorChipEl.removeEventListener('click', onCreatorChipClick);
      audioBarToggleEl.removeEventListener('click', onAudioBarToggleClick);
      audioScrubEl.removeEventListener('pointerdown', onAudioScrubStart);
      audioScrubEl.removeEventListener('pointerup', onAudioScrubEnd);
      audioScrubEl.removeEventListener('pointercancel', onAudioScrubEnd);
      audioScrubEl.removeEventListener('change', onAudioScrubEnd);
      audioScrubEl.removeEventListener('input', onAudioScrubInput);
      audioVolEl.removeEventListener('input', onAudioVolInput);
      audioVolEl.removeEventListener('change', onAudioVolChange);
      audioStopEl.removeEventListener('click', onAudioStopClick);
      audioBarEl.removeEventListener('keydown', onAudioBarKeyDown);
      scrollEl.removeEventListener('scroll', onScroll);
      searchInputEl.removeEventListener('input', onSearchInput);
      searchInputEl.removeEventListener('keydown', onSearchKeyDown);
      clearBtnEl.removeEventListener('click', onClearClick);
      win.removeEventListener('pointerdown', hideHoverPreview, true);
      win.removeEventListener('mousedown', hideHoverPreview, true);
      win.removeEventListener('keydown', onHoverDismissKeyDown, true);
      win.removeEventListener('blur', hideHoverPreview);
      win.removeEventListener('resize', hideHoverPreview);
      win.removeEventListener('storage', onStorageSync);
      root.remove();
    },
  };
}
