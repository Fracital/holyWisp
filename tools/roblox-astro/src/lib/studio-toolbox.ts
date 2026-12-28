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
  thumbnailUrl?: string;
  category?: ToolboxCategory;
}

export interface StudioToolboxState {
  tab: ToolboxTab;
  category: ToolboxCategory;
  sort: ToolboxSort;
  query: string;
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
  /** Focus the search input. */
  focusSearch(): void;
  /** Read current state snapshot. */
  getState(): StudioToolboxState;
  /** Tear down DOM, audio preview, timers, and listeners. */
  destroy(): void;
}

const TOOLBOX_RECENT_KEY = 'rbx-studio-toolbox-recent';
const TOOLBOX_CREATIONS_KEY = 'rbx-studio-toolbox-creations';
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
.st-tb-root .st-tb-sort-label[hidden] {
  display: none;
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

.st-tb-root .st-tb-card:hover,
.st-tb-root .st-tb-card:focus-visible {
  background: var(--tb-surface);
  border-color: var(--tb-accent-hover);
  box-shadow: 0 0 0 1px var(--tb-accent), 0 4px 12px rgba(0, 0, 0, 0.1);
}

html[data-studio-theme="dark"] .st-tb-root .st-tb-card:hover,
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

.st-tb-root .st-tb-audio-row:hover {
  border-color: var(--tb-accent);
  background: var(--tb-surface);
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

.st-tb-root .st-tb-audio-play:hover,
.st-tb-root .st-tb-audio-play.is-playing {
  background: var(--tb-accent);
  border-color: var(--tb-accent);
  color: #FFFFFF;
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

.st-tb-root .st-tb-empty {
  padding: 28px 16px;
  text-align: center;
  font-size: 11.5px;
  color: var(--tb-muted);
  line-height: 1.45;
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

function ensureScopedStyles(): void {
  if (typeof document === 'undefined') return;
  if (document.getElementById(SCOPED_STYLE_ID)) return;
  const style = document.createElement('style');
  style.id = SCOPED_STYLE_ID;
  style.textContent = SCOPED_CSS;
  document.head.appendChild(style);
}

function escapeHtml(s: string): string {
  return String(s || '')
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&#39;');
}

export function rewriteToolboxThumbUrl(raw: string | undefined): string {
  const s = String(raw || '').trim();
  if (!s) return '';
  if (s.startsWith('/') && !s.startsWith('//')) return s;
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
        /^\/(?:v1\/)?asset\/?$/i.test(u.pathname))
    ) {
      const id = u.searchParams.get('id');
      const hash = u.searchParams.get('hash');
      if (id && /^\d+$/.test(id)) return `/v1/asset/?id=${encodeURIComponent(id)}`;
      if (hash && /^[0-9a-f]{32}$/i.test(hash)) return `/v1/asset/?hash=${encodeURIComponent(hash.toLowerCase())}`;
      return `/v1/asset/${u.search}`;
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
  if (rbxId) {
    return { key: `id:${rbxId[1]}`, url: `/v1/asset/?id=${encodeURIComponent(rbxId[1])}`, displayId: rbxId[1] };
  }
  try {
    const u = new URL(raw, 'https://roblox.int.eli.gift');
    const id = u.searchParams.get('id');
    const hash = u.searchParams.get('hash');
    if (id && DIGITS_RE.test(id) && Number(id) > 0) {
      return { key: `id:${id}`, url: `/v1/asset/?id=${encodeURIComponent(id)}`, displayId: id };
    }
    if (hash && HEX32_RE.test(hash)) {
      const h = hash.toLowerCase();
      return { key: `hash:${h}`, url: `/v1/asset/?hash=${encodeURIComponent(h)}`, displayId: h };
    }
    const pathId = u.pathname.match(/^\/v[12]\/assets?\/(\d+)(?:\/|$)/i);
    if (pathId) {
      return {
        key: `id:${pathId[1]}`,
        url: `/v1/asset/?id=${encodeURIComponent(pathId[1])}`,
        displayId: pathId[1],
      };
    }
    const pathHash = u.pathname.match(/^\/v[12]\/assets?\/by-hash\/([0-9a-f]{32})(?:\/|$)/i);
    if (pathHash) {
      const h = pathHash[1].toLowerCase();
      return { key: `hash:${h}`, url: `/v1/asset/?hash=${encodeURIComponent(h)}`, displayId: h };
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
const assetBytesCache = new Map<string, Uint8Array>();
const assetInFlight = new Map<string, Promise<ToolboxAssetFetchResult>>();
const assetNegativeCache = new Map<string, { status: number; error: string }>();
const assetLoggedFailureKeys = new Set<string>();
const failedThumbUrls = new Set<string>();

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
    try {
      const resp = await fetch(info.url, {
        credentials: 'same-origin',
        referrerPolicy: 'strict-origin-when-cross-origin',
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
      assetBytesCache.set(info.key, bytes);
      return {
        ok: true,
        status: resp.status,
        bytes,
        cached: false,
        shouldLogFailure: false,
      };
    } catch (err) {
      const error = err instanceof Error ? err.message : String(err);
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
      assetInFlight.delete(info.key);
    }
  })();

  assetInFlight.set(info.key, promise);
  return promise;
}

/** Reset session asset & thumbnail caches (intended for tests). */
export function clearToolboxAssetCaches(): void {
  assetBytesCache.clear();
  assetInFlight.clear();
  assetNegativeCache.clear();
  assetLoggedFailureKeys.clear();
  failedThumbUrls.clear();
}

function currentToolboxTheme(): 'light' | 'dark' {
  if (typeof document !== 'undefined' && document.documentElement.dataset.studioTheme === 'dark') {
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
  const dataUri = inlineFallbackDataUri(currentToolboxTheme());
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

function normalizeToolboxRow(r: any, cat: ToolboxCategory): ToolboxItem {
  const assetId = Number(r?.assetId ?? r?.id ?? r?.asset?.id ?? 0);
  const assetTypeId = Number(r?.assetTypeId ?? r?.asset?.typeId ?? CATEGORY_ASSET_TYPE_ID[cat]);
  return {
    assetId,
    assetTypeId,
    assetType: String(r?.assetType ?? r?.asset?.typeName ?? ''),
    name: String(r?.name ?? r?.asset?.name ?? 'Untitled'),
    description: String(r?.description ?? r?.asset?.description ?? ''),
    creatorId: Number(r?.creatorId ?? r?.creator?.id ?? 0) || undefined,
    creatorName: String(r?.creatorName ?? r?.creator?.name ?? 'Roblox'),
    creatorType: String(r?.creatorType ?? r?.creator?.type ?? 'User'),
    creatorVerified: Boolean(
      r?.creatorVerified ?? r?.creatorHasVerifiedBadge ?? r?.creator?.hasVerifiedBadge,
    ),
    isEndorsed: Boolean(r?.isEndorsed ?? r?.asset?.isEndorsed),
    voteUp: Number(r?.voteUp ?? r?.voting?.upVotes ?? 0),
    voteDown: Number(r?.voteDown ?? r?.voting?.downVotes ?? 0),
    thumbnailUrl: rewriteToolboxThumbUrl(r?.thumbnailUrl ?? r?.thumbUrl),
    category: cat,
  };
}

function readStoredItems(key: string): ToolboxItem[] {
  try {
    const raw = window.localStorage.getItem(key);
    if (!raw) return [];
    const parsed = JSON.parse(raw);
    return Array.isArray(parsed) ? parsed.slice(0, 40) : [];
  } catch {
    return [];
  }
}

function writeStoredItems(key: string, items: ToolboxItem[]): void {
  try {
    window.localStorage.setItem(key, JSON.stringify(items.slice(0, 40)));
  } catch {
    // ignore storage quota errors
  }
}

function formatCompactCount(n: number): string {
  if (n >= 1000000) return `${(n / 1000000).toFixed(1).replace(/\.0$/, '')}M`;
  if (n >= 1000) return `${(n / 1000).toFixed(1).replace(/\.0$/, '')}K`;
  return String(n);
}

function sortItems(list: ToolboxItem[], sort: ToolboxSort): ToolboxItem[] {
  if (sort === 'relevance' || list.length <= 1) return list;
  const copy = list.slice();
  if (sort === 'popular') {
    copy.sort((a, b) => {
      const ta = Math.max(0, Number(a.voteUp || 0)) + Math.max(0, Number(a.voteDown || 0));
      const tb = Math.max(0, Number(b.voteUp || 0)) + Math.max(0, Number(b.voteDown || 0));
      return tb - ta;
    });
  } else if (sort === 'newest') {
    copy.sort((a, b) => Number(b.assetId || 0) - Number(a.assetId || 0));
  } else if (sort === 'votes') {
    copy.sort((a, b) => {
      const ua = Math.max(0, Number(a.voteUp || 0));
      const da = Math.max(0, Number(a.voteDown || 0));
      const ub = Math.max(0, Number(b.voteUp || 0));
      const db = Math.max(0, Number(b.voteDown || 0));
      const pa = ua + da > 0 ? ua / (ua + da) : 0;
      const pb = ub + db > 0 ? ub / (ub + db) : 0;
      if (pb !== pa) return pb - pa;
      return ub - ua;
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

function filterItems(items: ToolboxItem[], query: string): ToolboxItem[] {
  const q = query.trim().toLowerCase();
  if (!q) return items;
  return items.filter(
    (it) =>
      (it.name || '').toLowerCase().includes(q) ||
      (it.description || '').toLowerCase().includes(q) ||
      (it.creatorName || '').toLowerCase().includes(q) ||
      String(it.assetId).includes(q),
  );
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
let featuredFallbackCache: ToolboxItem[] | null = null;

async function loadLocalCategoryDataset(cat: ToolboxCategory): Promise<ToolboxItem[]> {
  const cached = localDatasetCache.get(cat);
  if (cached && cached.length > 0) return cached;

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
}

async function loadFeaturedFallback(cat: ToolboxCategory): Promise<ToolboxItem[]> {
  const matchesCat = (r: ToolboxItem): boolean => {
    if (cat === 'accessories') return isAccessoryAssetTypeId(r.assetTypeId);
    return !r.assetTypeId || r.assetTypeId === CATEGORY_ASSET_TYPE_ID[cat];
  };
  if (featuredFallbackCache && featuredFallbackCache.length > 0) {
    return featuredFallbackCache.filter(matchesCat);
  }
  try {
    const resp = await fetch('/data/marketplace-featured.json');
    if (resp.ok) {
      const json = await resp.json();
      const rows = Array.isArray(json) ? json : Array.isArray(json?.data) ? json.data : [];
      const normalized = rows
        .map((r: any) => normalizeToolboxRow(r, cat))
        .filter((r: ToolboxItem) => r.assetId > 0);
      featuredFallbackCache = normalized;
      return normalized.filter(matchesCat);
    }
  } catch {
    // ignore
  }
  return [];
}

export function mountStudioToolbox(opts: StudioToolboxOptions): StudioToolboxController {
  ensureScopedStyles();

  const searchEndpoint = opts.searchEndpoint || '/toolbox-service/v1/search/items/details';
  let activeTab: ToolboxTab = opts.initialTab || 'marketplace';
  let activeCategory: ToolboxCategory = opts.initialCategory || 'models';
  let activeSort: ToolboxSort =
    opts.initialSort && SORT_ORDER.includes(opts.initialSort) ? opts.initialSort : 'relevance';
  let searchQuery = '';
  let items: ToolboxItem[] = [];
  let source: 'live' | 'local' | 'recent' | '' = '';
  let loading = false;
  let loadingMore = false;
  let nextPageCursor: string | null = null;
  let loadSeq = 0;
  let debounceTimer: number | null = null;
  let liveAbort: AbortController | null = null;
  let recentItems: ToolboxItem[] = readStoredItems(TOOLBOX_RECENT_KEY);
  let destroyed = false;

  // Hover preview state (non-audio cards only; real metadata + thumbnail, no fake 3D)
  let hoverTimer: number | null = null;
  let hoverPreviewEl: HTMLElement | null = null;
  let activeGhostEl: HTMLElement | null = null;
  let activeCtxMenuEl: HTMLElement | null = null;

  function closeToolboxContextMenu(): void {
    if (!activeCtxMenuEl) return;
    window.removeEventListener('pointerdown', onCtxOutside, true);
    window.removeEventListener('keydown', onCtxKeyDown, true);
    window.removeEventListener('resize', closeToolboxContextMenu);
    activeCtxMenuEl.remove();
    activeCtxMenuEl = null;
  }

  function onCtxOutside(pe: PointerEvent): void {
    if (activeCtxMenuEl && !activeCtxMenuEl.contains(pe.target as Node)) {
      closeToolboxContextMenu();
    }
  }

  function onCtxKeyDown(ke: KeyboardEvent): void {
    if (ke.key === 'Escape') {
      ke.preventDefault();
      closeToolboxContextMenu();
    }
  }

  function openToolboxContextMenu(clientX: number, clientY: number, entries: ToolboxCtxEntry[], ariaLabel: string): void {
    closeToolboxContextMenu();
    hideHoverPreview();
    const menu = document.createElement('div');
    menu.className = 'st-ctx-menu';
    menu.setAttribute('role', 'menu');
    menu.setAttribute('aria-label', ariaLabel);
    menu.dataset.tbCtx = '1';

    for (const entry of entries) {
      if (entry.separator) {
        const sep = document.createElement('div');
        sep.className = 'st-ctx-sep';
        sep.setAttribute('role', 'separator');
        menu.appendChild(sep);
        continue;
      }
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'st-ctx-item';
      btn.setAttribute('role', 'menuitem');
      if (entry.disabled) {
        btn.disabled = true;
        btn.setAttribute('aria-disabled', 'true');
      }
      const ico = document.createElement('span');
      ico.className = 'st-ctx-icon';
      if (entry.icon) {
        const img = document.createElement('img');
        img.src = entry.icon;
        img.alt = '';
        img.width = 16;
        img.height = 16;
        img.draggable = false;
        ico.appendChild(img);
      }
      const label = document.createElement('span');
      label.className = 'st-ctx-label';
      label.textContent = entry.label;
      btn.appendChild(ico);
      btn.appendChild(label);
      if (entry.shortcut) {
        const sc = document.createElement('span');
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

    document.body.appendChild(menu);
    activeCtxMenuEl = menu;
    const rect = menu.getBoundingClientRect();
    const maxX = Math.max(4, window.innerWidth - rect.width - 4);
    const maxY = Math.max(4, window.innerHeight - rect.height - 4);
    menu.style.left = `${Math.min(Math.max(4, clientX), maxX)}px`;
    menu.style.top = `${Math.min(Math.max(4, clientY), maxY)}px`;

    window.addEventListener('pointerdown', onCtxOutside, true);
    window.addEventListener('keydown', onCtxKeyDown, true);
    window.addEventListener('resize', closeToolboxContextMenu);
  }

  function hideHoverPreview(): void {
    if (hoverTimer !== null) {
      window.clearTimeout(hoverTimer);
      hoverTimer = null;
    }
    if (hoverPreviewEl) {
      hoverPreviewEl.classList.remove('is-open');
    }
  }

  function ensureHoverPreviewEl(): HTMLElement {
    if (hoverPreviewEl) return hoverPreviewEl;
    const el = document.createElement('div');
    el.className = 'st-tb-hover-preview';
    el.setAttribute('role', 'tooltip');
    el.setAttribute('aria-hidden', 'true');
    document.body.appendChild(el);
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
    const imgWrap = document.createElement('div');
    imgWrap.className = 'st-tb-hover-preview-img-wrap';
    const img = document.createElement('img');
    img.className = isFallback ? 'st-tb-hover-preview-img is-fallback' : 'st-tb-hover-preview-img';
    img.src = imgSrc;
    img.alt = '';
    if (!isFallback && usableThumb) {
      img.addEventListener('error', () => {
        failedThumbUrls.add(usableThumb);
        if (img.src.endsWith(fallbackSrc)) return;
        img.src = fallbackSrc;
        img.classList.add('is-fallback');
      });
    }
    imgWrap.appendChild(img);
    el.appendChild(imgWrap);

    const titleEl = document.createElement('div');
    titleEl.className = 'st-tb-hover-preview-title';
    titleEl.textContent = item.name || 'Untitled';
    el.appendChild(titleEl);

    const metaEl = document.createElement('div');
    metaEl.className = 'st-tb-hover-preview-meta';
    const creatorLabel = item.creatorName || 'Roblox';
    const creatorSpan = document.createElement('span');
    creatorSpan.textContent = creatorLabel;
    metaEl.appendChild(creatorSpan);
    if (item.creatorVerified) {
      const badge = document.createElement('img');
      badge.className = 'st-tb-verified-img';
      badge.src = '/studio-icons/nextgen/toolbox/verified-badge-sm-2x.png';
      badge.alt = 'Verified';
      badge.width = 12;
      badge.height = 12;
      badge.addEventListener('error', () => {
        badge.hidden = true;
      });
      metaEl.appendChild(badge);
    }
    const detailSpan = document.createElement('span');
    detailSpan.textContent = `| ${catLabel} | #${item.assetId}`;
    metaEl.appendChild(detailSpan);
    el.appendChild(metaEl);

    if (desc) {
      const descEl = document.createElement('div');
      descEl.className = 'st-tb-hover-preview-desc';
      descEl.textContent = desc;
      el.appendChild(descEl);
    }

    if (total > 0) {
      const pct = Math.round((up / total) * 100);
      const votesEl = document.createElement('div');
      votesEl.className = 'st-tb-hover-preview-votes';
      votesEl.textContent = `${pct}% positive (${up.toLocaleString()} up, ${down.toLocaleString()} down)`;
      el.appendChild(votesEl);
    }

    const hintEl = document.createElement('div');
    hintEl.className = 'st-tb-hover-preview-hint';
    hintEl.textContent = 'Click or drag into viewport to insert';
    el.appendChild(hintEl);

    el.classList.add('is-open');

    // Position next to the hovered card, clamped cleanly inside the viewport.
    const rect = anchorEl.getBoundingClientRect();
    const pvRect = el.getBoundingClientRect();
    const margin = 8;
    let left = rect.left - pvRect.width - margin;
    if (left < margin) {
      left = rect.right + margin;
    }
    if (left + pvRect.width > window.innerWidth - margin) {
      left = Math.max(margin, window.innerWidth - pvRect.width - margin);
    }
    let top = rect.top;
    if (top + pvRect.height > window.innerHeight - margin) {
      top = Math.max(margin, window.innerHeight - pvRect.height - margin);
    }
    el.style.left = `${Math.round(left)}px`;
    el.style.top = `${Math.round(top)}px`;
  }

  function createDragGhost(item: ToolboxItem, sourceEl: HTMLElement): HTMLElement {
    const ghost = document.createElement('div');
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
    const thumb = document.createElement('img');
    thumb.className =
      existingImg?.classList.contains('is-fallback') || imgSrc === fallbackSrc
        ? 'st-tb-drag-ghost-img is-fallback'
        : 'st-tb-drag-ghost-img';
    thumb.src = imgSrc;
    thumb.alt = '';
    const meta = document.createElement('div');
    meta.className = 'st-tb-drag-ghost-meta';
    const nameEl = document.createElement('div');
    nameEl.className = 'st-tb-drag-ghost-name';
    nameEl.textContent = item.name || 'Untitled';
    const subEl = document.createElement('div');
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
  let audioEl: HTMLAudioElement | null = null;
  let audioObjectUrl: string | null = null;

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
    if (playingAssetId !== null) {
      playingAssetId = null;
      updateAudioButtons();
    }
  }

  function updateAudioButtons(): void {
    root.querySelectorAll<HTMLButtonElement>('[data-tb-audio-play]').forEach((btn) => {
      const id = Number(btn.dataset.tbAudioPlay || 0);
      const isPlaying = id > 0 && id === playingAssetId;
      btn.classList.toggle('is-playing', isPlaying);
      btn.title = isPlaying ? 'Stop preview' : 'Preview audio';
      btn.setAttribute('aria-label', isPlaying ? 'Stop preview' : 'Preview audio');
      const icon = btn.querySelector<HTMLElement>('.st-tb-icon');
      if (icon) {
        const uri = isPlaying ? STUDIO_ICONS.pause : STUDIO_ICONS.play;
        icon.style.webkitMaskImage = `url('${uri}')`;
        icon.style.maskImage = `url('${uri}')`;
      }
    });
  }

  function toggleAudioPreview(assetId: number): void {
    if (playingAssetId === assetId) {
      stopAudioPreview();
      return;
    }
    stopAudioPreview();
    if (isToolboxAssetUnavailable(assetId)) return;
    playingAssetId = assetId;
    updateAudioButtons();
    void fetchToolboxAsset(assetId, { category: 'audio' }).then((res) => {
      if (destroyed || playingAssetId !== assetId) return;
      if (!res.ok || !res.bytes) {
        stopAudioPreview();
        return;
      }
      const blob = new Blob([res.bytes.slice()]);
      const objUrl = URL.createObjectURL(blob);
      audioObjectUrl = objUrl;
      const el = new Audio(objUrl);
      audioEl = el;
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
  const root = document.createElement('div');
  root.className = 'st-tb-root';
  root.innerHTML = `
    <div class="st-tb-tabbar" role="tablist" aria-label="Toolbox Tabs">
      ${TAB_DEFS.map(
        (t) =>
          `<button type="button" class="st-tb-tabbtn${t.id === activeTab ? ' is-active' : ''}" role="tab" aria-selected="${t.id === activeTab ? 'true' : 'false'}" data-tb-tab="${t.id}" title="${escapeHtml(t.label)}" aria-label="${escapeHtml(t.label)}"><span class="st-tb-icon" style="${maskStyle(STUDIO_ICONS[t.iconKey])}"></span><span class="st-tb-tablabel">${escapeHtml(t.label)}</span></button>`,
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
      <div class="st-tb-subheader-left">
        <span data-tb-status>Marketplace</span>
        <span class="st-tb-count" data-tb-count></span>
      </div>
      <div class="st-tb-subheader-right">
        <span class="st-tb-sort-label" data-tb-sort-label>Sort:</span>
        <select class="st-tb-sort" aria-label="Sort Toolbox items">
          ${SORT_ORDER.map(
            (s) => `<option value="${s}"${s === activeSort ? ' selected' : ''}>${escapeHtml(SORT_LABELS[s])}</option>`,
          ).join('')}
        </select>
      </div>
    </div>
    <div class="st-tb-scroll" data-tb-scroll></div>
  `;

  opts.container.innerHTML = '';
  opts.container.appendChild(root);

  const tabBarEl = root.querySelector<HTMLElement>('.st-tb-tabbar')!;
  const catSelectEl = root.querySelector<HTMLSelectElement>('.st-tb-cat')!;
  const searchInputEl = root.querySelector<HTMLInputElement>('.st-tb-search-input')!;
  const clearBtnEl = root.querySelector<HTMLButtonElement>('.st-tb-clear-btn')!;
  const statusEl = root.querySelector<HTMLElement>('[data-tb-status]')!;
  const countEl = root.querySelector<HTMLElement>('[data-tb-count]')!;
  const sortLabelEl = root.querySelector<HTMLElement>('[data-tb-sort-label]')!;
  const sortSelectEl = root.querySelector<HTMLSelectElement>('.st-tb-sort')!;
  const scrollEl = root.querySelector<HTMLElement>('[data-tb-scroll]')!;

  function emitChange(): void {
    opts.onChange?.({
      tab: activeTab,
      category: activeCategory,
      sort: activeSort,
      query: searchQuery,
      itemCount: items.length,
      source,
    });
  }

  function recordRecent(item: ToolboxItem): void {
    const entry: ToolboxItem = { ...item, category: item.category || activeCategory };
    recentItems = [entry, ...recentItems.filter((r) => r.assetId !== entry.assetId)].slice(0, 40);
    writeStoredItems(TOOLBOX_RECENT_KEY, recentItems);
    if (activeTab === 'recent') {
      items = filterItems(recentItems, searchQuery);
      source = 'recent';
      renderItems();
    }
  }

  function triggerInsert(item: ToolboxItem): void {
    const entry: ToolboxItem = { ...item, category: item.category || activeCategory };
    recordRecent(entry);
    void opts.onInsert(entry, 0, 0, 0);
  }

  function updateHeaderUi(): void {
    tabBarEl.querySelectorAll<HTMLButtonElement>('[data-tb-tab]').forEach((btn) => {
      const isAct = btn.dataset.tbTab === activeTab;
      btn.classList.toggle('is-active', isAct);
      btn.setAttribute('aria-selected', isAct ? 'true' : 'false');
    });
    catSelectEl.value = activeCategory;
    sortSelectEl.value = activeSort;
    sortSelectEl.hidden = activeTab === 'recent';
    sortLabelEl.hidden = activeTab === 'recent';
    if (document.activeElement !== searchInputEl) {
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
    countEl.textContent = items.length > 0 ? `${items.length}` : '';

    if (loading && items.length === 0) {
      scrollEl.innerHTML = `<div class="st-tb-empty">Loading ${escapeHtml(CATEGORY_LABELS[activeCategory])}...</div>`;
      return;
    }

    if (items.length === 0) {
      const msg =
        activeTab === 'recent'
          ? 'No recently inserted assets yet. Click or drag any item in Marketplace to insert it.'
          : searchQuery.trim()
            ? `No ${CATEGORY_LABELS[activeCategory].toLowerCase()} matching "${escapeHtml(searchQuery.trim())}".`
            : `Loading ${escapeHtml(CATEGORY_LABELS[activeCategory].toLowerCase())}...`;
      scrollEl.innerHTML = `<div class="st-tb-empty">${msg}</div>`;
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
          const isPlaying = playingAssetId === it.assetId;
          const playUri = isPlaying ? STUDIO_ICONS.pause : STUDIO_ICONS.play;
          return `
            <div class="st-tb-audio-row" draggable="true" data-tb-idx="${idx}" title="${escapeHtml(it.name)} by ${escapeHtml(creator)}">
              <button type="button" class="st-tb-audio-play${isPlaying ? ' is-playing' : ''}" data-tb-audio-play="${it.assetId}" title="${isPlaying ? 'Stop preview' : 'Preview audio'}" aria-label="${isPlaying ? 'Stop preview' : 'Preview audio'}">
                <span class="st-tb-icon" style="${maskStyle(playUri)}"></span>
              </button>
              <div class="st-tb-audio-info">
                <div class="st-tb-audio-name">${escapeHtml(it.name)}</div>
                <div class="st-tb-creator-row">
                  <span class="st-tb-creator-name">${escapeHtml(creator)}${pctLabel}</span>
                  ${it.creatorVerified ? `<img class="st-tb-verified-img" src="/studio-icons/nextgen/toolbox/verified-badge-sm-2x.png" alt="Verified" width="12" height="12" data-tb-hide-on-error="1" />` : ''}
                  ${it.isEndorsed ? `<span class="st-tb-endorsed-inline" data-tb-endorsed="1" title="Endorsed" aria-label="Endorsed"><img src="/studio-icons/nextgen/toolbox/ico_favorite@2x.png" alt="" width="10" height="10" data-tb-hide-on-error="1" /></span>` : ''}
                </div>
              </div>
              <button type="button" class="st-tb-audio-insert" data-tb-audio-insert="${idx}">Insert</button>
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
          return `
            <div class="st-tb-card" role="button" tabindex="0" draggable="${opts.onPointerDrag && !isAudioView ? 'false' : 'true'}" data-tb-idx="${idx}" title="${escapeHtml(it.name)} by ${escapeHtml(creator)} - Click or drag into viewport to insert">
              <div class="st-tb-thumb-wrap">${thumbHtml}${endorsedHtml}</div>
              <div class="st-tb-title">${escapeHtml(it.name)}</div>
              <div class="st-tb-creator-row">
                <span class="st-tb-creator-name">${escapeHtml(creator)}</span>
                ${it.creatorVerified ? `<img class="st-tb-verified-img" src="/studio-icons/nextgen/toolbox/verified-badge-sm-2x.png" alt="Verified" width="12" height="12" data-tb-hide-on-error="1" />` : ''}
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
      const pag = document.createElement('div');
      pag.className = 'st-tb-pagination';
      const moreBtn = document.createElement('button');
      moreBtn.type = 'button';
      moreBtn.className = 'st-tb-load-more';
      moreBtn.dataset.tbLoadMore = '1';
      moreBtn.disabled = loadingMore;
      moreBtn.textContent = loadingMore ? 'Loading...' : 'Load More';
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
          const target = pe.target as HTMLElement | null;
          if (target?.closest('[data-tb-audio-play]')) return;
          pe.preventDefault();
          const startX = pe.clientX;
          const startY = pe.clientY;
          let started = false;
          const clearSuppressLater = () => {
            window.setTimeout(() => {
              suppressClickAfterDrag = false;
            }, 80);
          };
          const onMove = (me: PointerEvent) => {
            if (!started && Math.hypot(me.clientX - startX, me.clientY - startY) >= 5) {
              started = true;
              suppressClickAfterDrag = true;
              hideHoverPreview();
              window.removeEventListener('pointermove', onMove, true);
              window.removeEventListener('pointerup', onUp, true);
              window.removeEventListener('pointercancel', onUp, true);
              // Always clear suppressClickAfterDrag after the drag finishes so later clicks work.
              window.addEventListener('pointerup', clearSuppressLater, { capture: true, once: true });
              window.addEventListener('pointercancel', clearSuppressLater, { capture: true, once: true });
              window.setTimeout(clearSuppressLater, 500);
              opts.onPointerDrag?.({ ...item, category: item.category || activeCategory }, me, el);
            }
          };
          const onUp = () => {
            window.removeEventListener('pointermove', onMove, true);
            window.removeEventListener('pointerup', onUp, true);
            window.removeEventListener('pointercancel', onUp, true);
            if (started) {
              clearSuppressLater();
            }
          };
          window.addEventListener('pointermove', onMove, true);
          window.addEventListener('pointerup', onUp, true);
          window.addEventListener('pointercancel', onUp, true);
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
        de.dataTransfer.effectAllowed = 'copy';
        if (typeof de.dataTransfer.setDragImage === 'function') {
          if (activeGhostEl) {
            activeGhostEl.remove();
            activeGhostEl = null;
          }
          const ghost = createDragGhost(payload, el);
          activeGhostEl = ghost;
          document.body.appendChild(ghost);
          try {
            const gx = Math.round((ghost.offsetWidth || 44) / 2);
            const gy = Math.round((ghost.offsetHeight || 44) / 2);
            de.dataTransfer.setDragImage(ghost, gx, gy);
          } catch {
            // ignore synthetic DragEvent environments that reject setDragImage
          }
          window.setTimeout(() => {
            ghost.remove();
            if (activeGhostEl === ghost) activeGhostEl = null;
          }, 0);
        }
        opts.onDragStart?.(payload, de);
      });

      if (!isAudioView) {
        el.addEventListener('pointerenter', () => {
          if (hoverTimer !== null) window.clearTimeout(hoverTimer);
          hoverTimer = window.setTimeout(() => {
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
        const target = ev.target as HTMLElement | null;
        if (target?.closest('[data-tb-audio-play]')) return;
        triggerInsert(item);
      });

      el.addEventListener('keydown', (ev) => {
        if (ev.key === 'Enter' || ev.key === ' ') {
          ev.preventDefault();
          triggerInsert(item);
        }
      });
    });

    scrollEl.querySelectorAll<HTMLButtonElement>('[data-tb-audio-play]').forEach((btn) => {
      btn.addEventListener('click', (ev) => {
        ev.stopPropagation();
        const id = Number(btn.dataset.tbAudioPlay || 0);
        if (id > 0) toggleAudioPreview(id);
      });
    });
  }

  async function fetchLiveSearch(
    cat: ToolboxCategory,
    kw: string,
    sort: ToolboxSort,
    signal: AbortSignal,
    cursor?: string | null,
  ): Promise<{ items: ToolboxItem[]; nextPageCursor: string | null } | null> {
    try {
      const qs = new URLSearchParams({
        assetTypeId: String(CATEGORY_ASSET_TYPE_ID[cat]),
        keyword: kw,
        sort,
      });
      if (cat === 'accessories') {
        qs.set('assetTypeIds', ACCESSORY_ASSET_TYPE_IDS.join(','));
      }
      if (cursor) {
        qs.set('cursor', cursor);
      }
      const resp = await fetch(`${searchEndpoint}?${qs.toString()}`, {
        credentials: 'same-origin',
        signal,
      });
      if (!resp.ok) return null;
      const json = await resp.json();
      const rows = Array.isArray(json) ? json : Array.isArray(json?.data) ? json.data : null;
      if (!rows || rows.length === 0) return null;
      const normalized = rows
        .filter((r: any) => {
          const rawTypeId = Number(r?.assetTypeId ?? r?.asset?.typeId ?? 0);
          if (!rawTypeId) return cat === 'models';
          if (cat === 'accessories') return isAccessoryAssetTypeId(rawTypeId);
          return rawTypeId === CATEGORY_ASSET_TYPE_ID[cat];
        })
        .map((r: any) => normalizeToolboxRow(r, cat))
        .filter((r: ToolboxItem) => r.assetId > 0);
      const nextCursor =
        typeof json?.nextPageCursor === 'string' && json.nextPageCursor.trim().length > 0
          ? json.nextPageCursor.trim()
          : null;
      return normalized.length > 0 ? { items: normalized, nextPageCursor: nextCursor } : null;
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
    renderItems();
    const ac = new AbortController();
    const timeoutId = window.setTimeout(() => ac.abort(), 5000);
    try {
      const page = await fetchLiveSearch(cat, kw, sort, ac.signal, cursor);
      if (destroyed || seq !== loadSeq) return;
      if (page && page.items.length > 0) {
        const seen = new Set(items.map((it) => it.assetId));
        const nextItems = [...items];
        for (const row of page.items) {
          if (!seen.has(row.assetId)) {
            seen.add(row.assetId);
            nextItems.push(row);
          }
        }
        items = nextItems;
        nextPageCursor = page.nextPageCursor;
        source = 'live';
      } else {
        nextPageCursor = null;
      }
    } finally {
      window.clearTimeout(timeoutId);
      if (seq === loadSeq) {
        loadingMore = false;
        renderItems();
        emitChange();
      }
    }
  }

  async function loadTabItems(): Promise<void> {
    if (destroyed) return;
    stopAudioPreview();

    if (liveAbort) {
      liveAbort.abort();
      liveAbort = null;
    }

    const seq = ++loadSeq;
    nextPageCursor = null;
    loadingMore = false;
    const tab = activeTab;
    const cat = activeCategory;
    const sort = activeSort;
    const kw = searchQuery.trim();

    if (tab === 'recent') {
      loading = false;
      recentItems = readStoredItems(TOOLBOX_RECENT_KEY);
      items = filterItems(recentItems, kw);
      source = 'recent';
      renderItems();
      emitChange();
      return;
    }

    loading = true;
    renderItems();

    // 1. Immediately populate from local dataset so Toolbox is never empty or blocked by network latency
    let localRows = await loadLocalCategoryDataset(cat);
    if (destroyed || seq !== loadSeq) return;

    if (tab === 'inventory') {
      const featured = await loadFeaturedFallback(cat);
      if (destroyed || seq !== loadSeq) return;
      // Show verified/owned category items first, supplemented by featured catalog items if needed
      const base = localRows.length > 0 ? localRows : featured;
      localRows = base;
    } else if (tab === 'creations') {
      const userCreations = readStoredItems(TOOLBOX_CREATIONS_KEY);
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

    const filteredLocal = sortItems(filterItems(localRows, kw), sort);
    items = filteredLocal;
    source = 'local';
    loading = false;
    renderItems();
    emitChange();

    // 2. For Marketplace, optionally upgrade results from live endpoint using integer assetTypeId
    if (tab === 'marketplace') {
      const ac = new AbortController();
      liveAbort = ac;
      const timeoutId = window.setTimeout(() => ac.abort(), 3500);
      try {
        const livePage = await fetchLiveSearch(cat, kw, sort, ac.signal);
        if (destroyed || seq !== loadSeq) return;
        if (livePage && livePage.items.length > 0) {
          const liveRows = livePage.items;
          nextPageCursor = livePage.nextPageCursor;
          if (cat === 'models' && !kw && sort === 'relevance') {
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
          } else {
            items = liveRows;
          }
          source = 'live';
          renderItems();
          emitChange();
        }
      } finally {
        window.clearTimeout(timeoutId);
        if (liveAbort === ac) liveAbort = null;
      }
    }
  }

  // Event listeners
  const onTabClick = (ev: MouseEvent): void => {
    const btn = (ev.target as HTMLElement | null)?.closest<HTMLButtonElement>('[data-tb-tab]');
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
      scrollEl.scrollTop + scrollEl.clientHeight >= scrollEl.scrollHeight - 120
    ) {
      void loadMoreItems();
    }
  };

  const onContextMenu = (ev: MouseEvent): void => {
    const target = ev.target as HTMLElement | null;
    // Let text inputs keep standard editing behavior only if explicitly needed,
    // otherwise prevent native browser menu from ever leaking inside Toolbox.
    ev.preventDefault();
    ev.stopPropagation();

    const cardEl = target?.closest<HTMLElement>('[data-tb-idx]');
    if (cardEl) {
      const idx = Number(cardEl.dataset.tbIdx || -1);
      const item = idx >= 0 ? items[idx] : undefined;
      if (item) {
        openToolboxContextMenu(
          ev.clientX,
          ev.clientY,
          [
            {
              id: 'insert',
              label: 'Insert',
              icon: '/studio-icons/ribbon_insertobject_16.png',
              action: () => triggerInsert(item),
            },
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
          ],
          `${item.name} actions`,
        );
        return;
      }
    }

    openToolboxContextMenu(
      ev.clientX,
      ev.clientY,
      [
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
          id: 'focus-search',
          label: 'Focus Search',
          icon: '/studio-icons/ctx_find.png',
          action: () => searchInputEl.focus(),
        },
      ],
      'Toolbox actions',
    );
  };

  const onSearchInput = (): void => {
    searchQuery = searchInputEl.value;
    clearBtnEl.hidden = searchQuery.length === 0;
    if (activeTab === 'recent') {
      items = filterItems(recentItems, searchQuery);
      renderItems();
      emitChange();
      return;
    }
    if (debounceTimer !== null) window.clearTimeout(debounceTimer);
    debounceTimer = window.setTimeout(() => {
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
      window.clearTimeout(debounceTimer);
      debounceTimer = null;
    }
    void loadTabItems();
  };

  const onThumbError = (ev: Event): void => {
    const target = ev.target;
    if (!(target instanceof HTMLImageElement)) return;
    if (target.hasAttribute('data-tb-hide-on-error')) {
      target.hidden = true;
      return;
    }
    if (!target.hasAttribute('data-tb-fallback')) return;
    applyThumbFallback(target, fallbackIconForCategory(activeCategory));
  };

  const themeObserver =
    typeof MutationObserver !== 'undefined' && typeof document !== 'undefined'
      ? new MutationObserver(() => {
          if (destroyed) return;
          const nextUri = inlineFallbackDataUri(currentToolboxTheme());
          scrollEl.querySelectorAll<HTMLImageElement>('img[data-tb-fallback]').forEach((imgEl) => {
            if (imgEl.dataset.tbFallbackKind === 'inline') {
              imgEl.src = nextUri;
            } else if (imgEl.complete && imgEl.naturalWidth === 0) {
              applyThumbFallback(imgEl, fallbackIconForCategory(activeCategory));
            }
          });
        })
      : null;
  themeObserver?.observe(document.documentElement, {
    attributes: true,
    attributeFilter: ['data-studio-theme'],
  });

  const onHoverDismissKeyDown = (ev: KeyboardEvent): void => {
    if (ev.key === 'Escape') hideHoverPreview();
  };

  scrollEl.addEventListener('error', onThumbError, true);
  scrollEl.addEventListener('mouseleave', hideHoverPreview);
  scrollEl.addEventListener('pointerdown', hideHoverPreview);
  scrollEl.addEventListener('mousedown', hideHoverPreview);
  root.addEventListener('contextmenu', onContextMenu);
  root.addEventListener('mouseleave', hideHoverPreview);
  tabBarEl.addEventListener('click', onTabClick);
  catSelectEl.addEventListener('change', onCatChange);
  sortSelectEl.addEventListener('change', onSortChange);
  scrollEl.addEventListener('scroll', onScroll, { passive: true });
  searchInputEl.addEventListener('input', onSearchInput);
  clearBtnEl.addEventListener('click', onClearClick);
  window.addEventListener('pointerdown', hideHoverPreview, true);
  window.addEventListener('mousedown', hideHoverPreview, true);
  window.addEventListener('keydown', onHoverDismissKeyDown, true);
  window.addEventListener('blur', hideHoverPreview);

  // Auto-load immediately on mount so Toolbox is populated right away
  void loadTabItems();

  return {
    refresh: () => loadTabItems(),
    recordRecent,
    setTab(tab: ToolboxTab) {
      if (tab === activeTab) return;
      activeTab = tab;
      items = [];
      void loadTabItems();
    },
    setCategory(cat: ToolboxCategory) {
      if (!CATEGORY_ORDER.includes(cat) || cat === activeCategory) return;
      activeCategory = cat;
      items = [];
      void loadTabItems();
    },
    setSort(sort: ToolboxSort) {
      if (!SORT_ORDER.includes(sort) || sort === activeSort) return;
      activeSort = sort;
      void loadTabItems();
    },
    setQuery(query: string) {
      searchQuery = query;
      searchInputEl.value = query;
      clearBtnEl.hidden = query.length === 0;
      void loadTabItems();
    },
    focusSearch() {
      searchInputEl.focus();
    },
    getState(): StudioToolboxState {
      return {
        tab: activeTab,
        category: activeCategory,
        sort: activeSort,
        query: searchQuery,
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
      if (debounceTimer !== null) window.clearTimeout(debounceTimer);
      if (liveAbort) liveAbort.abort();
      themeObserver?.disconnect();
      scrollEl.removeEventListener('error', onThumbError, true);
      scrollEl.removeEventListener('mouseleave', hideHoverPreview);
      scrollEl.removeEventListener('pointerdown', hideHoverPreview);
      scrollEl.removeEventListener('mousedown', hideHoverPreview);
      root.removeEventListener('contextmenu', onContextMenu);
      root.removeEventListener('mouseleave', hideHoverPreview);
      tabBarEl.removeEventListener('click', onTabClick);
      catSelectEl.removeEventListener('change', onCatChange);
      sortSelectEl.removeEventListener('change', onSortChange);
      scrollEl.removeEventListener('scroll', onScroll);
      searchInputEl.removeEventListener('input', onSearchInput);
      clearBtnEl.removeEventListener('click', onClearClick);
      window.removeEventListener('pointerdown', hideHoverPreview, true);
      window.removeEventListener('mousedown', hideHoverPreview, true);
      window.removeEventListener('keydown', onHoverDismissKeyDown, true);
      window.removeEventListener('blur', hideHoverPreview);
      root.remove();
    },
  };
}
