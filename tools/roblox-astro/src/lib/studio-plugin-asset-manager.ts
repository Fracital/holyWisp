/* Roblox Studio Asset Manager, Drafts Widget, and Manage Collaborators renderers.
 * Strings and workflows match the extracted LocalizationTables from:
 * - BuiltInStandalonePlugins/Optimized_Embedded_Signature/AssetManager.rbxm
 * - BuiltInPlugins/Optimized_Embedded_Signature/DraftsWidget.rbxm
 * - BuiltInPlugins/Optimized_Embedded_Signature/ManageCollaborators.rbxm
 *
 * Pure DOM + scoped `.st-am-*` CSS using `--st-*` theme variables from
 * studio-ui-shell.css (Light and Dark themes).
 */

export type AssetFolderKey =
  | 'places'
  | 'images'
  | 'meshes'
  | 'packages'
  | 'audio'
  | 'models';

export type AssetViewMode = 'grid' | 'list';
export type AssetSortMode = 'name-asc' | 'name-desc' | 'recent-added' | 'recent-used';
export type CollaboratorPermission = 'Edit' | 'Play' | 'No Access';

export interface AssetManagerEntry {
  id: number;
  name: string;
  folder: AssetFolderKey;
  className: string;
  source: 'workspace' | 'place' | 'imported' | 'inventory';
  assetId: string;
  addedAt: number;
  usedAt: number;
  mimeType?: string;
  dataUrl?: string;
  sizeBytes?: number;
  autoUpdate?: boolean;
  packageVersion?: number;
  packageStatus?: 'up-to-date' | 'update-available' | 'modified';
  uploadStatus?: 'uploading' | 'uploaded' | 'failed';
  uploadError?: string;
}

export interface StudioScriptDraftTab {
  id: number;
  name: string;
  className: string;
  source: string;
  savedSource?: string;
  dirty?: boolean;
  deletedOnServer?: boolean;
  outdated?: boolean;
}

export interface StudioCollaboratorRecord {
  id: string;
  name: string;
  kind: 'user' | 'group';
  permission: CollaboratorPermission;
  isOwner?: boolean;
  badge?: string;
  subjectId?: number;
}

export interface StudioPluginExplorerNode {
  id: number;
  parentId: number;
  name: string;
  className: string;
}

export interface StudioPluginStateSnapshot {
  placeTitle?: string;
  placeId?: number;
  gameId?: number;
  user?: string;
  explorer?: StudioPluginExplorerNode[];
  parts?: Array<{ id: number; name: string; className: string; anchored?: boolean }>;
  gameSettings?: Record<string, unknown>;
}

export interface StudioPluginContext {
  dispatchEvent: (kind: number, id?: number, arg?: string) => void;
  getState: () => StudioPluginStateSnapshot | null;
  getOpenScriptTabs?: () => StudioScriptDraftTab[];
  openScriptTab?: (node: { id: number; name: string; className: string }) => void;
  saveScriptTab?: (id: number) => boolean;
  revertScriptTab?: (id: number) => boolean;
  logOutput?: (msg: string) => void;
  onInsertAsset?: (entry: AssetManagerEntry) => void;
  onOpenPlace?: (entry: AssetManagerEntry) => void;
  onCloseDialog?: () => void;
  importCustomMesh?: (mesh: {
    name: string;
    vertices: Float32Array;
    normals: Float32Array;
    vertexCount: number;
    triangleCount: number;
    bounds: { sx: number; sy: number; sz: number };
  }) => void;
  launchPlayMode?: (
    mode: 'play' | 'playHere' | 'run',
    opts?: { roomId?: string; teamTest?: boolean; owned?: boolean },
  ) => void;
  getLiveRoomInfo?: () => {
    roomId: string;
    placeId: string;
    owned: boolean;
    teamTestRoomId: string;
    players: Array<{ label: string; accountId?: number; sessionId?: number }>;
  };
  startTeamTest?: () => void | Promise<void>;
  cleanupTeamTest?: () => void;
  activePlaceId?: string;
}

const EV_OPEN_GAME = 6;
const EV_SELECT_INSTANCE = 10;
const EV_RENAME_INSTANCE = 16;
const EV_SET_GAME_SETTING = 23;
const EV_INSERT_OBJECT = 24;
const EV_LOG_OUTPUT = 27;

const STYLE_ELEMENT_ID = 'st-am-plugin-styles';
const AM_STORAGE_KEY = 'rbx-studio-asset-manager-v1';
const COLLAB_STORAGE_KEY = 'rbx-studio-collaborators-v1';

interface AssetManagerFolderDef {
  key: AssetFolderKey;
  label: string;
  singularLabel: string;
  emptyLabel: string;
}

/* Folder order and labels match Studio.AssetManager.Folders.* in AssetManager.rbxm */
const ASSET_FOLDERS: ReadonlyArray<AssetManagerFolderDef> = [
  { key: 'places', label: 'Places', singularLabel: 'Place', emptyLabel: 'No Places Found' },
  { key: 'images', label: 'Images', singularLabel: 'Image', emptyLabel: 'No Images Found' },
  { key: 'meshes', label: 'Meshes', singularLabel: 'Mesh', emptyLabel: 'No Meshes Found' },
  { key: 'packages', label: 'Packages', singularLabel: 'Package', emptyLabel: 'No Packages Found' },
  { key: 'audio', label: 'Audio', singularLabel: 'Audio', emptyLabel: 'No Audio Found' },
  { key: 'models', label: 'Models', singularLabel: 'Model', emptyLabel: 'No Models Found' },
];

interface PersistedAssetState {
  imported: AssetManagerEntry[];
  renames: Record<string, string>;
  removed: string[];
  usedAt: Record<string, number>;
  viewMode?: AssetViewMode;
  sortMode?: AssetSortMode;
  packageAutoUpdate?: Record<string, boolean>;
}

interface PersistedCollaboratorState {
  teamCreateEnabled: boolean;
  collaborators: StudioCollaboratorRecord[];
}

interface DiffLine {
  kind: 'same' | 'add' | 'del';
  leftLine: number | null;
  rightLine: number | null;
  text: string;
}

function escapeHtml(text: string): string {
  return String(text)
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&#39;');
}

function isImeComposingEvent(ev: KeyboardEvent): boolean {
  return Boolean(ev.isComposing || ev.keyCode === 229 || ev.key === 'Process' || ev.key === 'Dead');
}

function asElement(target: EventTarget | null): HTMLElement | null {
  if (!target || typeof target !== 'object') return null;
  const node = target as Node & { closest?: unknown };
  if (node.nodeType === 3) return node.parentElement;
  return typeof node.closest === 'function' ? (node as unknown as HTMLElement) : null;
}

function logPlugin(ctx: StudioPluginContext, msg: string): void {
  if (ctx.logOutput) ctx.logOutput(msg);
  else ctx.dispatchEvent(EV_LOG_OUTPUT, 0, msg);
}

function getStorage(win?: Window | null): Storage | null {
  try {
    const w = win || (typeof window !== 'undefined' ? window : null);
    if (w && w.localStorage) return w.localStorage;
  } catch {
    return null;
  }
  return null;
}

function readAssetState(win?: Window | null): PersistedAssetState {
  const store = getStorage(win);
  if (!store) return { imported: [], renames: {}, removed: [], usedAt: {} };
  try {
    const raw = store.getItem(AM_STORAGE_KEY);
    if (!raw) return { imported: [], renames: {}, removed: [], usedAt: {} };
    const parsed = JSON.parse(raw) as Partial<PersistedAssetState>;
    const validFolders = new Set<string>(ASSET_FOLDERS.map((f) => f.key));
    const imported: AssetManagerEntry[] = Array.isArray(parsed.imported)
      ? parsed.imported
          .filter((item): item is AssetManagerEntry => Boolean(item && typeof item === 'object'))
          .map((item) => {
            const folder: AssetFolderKey = validFolders.has(String(item.folder))
              ? (item.folder as AssetFolderKey)
              : 'models';
            const id = Number.isFinite(Number(item.id)) ? Number(item.id) : 0;
            const name = String(item.name || '').trim();
            if (!id || !name) return null;
            return {
              ...item,
              id,
              name,
              folder,
              className: String(item.className || 'Model'),
              source: 'imported' as const,
              assetId: String(item.assetId || id),
              addedAt: Number.isFinite(Number(item.addedAt)) ? Number(item.addedAt) : id,
              usedAt: Number.isFinite(Number(item.usedAt)) ? Number(item.usedAt) : id,
            };
          })
          .filter((x): x is AssetManagerEntry => Boolean(x))
      : [];
    const viewMode: AssetViewMode | undefined =
      parsed.viewMode === 'grid' || parsed.viewMode === 'list' ? parsed.viewMode : undefined;
    const sortMode: AssetSortMode | undefined =
      parsed.sortMode === 'name-asc' ||
      parsed.sortMode === 'name-desc' ||
      parsed.sortMode === 'recent-added' ||
      parsed.sortMode === 'recent-used'
        ? parsed.sortMode
        : undefined;
    return {
      imported,
      renames: parsed.renames && typeof parsed.renames === 'object' ? parsed.renames : {},
      removed: Array.isArray(parsed.removed) ? parsed.removed.filter((r): r is string => typeof r === 'string') : [],
      usedAt: parsed.usedAt && typeof parsed.usedAt === 'object' ? parsed.usedAt : {},
      viewMode,
      sortMode,
      packageAutoUpdate:
        parsed.packageAutoUpdate && typeof parsed.packageAutoUpdate === 'object'
          ? parsed.packageAutoUpdate
          : {},
    };
  } catch {
    return { imported: [], renames: {}, removed: [], usedAt: {} };
  }
}

function writeAssetState(state: PersistedAssetState, win?: Window | null): void {
  const store = getStorage(win);
  if (!store) return;
  try {
    store.setItem(AM_STORAGE_KEY, JSON.stringify(state));
  } catch {
    // Quota fallback: strip inline base64 thumbnails so metadata/renames/prefs still persist.
    try {
      const slim: PersistedAssetState = {
        ...state,
        imported: state.imported.map(({ dataUrl: _drop, ...rest }) => rest),
      };
      store.setItem(AM_STORAGE_KEY, JSON.stringify(slim));
    } catch {
      // Ignore quota errors in restricted storage environments.
    }
  }
}

function readCollaboratorState(ownerName: string, win?: Window | null): PersistedCollaboratorState {
  const ownerRow: StudioCollaboratorRecord = {
    id: 'owner',
    name: ownerName,
    kind: 'user',
    permission: 'Edit',
    isOwner: true,
    badge: 'Owner',
  };
  const store = getStorage(win);
  if (!store) {
    return { teamCreateEnabled: false, collaborators: [ownerRow] };
  }
  try {
    const raw = store.getItem(COLLAB_STORAGE_KEY);
    if (!raw) {
      return { teamCreateEnabled: false, collaborators: [ownerRow] };
    }
    const parsed = JSON.parse(raw) as Partial<PersistedCollaboratorState>;
    const list = Array.isArray(parsed.collaborators) ? parsed.collaborators : [];
    const seen = new Set<string>([ownerName.toLowerCase()]);
    const normalized: StudioCollaboratorRecord[] = [ownerRow];
    for (const item of list) {
      if (!item || typeof item !== 'object' || item.isOwner) continue;
      const name = String(item.name || '').trim();
      if (!name) continue;
      const lower = name.toLowerCase();
      if (seen.has(lower)) continue;
      seen.add(lower);
      const perm: CollaboratorPermission =
        item.permission === 'Edit' || item.permission === 'Play' || item.permission === 'No Access'
          ? item.permission
          : 'Edit';
      const parsedSubId = Number(item.subjectId || 0);
      normalized.push({
        id: String(item.id || `user:${lower}`),
        name,
        kind: item.kind === 'group' ? 'group' : 'user',
        permission: perm,
        subjectId: Number.isFinite(parsedSubId) && parsedSubId > 0 ? parsedSubId : undefined,
      });
    }
    return {
      teamCreateEnabled: Boolean(parsed.teamCreateEnabled),
      collaborators: normalized,
    };
  } catch {
    return { teamCreateEnabled: false, collaborators: [ownerRow] };
  }
}

function writeCollaboratorState(state: PersistedCollaboratorState, win?: Window | null): void {
  const store = getStorage(win);
  if (!store) return;
  try {
    store.setItem(COLLAB_STORAGE_KEY, JSON.stringify(state));
  } catch {
    // Ignore quota errors in restricted storage environments.
  }
}

function injectPluginStyles(doc?: Document | null): void {
  const targetDoc = doc || (typeof document !== 'undefined' ? document : null);
  if (!targetDoc || !targetDoc.head) return;
  if (targetDoc.getElementById(STYLE_ELEMENT_ID)) return;
  const style = targetDoc.createElement('style');
  style.id = STYLE_ELEMENT_ID;
  style.textContent = `
.st-am-root {
  display: flex;
  flex-direction: column;
  width: 100%;
  height: 100%;
  min-height: 200px;
  background: var(--st-dock-bg, #ffffff);
  color: var(--st-fg, #1f1f1f);
  font-family: var(--st-font, 'Builder Sans', 'Source Sans Pro', 'Segoe UI', Arial, sans-serif);
  font-size: 12px;
  box-sizing: border-box;
  overflow: hidden;
  user-select: none;
}

.st-am-root *,
.st-am-ctx-menu *,
.st-am-dialog-backdrop * {
  box-sizing: border-box;
}

.st-am-topbar {
  display: flex;
  align-items: center;
  gap: 4px;
  height: 34px;
  padding: 0 8px;
  min-width: 0;
  overflow-x: auto;
  scrollbar-width: none;
  background: var(--st-docstrip-bg, #f2f2f2);
  border-bottom: 1px solid var(--st-dock-title-border, #cbcbce);
  flex-shrink: 0;
}

.st-am-topbar::-webkit-scrollbar {
  display: none;
}

.st-am-icon-btn,
.st-am-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 5px;
  height: 24px;
  padding: 0 8px;
  border: 1px solid transparent;
  border-radius: 4px;
  background: transparent;
  color: var(--st-fg, #1f1f1f);
  font-family: inherit;
  font-size: 11px;
  line-height: 1;
  cursor: pointer;
  white-space: nowrap;
}

.st-am-btn {
  border-color: var(--st-input-border, #cfd0d4);
  background: var(--st-input-bg, #ffffff);
}

.st-am-icon-btn {
  width: 24px;
  padding: 0;
}

.st-am-icon-btn svg,
.st-am-btn svg {
  width: 14px;
  height: 14px;
  flex-shrink: 0;
}

.st-am-icon-btn:hover:not(:disabled),
.st-am-btn:hover:not(:disabled) {
  background: var(--st-btn-hover, rgba(0, 0, 0, 0.06));
}

.st-am-btn:hover:not(:disabled) {
  border-color: var(--st-accent, #335fff);
}

.st-am-icon-btn:disabled,
.st-am-btn:disabled {
  opacity: 0.4;
  cursor: default;
}

.st-am-btn-primary {
  background: var(--st-accent, #335fff);
  border-color: var(--st-accent, #335fff);
  color: #ffffff;
}

.st-am-btn-primary:hover:not(:disabled) {
  background: var(--st-accent-hover, #2851e0);
  border-color: var(--st-accent-hover, #2851e0);
  color: #ffffff;
}

.st-am-btn-danger {
  color: var(--st-danger, #e05252);
  border-color: rgba(224, 82, 82, 0.45);
}

.st-am-btn-danger:hover:not(:disabled) {
  background: rgba(224, 82, 82, 0.14);
  border-color: var(--st-danger, #e05252);
}

.st-am-icon-btn.is-active,
.st-am-btn.is-active {
  background: var(--st-btn-active-bg, rgba(51, 95, 255, 0.14));
  border-color: var(--st-btn-active-border, rgba(51, 95, 255, 0.35));
  color: var(--st-btn-active-fg, var(--st-accent, #335fff));
}

.st-am-view-toggle {
  display: inline-flex;
  align-items: center;
  border: 1px solid var(--st-input-border, #cfd0d4);
  border-radius: 4px;
  overflow: hidden;
  background: var(--st-input-bg, #ffffff);
}

.st-am-view-toggle .st-am-icon-btn {
  width: 24px;
  height: 22px;
  border: none;
  border-radius: 0;
}

.st-am-breadcrumbs {
  display: flex;
  align-items: center;
  gap: 2px;
  flex: 1 1 80px;
  min-width: 60px;
  height: 24px;
  padding: 0 4px;
  overflow: hidden;
}

.st-am-crumb {
  border: none;
  background: transparent;
  color: var(--st-fg, #1f1f1f);
  font-family: inherit;
  font-size: 12px;
  padding: 2px 5px;
  border-radius: 4px;
  cursor: pointer;
  max-width: 160px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.st-am-crumb:hover:not(.is-current) {
  background: var(--st-dock-row-hover, rgba(0, 0, 0, 0.06));
}

.st-am-crumb.is-current {
  font-weight: 600;
  cursor: default;
}

.st-am-crumb-sep {
  display: inline-flex;
  align-items: center;
  color: var(--st-muted, #61656b);
}

.st-am-crumb-sep svg {
  width: 12px;
  height: 12px;
}

.st-am-searchbar {
  display: flex;
  align-items: center;
  gap: 6px;
  height: 32px;
  padding: 0 8px;
  min-width: 0;
  overflow: hidden;
  background: var(--st-dock-bg, #ffffff);
  border-bottom: 1px solid var(--st-group-sep, #e3e3e3);
  flex-shrink: 0;
}

.st-am-search-wrap {
  position: relative;
  display: flex;
  align-items: center;
  flex: 1 1 auto;
  min-width: 90px;
}

.st-am-search-icon {
  position: absolute;
  left: 7px;
  display: inline-flex;
  align-items: center;
  color: var(--st-muted, #61656b);
  pointer-events: none;
}

.st-am-search-icon svg {
  width: 13px;
  height: 13px;
}

.st-am-search-input,
.st-am-select,
.st-am-text-input {
  height: 24px;
  padding: 0 8px;
  border: 1px solid var(--st-input-border, #cfd0d4);
  border-radius: 4px;
  background: var(--st-input-bg, #ffffff);
  color: var(--st-fg, #1f1f1f);
  font-family: inherit;
  font-size: 11px;
}

.st-am-search-input {
  width: 100%;
  padding-left: 25px;
}

.st-am-search-input:focus,
.st-am-select:focus,
.st-am-text-input:focus {
  border-color: var(--st-input-focus, var(--st-accent, #335fff));
  outline: none;
}

.st-am-split {
  display: flex;
  flex: 1 1 auto;
  min-height: 0;
  overflow: hidden;
}

.st-am-select {
  max-width: 112px;
  min-width: 0;
  flex-shrink: 1;
}

.st-am-sidebar {
  width: clamp(118px, 34%, 176px);
  flex-shrink: 0;
  display: flex;
  flex-direction: column;
  gap: 2px;
  padding: 8px 6px;
  border-right: 1px solid var(--st-group-sep, #e3e3e3);
  background: var(--st-docstrip-bg, rgba(0, 0, 0, 0.02));
  overflow-y: auto;
}

.st-am-sidebar-header {
  padding: 2px 8px 5px;
  font-size: 10px;
  font-weight: 600;
  letter-spacing: 0.03em;
  text-transform: uppercase;
  color: var(--st-muted, #61656b);
}

.st-am-sidebar-item {
  display: flex;
  align-items: center;
  gap: 7px;
  width: 100%;
  height: 26px;
  padding: 0 8px;
  border: none;
  border-radius: 4px;
  background: transparent;
  color: var(--st-fg, #1f1f1f);
  font-family: inherit;
  font-size: 12px;
  text-align: left;
  cursor: pointer;
}

.st-am-sidebar-item:hover {
  background: var(--st-dock-row-hover, rgba(0, 0, 0, 0.05));
}

.st-am-sidebar-item.is-active {
  background: var(--st-btn-active-bg, rgba(51, 95, 255, 0.14));
  color: var(--st-btn-active-fg, var(--st-accent, #335fff));
  font-weight: 600;
}

.st-am-sidebar-ico {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 16px;
  height: 16px;
  flex-shrink: 0;
}

.st-am-sidebar-ico svg {
  width: 15px;
  height: 15px;
}

.st-am-sidebar-lbl {
  flex: 1 1 auto;
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.st-am-sidebar-count {
  font-size: 10px;
  color: var(--st-muted, #61656b);
  font-variant-numeric: tabular-nums;
}

.st-am-body {
  flex: 1 1 auto;
  min-width: 0;
  overflow: auto;
  padding: 10px;
}

.st-am-body.is-drop-target {
  outline: 2px dashed var(--st-accent, #335fff);
  outline-offset: -4px;
  background: var(--st-selection-fill, rgba(51, 95, 255, 0.06));
}

.st-am-grid {
  display: grid;
  grid-template-columns: repeat(auto-fill, minmax(96px, 1fr));
  gap: 8px;
}

.st-am-list {
  display: flex;
  flex-direction: column;
  gap: 2px;
}

.st-am-tile {
  display: flex;
  flex-direction: column;
  align-items: center;
  justify-content: flex-start;
  gap: 6px;
  padding: 10px 8px;
  border: 1px solid var(--st-group-sep, rgba(128, 128, 128, 0.18));
  border-radius: 6px;
  background: var(--st-dock-bg, transparent);
  color: var(--st-fg, #1f1f1f);
  text-align: center;
  cursor: pointer;
}

.st-am-tile:hover {
  background: var(--st-dock-row-hover, rgba(0, 0, 0, 0.04));
  border-color: var(--st-input-border, rgba(128, 128, 128, 0.35));
}

.st-am-tile.is-selected {
  background: var(--st-selection-fill, rgba(51, 95, 255, 0.12));
  border-color: var(--st-accent, #335fff);
  box-shadow: inset 0 0 0 0.5px var(--st-accent, #335fff);
  color: var(--st-fg, #1f1f1f);
}

.st-am-tile-icon {
  display: flex;
  align-items: center;
  justify-content: center;
  width: 56px;
  height: 52px;
  border-radius: 5px;
  background: var(--st-docstrip-bg, rgba(128, 128, 128, 0.08));
  overflow: hidden;
}

.st-am-tile-icon img {
  width: 100%;
  height: 100%;
  object-fit: cover;
}

.st-am-tile-name {
  width: 100%;
  font-size: 11px;
  font-weight: 500;
  line-height: 1.25;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.st-am-tile-meta {
  font-size: 10px;
  color: var(--st-muted, #61656b);
}

.st-am-row {
  display: grid;
  grid-template-columns: 20px minmax(0, 1fr) auto;
  align-items: center;
  gap: 8px;
  height: 30px;
  padding: 0 8px;
  border: 1px solid transparent;
  border-radius: 4px;
  cursor: pointer;
}

.st-am-row:nth-child(even) {
  background: var(--st-dock-row-alt, rgba(128, 128, 128, 0.04));
}

.st-am-row:hover {
  background: var(--st-dock-row-hover, rgba(0, 0, 0, 0.06));
}

.st-am-row.is-selected {
  background: var(--st-selection-fill, rgba(51, 95, 255, 0.14));
  border-color: var(--st-accent, #335fff);
  color: var(--st-fg, #1f1f1f);
}

.st-am-row-main {
  min-width: 0;
  display: flex;
  flex-direction: column;
  gap: 1px;
}

.st-am-row-name {
  font-size: 12px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.st-am-row-sub {
  font-size: 10px;
  color: var(--st-muted, #61656b);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.st-am-empty {
  display: flex;
  flex-direction: column;
  align-items: center;
  justify-content: center;
  text-align: center;
  gap: 6px;
  min-height: 120px;
  padding: 18px 12px;
  color: var(--st-muted, #61656b);
}

.st-am-details {
  width: 224px;
  flex-shrink: 0;
  display: flex;
  flex-direction: column;
  border-left: 1px solid var(--st-group-sep, #e3e3e3);
  background: var(--st-dock-bg, #ffffff);
  overflow-y: auto;
}

.st-am-details-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 6px;
  padding: 8px 8px 6px 10px;
  border-bottom: 1px solid var(--st-group-sep, #e3e3e3);
}

.st-am-details-title {
  flex: 1 1 auto;
  min-width: 0;
  font-size: 12px;
  font-weight: 600;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.st-am-details-thumb {
  display: flex;
  align-items: center;
  justify-content: center;
  height: 120px;
  margin: 10px;
  border-radius: 6px;
  border: 1px solid var(--st-group-sep, rgba(128, 128, 128, 0.2));
  background: var(--st-docstrip-bg, rgba(128, 128, 128, 0.08));
  overflow: hidden;
}

.st-am-details-thumb img {
  width: 100%;
  height: 100%;
  object-fit: contain;
}

.st-am-details-thumb svg {
  width: 40px;
  height: 40px;
}

.st-am-details-actions {
  display: flex;
  gap: 6px;
  padding: 0 10px 10px;
}

.st-am-details-actions .st-am-btn {
  flex: 1 1 0;
}

.st-am-details-section {
  padding: 8px 10px;
  border-top: 1px solid var(--st-group-sep, #e3e3e3);
}

.st-am-details-section-title {
  font-size: 10px;
  font-weight: 600;
  letter-spacing: 0.03em;
  text-transform: uppercase;
  color: var(--st-muted, #61656b);
  margin-bottom: 6px;
}

.st-am-details-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 3px 0;
  font-size: 11px;
}

.st-am-details-key {
  color: var(--st-muted, #61656b);
  flex-shrink: 0;
}

.st-am-details-val {
  color: var(--st-fg, #1f1f1f);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  text-align: right;
  font-variant-numeric: tabular-nums;
}

.st-am-ctx-menu {
  position: fixed;
  z-index: 10050;
  min-width: 176px;
  padding: 4px;
  border: 1px solid var(--st-acrylic-border, rgba(0, 0, 0, 0.14));
  border-radius: 5px;
  background: var(--st-menu-bg, #ffffff);
  color: var(--st-menu-fg, var(--st-text-standard, #121215));
  box-shadow: var(--st-menu-shadow, 0 8px 20px rgba(0, 0, 0, 0.16));
  font-family: var(--st-font, 'Builder Sans', 'Source Sans Pro', 'Segoe UI', Arial, sans-serif);
  font-size: 12px;
}

.st-am-ctx-item {
  display: flex;
  align-items: center;
  justify-content: space-between;
  width: 100%;
  padding: 5px 9px;
  border: none;
  border-radius: 3px;
  background: transparent;
  color: inherit;
  font-family: inherit;
  font-size: 12px;
  text-align: left;
  cursor: pointer;
}

.st-am-ctx-item:hover:not(:disabled) {
  background: var(--st-dock-row-hover, #e8f1fc);
}

.st-am-ctx-item:disabled {
  opacity: 0.45;
  cursor: default;
}

.st-am-ctx-item.is-danger {
  color: var(--st-danger, #e05252);
}

.st-am-ctx-sep {
  height: 1px;
  margin: 3px 6px;
  background: var(--st-menu-divider, rgba(0, 0, 0, 0.08));
}

.st-am-draft-row {
  display: grid;
  grid-template-columns: 20px minmax(0, 1fr) auto;
  align-items: center;
  gap: 8px;
  padding: 6px 8px;
  border: 1px solid var(--st-group-sep, #e3e3e3);
  border-radius: 3px;
  background: var(--st-input-bg, #ffffff);
  margin-bottom: 4px;
}

.st-am-draft-row:hover {
  background: var(--st-dock-row-hover, #e8f1fc);
}

.st-am-draft-actions {
  display: inline-flex;
  align-items: center;
  gap: 4px;
}

.st-am-status-pill {
  display: inline-flex;
  align-items: center;
  gap: 3px;
  padding: 1px 6px;
  border-radius: 10px;
  font-size: 10px;
  font-weight: 600;
  background: var(--st-accent-soft, rgba(47, 111, 191, 0.16));
  color: var(--st-accent, #2f6fbf);
}

.st-am-status-pill.is-warn {
  background: rgba(229, 160, 13, 0.18);
  color: var(--st-warn, #d99100);
}

.st-am-status-pill.is-danger {
  background: rgba(224, 82, 82, 0.16);
  color: var(--st-danger, #e05252);
}

.st-am-diff-box {
  border: 1px solid var(--st-dock-title-border, #cbcbce);
  border-radius: 3px;
  background: var(--st-input-bg, #ffffff);
  font-family: var(--st-mono, 'Cascadia Mono', 'Consolas', monospace);
  font-size: 11px;
  overflow: auto;
  max-height: 280px;
  margin-top: 6px;
}

.st-am-diff-line {
  display: grid;
  grid-template-columns: 36px 36px 18px minmax(0, 1fr);
  padding: 1px 6px;
  white-space: pre;
}

.st-am-diff-line.is-add {
  background: rgba(46, 160, 67, 0.15);
}

.st-am-diff-line.is-del {
  background: rgba(201, 59, 59, 0.15);
}

.st-am-diff-ln {
  color: var(--st-muted, #61656b);
  text-align: right;
  padding-right: 6px;
  user-select: none;
}

.st-am-dialog-backdrop {
  position: fixed;
  inset: 0;
  z-index: 10040;
  display: flex;
  align-items: center;
  justify-content: center;
  background: var(--st-modal-backdrop, rgba(0, 0, 0, 0.35));
  padding: 16px;
}

.st-am-dialog {
  display: flex;
  flex-direction: column;
  width: 100%;
  max-width: 560px;
  max-height: 86vh;
  background: var(--st-modal-bg, #f8f8f8);
  color: var(--st-fg, #1f1f1f);
  border: 1px solid var(--st-dock-title-border, #cbcbce);
  border-radius: 6px;
  box-shadow: var(--st-menu-shadow, 0 12px 32px rgba(0, 0, 0, 0.24));
  overflow: hidden;
  font-family: var(--st-font, 'Builder Sans', 'Source Sans Pro', 'Segoe UI', Arial, sans-serif);
  font-size: 12px;
}

.st-am-dialog-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 10px 14px;
  background: var(--st-dock-title-bg, #e3e3e3);
  border-bottom: 1px solid var(--st-dock-title-border, #cbcbce);
  font-weight: 600;
  font-size: 13px;
}

.st-am-dialog-body {
  display: flex;
  flex-direction: column;
  gap: 10px;
  padding: 12px 14px;
  overflow: auto;
  flex: 1 1 auto;
}

.st-am-dialog-footer {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 10px 14px;
  background: var(--st-status-bg, #f0f0f0);
  border-top: 1px solid var(--st-dock-title-border, #cbcbce);
}

.st-am-collab-card {
  background: var(--st-modal-card-bg, #ffffff);
  border: 1px solid var(--st-group-sep, #e3e3e3);
  border-radius: 4px;
  padding: 8px 10px;
}

.st-am-collab-row {
  display: grid;
  grid-template-columns: 28px minmax(0, 1fr) auto auto;
  align-items: center;
  gap: 8px;
  padding: 6px 4px;
  border-bottom: 1px solid var(--st-group-sep, #e3e3e3);
}

.st-am-collab-row:last-child {
  border-bottom: none;
}

.st-am-avatar {
  display: flex;
  align-items: center;
  justify-content: center;
  width: 26px;
  height: 26px;
  border-radius: 50%;
  background: var(--st-accent-soft, rgba(47, 111, 191, 0.16));
  color: var(--st-accent, #2f6fbf);
  font-weight: 700;
  font-size: 11px;
}

.st-am-switch-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 12px;
}

.st-am-switch {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  cursor: pointer;
  font-size: 12px;
  font-weight: 600;
}

.st-am-note {
  font-size: 11px;
  color: var(--st-muted, #61656b);
  line-height: 1.4;
}

.st-am-statusbar {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  height: 24px;
  padding: 0 10px;
  border-top: 1px solid var(--st-dock-title-border, #cbcbce);
  background: var(--st-status-bg, #f0f0f0);
  color: var(--st-muted, #61656b);
  font-size: 11px;
  flex-shrink: 0;
}

.st-am-tile:focus-visible,
.st-am-row:focus-visible,
.st-am-sidebar-item:focus-visible,
.st-am-btn:focus-visible,
.st-am-icon-btn:focus-visible,
.st-am-ctx-item:focus-visible,
.st-am-draft-row:focus-visible,
.st-am-crumb:focus-visible {
  outline: 2px solid var(--st-accent, #335fff);
  outline-offset: -2px;
}
`;
  targetDoc.head.appendChild(style);
}

let activeContextMenu: HTMLElement | null = null;
let activeContextCleanup: (() => void) | null = null;

function closeContextMenu(): void {
  if (activeContextCleanup) {
    activeContextCleanup();
    activeContextCleanup = null;
  }
  if (activeContextMenu) {
    activeContextMenu.remove();
    activeContextMenu = null;
  }
}

interface ContextMenuAction {
  label?: string;
  separator?: boolean;
  danger?: boolean;
  disabled?: boolean;
  onClick?: () => void;
}

function showContextMenu(x: number, y: number, items: ContextMenuAction[], doc?: Document | null): void {
  closeContextMenu();
  const targetDoc = doc || (typeof document !== 'undefined' ? document : null);
  if (!targetDoc || !targetDoc.body) return;
  const targetWin = targetDoc.defaultView || (typeof window !== 'undefined' ? window : null);
  if (!targetWin) return;
  const menu = targetDoc.createElement('div');
  menu.className = 'st-am-ctx-menu';
  menu.setAttribute('role', 'menu');
  menu.addEventListener('contextmenu', (ev) => {
    ev.preventDefault();
  });

  const normalizedItems: ContextMenuAction[] = [];
  for (const item of items) {
    if (item.separator) {
      if (normalizedItems.length === 0 || normalizedItems[normalizedItems.length - 1].separator) continue;
    }
    normalizedItems.push(item);
  }
  while (normalizedItems.length > 0 && normalizedItems[normalizedItems.length - 1].separator) {
    normalizedItems.pop();
  }

  for (const item of normalizedItems) {
    if (item.separator) {
      const sep = targetDoc.createElement('div');
      sep.className = 'st-am-ctx-sep';
      menu.appendChild(sep);
      continue;
    }
    const btn = targetDoc.createElement('button');
    btn.type = 'button';
    btn.className = `st-am-ctx-item${item.danger ? ' is-danger' : ''}`;
    btn.textContent = item.label || '';
    btn.disabled = Boolean(item.disabled);
    btn.addEventListener('click', (ev) => {
      ev.stopPropagation();
      closeContextMenu();
      item.onClick?.();
    });
    menu.appendChild(btn);
  }

  targetDoc.body.appendChild(menu);
  const rect = menu.getBoundingClientRect();
  const left = Math.min(Math.max(4, x), targetWin.innerWidth - rect.width - 4);
  const top = Math.min(Math.max(4, y), targetWin.innerHeight - rect.height - 4);
  menu.style.left = `${left}px`;
  menu.style.top = `${top}px`;

  const onDown = (ev: MouseEvent) => {
    if (!menu.contains(ev.target as Node)) closeContextMenu();
  };
  const menuButtons = () =>
    Array.from(menu.querySelectorAll<HTMLButtonElement>('.st-am-ctx-item:not(:disabled)'));
  const onKey = (ev: KeyboardEvent) => {
    if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      closeContextMenu();
      return;
    }
    const btns = menuButtons();
    if (!btns.length) return;
    const cur = btns.indexOf(targetDoc.activeElement as HTMLButtonElement);
    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      btns[(cur + 1 + btns.length) % btns.length].focus();
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      btns[(cur - 1 + btns.length) % btns.length].focus();
    } else if (ev.key === 'Home') {
      ev.preventDefault();
      btns[0].focus();
    } else if (ev.key === 'End') {
      ev.preventDefault();
      btns[btns.length - 1].focus();
    }
  };
  const onBlurOrResize = () => closeContextMenu();
  const onScrollOrWheel = (ev: Event) => {
    if (!menu.contains(ev.target as Node)) closeContextMenu();
  };
  targetWin.addEventListener('mousedown', onDown, true);
  targetWin.addEventListener('keydown', onKey, true);
  targetWin.addEventListener('blur', onBlurOrResize);
  targetWin.addEventListener('resize', onBlurOrResize);
  targetWin.addEventListener('scroll', onScrollOrWheel, true);
  targetWin.addEventListener('wheel', onScrollOrWheel, true);
  activeContextMenu = menu;
  activeContextCleanup = () => {
    targetWin.removeEventListener('mousedown', onDown, true);
    targetWin.removeEventListener('keydown', onKey, true);
    targetWin.removeEventListener('blur', onBlurOrResize);
    targetWin.removeEventListener('resize', onBlurOrResize);
    targetWin.removeEventListener('scroll', onScrollOrWheel, true);
    targetWin.removeEventListener('wheel', onScrollOrWheel, true);
  };
  const firstBtn = menuButtons()[0];
  firstBtn?.focus();
}

function folderIconSvg(key: AssetFolderKey): string {
  const color =
    key === 'places'
      ? '#3b82d6'
      : key === 'images'
        ? '#2ea043'
        : key === 'meshes'
          ? '#d98e00'
          : key === 'packages'
            ? '#7c5cdb'
            : key === 'audio'
              ? '#e05252'
              : '#0097a7';
  return `<svg width="26" height="22" viewBox="0 0 24 20" fill="none" aria-hidden="true">
    <path d="M1 4.5C1 3.12 2.12 2 3.5 2H9l2 2.5h9.5C21.88 4.5 23 5.62 23 7v9.5c0 1.38-1.12 2.5-2.5 2.5h-17C2.12 19 1 17.88 1 16.5V4.5z" fill="${color}" fill-opacity="0.18" stroke="${color}" stroke-width="1.5"/>
  </svg>`;
}

function assetIconSvg(folder: AssetFolderKey): string {
  if (folder === 'places') {
    return `<svg width="16" height="16" viewBox="0 0 16 16" fill="none" aria-hidden="true"><rect x="2" y="2" width="12" height="12" rx="2" stroke="#3b82d6" stroke-width="1.4"/><path d="M5 10l2-2 2 2 3-4" stroke="#3b82d6" stroke-width="1.3"/></svg>`;
  }
  if (folder === 'images') {
    return `<svg width="16" height="16" viewBox="0 0 16 16" fill="none" aria-hidden="true"><rect x="2" y="3" width="12" height="10" rx="1.5" stroke="#2ea043" stroke-width="1.4"/><circle cx="5.5" cy="6.5" r="1.2" fill="#2ea043"/><path d="M3 12l3.5-3.5L9 11l2-2 2 3" stroke="#2ea043" stroke-width="1.2"/></svg>`;
  }
  if (folder === 'meshes') {
    return `<svg width="16" height="16" viewBox="0 0 16 16" fill="none" aria-hidden="true"><path d="M8 2l5.5 3v6L8 14l-5.5-3V5L8 2z" stroke="#d98e00" stroke-width="1.4"/><path d="M8 8v6M8 8l5.5-3M8 8L2.5 5" stroke="#d98e00" stroke-width="1.1"/></svg>`;
  }
  if (folder === 'packages') {
    return `<svg width="16" height="16" viewBox="0 0 16 16" fill="none" aria-hidden="true"><path d="M8 2l5 2.6v6.8L8 14l-5-2.6V4.6L8 2z" stroke="#7c5cdb" stroke-width="1.4"/><path d="M5.5 3.3l5 2.6" stroke="#7c5cdb" stroke-width="1.2"/></svg>`;
  }
  if (folder === 'audio') {
    return `<svg width="16" height="16" viewBox="0 0 16 16" fill="none" aria-hidden="true"><path d="M3 6h2.5L9 3v10L5.5 10H3V6z" stroke="#e05252" stroke-width="1.3"/><path d="M11 5.5c1.1 1.4 1.1 3.6 0 5M13 4c1.8 2.2 1.8 5.8 0 8" stroke="#e05252" stroke-width="1.2"/></svg>`;
  }
  return `<svg width="16" height="16" viewBox="0 0 16 16" fill="none" aria-hidden="true"><rect x="2.5" y="2.5" width="11" height="11" rx="2" stroke="#0097a7" stroke-width="1.4"/><path d="M8 5v6M5 8h6" stroke="#0097a7" stroke-width="1.3"/></svg>`;
}

function scriptIconSvg(className: string): string {
  const color =
    className === 'LocalScript'
      ? '#2f6fbf'
      : className === 'ModuleScript'
        ? '#7c5cdb'
        : '#3d9970';
  return `<svg width="15" height="15" viewBox="0 0 16 16" fill="none" aria-hidden="true">
    <path d="M3 2h7l3 3v9H3V2z" fill="${color}" fill-opacity="0.16" stroke="${color}" stroke-width="1.3"/>
    <path d="M6 8h4M6 10.5h3" stroke="${color}" stroke-width="1.2"/>
  </svg>`;
}

export interface ParsedCustomMesh {
  name: string;
  vertices: Float32Array;
  normals: Float32Array;
  vertexCount: number;
  triangleCount: number;
  bounds: { sx: number; sy: number; sz: number };
}

interface AssetUploadJob {
  key: string;
  file: File;
  entryId: number;
  folder: AssetFolderKey;
  status: 'uploading' | 'uploaded' | 'failed';
  error?: string;
  attempts: number;
}

const importedMeshStore = new Map<string, ParsedCustomMesh>();
const importedAudioStore = new Map<string, string>();
const assetUploadJobs = new Map<string, AssetUploadJob>();
const universePlacesCache = new Map<string, AssetManagerEntry[]>();
const universePlacesFetched = new Set<string>();
const creatorInventoryCache = new Map<AssetFolderKey, AssetManagerEntry[]>();
const creatorInventoryFetched = new Set<AssetFolderKey>();
const creatorInventoryCursors = new Map<AssetFolderKey, string>();
const creatorInventoryLoadingMore = new Set<AssetFolderKey>();

function uploadTypeForFolder(folder: AssetFolderKey): string {
  if (folder === 'images') return 'Image';
  if (folder === 'meshes') return 'Mesh';
  if (folder === 'audio') return 'Audio';
  if (folder === 'places') return 'Place';
  return 'Model';
}

const FOLDER_TO_INVENTORY_ASSET_TYPES: Partial<Record<AssetFolderKey, string>> = {
  images: 'Image,Decal',
  meshes: 'MeshPart,Mesh',
  audio: 'Audio',
  models: 'Model',
  packages: 'Model',
};

const FOLDER_TO_CREATIONS_TYPE_ID: Partial<Record<AssetFolderKey, number>> = {
  images: 13,
  meshes: 40,
  audio: 3,
  models: 10,
  packages: 10,
};

export function buildAssetDragPayloads(targets: AssetManagerEntry[]): {
  robloxAssetJson: string;
  plainText: string;
} {
  const items = targets.map((t) => {
    const aid = t.assetId && t.assetId !== '0' ? t.assetId : String(t.id);
    return {
      id: t.id,
      assetId: aid,
      name: t.name,
      className: t.className,
      folder: t.folder,
      uri: `rbxassetid://${aid}`,
    };
  });
  const first = items[0];
  const payload =
    items.length === 1
      ? { ...first, multi: false, count: 1, items }
      : { multi: true, count: items.length, items };
  return {
    robloxAssetJson: JSON.stringify(payload),
    plainText: items.map((i) => i.uri).join('\n'),
  };
}

export function parseObjMesh(name: string, text: string): ParsedCustomMesh | null {
  const positions: number[] = [];
  const normalsIn: number[] = [];
  const outPos: number[] = [];
  const outNorm: number[] = [];
  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;

  const lines = text.split(/\r?\n/);
  for (const rawLine of lines) {
    const line = rawLine.trim();
    if (!line || line.startsWith('#')) continue;
    const parts = line.split(/\s+/);
    if (parts[0] === 'v' && parts.length >= 4) {
      const x = Number(parts[1]);
      const y = Number(parts[2]);
      const z = Number(parts[3]);
      if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) {
        positions.push(x, y, z);
        if (x < minX) minX = x;
        if (y < minY) minY = y;
        if (z < minZ) minZ = z;
        if (x > maxX) maxX = x;
        if (y > maxY) maxY = y;
        if (z > maxZ) maxZ = z;
      }
    } else if (parts[0] === 'vn' && parts.length >= 4) {
      const nx = Number(parts[1]);
      const ny = Number(parts[2]);
      const nz = Number(parts[3]);
      if (Number.isFinite(nx) && Number.isFinite(ny) && Number.isFinite(nz)) {
        const nl = Math.hypot(nx, ny, nz);
        if (nl > 1e-8) normalsIn.push(nx / nl, ny / nl, nz / nl);
        else normalsIn.push(0, 1, 0);
      }
    } else if (parts[0] === 'f' && parts.length >= 4) {
      if (outPos.length >= 900000) continue; // Cap at 100,000 triangles for browser memory safety.
      const vCount = positions.length / 3;
      const nCount = normalsIn.length / 3;
      const faceVerts: Array<{ vi: number; ni: number }> = [];
      for (let i = 1; i < parts.length; i += 1) {
        const segs = parts[i].split('/');
        let vi = parseInt(segs[0], 10);
        if (!Number.isFinite(vi) || vi === 0) continue;
        vi = vi < 0 ? vCount + vi : vi - 1;
        if (vi < 0 || vi >= vCount) continue;
        let ni = segs.length >= 3 && segs[2] ? parseInt(segs[2], 10) : 0;
        ni = Number.isFinite(ni) && ni !== 0 ? (ni < 0 ? nCount + ni : ni - 1) : -1;
        if (ni < 0 || ni >= nCount) ni = -1;
        faceVerts.push({ vi, ni });
      }
      for (let i = 1; i + 1 < faceVerts.length; i += 1) {
        if (outPos.length >= 900000) break;
        const tri = [faceVerts[0], faceVerts[i], faceVerts[i + 1]];
        const p0 = tri[0].vi * 3;
        const p1 = tri[1].vi * 3;
        const p2 = tri[2].vi * 3;
        const ax = positions[p1] - positions[p0];
        const ay = positions[p1 + 1] - positions[p0 + 1];
        const az = positions[p1 + 2] - positions[p0 + 2];
        const bx = positions[p2] - positions[p0];
        const by = positions[p2 + 1] - positions[p0 + 1];
        const bz = positions[p2 + 2] - positions[p0 + 2];
        let fnx = ay * bz - az * by;
        let fny = az * bx - ax * bz;
        let fnz = ax * by - ay * bx;
        const len = Math.hypot(fnx, fny, fnz);
        if (len > 1e-8) {
          fnx /= len;
          fny /= len;
          fnz /= len;
        } else {
          fnx = 0;
          fny = 1;
          fnz = 0;
        }
        for (const v of tri) {
          outPos.push(positions[v.vi * 3], positions[v.vi * 3 + 1], positions[v.vi * 3 + 2]);
          if (v.ni >= 0) {
            outNorm.push(normalsIn[v.ni * 3], normalsIn[v.ni * 3 + 1], normalsIn[v.ni * 3 + 2]);
          } else {
            outNorm.push(fnx, fny, fnz);
          }
        }
      }
    }
  }

  const vertexCount = outPos.length / 3;
  const triangleCount = Math.floor(vertexCount / 3);
  if (triangleCount === 0) return null;
  const sx = Number.isFinite(maxX - minX) ? Math.max(0.05, maxX - minX) : 1;
  const sy = Number.isFinite(maxY - minY) ? Math.max(0.05, maxY - minY) : 1;
  const sz = Number.isFinite(maxZ - minZ) ? Math.max(0.05, maxZ - minZ) : 1;
  return {
    name,
    vertices: new Float32Array(outPos),
    normals: new Float32Array(outNorm),
    vertexCount,
    triangleCount,
    bounds: { sx, sy, sz },
  };
}

function formatByteSize(bytes?: number): string {
  if (!bytes || !Number.isFinite(bytes) || bytes <= 0) return '-';
  if (bytes < 1024) return `${bytes} B`;
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  if (bytes < 1024 * 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
  return `${(bytes / (1024 * 1024 * 1024)).toFixed(2)} GB`;
}

export function classifyExplorerNode(node: StudioPluginExplorerNode): AssetFolderKey | null {
  const cls = node.className;
  if (
    cls === 'Decal' ||
    cls === 'Texture' ||
    cls === 'ImageLabel' ||
    cls === 'ImageButton' ||
    cls === 'SurfaceAppearance' ||
    cls === 'MaterialVariant' ||
    cls === 'Sky' ||
    cls === 'Clouds' ||
    cls === 'VideoFrame' ||
    cls === 'Shirt' ||
    cls === 'Pants' ||
    cls === 'ShirtGraphic'
  ) {
    return 'images';
  }
  if (
    cls === 'MeshPart' ||
    cls === 'SpecialMesh' ||
    cls === 'FileMesh' ||
    cls === 'CharacterMesh' ||
    cls === 'BlockMesh' ||
    cls === 'CylinderMesh' ||
    cls === 'TriangleMeshPart' ||
    cls === 'WrapTarget' ||
    cls === 'WrapLayer' ||
    cls === 'UnionOperation' ||
    cls === 'IntersectOperation' ||
    cls === 'NegateOperation' ||
    cls === 'PartOperation'
  ) {
    return 'meshes';
  }
  if (cls === 'PackageLink') {
    return 'packages';
  }
  if (
    cls === 'Sound' ||
    cls === 'SoundGroup' ||
    cls === 'AudioPlayer' ||
    cls === 'AudioEmitter' ||
    cls === 'AudioListener' ||
    cls === 'AudioDeviceInput' ||
    cls === 'AudioDeviceOutput' ||
    cls === 'AudioFader' ||
    cls === 'AudioEqualizer' ||
    cls === 'AudioCompressor' ||
    cls === 'AudioReverb' ||
    cls === 'AudioChorus' ||
    cls === 'AudioDistortion' ||
    cls === 'AudioEcho' ||
    cls === 'AudioFlanger' ||
    cls === 'AudioPitchShifter' ||
    cls === 'AudioAnalyzer' ||
    cls === 'AudioFilter' ||
    cls === 'AudioLimiter' ||
    cls === 'AudioChannelSplitter' ||
    cls === 'AudioChannelMixer' ||
    cls === 'AudioWindSynthesizer' ||
    cls === 'AudioGate' ||
    cls === 'AudioRecorder' ||
    cls === 'AudioTextToSpeech' ||
    cls === 'AudioSpeechToText'
  ) {
    return 'audio';
  }
  if (
    cls === 'Model' ||
    cls === 'Tool' ||
    cls === 'Accessory' ||
    cls === 'Hat' ||
    cls === 'HopperBin'
  ) {
    return 'models';
  }
  return null;
}

function collectLiveAssets(ctx: StudioPluginContext, persisted: PersistedAssetState): AssetManagerEntry[] {
  const state = ctx.getState();
  const removed = new Set(persisted.removed);
  const entries: AssetManagerEntry[] = [];
  const placeTitle = (state?.placeTitle || '').trim() || 'My Project';
  const placeId = Number(state?.placeId || state?.gameId || 0);

  if (state) {
    const placeKey = `place:${placeId || 1}`;
    if (!removed.has(placeKey)) {
      entries.push({
        id: placeId || 1,
        name: persisted.renames[placeKey] || placeTitle,
        folder: 'places',
        className: 'Place',
        source: 'place',
        assetId: String(placeId || 0),
        addedAt: 1,
        usedAt: persisted.usedAt[placeKey] || 1,
      });
    }
    const universeKey = String(state.gameId || state.placeId || '');
    const cachedPlaces = universeKey ? universePlacesCache.get(universeKey) : undefined;
    if (cachedPlaces) {
      for (const cp of cachedPlaces) {
        if (cp.id === (placeId || 1)) continue;
        const cpKey = `place:${cp.id}`;
        if (removed.has(cpKey)) continue;
        entries.push({
          ...cp,
          name: persisted.renames[cpKey] || cp.name,
          usedAt: persisted.usedAt[cpKey] || cp.usedAt || 1,
        });
      }
    }
  }

  for (const node of state?.explorer || []) {
    const folder = classifyExplorerNode(node);
    if (!folder) continue;
    const key = `${folder}:${node.id}`;
    if (removed.has(key)) continue;
    const pkgAuto = folder === 'packages' ? Boolean(persisted.packageAutoUpdate?.[key]) : undefined;
    entries.push({
      id: node.id,
      name: persisted.renames[key] || node.name,
      folder,
      className: node.className,
      source: 'workspace',
      assetId: String(node.id),
      addedAt: node.id,
      usedAt: persisted.usedAt[key] || node.id,
      autoUpdate: pkgAuto,
      packageVersion: folder === 'packages' ? 1 : undefined,
      packageStatus: folder === 'packages' ? 'up-to-date' : undefined,
    });
  }

  for (const imp of persisted.imported) {
    const key = `${imp.folder}:${imp.id}`;
    if (removed.has(key)) continue;
    const job = assetUploadJobs.get(key);
    const pkgAuto =
      imp.folder === 'packages'
        ? (persisted.packageAutoUpdate?.[key] ?? Boolean(imp.autoUpdate))
        : imp.autoUpdate;
    entries.push({
      ...imp,
      name: persisted.renames[key] || imp.name,
      usedAt: persisted.usedAt[key] || imp.usedAt || imp.addedAt,
      autoUpdate: pkgAuto,
      uploadStatus: job?.status ?? imp.uploadStatus,
      uploadError: job?.error ?? imp.uploadError,
    });
  }

  const seenKeys = new Set(entries.map((e) => entryKey(e)));
  for (const [, invItems] of creatorInventoryCache.entries()) {
    for (const inv of invItems) {
      const key = entryKey(inv);
      if (removed.has(key) || seenKeys.has(key)) continue;
      seenKeys.add(key);
      const pkgAuto =
        inv.folder === 'packages'
          ? (persisted.packageAutoUpdate?.[key] ?? Boolean(inv.autoUpdate))
          : inv.autoUpdate;
      entries.push({
        ...inv,
        name: persisted.renames[key] || inv.name,
        usedAt: persisted.usedAt[key] || inv.usedAt || inv.addedAt,
        autoUpdate: pkgAuto,
      });
    }
  }

  return entries;
}

function resolveDisplayAssetId(entry: AssetManagerEntry): string {
  if (entry.assetId && entry.assetId !== '0') return entry.assetId;
  if (entry.source !== 'place' && entry.id > 0) return String(entry.id);
  return '';
}

function entryKey(entry: AssetManagerEntry): string {
  return entry.source === 'place' ? `place:${entry.id}` : `${entry.folder}:${entry.id}`;
}

function copyTextToClipboard(
  text: string,
  onDone: (ok: boolean) => void,
  doc?: Document | null,
): void {
  const tryExecCommand = (): boolean => {
    const targetDoc = doc || (typeof document !== 'undefined' ? document : null);
    if (!targetDoc || !targetDoc.body) return false;
    const ta = targetDoc.createElement('textarea');
    ta.value = text;
    ta.setAttribute('readonly', 'true');
    ta.style.position = 'fixed';
    ta.style.opacity = '0';
    ta.style.pointerEvents = 'none';
    targetDoc.body.appendChild(ta);
    ta.select();
    let ok = false;
    try {
      ok = Boolean(targetDoc.execCommand && targetDoc.execCommand('copy'));
    } catch {
      ok = false;
    } finally {
      ta.remove();
    }
    return ok;
  };
  const targetDoc = doc || (typeof document !== 'undefined' ? document : null);
  const targetNav = targetDoc?.defaultView?.navigator ?? (typeof navigator !== 'undefined' ? navigator : null);
  if (targetNav && targetNav.clipboard && typeof targetNav.clipboard.writeText === 'function') {
    targetNav.clipboard.writeText(text).then(
      () => onDone(true),
      () => onDone(tryExecCommand()),
    );
    return;
  }
  onDone(tryExecCommand());
}

function openConfirmDialog(
  title: string,
  message: string,
  confirmLabel: string,
  cancelLabel: string,
  onConfirm: () => void,
  danger = false,
  doc?: Document | null,
): void {
  const targetDoc = doc || (typeof document !== 'undefined' ? document : null);
  if (!targetDoc || !targetDoc.body) return;
  const targetWin = targetDoc.defaultView || (typeof window !== 'undefined' ? window : null);
  if (!targetWin) return;
  const backdrop = targetDoc.createElement('div');
  backdrop.className = 'st-am-dialog-backdrop';
  backdrop.addEventListener('contextmenu', (ev) => ev.preventDefault());

  const dialog = targetDoc.createElement('div');
  dialog.className = 'st-am-dialog';
  dialog.setAttribute('role', 'dialog');
  dialog.setAttribute('aria-modal', 'true');
  dialog.style.maxWidth = '400px';
  dialog.innerHTML = `
    <div class="st-am-dialog-header">
      <span>${escapeHtml(title)}</span>
      <button type="button" class="st-am-icon-btn" data-am-close="1" aria-label="Close">${AM_SVG.close}</button>
    </div>
    <div class="st-am-dialog-body">
      <div style="white-space:pre-line">${escapeHtml(message)}</div>
    </div>
    <div class="st-am-dialog-footer" style="justify-content:flex-end">
      <button type="button" class="st-am-btn" data-am-cancel="1">${escapeHtml(cancelLabel)}</button>
      <button type="button" class="st-am-btn ${danger ? 'st-am-btn-danger' : 'st-am-btn-primary'}" data-am-confirm="1">${escapeHtml(confirmLabel)}</button>
    </div>
  `;
  backdrop.appendChild(dialog);
  targetDoc.body.appendChild(backdrop);

  const previouslyFocused = targetDoc.activeElement as HTMLElement | null;
  const onKey = (ev: KeyboardEvent) => {
    if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      close();
    }
  };
  const close = () => {
    targetWin.removeEventListener('keydown', onKey, true);
    backdrop.remove();
    if (previouslyFocused && previouslyFocused.isConnected && typeof previouslyFocused.focus === 'function') {
      previouslyFocused.focus();
    }
  };
  targetWin.addEventListener('keydown', onKey, true);
  backdrop.addEventListener('mousedown', (ev) => {
    if (ev.target === backdrop) close();
  });
  dialog.querySelector('[data-am-close]')?.addEventListener('click', close);
  const cancelBtn = dialog.querySelector<HTMLButtonElement>('[data-am-cancel]');
  const confirmBtn = dialog.querySelector<HTMLButtonElement>('[data-am-confirm]');
  cancelBtn?.addEventListener('click', close);
  confirmBtn?.addEventListener('click', () => {
    close();
    onConfirm();
  });
  (danger ? cancelBtn : confirmBtn)?.focus();
}

function openRenameDialog(
  currentName: string,
  onSave: (nextName: string) => void,
  doc?: Document | null,
): void {
  const targetDoc = doc || (typeof document !== 'undefined' ? document : null);
  if (!targetDoc || !targetDoc.body) return;
  const targetWin = targetDoc.defaultView || (typeof window !== 'undefined' ? window : null);
  if (!targetWin) return;
  const backdrop = targetDoc.createElement('div');
  backdrop.className = 'st-am-dialog-backdrop';
  backdrop.addEventListener('contextmenu', (ev) => ev.preventDefault());

  const dialog = targetDoc.createElement('div');
  dialog.className = 'st-am-dialog';
  dialog.setAttribute('role', 'dialog');
  dialog.setAttribute('aria-modal', 'true');
  dialog.style.maxWidth = '360px';
  dialog.innerHTML = `
    <div class="st-am-dialog-header">
      <span>Rename</span>
      <button type="button" class="st-am-icon-btn" data-am-close="1" aria-label="Close">${AM_SVG.close}</button>
    </div>
    <div class="st-am-dialog-body">
      <input type="text" class="st-am-text-input" data-am-rename-input="1" value="${escapeHtml(currentName)}" />
    </div>
    <div class="st-am-dialog-footer" style="justify-content:flex-end">
      <button type="button" class="st-am-btn" data-am-cancel="1">Cancel</button>
      <button type="button" class="st-am-btn st-am-btn-primary" data-am-save="1">Rename</button>
    </div>
  `;
  backdrop.appendChild(dialog);
  targetDoc.body.appendChild(backdrop);

  const input = dialog.querySelector<HTMLInputElement>('[data-am-rename-input]');
  const saveBtn = dialog.querySelector<HTMLButtonElement>('[data-am-save]');
  const syncSaveState = () => {
    if (saveBtn) saveBtn.disabled = !(input?.value || '').trim();
  };
  const previouslyFocused = targetDoc.activeElement as HTMLElement | null;
  const onKey = (ev: KeyboardEvent) => {
    if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      close();
    }
  };
  const close = () => {
    targetWin.removeEventListener('keydown', onKey, true);
    backdrop.remove();
    if (previouslyFocused && previouslyFocused.isConnected && typeof previouslyFocused.focus === 'function') {
      previouslyFocused.focus();
    }
  };
  const submit = () => {
    const val = (input?.value || '').trim();
    if (!val) return;
    onSave(val);
    close();
  };

  targetWin.addEventListener('keydown', onKey, true);
  backdrop.addEventListener('mousedown', (ev) => {
    if (ev.target === backdrop) close();
  });
  dialog.querySelector('[data-am-close]')?.addEventListener('click', close);
  dialog.querySelector('[data-am-cancel]')?.addEventListener('click', close);
  saveBtn?.addEventListener('click', submit);
  input?.addEventListener('input', syncSaveState);
  input?.addEventListener('keydown', (ev) => {
    if (isImeComposingEvent(ev)) return;
    if (ev.key === 'Enter') {
      ev.preventDefault();
      ev.stopPropagation();
      submit();
    } else if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      close();
    }
  });
  syncSaveState();
  input?.focus();
  input?.select();
}

function classifyImportedFile(file: File): AssetFolderKey {
  const name = file.name.toLowerCase();
  if (file.type.startsWith('image/') || /\.(png|jpe?g|webp|gif|bmp|tga|tiff?)$/.test(name)) return 'images';
  if (file.type.startsWith('audio/') || /\.(mp3|ogg|wav|flac|m4a|aac|opus)$/.test(name)) return 'audio';
  if (/\.(obj|fbx|gltf|glb|mesh|stl|dae)$/.test(name)) return 'meshes';
  if (/\.(rbxl|rbxlx)$/.test(name)) return 'places';
  return 'models';
}

/* -------------------------------------------------------------------------- */
/* 1. Asset Manager                                                           */
/* -------------------------------------------------------------------------- */

interface AssetManagerUiState {
  currentFolder: AssetFolderKey | null;
  history: Array<AssetFolderKey | null>;
  historyIndex: number;
  viewMode: AssetViewMode;
  sortMode: AssetSortMode;
  query: string;
  selectedId: string | null;
  selectedIds: string[];
  anchorId: string | null;
  sidebarOpen: boolean;
}

const AM_SVG = {
  sidebar: '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><rect x="2" y="2.5" width="12" height="11" rx="1.5"/><line x1="6" y1="2.5" x2="6" y2="13.5"/></svg>',
  back: '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round"><polyline points="10 3.5 5.5 8 10 12.5"/></svg>',
  fwd: '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round"><polyline points="6 3.5 10.5 8 6 12.5"/></svg>',
  crumbSep: '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round"><polyline points="6 4 10 8 6 12"/></svg>',
  import: '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><path d="M8 10V2.5"/><polyline points="5 5.5 8 2.5 11 5.5"/><path d="M2.5 10.5v2a1 1 0 0 0 1 1h9a1 1 0 0 0 1-1v-2"/></svg>',
  search: '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round"><circle cx="7" cy="7" r="4.25"/><line x1="10.2" y1="10.2" x2="13.5" y2="13.5"/></svg>',
  grid: '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.4" stroke-linejoin="round"><rect x="2.5" y="2.5" width="4.2" height="4.2" rx="0.8"/><rect x="9.3" y="2.5" width="4.2" height="4.2" rx="0.8"/><rect x="2.5" y="9.3" width="4.2" height="4.2" rx="0.8"/><rect x="9.3" y="9.3" width="4.2" height="4.2" rx="0.8"/></svg>',
  list: '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round"><line x1="3" y1="4.2" x2="13" y2="4.2"/><line x1="3" y1="8" x2="13" y2="8"/><line x1="3" y1="11.8" x2="13" y2="11.8"/></svg>',
  refresh: '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"><path d="M13 8a5 5 0 1 1-1.46-3.54L13 6"/><polyline points="13 2.5 13 6 9.5 6"/></svg>',
  close: '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round"><line x1="4" y1="4" x2="12" y2="12"/><line x1="12" y1="4" x2="4" y2="12"/></svg>',
  copy: '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.4" stroke-linejoin="round"><rect x="5.5" y="5.5" width="7.5" height="8" rx="1"/><path d="M10.5 5.5V3.5a1 1 0 0 0-1-1h-6a1 1 0 0 0-1 1v7a1 1 0 0 0 1 1h2"/></svg>',
  allAssets: '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.4" stroke-linejoin="round"><path d="M2 4.5a1 1 0 0 1 1-1h3.2l1.2 1.5H13a1 1 0 0 1 1 1v6.5a1 1 0 0 1-1 1H3a1 1 0 0 1-1-1z"/></svg>',
};

function formatAssetDate(ts: number): string {
  // Reject unset or epoch-relative placeholder timestamps that format as 1970-01-01.
  if (!ts || !Number.isFinite(ts) || ts < 946684800000) return '-';
  try {
    return new Date(ts).toISOString().slice(0, 10);
  } catch {
    return '-';
  }
}

const amStateMap = new WeakMap<HTMLElement, AssetManagerUiState>();

export function renderAssetManagerView(container: HTMLElement | null, ctx: StudioPluginContext): void {
  if (!container) return;
  const doc = container.ownerDocument || document;
  const win = doc.defaultView || (typeof window !== 'undefined' ? window : null);
  injectPluginStyles(doc);

  const persisted = readAssetState(win);
  let ui = amStateMap.get(container);
  if (!ui) {
    const initialW = container.getBoundingClientRect().width || 0;
    ui = {
      currentFolder: null,
      history: [null],
      historyIndex: 0,
      viewMode: persisted.viewMode || 'grid',
      sortMode: persisted.sortMode || 'name-asc',
      query: '',
      selectedId: null,
      selectedIds: [],
      anchorId: null,
      sidebarOpen: initialW === 0 || initialW >= 480,
    };
    amStateMap.set(container, ui);
  }

  const clearSelection = () => {
    ui!.selectedId = null;
    ui!.selectedIds = [];
    ui!.anchorId = null;
  };

  const setSingleSelection = (key: string) => {
    ui!.selectedId = key;
    ui!.selectedIds = [key];
    ui!.anchorId = key;
  };

  const navigateTo = (folder: AssetFolderKey | null) => {
    if (ui!.currentFolder === folder) return;
    ui!.history = ui!.history.slice(0, ui!.historyIndex + 1);
    ui!.history.push(folder);
    ui!.historyIndex = ui!.history.length - 1;
    ui!.currentFolder = folder;
    clearSelection();
    renderAssetManagerView(container, ctx);
  };

  const allEntries = collectLiveAssets(ctx, persisted);
  const placeTitle = (ctx.getState()?.placeTitle || '').trim() || 'My Project';
  const universeIdForPlaces = String(ctx.getState()?.gameId || ctx.getState()?.placeId || '');
  if (
    universeIdForPlaces &&
    universeIdForPlaces !== '0' &&
    !universePlacesFetched.has(universeIdForPlaces) &&
    typeof fetch === 'function'
  ) {
    universePlacesFetched.add(universeIdForPlaces);
    void (async () => {
      try {
        const uid = encodeURIComponent(universeIdForPlaces);
        const candidates = [
          `/universes/v2/universes/${uid}/places?limit=50`,
          `/v1/universes/${uid}/places?limit=50`,
          `/develop/v1/universes/${uid}/places?limit=50`,
        ];
        let resp: Response | null = null;
        for (const url of candidates) {
          const r = await fetch(url, {
            credentials: 'include',
            headers: { Accept: 'application/json' },
          });
          if (r.ok) {
            resp = r;
            break;
          }
        }
        if (!resp) return;
        const json = (await resp.json().catch(() => null)) as Record<string, unknown> | null;
        const rows = Array.isArray(json?.data) ? json!.data : [];
        const parsedPlaces: AssetManagerEntry[] = [];
        for (const row of rows) {
          if (!row || typeof row !== 'object') continue;
          const obj = row as Record<string, unknown>;
          const pid = Number(obj.id || obj.placeId || 0);
          const pname = String(obj.name || '').trim();
          if (!pid || !pname) continue;
          parsedPlaces.push({
            id: pid,
            name: pname,
            folder: 'places',
            className: 'Place',
            source: 'place',
            assetId: String(pid),
            addedAt: 1,
            usedAt: 1,
          });
        }
        if (parsedPlaces.length > 0) {
          universePlacesCache.set(universeIdForPlaces, parsedPlaces);
          if (container.isConnected) renderAssetManagerView(container, ctx);
        }
      } catch {
        // Best-effort sync; keep local place entry intact.
      }
    })();
  }
  const fetchCreatorInventoryPage = (folder: AssetFolderKey, pageToken?: string) => {
    const assetTypes = FOLDER_TO_INVENTORY_ASSET_TYPES[folder];
    if (!assetTypes || typeof fetch !== 'function') return;
    if (pageToken) creatorInventoryLoadingMore.add(folder);
    const tokenParam = pageToken ? `&pageToken=${encodeURIComponent(pageToken)}` : '';
    let shouldRerender = Boolean(pageToken);
    void (async () => {
      try {
        let resp = await fetch(
          `/creator-inventory-api/v1/-/creator-inventory-items?filter=${encodeURIComponent(`assetTypes=${assetTypes}`)}&maxPageSize=50${tokenParam}`,
          {
            credentials: 'include',
            headers: { Accept: 'application/json' },
          },
        );
        if (!resp.ok && FOLDER_TO_CREATIONS_TYPE_ID[folder]) {
          const cursorParam = pageToken ? `?cursor=${encodeURIComponent(pageToken)}` : '';
          resp = await fetch(
            `/toolbox-service/v1/creations/${FOLDER_TO_CREATIONS_TYPE_ID[folder]}${cursorParam}`,
            {
              credentials: 'include',
              headers: { Accept: 'application/json' },
            },
          );
        }
        if (!resp.ok) return;
        const json = (await resp.json().catch(() => null)) as Record<string, unknown> | null;
        const rows = Array.isArray(json?.creatorInventoryItems)
          ? (json!.creatorInventoryItems as unknown[])
          : Array.isArray(json?.data)
            ? (json!.data as unknown[])
            : [];
        const nextCursor = String(json?.nextPageToken || json?.nextPageCursor || '').trim();
        if (nextCursor) {
          creatorInventoryCursors.set(folder, nextCursor);
          shouldRerender = true;
        } else {
          creatorInventoryCursors.delete(folder);
        }
        const parsed: AssetManagerEntry[] = [];
        for (const row of rows) {
          if (!row || typeof row !== 'object') continue;
          const obj = row as Record<string, unknown>;
          const aid = Number(obj.assetId || obj.id || 0);
          const name = String(obj.displayName || obj.name || '').trim();
          if (!aid || !name) continue;
          if (folder === 'packages' && obj.isPackage === false) continue;
          const className =
            folder === 'images'
              ? 'ImageLabel'
              : folder === 'meshes'
                ? 'MeshPart'
                : folder === 'audio'
                  ? 'Sound'
                  : folder === 'packages'
                    ? 'PackageLink'
                    : 'Model';
          const tsRaw = obj.createdUtc || obj.created || obj.updatedUtc;
          const addedAt = typeof tsRaw === 'string' ? Date.parse(tsRaw) || aid : Number(tsRaw) || aid;
          const thumbRaw = obj.thumbnailUrl || obj.iconUrl || obj.imageUrl;
          const dataUrl = typeof thumbRaw === 'string' && thumbRaw.trim() ? thumbRaw.trim() : undefined;
          parsed.push({
            id: aid,
            name,
            folder,
            className,
            source: 'inventory',
            assetId: String(aid),
            addedAt,
            usedAt: addedAt,
            dataUrl,
            autoUpdate: folder === 'packages' ? Boolean(obj.autoUpdate) : undefined,
            packageVersion:
              folder === 'packages'
                ? Number(obj.versionNumber || obj.packageVersion || 1)
                : undefined,
            packageStatus:
              folder === 'packages'
                ? (obj.hasUpdate ? 'update-available' : 'up-to-date')
                : undefined,
          });
        }
        const existing = pageToken ? (creatorInventoryCache.get(folder) || []).slice() : [];
        const seenIds = new Set(existing.map((e) => e.id));
        let changed = false;
        for (const item of parsed) {
          if (!seenIds.has(item.id)) {
            seenIds.add(item.id);
            existing.push(item);
            changed = true;
          }
        }
        if (changed || !pageToken) {
          creatorInventoryCache.set(folder, existing);
        }
        if (changed) shouldRerender = true;
      } catch {
        // Best-effort Creator Inventory API sync; local/workspace assets remain intact.
      } finally {
        creatorInventoryLoadingMore.delete(folder);
        if (shouldRerender && container.isConnected) renderAssetManagerView(container, ctx);
      }
    })();
  };

  const activeInventoryFolder = ui.currentFolder;
  if (
    activeInventoryFolder &&
    FOLDER_TO_INVENTORY_ASSET_TYPES[activeInventoryFolder] &&
    !creatorInventoryFetched.has(activeInventoryFolder)
  ) {
    creatorInventoryFetched.add(activeInventoryFolder);
    fetchCreatorInventoryPage(activeInventoryFolder);
  }

  const activeFolderDef = ASSET_FOLDERS.find((f) => f.key === ui!.currentFolder) || null;
  const queryLower = ui!.query.trim().toLowerCase();

  const prevFolder = container.dataset.amLastFolder ?? '';
  const nextFolderKey = ui.currentFolder ?? '';
  const sameFolder = prevFolder === nextFolderKey;
  const prevBodyScroll = sameFolder ? (container.querySelector<HTMLElement>('.st-am-body')?.scrollTop ?? 0) : 0;
  const prevSidebarScroll = container.querySelector<HTMLElement>('.st-am-sidebar')?.scrollTop ?? 0;
  container.dataset.amLastFolder = nextFolderKey;

  const sortEntries = (list: AssetManagerEntry[]): AssetManagerEntry[] => {
    const copy = list.slice();
    const cmpName = (a: AssetManagerEntry, b: AssetManagerEntry) =>
      a.name.localeCompare(b.name, undefined, { numeric: true, sensitivity: 'base' });
    if (ui!.sortMode === 'name-asc') copy.sort((a, b) => cmpName(a, b) || a.id - b.id);
    else if (ui!.sortMode === 'name-desc') copy.sort((a, b) => cmpName(b, a) || a.id - b.id);
    else if (ui!.sortMode === 'recent-added') copy.sort((a, b) => (b.addedAt - a.addedAt) || cmpName(a, b) || a.id - b.id);
    else copy.sort((a, b) => (b.usedAt - a.usedAt) || cmpName(a, b) || a.id - b.id);
    return copy;
  };

  const folderCount = (key: AssetFolderKey): number =>
    allEntries.filter((e) => e.folder === key).length;

  const visibleEntries = sortEntries(
    allEntries.filter((entry) => {
      if (ui!.currentFolder && entry.folder !== ui!.currentFolder) return false;
      if (queryLower) {
        return (
          entry.name.toLowerCase().includes(queryLower) ||
          entry.className.toLowerCase().includes(queryLower) ||
          entry.assetId.toLowerCase().includes(queryLower)
        );
      }
      return true;
    }),
  );

  const showRootFolders = ui.currentFolder === null && !queryLower;
  const visibleFolders = showRootFolders ? ASSET_FOLDERS : [];

  const canBack = ui.historyIndex > 0;
  const canForward = ui.historyIndex < ui.history.length - 1;
  const visibleKeySet = new Set(visibleEntries.map((e) => entryKey(e)));
  const validKeySet = showRootFolders ? new Set(allEntries.map((e) => entryKey(e))) : visibleKeySet;
  ui.selectedIds = ui.selectedIds.filter((k) => validKeySet.has(k));
  if (ui.selectedId && !validKeySet.has(ui.selectedId)) {
    ui.selectedId = ui.selectedIds[ui.selectedIds.length - 1] || null;
  } else if (ui.selectedId && !ui.selectedIds.includes(ui.selectedId)) {
    ui.selectedIds.push(ui.selectedId);
  }
  const selectedIdSet = new Set(ui.selectedIds);
  const selectedEntries = ui.selectedIds
    .map((k) => visibleEntries.find((e) => entryKey(e) === k))
    .filter((e): e is AssetManagerEntry => Boolean(e));
  const selectedEntry =
    selectedEntries.length === 1
      ? selectedEntries[0]
      : null;

  const containerW = container.getBoundingClientRect().width || 0;
  const showSidebar = ui.sidebarOpen && !(selectedEntries.length > 0 && containerW > 0 && containerW < 680);

  let uploadingJobsCount = 0;
  let failedJobsCount = 0;
  for (const job of assetUploadJobs.values()) {
    if (job.status === 'uploading') uploadingJobsCount += 1;
    else if (job.status === 'failed') failedJobsCount += 1;
  }
  const outdatedPackages =
    ui.currentFolder === 'packages'
      ? visibleEntries.filter((e) => e.packageStatus === 'update-available')
      : [];
  const nextInventoryCursor = ui.currentFolder ? creatorInventoryCursors.get(ui.currentFolder) || '' : '';
  const isLoadingMoreInventory = ui.currentFolder ? creatorInventoryLoadingMore.has(ui.currentFolder) : false;

  const renderEntryBadges = (entry: AssetManagerEntry): string => {
    const badges: string[] = [];
    if (entry.folder === 'packages') {
      if (entry.autoUpdate) {
        badges.push('<span class="st-am-status-pill" title="Auto-Update enabled">Auto-Update</span>');
      }
      if (entry.packageStatus === 'update-available') {
        badges.push('<span class="st-am-status-pill is-warn" title="Newer package version available">Update</span>');
      }
    }
    if (entry.uploadStatus === 'uploading') {
      badges.push('<span class="st-am-status-pill" title="Uploading to Roblox...">Uploading...</span>');
    } else if (entry.uploadStatus === 'failed') {
      badges.push(
        `<span class="st-am-status-pill is-danger" title="${escapeHtml(entry.uploadError || 'Upload failed')}">Upload Failed</span>`,
      );
    }
    return badges.join(' ');
  };

  container.innerHTML = `
    <div class="st-am-root" data-am-root="1">
      <div class="st-am-topbar">
        <button type="button" class="st-am-icon-btn${showSidebar ? ' is-active' : ''}" data-am-sidebar-toggle="1" title="Toggle Sidebar" aria-label="Toggle Sidebar" aria-pressed="${showSidebar ? 'true' : 'false'}">${AM_SVG.sidebar}</button>
        <button type="button" class="st-am-icon-btn" data-am-back="1" title="Go Back" aria-label="Back"${canBack ? '' : ' disabled'}>${AM_SVG.back}</button>
        <button type="button" class="st-am-icon-btn" data-am-fwd="1" title="Go Forward" aria-label="Forward"${canForward ? '' : ' disabled'}>${AM_SVG.fwd}</button>
        <div class="st-am-breadcrumbs" aria-label="Breadcrumbs">
          <button type="button" class="st-am-crumb${activeFolderDef ? '' : ' is-current'}" data-am-crumb="root"${activeFolderDef ? '' : ' aria-current="page"'}>${escapeHtml(placeTitle)}</button>
          ${
            activeFolderDef
              ? `<span class="st-am-crumb-sep">${AM_SVG.crumbSep}</span><span class="st-am-crumb is-current" aria-current="page">${escapeHtml(activeFolderDef.label)}</span>`
              : ''
          }
        </div>
        <button type="button" class="st-am-btn" data-am-bulk-import="1" data-am-import="1" title="Import">${AM_SVG.import}<span>Import</span></button>
        <div class="st-am-view-toggle" role="group" aria-label="View Mode">
          <button type="button" class="st-am-icon-btn${ui.viewMode === 'grid' ? ' is-active' : ''}" data-am-view="grid" title="Grid View" aria-label="Grid View" aria-pressed="${ui.viewMode === 'grid' ? 'true' : 'false'}">${AM_SVG.grid}</button>
          <button type="button" class="st-am-icon-btn${ui.viewMode === 'list' ? ' is-active' : ''}" data-am-view="list" title="List View" aria-label="List View" aria-pressed="${ui.viewMode === 'list' ? 'true' : 'false'}">${AM_SVG.list}</button>
        </div>
        <button type="button" class="st-am-icon-btn" data-am-refresh="1" title="Refresh" aria-label="Refresh">${AM_SVG.refresh}</button>
      </div>
      <div class="st-am-searchbar">
        <div class="st-am-search-wrap">
          <span class="st-am-search-icon" aria-hidden="true">${AM_SVG.search}</span>
          <input type="search" class="st-am-search-input" data-am-search="1" placeholder="Search..." value="${escapeHtml(ui.query)}" />
        </div>
        <select class="st-am-select" data-am-sort="1" title="Sorting Options">
          <option value="name-asc"${ui.sortMode === 'name-asc' ? ' selected' : ''}>Name (A-Z)</option>
          <option value="name-desc"${ui.sortMode === 'name-desc' ? ' selected' : ''}>Name (Z-A)</option>
          <option value="recent-added"${ui.sortMode === 'recent-added' ? ' selected' : ''}>Recently Added</option>
          <option value="recent-used"${ui.sortMode === 'recent-used' ? ' selected' : ''}>Recently Used</option>
        </select>
      </div>
      ${
        uploadingJobsCount > 0 || failedJobsCount > 0
          ? `<div class="st-am-searchbar" role="status" aria-live="polite" style="justify-content:space-between;background:var(--st-docstrip-bg, #f2f2f2)">
              <span class="st-am-note">${
                uploadingJobsCount > 0
                  ? `Uploading ${uploadingJobsCount} asset${uploadingJobsCount === 1 ? '' : 's'}...`
                  : `${failedJobsCount} upload${failedJobsCount === 1 ? '' : 's'} failed`
              }${uploadingJobsCount > 0 && failedJobsCount > 0 ? ` (${failedJobsCount} failed)` : ''}</span>
              ${
                failedJobsCount > 0
                  ? `<div style="display:flex;gap:4px">
                      <button type="button" class="st-am-btn" data-am-retry-all-uploads="1">Retry Failed</button>
                      <button type="button" class="st-am-btn" data-am-dismiss-failed-uploads="1">Dismiss</button>
                    </div>`
                  : ''
              }
            </div>`
          : ''
      }
      ${
        outdatedPackages.length > 0
          ? `<div class="st-am-searchbar" role="status" aria-live="polite" style="justify-content:space-between;background:var(--st-docstrip-bg, #f2f2f2)">
              <span class="st-am-note">${outdatedPackages.length} package update${outdatedPackages.length === 1 ? '' : 's'} available</span>
              <button type="button" class="st-am-btn st-am-btn-primary" data-am-update-all-pkgs="1">Update All</button>
            </div>`
          : ''
      }
      <div class="st-am-split">
        ${
          showSidebar
            ? `<nav class="st-am-sidebar" aria-label="Asset folders">
                <div class="st-am-sidebar-header">This Experience</div>
                <button type="button" class="st-am-sidebar-item${ui.currentFolder === null ? ' is-active' : ''}" data-am-sidebar-folder=""${ui.currentFolder === null ? ' aria-current="page"' : ''}>
                  <span class="st-am-sidebar-ico">${AM_SVG.allAssets}</span>
                  <span class="st-am-sidebar-lbl">All Assets</span>
                  <span class="st-am-sidebar-count">${allEntries.length}</span>
                </button>
                ${ASSET_FOLDERS.map((folder) => {
                  const count = folderCount(folder.key);
                  const active = ui!.currentFolder === folder.key ? ' is-active' : '';
                  const ariaCur = ui!.currentFolder === folder.key ? ' aria-current="page"' : '';
                  return `<button type="button" class="st-am-sidebar-item${active}" data-am-sidebar-folder="${folder.key}"${ariaCur}>
                    <span class="st-am-sidebar-ico">${folderIconSvg(folder.key)}</span>
                    <span class="st-am-sidebar-lbl">${escapeHtml(folder.label)}</span>
                    <span class="st-am-sidebar-count">${count}</span>
                  </button>`;
                }).join('')}
              </nav>`
            : ''
        }
        <div class="st-am-body" data-am-body="1">
          ${
            showRootFolders
              ? visibleFolders.length
                ? `<div class="${ui.viewMode === 'grid' ? 'st-am-grid' : 'st-am-list'}">
                    ${visibleFolders
                      .map((folder) => {
                        const count = folderCount(folder.key);
                        if (ui!.viewMode === 'grid') {
                          return `<div class="st-am-tile" data-am-folder="${folder.key}" tabindex="0">
                            <div class="st-am-tile-icon">${folderIconSvg(folder.key)}</div>
                            <div class="st-am-tile-name">${escapeHtml(folder.label)}</div>
                            <div class="st-am-tile-meta">${count}</div>
                          </div>`;
                        }
                        return `<div class="st-am-row" data-am-folder="${folder.key}" tabindex="0">
                          <span>${folderIconSvg(folder.key)}</span>
                          <div class="st-am-row-main">
                            <div class="st-am-row-name">${escapeHtml(folder.label)}</div>
                            <div class="st-am-row-sub">${count} item${count === 1 ? '' : 's'}</div>
                          </div>
                          <span class="st-am-crumb-sep">${AM_SVG.crumbSep}</span>
                        </div>`;
                      })
                      .join('')}
                  </div>`
                : `<div class="st-am-empty">No results found</div>`
              : visibleEntries.length
                ? `<div class="${ui.viewMode === 'grid' ? 'st-am-grid' : 'st-am-list'}" role="listbox" aria-multiselectable="true" aria-label="Assets">
                    ${visibleEntries
                      .map((entry) => {
                        const key = entryKey(entry);
                        const isSel = selectedIdSet.has(key);
                        const sel = isSel ? ' is-selected' : '';
                        const thumb = entry.dataUrl
                          ? `<img src="${escapeHtml(entry.dataUrl)}" alt="${escapeHtml(entry.name)}" />`
                          : assetIconSvg(entry.folder);
                        const badgeHtml = renderEntryBadges(entry);
                        if (ui!.viewMode === 'grid') {
                          return `<div class="st-am-tile${sel}" role="option" aria-selected="${isSel ? 'true' : 'false'}" draggable="true" data-am-entry="${escapeHtml(key)}" data-asset-id="${escapeHtml(entry.assetId)}" tabindex="0">
                            <div class="st-am-tile-icon">${thumb}</div>
                            <div class="st-am-tile-name" title="${escapeHtml(entry.name)}">${escapeHtml(entry.name)}</div>
                            <div class="st-am-tile-meta">${escapeHtml(entry.className)}${badgeHtml ? ` ${badgeHtml}` : ''}</div>
                          </div>`;
                        }
                        return `<div class="st-am-row${sel}" role="option" aria-selected="${isSel ? 'true' : 'false'}" draggable="true" data-am-entry="${escapeHtml(key)}" data-asset-id="${escapeHtml(entry.assetId)}" tabindex="0">
                          <span>${assetIconSvg(entry.folder)}</span>
                          <div class="st-am-row-main">
                            <div class="st-am-row-name">${escapeHtml(entry.name)}${badgeHtml ? ` ${badgeHtml}` : ''}</div>
                            <div class="st-am-row-sub">${escapeHtml(entry.className)} | ID: ${escapeHtml(entry.assetId)}</div>
                          </div>
                          <span class="st-am-tile-meta">${escapeHtml(entry.source)}</span>
                        </div>`;
                      })
                      .join('')}
                  </div>
                  ${
                    nextInventoryCursor
                      ? `<div style="display:flex;justify-content:center;padding:10px 0">
                          <button type="button" class="st-am-btn" data-am-load-more="1"${isLoadingMoreInventory ? ' disabled' : ''}>${isLoadingMoreInventory ? 'Loading...' : 'Load More'}</button>
                        </div>`
                      : ''
                  }`
                : `<div class="st-am-empty">
                    <div>${escapeHtml(queryLower ? 'No results found' : activeFolderDef?.emptyLabel || 'No results found')}</div>
                    ${!queryLower ? `<button type="button" class="st-am-btn" data-am-empty-import="1">${AM_SVG.import}<span>Import</span></button>` : ''}
                  </div>`
          }
        </div>
        ${
          selectedEntries.length > 1
            ? `<aside class="st-am-details" data-am-details="1" aria-label="Asset Details">
                <div class="st-am-details-header">
                  <div class="st-am-details-title">${selectedEntries.length} items selected</div>
                  <button type="button" class="st-am-icon-btn" data-am-details-close="1" title="Close" aria-label="Close Details">${AM_SVG.close}</button>
                </div>
                <div class="st-am-details-section" style="border-top:none">
                  <div class="st-am-note">Hold Ctrl/Cmd to toggle items or Shift to select a range.</div>
                </div>
                <div class="st-am-details-actions">
                  <button type="button" class="st-am-btn st-am-btn-primary" data-am-details-bulk-insert="1">Insert All</button>
                  <button type="button" class="st-am-btn" data-am-details-bulk-copy-uri="1" title="Copy rbxassetid URIs">${AM_SVG.copy}<span>Copy URIs</span></button>
                </div>
                <div class="st-am-details-actions">
                  <button type="button" class="st-am-btn st-am-btn-danger" data-am-details-bulk-remove="1">Remove All</button>
                </div>
              </aside>`
            : selectedEntry
            ? `<aside class="st-am-details" data-am-details="1" aria-label="Asset Details">
                <div class="st-am-details-header">
                  <div class="st-am-details-title" title="${escapeHtml(selectedEntry.name)}">${escapeHtml(selectedEntry.name)}</div>
                  <button type="button" class="st-am-icon-btn" data-am-details-close="1" title="Close" aria-label="Close Details">${AM_SVG.close}</button>
                </div>
                <div class="st-am-details-thumb">
                  ${
                    selectedEntry.dataUrl
                      ? `<img src="${escapeHtml(selectedEntry.dataUrl)}" alt="${escapeHtml(selectedEntry.name)}" />`
                      : selectedEntry.folder === 'audio' && importedAudioStore.has(entryKey(selectedEntry))
                        ? `<audio controls preload="metadata" style="width:92%;height:36px" src="${escapeHtml(importedAudioStore.get(entryKey(selectedEntry)) || '')}"></audio>`
                        : assetIconSvg(selectedEntry.folder)
                  }
                </div>
                <div class="st-am-details-actions">
                  <button type="button" class="st-am-btn st-am-btn-primary" data-am-details-primary="1">${selectedEntry.folder === 'places' ? 'Open Place' : 'Insert'}</button>
                  <button type="button" class="st-am-btn" data-am-details-copy-uri="1" title="${resolveDisplayAssetId(selectedEntry) ? 'Copy rbxassetid URI' : 'Publish place to assign an Asset ID'}"${resolveDisplayAssetId(selectedEntry) ? '' : ' disabled'}>${AM_SVG.copy}<span>Copy URI</span></button>
                </div>
                <div class="st-am-details-section">
                  <div class="st-am-details-section-title">Details</div>
                  <div class="st-am-details-row"><span class="st-am-details-key">Asset Type</span><span class="st-am-details-val">${escapeHtml(selectedEntry.className)}</span></div>
                  <div class="st-am-details-row"><span class="st-am-details-key">Asset ID</span><span class="st-am-details-val">${escapeHtml(resolveDisplayAssetId(selectedEntry) || '-')}</span></div>
                  <div class="st-am-details-row"><span class="st-am-details-key">Source</span><span class="st-am-details-val">${escapeHtml(selectedEntry.source)}</span></div>
                  ${selectedEntry.sizeBytes ? `<div class="st-am-details-row"><span class="st-am-details-key">Size</span><span class="st-am-details-val">${escapeHtml(formatByteSize(selectedEntry.sizeBytes))}</span></div>` : ''}
                  ${(() => {
                    const parsedMesh = importedMeshStore.get(entryKey(selectedEntry));
                    return parsedMesh
                      ? `<div class="st-am-details-row"><span class="st-am-details-key">Triangles</span><span class="st-am-details-val">${parsedMesh.triangleCount.toLocaleString()}</span></div>`
                      : '';
                  })()}
                  <div class="st-am-details-row"><span class="st-am-details-key">Added</span><span class="st-am-details-val">${formatAssetDate(selectedEntry.addedAt)}</span></div>
                  ${
                    selectedEntry.folder === 'packages'
                      ? `<div class="st-am-details-row"><span class="st-am-details-key">Version</span><span class="st-am-details-val">v${selectedEntry.packageVersion || 1}</span></div>
                         <div class="st-am-details-row">
                           <span class="st-am-details-key">Auto-Update</span>
                           <label class="st-am-switch" style="font-size:11px">
                             <input type="checkbox" data-am-details-autoupdate="1"${selectedEntry.autoUpdate ? ' checked' : ''} />
                             <span>${selectedEntry.autoUpdate ? 'On' : 'Off'}</span>
                           </label>
                         </div>`
                      : ''
                  }
                  ${
                    selectedEntry.uploadStatus === 'failed'
                      ? `<div class="st-am-details-row"><span class="st-am-details-key">Upload</span><span class="st-am-status-pill is-danger">${escapeHtml(selectedEntry.uploadError || 'Failed')}</span></div>`
                      : selectedEntry.uploadStatus === 'uploading'
                        ? `<div class="st-am-details-row"><span class="st-am-details-key">Upload</span><span class="st-am-status-pill">Uploading...</span></div>`
                        : ''
                  }
                </div>
                ${
                  selectedEntry.uploadStatus === 'failed' && assetUploadJobs.has(entryKey(selectedEntry))
                    ? `<div class="st-am-details-actions"><button type="button" class="st-am-btn st-am-btn-primary" data-am-details-retry-upload="1">Retry Upload</button></div>`
                    : ''
                }
                ${
                  selectedEntry.folder === 'packages'
                    ? `<div class="st-am-details-actions"><button type="button" class="st-am-btn" data-am-details-update-pkg="1">Update to Latest</button></div>`
                    : ''
                }
                <div class="st-am-details-actions">
                  <button type="button" class="st-am-btn" data-am-details-rename="1">Rename</button>
                  <button type="button" class="st-am-btn st-am-btn-danger" data-am-details-remove="1">Remove</button>
                </div>
              </aside>`
            : ''
        }
      </div>
      <div class="st-am-statusbar" role="status" aria-live="polite">
        <span>${
          showRootFolders
            ? `${visibleFolders.length} folders | ${allEntries.length} asset${allEntries.length === 1 ? '' : 's'}`
            : `${selectedEntries.length > 1 ? `${selectedEntries.length} selected | ` : ''}${visibleEntries.length} item${visibleEntries.length === 1 ? '' : 's'}${queryLower ? ` matching "${escapeHtml(ui.query.trim())}"` : ''}`
        }</span>
        <span>${escapeHtml(activeFolderDef ? activeFolderDef.label : 'All Assets')}</span>
      </div>
    </div>
  `;

  const root = container.querySelector<HTMLElement>('[data-am-root]');
  root?.addEventListener('contextmenu', (ev) => {
    ev.preventDefault();
    ev.stopPropagation();
  });
  const refreshView = () => {
    if (universeIdForPlaces) universePlacesFetched.delete(universeIdForPlaces);
    if (ui!.currentFolder) {
      creatorInventoryFetched.delete(ui!.currentFolder);
      creatorInventoryCursors.delete(ui!.currentFolder);
    } else {
      creatorInventoryFetched.clear();
      creatorInventoryCursors.clear();
    }
    renderAssetManagerView(container, ctx);
  };

  root?.addEventListener('keydown', (ev) => {
    if (isImeComposingEvent(ev)) return;
    const keyLower = typeof ev.key === 'string' ? ev.key.toLowerCase() : '';
    if (ev.key === 'F5') {
      ev.preventDefault();
      refreshView();
    } else if ((ev.ctrlKey || ev.metaKey) && keyLower === 'f') {
      const searchInput = container.querySelector<HTMLInputElement>('[data-am-search]');
      if (searchInput) {
        ev.preventDefault();
        ev.stopPropagation();
        searchInput.focus();
        searchInput.select();
      }
    } else if (ev.altKey && ev.key === 'ArrowLeft' && ui!.historyIndex > 0) {
      ev.preventDefault();
      ui!.historyIndex -= 1;
      ui!.currentFolder = ui!.history[ui!.historyIndex];
      clearSelection();
      renderAssetManagerView(container, ctx);
    } else if (ev.altKey && ev.key === 'ArrowRight' && ui!.historyIndex < ui!.history.length - 1) {
      ev.preventDefault();
      ui!.historyIndex += 1;
      ui!.currentFolder = ui!.history[ui!.historyIndex];
      clearSelection();
      renderAssetManagerView(container, ctx);
    } else if (ev.key === 'Escape' && ui!.selectedIds.length > 0) {
      ev.preventDefault();
      clearSelection();
      renderAssetManagerView(container, ctx);
    } else if ((ev.ctrlKey || ev.metaKey) && keyLower === 'a' && !showRootFolders && visibleEntries.length > 0) {
      const target = ev.target as HTMLElement | null;
      if (target && (target.tagName === 'INPUT' || target.tagName === 'TEXTAREA')) return;
      ev.preventDefault();
      ui!.selectedIds = visibleEntries.map((e) => entryKey(e));
      ui!.selectedId = ui!.selectedIds[0] || null;
      ui!.anchorId = ui!.selectedId;
      renderAssetManagerView(container, ctx);
    }
  });
  const bodyEl = container.querySelector<HTMLElement>('[data-am-body]');
  const sidebarEl = container.querySelector<HTMLElement>('.st-am-sidebar');
  if (bodyEl && prevBodyScroll > 0) bodyEl.scrollTop = prevBodyScroll;
  if (sidebarEl && prevSidebarScroll > 0) sidebarEl.scrollTop = prevSidebarScroll;
  bodyEl?.addEventListener('click', (ev) => {
    if (ui!.selectedIds.length === 0) return;
    const target = asElement(ev.target);
    if (!target || !target.closest('[data-am-entry], [data-am-folder]')) {
      clearSelection();
      renderAssetManagerView(container, ctx);
    }
  });
  bodyEl?.addEventListener('contextmenu', (ev) => {
    const target = asElement(ev.target);
    if (target && target.closest('[data-am-entry], [data-am-folder]')) return;
    ev.preventDefault();
    ev.stopPropagation();
    const bgMenu: ContextMenuAction[] = [
      {
        label: 'Import...',
        onClick: () => {
          container.querySelector<HTMLButtonElement>('[data-am-bulk-import]')?.click();
        },
      },
      { label: 'Refresh', onClick: refreshView },
    ];
    if (persisted.removed.length > 0) {
      bgMenu.push(
        { separator: true },
        {
          label: `Restore ${persisted.removed.length} Hidden Asset${persisted.removed.length === 1 ? '' : 's'}`,
          onClick: () => {
            const next = readAssetState(win);
            const count = next.removed.length;
            next.removed = [];
            writeAssetState(next, win);
            logPlugin(ctx, `Asset Manager: Restored ${count} hidden asset(s)`);
            renderAssetManagerView(container, ctx);
          },
        },
      );
    }
    showContextMenu(ev.clientX, ev.clientY, bgMenu, doc);
  });

  const handleInsert = (entry: AssetManagerEntry, withLocation = false) => {
    const key = entryKey(entry);
    const next = readAssetState(win);
    next.usedAt[key] = Date.now();
    writeAssetState(next, win);
    const parsedMesh = importedMeshStore.get(key);
    if (parsedMesh && ctx.importCustomMesh) {
      ctx.importCustomMesh(parsedMesh);
      logPlugin(
        ctx,
        `Asset Manager: Inserted custom mesh "${entry.name}" (${parsedMesh.triangleCount} tris${withLocation ? ', with location' : ''})`,
      );
      return;
    }
    if (ctx.onInsertAsset) {
      ctx.onInsertAsset(entry);
    } else if (entry.source === 'workspace') {
      ctx.dispatchEvent(EV_SELECT_INSTANCE, entry.id);
    } else {
      const insertCls =
        entry.className === 'Place' || entry.className === 'PackageLink' ? 'Model' : entry.className;
      ctx.dispatchEvent(EV_INSERT_OBJECT, 0, insertCls);
    }
    logPlugin(
      ctx,
      `Asset Manager: Insert${withLocation ? ' With Location' : ''} "${entry.name}" (${entry.className})`,
    );
  };

  const handleCopyId = (entry: AssetManagerEntry) => {
    const idText = resolveDisplayAssetId(entry);
    if (!idText) {
      logPlugin(ctx, `Asset Manager: "${entry.name}" has no published Asset ID yet`);
      return;
    }
    copyTextToClipboard(
      idText,
      (ok) => {
        logPlugin(
          ctx,
          ok
            ? `Asset Manager: Copied ID ${idText} to clipboard`
            : `Asset Manager: Asset ID ${idText}`,
        );
      },
      doc,
    );
  };

  const handleRename = (entry: AssetManagerEntry) => {
    openRenameDialog(
      entry.name,
      (nextName) => {
        if (nextName === entry.name) return;
        const key = entryKey(entry);
        const next = readAssetState(win);
        next.renames[key] = nextName;
        if (entry.source === 'imported') {
          const imp = next.imported.find((item) => `${item.folder}:${item.id}` === key);
          if (imp) imp.name = nextName;
        }
        writeAssetState(next, win);
        if (entry.source === 'workspace' && entry.id > 0) {
          ctx.dispatchEvent(EV_RENAME_INSTANCE, entry.id, nextName);
        } else if (entry.source === 'place') {
          ctx.dispatchEvent(EV_SET_GAME_SETTING, 0, `name=${nextName}`);
        }
        logPlugin(ctx, `Asset Manager: Renamed "${entry.name}" to "${nextName}"`);
        renderAssetManagerView(container, ctx);
      },
      doc,
    );
  };

  const handleOpenPlace = (entry: AssetManagerEntry) => {
    if (ctx.onOpenPlace) {
      ctx.onOpenPlace(entry);
      return;
    }
    const currentPlaceId = String(ctx.getState()?.placeId || ctx.getState()?.gameId || '');
    if (entry.assetId && entry.assetId !== '0' && entry.assetId !== currentPlaceId) {
      ctx.dispatchEvent(EV_OPEN_GAME, 0, `${entry.assetId}|${entry.name}`);
    }
    logPlugin(ctx, `Asset Manager: Open Place "${entry.name}" (ID: ${entry.assetId})`);
  };

  const revokeImportedResources = (key: string) => {
    importedMeshStore.delete(key);
    assetUploadJobs.delete(key);
    const audioUrl = importedAudioStore.get(key);
    if (audioUrl) {
      try {
        URL.revokeObjectURL(audioUrl);
      } catch {
        // Ignore revoke errors in non-browser test environments.
      }
      importedAudioStore.delete(key);
    }
  };

  const togglePackageAutoUpdate = (entry: AssetManagerEntry, nextEnabled?: boolean) => {
    const key = entryKey(entry);
    const next = readAssetState(win);
    const map = next.packageAutoUpdate || {};
    const enabled = nextEnabled !== undefined ? nextEnabled : !Boolean(entry.autoUpdate);
    map[key] = enabled;
    next.packageAutoUpdate = map;
    writeAssetState(next, win);
    logPlugin(ctx, `Asset Manager: Package "${entry.name}" Auto-Update ${enabled ? 'enabled' : 'disabled'}`);
    renderAssetManagerView(container, ctx);
  };

  const updatePackageToLatest = (entry: AssetManagerEntry) => {
    const cached = creatorInventoryCache.get('packages');
    if (cached) {
      const target = cached.find((c) => entryKey(c) === entryKey(entry));
      if (target) {
        target.packageStatus = 'up-to-date';
        target.packageVersion = (target.packageVersion || 1) + 1;
      }
    }
    logPlugin(ctx, `Asset Manager: Updated package "${entry.name}" to latest version`);
    renderAssetManagerView(container, ctx);
  };

  const runAssetUpload = (job: AssetUploadJob) => {
    if (typeof fetch !== 'function') return;
    job.status = 'uploading';
    job.error = undefined;
    job.attempts += 1;
    assetUploadJobs.set(job.key, job);
    if (container.isConnected) renderAssetManagerView(container, ctx);
    const uploadUrl = `/Data/Upload.ashx?assetid=${encodeURIComponent(String(job.entryId))}&type=${encodeURIComponent(uploadTypeForFolder(job.folder))}&name=${encodeURIComponent(job.file.name)}`;
    const ac = typeof AbortController !== 'undefined' ? new AbortController() : null;
    const setT = win && typeof win.setTimeout === 'function' ? win.setTimeout.bind(win) : setTimeout;
    const clearT = win && typeof win.clearTimeout === 'function' ? win.clearTimeout.bind(win) : clearTimeout;
    const timeoutId = ac
      ? (setT(() => {
          ac.abort();
        }, 30000) as unknown as number)
      : null;
    void fetch(uploadUrl, {
      method: 'POST',
      credentials: 'include',
      headers: { 'Content-Type': job.file.type || 'application/octet-stream' },
      body: job.file,
      signal: ac?.signal,
    })
      .then(async (resp) => {
        if (!resp.ok) {
          throw new Error(`HTTP ${resp.status}`);
        }
        const text = (await resp.text()).trim();
        let remoteId = Number(text);
        if ((!Number.isFinite(remoteId) || remoteId <= 0) && text.startsWith('{')) {
          try {
            const parsed = JSON.parse(text) as Record<string, unknown>;
            remoteId = Number(parsed.assetId ?? parsed.id ?? 0);
          } catch {
            remoteId = 0;
          }
        }
        const hasRemoteId = Number.isFinite(remoteId) && remoteId > 0;
        job.status = 'uploaded';
        const next = readAssetState(win);
        const imp = next.imported.find((item) => `${item.folder}:${item.id}` === job.key);
        if (imp) {
          if (hasRemoteId) imp.assetId = String(remoteId);
          imp.uploadStatus = 'uploaded';
          delete imp.uploadError;
          writeAssetState(next, win);
        }
        assetUploadJobs.delete(job.key);
        logPlugin(
          ctx,
          `Asset Manager: Uploaded "${job.file.name}"${hasRemoteId ? ` (Asset ID ${remoteId})` : ''}`,
        );
      })
      .catch((err) => {
        job.status = 'failed';
        job.error =
          err instanceof Error && err.name === 'AbortError'
            ? 'Upload timed out'
            : err instanceof Error
              ? err.message
              : String(err);
        assetUploadJobs.set(job.key, job);
        logPlugin(ctx, `Asset Manager: Upload failed for "${job.file.name}" (${job.error})`);
      })
      .finally(() => {
        if (timeoutId !== null) clearT(timeoutId);
        if (container.isConnected) renderAssetManagerView(container, ctx);
      });
  };

  const handleRemoveMany = (targets: AssetManagerEntry[]) => {
    if (!targets.length) return;
    if (targets.length === 1) {
      handleRemove(targets[0]);
      return;
    }
    openConfirmDialog(
      'Remove From Game',
      `Remove ${targets.length} selected assets from game?`,
      'Confirm',
      'Cancel',
      () => {
        const next = readAssetState(win);
        for (const entry of targets) {
          const key = entryKey(entry);
          if (entry.source === 'imported') {
            next.imported = next.imported.filter((imp) => `${imp.folder}:${imp.id}` !== key);
            delete next.renames[key];
            delete next.usedAt[key];
            revokeImportedResources(key);
          } else if (!next.removed.includes(key)) {
            next.removed.push(key);
          }
        }
        writeAssetState(next, win);
        clearSelection();
        logPlugin(ctx, `Asset Manager: Removed ${targets.length} asset(s) from game`);
        renderAssetManagerView(container, ctx);
      },
      true,
      doc,
    );
  };

  const handleRemove = (entry: AssetManagerEntry) => {
    const message =
      entry.folder === 'places'
        ? 'Are you sure you would like to remove the selected place(s)?'
        : `Remove "${entry.name}" from game?`;
    openConfirmDialog(
      entry.folder === 'places' ? 'Remove From Game' : 'Remove from Game',
      message,
      'Confirm',
      'Cancel',
      () => {
        const next = readAssetState(win);
        const key = entryKey(entry);
        if (entry.source === 'imported') {
          next.imported = next.imported.filter((imp) => `${imp.folder}:${imp.id}` !== key);
          delete next.renames[key];
          delete next.usedAt[key];
          revokeImportedResources(key);
        } else if (!next.removed.includes(key)) {
          next.removed.push(key);
        }
        writeAssetState(next, win);
        clearSelection();
        logPlugin(ctx, `Asset Manager: Removed "${entry.name}" from game`);
        renderAssetManagerView(container, ctx);
      },
      true,
      doc,
    );
  };

  container.querySelector('[data-am-sidebar-toggle]')?.addEventListener('click', () => {
    ui!.sidebarOpen = !ui!.sidebarOpen;
    renderAssetManagerView(container, ctx);
  });

  container.querySelectorAll<HTMLButtonElement>('[data-am-sidebar-folder]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const raw = btn.dataset.amSidebarFolder || '';
      navigateTo(raw ? (raw as AssetFolderKey) : null);
    });
  });

  if (selectedEntries.length > 1) {
    container.querySelector('[data-am-details-close]')?.addEventListener('click', () => {
      clearSelection();
      renderAssetManagerView(container, ctx);
    });
    container.querySelector('[data-am-details-bulk-insert]')?.addEventListener('click', () => {
      for (const entry of selectedEntries) {
        if (entry.folder === 'places') handleOpenPlace(entry);
        else handleInsert(entry);
      }
    });
    container.querySelector('[data-am-details-bulk-copy-uri]')?.addEventListener('click', () => {
      const uris = selectedEntries
        .map((e) => resolveDisplayAssetId(e))
        .filter((id) => Boolean(id))
        .map((id) => `rbxassetid://${id}`);
      if (!uris.length) {
        logPlugin(ctx, 'Asset Manager: Selected items have no published Asset IDs yet');
        return;
      }
      copyTextToClipboard(
        uris.join('\n'),
        (ok) => {
          logPlugin(
            ctx,
            ok
              ? `Asset Manager: Copied ${uris.length} URI(s) to clipboard`
              : `Asset Manager: URIs: ${uris.join(', ')}`,
          );
        },
        doc,
      );
    });
    container.querySelector('[data-am-details-bulk-remove]')?.addEventListener('click', () => {
      handleRemoveMany(selectedEntries);
    });
  } else if (selectedEntry) {
    container.querySelector('[data-am-details-close]')?.addEventListener('click', () => {
      clearSelection();
      renderAssetManagerView(container, ctx);
    });
    container.querySelector('[data-am-details-primary]')?.addEventListener('click', () => {
      if (selectedEntry.folder === 'places') handleOpenPlace(selectedEntry);
      else handleInsert(selectedEntry);
    });
    container.querySelector('[data-am-details-copy-uri]')?.addEventListener('click', () => {
      const aid = resolveDisplayAssetId(selectedEntry);
      if (!aid) return;
      const uri = `rbxassetid://${aid}`;
      copyTextToClipboard(
        uri,
        (ok) => {
          logPlugin(ctx, ok ? `Asset Manager: Copied ${uri}` : `Asset Manager: ${uri}`);
        },
        doc,
      );
    });
    container.querySelector('[data-am-details-rename]')?.addEventListener('click', () => {
      handleRename(selectedEntry);
    });
    container.querySelector('[data-am-details-remove]')?.addEventListener('click', () => {
      handleRemove(selectedEntry);
    });
    container
      .querySelector<HTMLInputElement>('[data-am-details-autoupdate]')
      ?.addEventListener('change', (ev) => {
        togglePackageAutoUpdate(selectedEntry, (ev.target as HTMLInputElement).checked);
      });
    container.querySelector('[data-am-details-update-pkg]')?.addEventListener('click', () => {
      updatePackageToLatest(selectedEntry);
    });
    container.querySelector('[data-am-details-retry-upload]')?.addEventListener('click', () => {
      const job = assetUploadJobs.get(entryKey(selectedEntry));
      if (job) runAssetUpload(job);
    });
  }

  container.querySelector('[data-am-retry-all-uploads]')?.addEventListener('click', () => {
    for (const job of assetUploadJobs.values()) {
      if (job.status === 'failed') runAssetUpload(job);
    }
  });
  container.querySelector('[data-am-dismiss-failed-uploads]')?.addEventListener('click', () => {
    for (const [k, job] of Array.from(assetUploadJobs.entries())) {
      if (job.status === 'failed') assetUploadJobs.delete(k);
    }
    renderAssetManagerView(container, ctx);
  });
  container.querySelector('[data-am-update-all-pkgs]')?.addEventListener('click', () => {
    const cached = creatorInventoryCache.get('packages');
    let updated = 0;
    if (cached) {
      for (const item of cached) {
        if (item.packageStatus === 'update-available') {
          item.packageStatus = 'up-to-date';
          item.packageVersion = (item.packageVersion || 1) + 1;
          updated += 1;
        }
      }
    }
    if (updated > 0) {
      logPlugin(ctx, `Asset Manager: Updated ${updated} package(s) to latest version`);
      renderAssetManagerView(container, ctx);
    }
  });
  container.querySelector('[data-am-load-more]')?.addEventListener('click', () => {
    if (ui!.currentFolder && nextInventoryCursor && !isLoadingMoreInventory) {
      fetchCreatorInventoryPage(ui!.currentFolder, nextInventoryCursor);
      renderAssetManagerView(container, ctx);
    }
  });

  container.querySelector('[data-am-back]')?.addEventListener('click', () => {
    if (ui!.historyIndex > 0) {
      ui!.historyIndex -= 1;
      ui!.currentFolder = ui!.history[ui!.historyIndex];
      clearSelection();
      renderAssetManagerView(container, ctx);
    }
  });

  container.querySelector('[data-am-fwd]')?.addEventListener('click', () => {
    if (ui!.historyIndex < ui!.history.length - 1) {
      ui!.historyIndex += 1;
      ui!.currentFolder = ui!.history[ui!.historyIndex];
      clearSelection();
      renderAssetManagerView(container, ctx);
    }
  });

  container.querySelector('[data-am-crumb="root"]')?.addEventListener('click', () => navigateTo(null));

  container.querySelectorAll<HTMLButtonElement>('[data-am-view]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const mode = btn.dataset.amView as AssetViewMode;
      if (mode === 'grid' || mode === 'list') {
        ui!.viewMode = mode;
        const next = readAssetState(win);
        next.viewMode = mode;
        writeAssetState(next, win);
        renderAssetManagerView(container, ctx);
      }
    });
  });

  container.querySelector('[data-am-refresh]')?.addEventListener('click', refreshView);

  container.querySelector<HTMLSelectElement>('[data-am-sort]')?.addEventListener('change', (ev) => {
    const val = (ev.target as HTMLSelectElement).value;
    if (
      val !== 'name-asc' &&
      val !== 'name-desc' &&
      val !== 'recent-added' &&
      val !== 'recent-used'
    ) {
      return;
    }
    ui!.sortMode = val;
    const next = readAssetState(win);
    next.sortMode = val;
    writeAssetState(next, win);
    renderAssetManagerView(container, ctx);
  });

  const searchEl = container.querySelector<HTMLInputElement>('[data-am-search]');
  searchEl?.addEventListener('input', () => {
    ui!.query = searchEl.value;
    const pos = searchEl.selectionStart ?? searchEl.value.length;
    renderAssetManagerView(container, ctx);
    const nextSearch = container.querySelector<HTMLInputElement>('[data-am-search]');
    if (nextSearch) {
      nextSearch.focus();
      nextSearch.setSelectionRange(pos, pos);
    }
  });
  searchEl?.addEventListener('keydown', (ev) => {
    if (isImeComposingEvent(ev)) return;
    if (ev.key === 'Escape' && ui!.query) {
      ev.preventDefault();
      ev.stopPropagation();
      ui!.query = '';
      renderAssetManagerView(container, ctx);
      container.querySelector<HTMLInputElement>('[data-am-search]')?.focus();
    } else if (ev.key === 'ArrowDown') {
      const firstItem = container.querySelector<HTMLElement>('[data-am-entry], [data-am-folder]');
      if (firstItem) {
        ev.preventDefault();
        firstItem.focus();
      }
    }
  });

  const importFiles = (files: File[]) => {
    if (!files.length) return;
    const initial = readAssetState(win);
    let nextId = Math.max(
      Date.now(),
      ...initial.imported.map((item) => (Number.isFinite(item.id) ? item.id + 1 : 0)),
    );
    let importedCount = 0;
    const newEntries: AssetManagerEntry[] = [];
    const queuedUploads: AssetUploadJob[] = [];
    const canUpload = typeof fetch === 'function';
    const finishOne = () => {
      importedCount += 1;
      if (importedCount === files.length) {
        const latest = readAssetState(win);
        latest.imported.push(...newEntries);
        writeAssetState(latest, win);
        logPlugin(ctx, `Asset Manager: Added ${files.length} asset(s) to game`);
        if (canUpload) {
          for (const job of queuedUploads) {
            assetUploadJobs.set(job.key, job);
          }
        }
        renderAssetManagerView(container, ctx);
        for (const job of queuedUploads) {
          runAssetUpload(job);
        }
      }
    };
    files.forEach((file) => {
      const folder = classifyImportedFile(file);
      const className =
        folder === 'images'
          ? 'ImageLabel'
          : folder === 'audio'
            ? 'Sound'
            : folder === 'meshes'
              ? 'MeshPart'
              : folder === 'places'
                ? 'Place'
                : 'Model';
      const id = nextId++;
      const entry: AssetManagerEntry = {
        id,
        name: file.name,
        folder,
        className,
        source: 'imported',
        assetId: String(id),
        addedAt: id,
        usedAt: id,
        mimeType: file.type,
        sizeBytes: file.size,
        uploadStatus: canUpload ? 'uploading' : undefined,
      };
      const key = entryKey(entry);
      if (canUpload) {
        queuedUploads.push({ key, file, entryId: id, folder, status: 'uploading', attempts: 0 });
      }
      if (folder === 'images' && file.size < 256 * 1024) {
        const reader = new FileReader();
        reader.onload = () => {
          if (typeof reader.result === 'string') entry.dataUrl = reader.result;
          newEntries.push(entry);
          finishOne();
        };
        reader.onerror = () => {
          newEntries.push(entry);
          finishOne();
        };
        reader.readAsDataURL(file);
      } else if (folder === 'meshes' && file.name.toLowerCase().endsWith('.obj') && file.size < 8 * 1024 * 1024) {
        const reader = new FileReader();
        reader.onload = () => {
          if (typeof reader.result === 'string') {
            const parsed = parseObjMesh(file.name, reader.result);
            if (parsed) importedMeshStore.set(entryKey(entry), parsed);
          }
          newEntries.push(entry);
          finishOne();
        };
        reader.onerror = () => {
          newEntries.push(entry);
          finishOne();
        };
        reader.readAsText(file);
      } else if (folder === 'audio' && file.size < 10 * 1024 * 1024 && typeof URL !== 'undefined' && typeof URL.createObjectURL === 'function') {
        try {
          importedAudioStore.set(entryKey(entry), URL.createObjectURL(file));
        } catch {
          // Ignore object URL errors in restricted environments.
        }
        newEntries.push(entry);
        finishOne();
      } else {
        newEntries.push(entry);
        finishOne();
      }
    });
  };

  bodyEl?.addEventListener('dragover', (ev) => {
    if (ev.dataTransfer?.types?.includes('Files')) {
      ev.preventDefault();
      bodyEl.classList.add('is-drop-target');
    }
  });
  bodyEl?.addEventListener('dragleave', (ev) => {
    if (ev.target === bodyEl) bodyEl.classList.remove('is-drop-target');
  });
  bodyEl?.addEventListener('drop', (ev) => {
    bodyEl.classList.remove('is-drop-target');
    const files = Array.from(ev.dataTransfer?.files || []);
    if (files.length > 0) {
      ev.preventDefault();
      importFiles(files);
    }
  });

  container.querySelector('[data-am-empty-import]')?.addEventListener('click', () => {
    container.querySelector<HTMLButtonElement>('[data-am-bulk-import]')?.click();
  });

  container.querySelectorAll<HTMLImageElement>('.st-am-tile-icon img, .st-am-details-thumb img').forEach((img) => {
    img.addEventListener('error', () => {
      const entryEl = img.closest<HTMLElement>('[data-am-entry]');
      const key = entryEl?.dataset.amEntry || ui!.selectedId || '';
      const folder = (key.split(':')[0] || 'images') as AssetFolderKey;
      const parent = img.parentElement;
      if (parent) parent.innerHTML = assetIconSvg(folder);
    });
  });

  container.querySelector('[data-am-bulk-import]')?.addEventListener('click', () => {
    const input = doc.createElement('input');
    input.type = 'file';
    input.multiple = true;
    input.accept = 'image/*,audio/*,.tga,.tif,.tiff,.aac,.opus,.obj,.fbx,.gltf,.glb,.stl,.dae,.rbxm,.rbxmx,.rbxl,.rbxlx';
    input.addEventListener('change', () => {
      importFiles(Array.from(input.files || []));
    });
    input.click();
  });

  const folderEls = Array.from(container.querySelectorAll<HTMLElement>('[data-am-folder]'));
  folderEls.forEach((el, idx) => {
    const key = el.dataset.amFolder as AssetFolderKey;
    el.addEventListener('dblclick', () => navigateTo(key));
    el.addEventListener('click', () => navigateTo(key));
    el.addEventListener('keydown', (ev) => {
      if (isImeComposingEvent(ev)) return;
      if (ev.key === 'Enter' || ev.key === ' ') {
        ev.preventDefault();
        navigateTo(key);
      } else if (ev.key === 'ArrowRight' || ev.key === 'ArrowDown') {
        ev.preventDefault();
        folderEls[(idx + 1) % folderEls.length]?.focus();
      } else if (ev.key === 'ArrowLeft' || ev.key === 'ArrowUp') {
        ev.preventDefault();
        folderEls[(idx - 1 + folderEls.length) % folderEls.length]?.focus();
      } else if (ev.key === 'Home') {
        ev.preventDefault();
        folderEls[0]?.focus();
      } else if (ev.key === 'End') {
        ev.preventDefault();
        folderEls[folderEls.length - 1]?.focus();
      }
    });
    el.addEventListener('contextmenu', (ev) => {
      ev.preventDefault();
      ev.stopPropagation();
      showContextMenu(
        ev.clientX,
        ev.clientY,
        [
          { label: 'Open', onClick: () => navigateTo(key) },
          { label: 'Refresh', onClick: refreshView },
        ],
        doc,
      );
    });
  });

  const entryEls = Array.from(container.querySelectorAll<HTMLElement>('[data-am-entry]'));
  entryEls.forEach((el, idx) => {
    const key = el.dataset.amEntry || '';
    const entry = visibleEntries.find((e) => entryKey(e) === key);
    if (!entry) return;

    el.addEventListener('click', (ev) => {
      if (ev.shiftKey && ui!.anchorId) {
        const anchorIdx = visibleEntries.findIndex((e) => entryKey(e) === ui!.anchorId);
        if (anchorIdx >= 0) {
          const lo = Math.min(anchorIdx, idx);
          const hi = Math.max(anchorIdx, idx);
          ui!.selectedIds = visibleEntries.slice(lo, hi + 1).map((e) => entryKey(e));
          ui!.selectedId = key;
          renderAssetManagerView(container, ctx);
          return;
        }
      }
      if (ev.ctrlKey || ev.metaKey) {
        if (selectedIdSet.has(key)) {
          ui!.selectedIds = ui!.selectedIds.filter((k) => k !== key);
          ui!.selectedId = ui!.selectedIds[ui!.selectedIds.length - 1] || null;
        } else {
          ui!.selectedIds = [...ui!.selectedIds, key];
          ui!.selectedId = key;
          ui!.anchorId = key;
        }
        renderAssetManagerView(container, ctx);
        return;
      }
      if (ui!.selectedIds.length === 1 && ui!.selectedId === key) return;
      setSingleSelection(key);
      renderAssetManagerView(container, ctx);
    });

    el.addEventListener('dblclick', () => {
      if (entry.folder === 'places') handleOpenPlace(entry);
      else handleInsert(entry);
    });

    el.addEventListener('dragstart', (ev) => {
      if (!ev.dataTransfer) return;
      const dragTargets =
        selectedIdSet.has(key) && selectedEntries.length > 1 ? selectedEntries : [entry];
      const { robloxAssetJson, plainText } = buildAssetDragPayloads(dragTargets);
      ev.dataTransfer.effectAllowed = 'copy';
      ev.dataTransfer.setData('application/x-roblox-asset', robloxAssetJson);
      ev.dataTransfer.setData('text/plain', plainText);
    });

    el.addEventListener('keydown', (ev) => {
      if (isImeComposingEvent(ev)) return;
      if (ev.key === 'Enter') {
        ev.preventDefault();
        if (entry.folder === 'places') handleOpenPlace(entry);
        else handleInsert(entry);
      } else if (ev.key === ' ') {
        ev.preventDefault();
        if (ui!.selectedIds.length !== 1 || ui!.selectedId !== key) {
          setSingleSelection(key);
          renderAssetManagerView(container, ctx);
          const nextEl = Array.from(container.querySelectorAll<HTMLElement>('[data-am-entry]')).find(
            (n) => n.dataset.amEntry === key,
          );
          nextEl?.focus();
        }
      } else if (ev.key === 'ArrowRight' || ev.key === 'ArrowDown') {
        ev.preventDefault();
        entryEls[(idx + 1) % entryEls.length]?.focus();
      } else if (ev.key === 'ArrowLeft' || ev.key === 'ArrowUp') {
        ev.preventDefault();
        entryEls[(idx - 1 + entryEls.length) % entryEls.length]?.focus();
      } else if (ev.key === 'Home') {
        ev.preventDefault();
        entryEls[0]?.focus();
      } else if (ev.key === 'End') {
        ev.preventDefault();
        entryEls[entryEls.length - 1]?.focus();
      } else if (ev.key === 'F2') {
        ev.preventDefault();
        handleRename(entry);
      } else if (ev.key === 'Delete' || ev.key === 'Backspace') {
        ev.preventDefault();
        const targets = selectedIdSet.has(key) && selectedEntries.length > 1 ? selectedEntries : [entry];
        handleRemoveMany(targets);
      } else if (ev.key === 'ContextMenu' || (ev.shiftKey && ev.key === 'F10')) {
        ev.preventDefault();
        ev.stopPropagation();
        const rect = el.getBoundingClientRect();
        openEntryContextMenu(rect.left + 16, rect.top + rect.height / 2);
      }
    });

    const openEntryContextMenu = (x: number, y: number) => {
      if (!selectedIdSet.has(key)) {
        setSingleSelection(key);
        container.querySelectorAll('.is-selected').forEach((n) => n.classList.remove('is-selected'));
        el.classList.add('is-selected');
      }
      const targets = selectedIdSet.has(key) && selectedEntries.length > 1 ? selectedEntries : [entry];
      if (targets.length > 1) {
        const validIds = targets.map((t) => resolveDisplayAssetId(t)).filter((id) => Boolean(id));
        showContextMenu(
          x,
          y,
          [
            {
              label: `Insert ${targets.length} Assets`,
              onClick: () => {
                for (const t of targets) {
                  if (t.folder === 'places') handleOpenPlace(t);
                  else handleInsert(t);
                }
              },
            },
            {
              label: `Copy ${targets.length} URIs`,
              disabled: validIds.length === 0,
              onClick: () => {
                const urisText = validIds.map((id) => `rbxassetid://${id}`).join('\n');
                copyTextToClipboard(
                  urisText,
                  (ok) => {
                    logPlugin(
                      ctx,
                      ok
                        ? `Asset Manager: Copied ${validIds.length} URI(s) to clipboard`
                        : `Asset Manager: URIs: ${urisText.replace(/\n/g, ', ')}`,
                    );
                  },
                  doc,
                );
              },
            },
            {
              label: `Copy ${targets.length} IDs to Clipboard`,
              disabled: validIds.length === 0,
              onClick: () => {
                const idsText = validIds.join('\n');
                copyTextToClipboard(
                  idsText,
                  (ok) => {
                    logPlugin(
                      ctx,
                      ok
                        ? `Asset Manager: Copied ${validIds.length} asset ID(s) to clipboard`
                        : `Asset Manager: Asset IDs: ${idsText.replace(/\n/g, ', ')}`,
                    );
                  },
                  doc,
                );
              },
            },
            { separator: true },
            {
              label: `Remove ${targets.length} From Game`,
              danger: true,
              onClick: () => handleRemoveMany(targets),
            },
          ],
          doc,
        );
        return;
      }
      const resolvedId = resolveDisplayAssetId(entry);
      const uri = resolvedId ? `rbxassetid://${resolvedId}` : '';
      const menuItems: ContextMenuAction[] =
        entry.folder === 'places'
          ? [{ label: 'Open Place', onClick: () => handleOpenPlace(entry) }]
          : [{ label: 'Insert', onClick: () => handleInsert(entry) }];
      if (entry.folder === 'meshes') {
        menuItems.push({ label: 'Insert With Location', onClick: () => handleInsert(entry, true) });
      }
      if (entry.folder === 'packages') {
        menuItems.push(
          {
            label: entry.autoUpdate ? 'Disable Auto-Update' : 'Enable Auto-Update',
            onClick: () => togglePackageAutoUpdate(entry),
          },
          {
            label: 'Update to Latest Package',
            onClick: () => updatePackageToLatest(entry),
          },
        );
      }
      const failedJob = entry.uploadStatus === 'failed' ? assetUploadJobs.get(key) : undefined;
      if (failedJob) {
        menuItems.push({ label: 'Retry Upload', onClick: () => runAssetUpload(failedJob) });
      }
      menuItems.push(
        {
          label: 'Copy URI',
          disabled: !uri,
          onClick: () => {
            if (!uri) return;
            copyTextToClipboard(
              uri,
              (ok) => {
                logPlugin(ctx, ok ? `Asset Manager: Copied ${uri}` : `Asset Manager: ${uri}`);
              },
              doc,
            );
          },
        },
        { label: 'Copy ID to Clipboard', disabled: !resolvedId, onClick: () => handleCopyId(entry) },
        { label: 'Rename', onClick: () => handleRename(entry) },
        { separator: true },
        {
          label: 'Remove From Game',
          danger: true,
          onClick: () => handleRemove(entry),
        },
      );
      showContextMenu(x, y, menuItems, doc);
    };

    el.addEventListener('contextmenu', (ev) => {
      ev.preventDefault();
      ev.stopPropagation();
      openEntryContextMenu(ev.clientX, ev.clientY);
    });
  });
}

/* -------------------------------------------------------------------------- */
/* 2. Drafts Widget                                                           */
/* -------------------------------------------------------------------------- */

export function computeLineDiff(beforeText: string, afterText: string): DiffLine[] {
  const normBefore = beforeText.replace(/\r\n/g, '\n');
  const normAfter = afterText.replace(/\r\n/g, '\n');
  const a = normBefore === '' ? [] : normBefore.split('\n');
  const b = normAfter === '' ? [] : normAfter.split('\n');
  const out: DiffLine[] = [];

  let prefix = 0;
  const minLen = Math.min(a.length, b.length);
  while (prefix < minLen && a[prefix] === b[prefix]) {
    out.push({ kind: 'same', leftLine: prefix + 1, rightLine: prefix + 1, text: a[prefix] });
    prefix += 1;
  }

  let aEnd = a.length - 1;
  let bEnd = b.length - 1;
  const suffix: DiffLine[] = [];
  while (aEnd >= prefix && bEnd >= prefix && a[aEnd] === b[bEnd]) {
    suffix.push({ kind: 'same', leftLine: aEnd + 1, rightLine: bEnd + 1, text: a[aEnd] });
    aEnd -= 1;
    bEnd -= 1;
  }

  const m = aEnd - prefix + 1;
  const n = bEnd - prefix + 1;

  if (m > 0 && n > 0 && m * n <= 250000) {
    const stride = n + 1;
    const dp = new Int32Array((m + 1) * stride);
    for (let i = m - 1; i >= 0; i -= 1) {
      const ai = a[prefix + i];
      const rowOff = i * stride;
      const nextRowOff = (i + 1) * stride;
      for (let j = n - 1; j >= 0; j -= 1) {
        if (ai === b[prefix + j]) {
          dp[rowOff + j] = dp[nextRowOff + j + 1] + 1;
        } else {
          const down = dp[nextRowOff + j];
          const right = dp[rowOff + j + 1];
          dp[rowOff + j] = down >= right ? down : right;
        }
      }
    }
    let i = 0;
    let j = 0;
    while (i < m && j < n) {
      if (a[prefix + i] === b[prefix + j]) {
        out.push({ kind: 'same', leftLine: prefix + i + 1, rightLine: prefix + j + 1, text: a[prefix + i] });
        i += 1;
        j += 1;
      } else if (dp[(i + 1) * stride + j] >= dp[i * stride + j + 1]) {
        out.push({ kind: 'del', leftLine: prefix + i + 1, rightLine: null, text: a[prefix + i] });
        i += 1;
      } else {
        out.push({ kind: 'add', leftLine: null, rightLine: prefix + j + 1, text: b[prefix + j] });
        j += 1;
      }
    }
    while (i < m) {
      out.push({ kind: 'del', leftLine: prefix + i + 1, rightLine: null, text: a[prefix + i] });
      i += 1;
    }
    while (j < n) {
      out.push({ kind: 'add', leftLine: null, rightLine: prefix + j + 1, text: b[prefix + j] });
      j += 1;
    }
  } else {
    for (let i = 0; i < m; i += 1) {
      out.push({ kind: 'del', leftLine: prefix + i + 1, rightLine: null, text: a[prefix + i] });
    }
    for (let j = 0; j < n; j += 1) {
      out.push({ kind: 'add', leftLine: null, rightLine: prefix + j + 1, text: b[prefix + j] });
    }
  }

  for (let k = suffix.length - 1; k >= 0; k -= 1) {
    out.push(suffix[k]);
  }
  return out;
}

function openDraftDiffDialog(
  draft: StudioScriptDraftTab,
  opts?: { onCommit?: () => void; onLog?: (msg: string) => void; doc?: Document | null },
): void {
  const targetDoc = opts?.doc || (typeof document !== 'undefined' ? document : null);
  if (!targetDoc || !targetDoc.body) return;
  const targetWin = targetDoc.defaultView || (typeof window !== 'undefined' ? window : null);
  if (!targetWin) return;
  const backdrop = targetDoc.createElement('div');
  backdrop.className = 'st-am-dialog-backdrop';
  backdrop.addEventListener('contextmenu', (ev) => ev.preventDefault());

  const diff = computeLineDiff(draft.savedSource || '', draft.source || '');
  const addedCount = diff.filter((l) => l.kind === 'add').length;
  const deletedCount = diff.filter((l) => l.kind === 'del').length;
  const hasChanges = addedCount > 0 || deletedCount > 0;
  const canCollapse = hasChanges && diff.length > 40;
  let showFullDiff = !canCollapse;

  const renderDiffHtml = (): string => {
    if (!hasChanges) {
      return '<div style="padding:12px;color:var(--st-muted)">No line differences from last saved source.</div>';
    }
    const renderLine = (line: DiffLine) =>
      `<div class="st-am-diff-line${line.kind === 'add' ? ' is-add' : line.kind === 'del' ? ' is-del' : ''}">
        <span class="st-am-diff-ln">${line.leftLine ?? ''}</span>
        <span class="st-am-diff-ln">${line.rightLine ?? ''}</span>
        <span>${line.kind === 'add' ? '+' : line.kind === 'del' ? '-' : ' '}</span>
        <span>${escapeHtml(line.text)}</span>
      </div>`;
    if (showFullDiff) {
      return diff.map(renderLine).join('');
    }
    const CONTEXT = 3;
    const keep = new Uint8Array(diff.length);
    for (let i = 0; i < diff.length; i += 1) {
      if (diff[i].kind !== 'same') {
        const lo = Math.max(0, i - CONTEXT);
        const hi = Math.min(diff.length - 1, i + CONTEXT);
        for (let k = lo; k <= hi; k += 1) keep[k] = 1;
      }
    }
    const chunks: string[] = [];
    let skipped = 0;
    for (let i = 0; i < diff.length; i += 1) {
      if (keep[i]) {
        if (skipped > 0) {
          chunks.push(
            `<div class="st-am-diff-line" style="color:var(--st-muted);font-style:italic"><span class="st-am-diff-ln">…</span><span class="st-am-diff-ln">…</span><span> </span><span>${skipped} unchanged line${skipped === 1 ? '' : 's'} hidden</span></div>`,
          );
          skipped = 0;
        }
        chunks.push(renderLine(diff[i]));
      } else {
        skipped += 1;
      }
    }
    if (skipped > 0) {
      chunks.push(
        `<div class="st-am-diff-line" style="color:var(--st-muted);font-style:italic"><span class="st-am-diff-ln">…</span><span class="st-am-diff-ln">…</span><span> </span><span>${skipped} unchanged line${skipped === 1 ? '' : 's'} hidden</span></div>`,
      );
    }
    return chunks.join('');
  };

  const dialog = targetDoc.createElement('div');
  dialog.className = 'st-am-dialog';
  dialog.setAttribute('role', 'dialog');
  dialog.setAttribute('aria-modal', 'true');
  dialog.style.maxWidth = '640px';
  dialog.innerHTML = `
    <div class="st-am-dialog-header">
      <span>Compare with server: ${escapeHtml(draft.name)}</span>
      <button type="button" class="st-am-icon-btn" data-am-close="1" aria-label="Close">${AM_SVG.close}</button>
    </div>
    <div class="st-am-dialog-body">
      <div style="display:flex;align-items:center;justify-content:space-between;gap:8px">
        <div class="st-am-note">${escapeHtml(draft.className)} | Left: last committed source | Right: uncommitted draft${hasChanges ? ` | +${addedCount} / -${deletedCount} lines` : ''}</div>
        ${canCollapse ? `<button type="button" class="st-am-btn" data-am-diff-toggle="1">Show Full File</button>` : ''}
      </div>
      <div class="st-am-diff-box" data-am-diff-box="1">
        ${renderDiffHtml()}
      </div>
    </div>
    <div class="st-am-dialog-footer">
      <button type="button" class="st-am-btn" data-am-copy-diff="1"${hasChanges ? '' : ' disabled'}>Copy Diff</button>
      <div style="display:flex;gap:6px">
        ${opts?.onCommit && !draft.deletedOnServer ? `<button type="button" class="st-am-btn st-am-btn-primary" data-am-diff-commit="1">Commit</button>` : ''}
        <button type="button" class="st-am-btn${opts?.onCommit && !draft.deletedOnServer ? '' : ' st-am-btn-primary'}" data-am-close-btn="1">Close</button>
      </div>
    </div>
  `;
  backdrop.appendChild(dialog);
  targetDoc.body.appendChild(backdrop);

  const previouslyFocused = targetDoc.activeElement as HTMLElement | null;
  const onKey = (ev: KeyboardEvent) => {
    if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      close();
    }
  };
  const close = () => {
    targetWin.removeEventListener('keydown', onKey, true);
    backdrop.remove();
    if (previouslyFocused && previouslyFocused.isConnected && typeof previouslyFocused.focus === 'function') {
      previouslyFocused.focus();
    }
  };
  targetWin.addEventListener('keydown', onKey, true);
  backdrop.addEventListener('mousedown', (ev) => {
    if (ev.target === backdrop) close();
  });
  dialog.querySelector('[data-am-close]')?.addEventListener('click', close);
  dialog.querySelector('[data-am-close-btn]')?.addEventListener('click', close);
  const toggleDiffBtn = dialog.querySelector<HTMLButtonElement>('[data-am-diff-toggle]');
  const diffBoxEl = dialog.querySelector<HTMLElement>('[data-am-diff-box]');
  toggleDiffBtn?.addEventListener('click', () => {
    showFullDiff = !showFullDiff;
    toggleDiffBtn.textContent = showFullDiff ? 'Changes Only' : 'Show Full File';
    if (diffBoxEl) diffBoxEl.innerHTML = renderDiffHtml();
  });
  const copyDiffBtn = dialog.querySelector<HTMLButtonElement>('[data-am-copy-diff]');
  copyDiffBtn?.addEventListener('click', () => {
    const unified = diff
      .map((l) => `${l.kind === 'add' ? '+' : l.kind === 'del' ? '-' : ' '}${l.text}`)
      .join('\n');
    copyTextToClipboard(
      unified,
      (ok) => {
        if (ok && copyDiffBtn) {
          const orig = copyDiffBtn.textContent;
          copyDiffBtn.textContent = 'Copied!';
          const setT =
            targetWin && typeof targetWin.setTimeout === 'function'
              ? targetWin.setTimeout.bind(targetWin)
              : setTimeout;
          setT(() => {
            if (copyDiffBtn.isConnected) copyDiffBtn.textContent = orig;
          }, 1200);
        }
        opts?.onLog?.(ok ? `Drafts: Copied diff for ${draft.name}` : `Drafts: Unable to copy diff for ${draft.name}`);
      },
      targetDoc,
    );
  });
  dialog.querySelector('[data-am-diff-commit]')?.addEventListener('click', () => {
    close();
    opts?.onCommit?.();
  });
}

const draftsQueryMap = new WeakMap<HTMLElement, string>();

export function renderDraftsWidgetView(container: HTMLElement | null, ctx: StudioPluginContext): void {
  if (!container) return;
  const doc = container.ownerDocument || document;
  injectPluginStyles(doc);

  const prevScroll = container.querySelector<HTMLElement>('.st-am-body')?.scrollTop ?? 0;
  const openTabs = ctx.getOpenScriptTabs?.() || [];
  const drafts = openTabs.filter((tab) => tab.dirty || tab.deletedOnServer || tab.outdated);
  const query = draftsQueryMap.get(container) || '';
  const qLower = query.trim().toLowerCase();
  const visibleDrafts = qLower
    ? drafts.filter(
        (d) =>
          d.name.toLowerCase().includes(qLower) ||
          d.className.toLowerCase().includes(qLower),
      )
    : drafts;

  container.innerHTML = `
    <div class="st-am-root" data-drafts-root="1">
      <div class="st-am-topbar">
        <strong style="font-size:12px;padding:0 4px">Drafts (${drafts.length})</strong>
        <span style="flex:1 1 auto"></span>
        <button type="button" class="st-am-btn" data-draft-discard-all="1"${visibleDrafts.length ? '' : ' disabled'} title="${qLower ? 'Discard filtered drafts' : 'Discard all drafts'}">${qLower ? 'Discard Shown' : 'Discard All'}</button>
        <button type="button" class="st-am-btn st-am-btn-primary" data-draft-commit-all="1"${visibleDrafts.some((d) => !d.deletedOnServer) ? '' : ' disabled'} title="${qLower ? 'Commit filtered drafts' : 'Commit all drafts'}">${qLower ? 'Commit Shown' : 'Commit All'}</button>
        <button type="button" class="st-am-icon-btn" data-draft-refresh="1" title="Refresh" aria-label="Refresh">${AM_SVG.refresh}</button>
      </div>
      ${
        drafts.length > 0
          ? `<div class="st-am-searchbar">
              <div class="st-am-search-wrap">
                <span class="st-am-search-icon" aria-hidden="true">${AM_SVG.search}</span>
                <input type="search" class="st-am-search-input" data-draft-search="1" placeholder="Filter drafts..." value="${escapeHtml(query)}" />
              </div>
            </div>`
          : ''
      }
      <div class="st-am-body">
        ${
          visibleDrafts.length
            ? visibleDrafts
                .map((draft) => {
                  const statusLabel = draft.deletedOnServer
                    ? 'Deleted'
                    : draft.outdated
                      ? 'Outdated'
                      : 'Uncommitted';
                  const statusClass = draft.deletedOnServer
                    ? ' is-danger'
                    : draft.outdated
                      ? ' is-warn'
                      : '';
                  const statusTitle = draft.deletedOnServer
                    ? 'The original script has been deleted from the server'
                    : draft.outdated
                      ? 'Newer version on server'
                      : 'Uncommitted';
                  const revertLabel = draft.outdated ? 'Restore' : 'Revert';
                  const revertTitle = draft.outdated ? 'Restore Server Version' : 'Discard Draft';
                  return `<div class="st-am-draft-row" data-draft-row="${draft.id}" tabindex="0">
                    <span>${scriptIconSvg(draft.className)}</span>
                    <div class="st-am-row-main">
                      <div class="st-am-row-name">${escapeHtml(draft.name)}</div>
                      <div class="st-am-row-sub">
                        ${escapeHtml(draft.className)}
                        <span class="st-am-status-pill${statusClass}" title="${escapeHtml(statusTitle)}">${escapeHtml(statusLabel)}</span>
                      </div>
                    </div>
                    <div class="st-am-draft-actions">
                      <button type="button" class="st-am-btn" data-draft-diff="${draft.id}" title="Compare with server">Diff</button>
                      <button type="button" class="st-am-btn" data-draft-revert="${draft.id}" title="${escapeHtml(revertTitle)}">${revertLabel}</button>
                      <button type="button" class="st-am-btn st-am-btn-primary" data-draft-commit="${draft.id}"${draft.deletedOnServer ? ' disabled title="Script was deleted on server"' : ''}>Commit</button>
                    </div>
                  </div>`;
                })
                .join('')
            : drafts.length > 0
              ? `<div class="st-am-empty"><div>No drafts matching "${escapeHtml(query.trim())}"</div></div>`
              : `<div class="st-am-empty">
                  <div>(Empty)</div>
                  <div class="st-am-note">All scripts are committed. Edit a script to see drafts here.</div>
                </div>`
        }
      </div>
      <div class="st-am-statusbar" role="status" aria-live="polite">
        <span>${drafts.length ? `${drafts.length} uncommitted draft${drafts.length === 1 ? '' : 's'}${qLower ? ` (${visibleDrafts.length} shown)` : ''}` : 'Saved'}</span>
        <span>Drafts</span>
      </div>
    </div>
  `;

  const root = container.querySelector<HTMLElement>('[data-drafts-root]');
  const draftsBodyEl = container.querySelector<HTMLElement>('.st-am-body');
  if (draftsBodyEl && prevScroll > 0) draftsBodyEl.scrollTop = prevScroll;
  root?.addEventListener('contextmenu', (ev) => {
    ev.preventDefault();
    ev.stopPropagation();
  });
  root?.addEventListener('keydown', (ev) => {
    const keyLower = typeof ev.key === 'string' ? ev.key.toLowerCase() : '';
    if (ev.key === 'F5') {
      ev.preventDefault();
      renderDraftsWidgetView(container, ctx);
    } else if ((ev.ctrlKey || ev.metaKey) && keyLower === 'f') {
      const searchInput = container.querySelector<HTMLInputElement>('[data-draft-search]');
      if (searchInput) {
        ev.preventDefault();
        ev.stopPropagation();
        searchInput.focus();
        searchInput.select();
      }
    }
  });

  const commitDraft = (draft: StudioScriptDraftTab) => {
    if (draft.deletedOnServer) {
      logPlugin(ctx, `Drafts: Cannot commit "${draft.name}" (deleted on server)`);
      return;
    }
    const ok = ctx.saveScriptTab ? ctx.saveScriptTab(draft.id) : false;
    logPlugin(
      ctx,
      ok
        ? `Drafts: ${draft.name} committed`
        : `Drafts: Draft commit requested for ${draft.name}`,
    );
    renderDraftsWidgetView(container, ctx);
  };

  const revertDraft = (draft: StudioScriptDraftTab) => {
    const title = draft.outdated ? 'Restore Server Version' : 'Discard Edits to Scripts';
    const message = draft.outdated
      ? `Replace local draft "${draft.name}" with the newer version from the server?`
      : `Are you sure you want to discard your uncommitted edits to the following scripts?\n\n${draft.name}`;
    openConfirmDialog(
      title,
      message,
      'Yes',
      'No',
      () => {
        const ok = ctx.revertScriptTab
          ? ctx.revertScriptTab(draft.id)
          : (() => {
              draft.source = draft.savedSource ?? draft.source;
              draft.dirty = false;
              return true;
            })();
        if (ok) {
          logPlugin(
            ctx,
            draft.outdated
              ? `Drafts: Restored server version for ${draft.name}`
              : `Drafts: Discarded draft for ${draft.name}`,
          );
        } else {
          logPlugin(ctx, `Drafts: Unable to discard draft for ${draft.name}`);
        }
        renderDraftsWidgetView(container, ctx);
      },
      true,
      doc,
    );
  };

  container.querySelector('[data-draft-discard-all]')?.addEventListener('click', () => {
    if (!visibleDrafts.length) return;
    const names = visibleDrafts.map((d) => d.name).join('\n');
    openConfirmDialog(
      'Discard Edits to Scripts',
      `Are you sure you want to discard your uncommitted edits to ${visibleDrafts.length} script(s)?\n\n${names}`,
      'Yes',
      'No',
      () => {
        let reverted = 0;
        let failed = 0;
        for (const draft of visibleDrafts) {
          const ok = ctx.revertScriptTab
            ? ctx.revertScriptTab(draft.id)
            : (() => {
                draft.source = draft.savedSource ?? draft.source;
                draft.dirty = false;
                return true;
              })();
          if (ok) reverted += 1;
          else failed += 1;
        }
        const suffix = failed ? ` (${failed} failed)` : '';
        logPlugin(ctx, `Drafts: Discarded ${reverted} draft(s)${suffix}`);
        renderDraftsWidgetView(container, ctx);
      },
      true,
      doc,
    );
  });

  container.querySelector('[data-draft-commit-all]')?.addEventListener('click', () => {
    let committed = 0;
    let skippedDeleted = 0;
    let failed = 0;
    for (const draft of visibleDrafts) {
      if (draft.deletedOnServer) {
        skippedDeleted += 1;
        continue;
      }
      if (ctx.saveScriptTab?.(draft.id)) committed += 1;
      else failed += 1;
    }
    const notes: string[] = [];
    if (skippedDeleted) notes.push(`${skippedDeleted} deleted on server skipped`);
    if (failed) notes.push(`${failed} failed`);
    const suffix = notes.length ? ` (${notes.join(', ')})` : '';
    logPlugin(ctx, `Drafts: ${committed} draft(s) committed${suffix}`);
    renderDraftsWidgetView(container, ctx);
  });

  container.querySelector('[data-draft-refresh]')?.addEventListener('click', () => {
    renderDraftsWidgetView(container, ctx);
  });

  container.querySelectorAll<HTMLButtonElement>('[data-draft-diff]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const id = Number(btn.dataset.draftDiff || 0);
      const draft = drafts.find((d) => d.id === id);
      if (draft) {
        openDraftDiffDialog(draft, {
          onCommit: () => commitDraft(draft),
          onLog: (msg) => logPlugin(ctx, msg),
          doc,
        });
      }
    });
  });

  container.querySelectorAll<HTMLButtonElement>('[data-draft-revert]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const id = Number(btn.dataset.draftRevert || 0);
      const draft = drafts.find((d) => d.id === id);
      if (draft) revertDraft(draft);
    });
  });

  container.querySelectorAll<HTMLButtonElement>('[data-draft-commit]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const id = Number(btn.dataset.draftCommit || 0);
      const draft = drafts.find((d) => d.id === id);
      if (draft) commitDraft(draft);
    });
  });

  const draftSearchEl = container.querySelector<HTMLInputElement>('[data-draft-search]');
  draftSearchEl?.addEventListener('input', () => {
    draftsQueryMap.set(container, draftSearchEl.value);
    const pos = draftSearchEl.selectionStart ?? draftSearchEl.value.length;
    renderDraftsWidgetView(container, ctx);
    const nextSearch = container.querySelector<HTMLInputElement>('[data-draft-search]');
    if (nextSearch) {
      nextSearch.focus();
      nextSearch.setSelectionRange(pos, pos);
    }
  });
  draftSearchEl?.addEventListener('keydown', (ev) => {
    if (isImeComposingEvent(ev)) return;
    if (ev.key === 'Escape' && draftsQueryMap.get(container)) {
      ev.preventDefault();
      ev.stopPropagation();
      draftsQueryMap.set(container, '');
      renderDraftsWidgetView(container, ctx);
      container.querySelector<HTMLInputElement>('[data-draft-search]')?.focus();
    } else if (ev.key === 'ArrowDown') {
      const firstRow = container.querySelector<HTMLElement>('[data-draft-row]');
      if (firstRow) {
        ev.preventDefault();
        firstRow.focus();
      }
    }
  });

  const draftRowEls = Array.from(container.querySelectorAll<HTMLElement>('[data-draft-row]'));
  draftRowEls.forEach((row, idx) => {
    const id = Number(row.dataset.draftRow || 0);
    const draft = visibleDrafts.find((d) => d.id === id);
    if (!draft) return;

    row.addEventListener('dblclick', (ev) => {
      if (asElement(ev.target)?.closest('button')) return;
      ctx.openScriptTab?.({ id: draft.id, name: draft.name, className: draft.className });
    });

    const openDraftContextMenu = (x: number, y: number) => {
      showContextMenu(
        x,
        y,
        [
          {
            label: 'Open Draft',
            onClick: () =>
              ctx.openScriptTab?.({ id: draft.id, name: draft.name, className: draft.className }),
          },
          {
            label: 'Compare with server',
            onClick: () =>
              openDraftDiffDialog(draft, {
                onCommit: () => commitDraft(draft),
                onLog: (msg) => logPlugin(ctx, msg),
                doc,
              }),
          },
          {
            label: 'Commit',
            disabled: Boolean(draft.deletedOnServer),
            onClick: () => commitDraft(draft),
          },
          { separator: true },
          {
            label: draft.outdated ? 'Restore Server Version' : 'Discard Draft',
            danger: true,
            onClick: () => revertDraft(draft),
          },
        ],
        doc,
      );
    };

    row.addEventListener('keydown', (ev) => {
      if (isImeComposingEvent(ev)) return;
      if (ev.key === 'Enter' && ev.target === row) {
        ev.preventDefault();
        ctx.openScriptTab?.({ id: draft.id, name: draft.name, className: draft.className });
      } else if (ev.key === 'ArrowDown' && ev.target === row) {
        ev.preventDefault();
        draftRowEls[(idx + 1) % draftRowEls.length]?.focus();
      } else if (ev.key === 'ArrowUp' && ev.target === row) {
        ev.preventDefault();
        draftRowEls[(idx - 1 + draftRowEls.length) % draftRowEls.length]?.focus();
      } else if (ev.key === 'Home' && ev.target === row) {
        ev.preventDefault();
        draftRowEls[0]?.focus();
      } else if (ev.key === 'End' && ev.target === row) {
        ev.preventDefault();
        draftRowEls[draftRowEls.length - 1]?.focus();
      } else if ((ev.key === 'ContextMenu' || (ev.shiftKey && ev.key === 'F10')) && ev.target === row) {
        ev.preventDefault();
        ev.stopPropagation();
        const rect = row.getBoundingClientRect();
        openDraftContextMenu(rect.left + 16, rect.top + rect.height / 2);
      }
    });

    row.addEventListener('contextmenu', (ev) => {
      ev.preventDefault();
      ev.stopPropagation();
      openDraftContextMenu(ev.clientX, ev.clientY);
    });
  });
}

/* -------------------------------------------------------------------------- */
/* 3. Manage Collaborators Dialog                                             */
/* -------------------------------------------------------------------------- */

export function renderManageCollaboratorsDialog(
  container: HTMLElement | null,
  ctx: StudioPluginContext,
): void {
  if (!container) return;
  const doc = container.ownerDocument || document;
  const win = doc.defaultView || (typeof window !== 'undefined' ? window : null);
  injectPluginStyles(doc);

  const state = ctx.getState();
  const ownerName = (state?.user || '').trim() || 'Creator';
  const placeTitle = (state?.placeTitle || '').trim() || 'My Project';
  const initial = readCollaboratorState(ownerName, win);

  const liveInfo = ctx.getLiveRoomInfo?.();
  const resolvedPlaceId = String(
    (liveInfo?.placeId && liveInfo.placeId !== '0' ? liveInfo.placeId : '') ||
      ctx.activePlaceId ||
      (state?.placeId || state?.gameId || '1818'),
  );
  const resolvedUniverseId = String(state?.gameId || resolvedPlaceId);
  let activeRoomId = String(liveInfo?.roomId || liveInfo?.teamTestRoomId || '');
  let connectedPlayers: Array<{ label: string; accountId?: number; sessionId?: number }> =
    Array.isArray(liveInfo?.players) ? liveInfo!.players.slice() : [];
  let friendsList: Array<{ id: number; name: string; displayName?: string }> = [];
  let groupsList: Array<{ id: number; name: string }> = [];
  let roomLoading = Boolean(activeRoomId);
  let friendsLoading = true;
  let statusMessage = '';

  const instanceId = `collab-${Date.now()}-${Math.floor(Math.random() * 1e6)}`;
  container.dataset.collabInstance = instanceId;
  const abortController = typeof AbortController !== 'undefined' ? new AbortController() : null;
  let roomFetchSeq = 0;
  let roomPollTimer: ReturnType<typeof setInterval> | null = null;
  let disposed = false;
  let saving = false;

  const stopRoomPolling = () => {
    if (roomPollTimer !== null) {
      if (win && typeof win.clearInterval === 'function') win.clearInterval(roomPollTimer as unknown as number);
      else clearInterval(roomPollTimer);
      roomPollTimer = null;
    }
  };
  const isStale = () => disposed || !container.isConnected || container.dataset.collabInstance !== instanceId;
  const closeDialog = () => {
    disposed = true;
    stopRoomPolling();
    abortController?.abort();
    ctx.onCloseDialog?.();
  };

  let teamCreateEnabled =
    Boolean(activeRoomId) ||
    (typeof state?.gameSettings?.teamCreateEnabled === 'boolean'
      ? Boolean(state.gameSettings.teamCreateEnabled)
      : initial.teamCreateEnabled);
  let collaborators: StudioCollaboratorRecord[] = initial.collaborators.map((c) => ({ ...c }));
  let removedSubjectIds: number[] = [];
  let searchQuery = '';
  let dirty = false;

  const paint = () => {
    if (isStale()) return;
    const prevDialogScroll = container.querySelector<HTMLElement>('.st-am-dialog-body')?.scrollTop ?? 0;
    const q = searchQuery.trim().toLowerCase();
    const filtered = collaborators.filter(
      (c) =>
        !q ||
        c.name.toLowerCase().includes(q) ||
        c.kind.toLowerCase().includes(q) ||
        c.permission.toLowerCase().includes(q),
    );
    const canAddNew =
      q.length > 0 &&
      !collaborators.some((c) => c.name.toLowerCase() === q);
    const filteredFriends = friendsList.filter(
      (f) =>
        !q ||
        f.name.toLowerCase().includes(q) ||
        String(f.displayName || '').toLowerCase().includes(q),
    );
    const filteredGroups = groupsList.filter(
      (g) => !q || g.name.toLowerCase().includes(q),
    );

    container.innerHTML = `
      <div class="st-am-dialog" style="max-width:100%;height:100%;box-shadow:none;border:none;border-radius:0" data-collab-root="1">
        <div class="st-am-dialog-header">
          <span>Collaboration - ${escapeHtml(placeTitle)}</span>
          <button type="button" class="st-am-icon-btn" data-collab-close="1" aria-label="Close">${AM_SVG.close}</button>
        </div>
        <div class="st-am-dialog-body">
          <div class="st-am-collab-card">
            <div class="st-am-switch-row">
              <div>
                <div style="font-weight:600">Enable Team Create</div>
                <div class="st-am-note">
                  ${
                    teamCreateEnabled
                      ? activeRoomId
                        ? `Team Create is enabled. Shared room: ${escapeHtml(activeRoomId)}`
                        : 'Team Create is enabled. Click Save to create a shared RCC room.'
                      : 'Team Create must be on to give access to your collaborators. Click Save to enable Team Create and edit with your friends.'
                  }
                </div>
              </div>
              <label class="st-am-switch">
                <input type="checkbox" data-collab-tc-toggle="1"${teamCreateEnabled ? ' checked' : ''} />
                <span>${teamCreateEnabled ? 'On' : 'Off'}</span>
              </label>
            </div>
            ${statusMessage ? `<div class="st-am-note" role="status" aria-live="polite" style="margin-top:6px;color:var(--st-accent,#00a2ff)">${escapeHtml(statusMessage)}</div>` : ''}
          </div>

          <div class="st-am-collab-card" style="padding:6px 8px">
            <div style="display:flex;align-items:center;justify-content:space-between;gap:8px;margin-bottom:4px">
              <div style="font-weight:600;font-size:12px">Connected Players${connectedPlayers.length ? ` (${connectedPlayers.length})` : ''}</div>
              <div style="display:flex;gap:4px;align-items:center">
                ${activeRoomId ? `<button type="button" class="st-am-icon-btn" data-collab-refresh-room="1" title="Refresh Connected Players" aria-label="Refresh Connected Players"${roomLoading ? ' disabled' : ''}>${AM_SVG.refresh}</button>` : ''}
                ${ctx.startTeamTest ? `<button type="button" class="st-am-btn" data-collab-team-test="1">Team Test</button>` : ''}
                ${ctx.cleanupTeamTest && activeRoomId ? `<button type="button" class="st-am-btn st-am-btn-danger" data-collab-stop-test="1">Stop Team Test</button>` : ''}
              </div>
            </div>
            ${
              roomLoading
                ? `<div class="st-am-note">Loading room players...</div>`
                : connectedPlayers.length > 0
                  ? connectedPlayers
                      .map(
                        (p) =>
                          `<div class="st-am-collab-row" style="min-height:28px">
                            <div class="st-am-avatar">${escapeHtml((p.label || '?').slice(0, 1).toUpperCase())}</div>
                            <div class="st-am-row-main">
                              <div class="st-am-row-name">${escapeHtml(p.label)}</div>
                              <div class="st-am-row-sub">${p.accountId ? `ID ${p.accountId}` : 'In session'}</div>
                            </div>
                            <span class="st-am-status-pill">Live</span>
                          </div>`,
                      )
                      .join('')
                  : `<div class="st-am-note">${activeRoomId ? 'No connected players in room yet.' : 'No active shared room. Enable Team Create and save to host one.'}</div>`
            }
          </div>

          <div style="display:flex;gap:6px;align-items:center">
            <div class="st-am-search-wrap">
              <span class="st-am-search-icon" aria-hidden="true">${AM_SVG.search}</span>
              <input
                type="search"
                class="st-am-search-input"
                data-collab-search="1"
                placeholder="Search Collaborators / Add Users and Groups"
                value="${escapeHtml(searchQuery)}"
              />
            </div>
            ${
              canAddNew
                ? `<button type="button" class="st-am-btn st-am-btn-primary" data-collab-add-user="1"${teamCreateEnabled ? '' : ' disabled title="Enable Team Create to add collaborators"'}>Add User</button>
                   <button type="button" class="st-am-btn" data-collab-add-group="1"${teamCreateEnabled ? '' : ' disabled title="Enable Team Create to add collaborators"'}>Add Group</button>`
                : ''
            }
          </div>

          <div class="st-am-collab-card" style="padding:2px 8px">
            ${
              filtered.length
                ? filtered
                    .map((collab) => {
                      const initialChar = (collab.name || '?').slice(0, 1).toUpperCase();
                      return `<div class="st-am-collab-row" data-collab-row="${escapeHtml(collab.id)}">
                        <div class="st-am-avatar">${escapeHtml(initialChar)}</div>
                        <div class="st-am-row-main">
                          <div class="st-am-row-name">${escapeHtml(collab.name)}</div>
                          <div class="st-am-row-sub">${
                            collab.isOwner
                              ? 'Owner'
                              : collab.kind === 'group'
                                ? 'Groups'
                                : 'Users'
                          }</div>
                        </div>
                        ${
                          collab.isOwner
                            ? `<span class="st-am-status-pill">Owner</span><span></span>`
                            : `<select class="st-am-select" data-collab-perm="${escapeHtml(collab.id)}" aria-label="Permission for ${escapeHtml(collab.name)}"${teamCreateEnabled ? '' : ' disabled title="Enable Team Create to edit permissions"'}>
                                <option value="Edit"${collab.permission === 'Edit' ? ' selected' : ''}>Edit</option>
                                <option value="Play"${collab.permission === 'Play' ? ' selected' : ''}>Play</option>
                                <option value="No Access"${collab.permission === 'No Access' ? ' selected' : ''}>No Access</option>
                              </select>
                              <button type="button" class="st-am-icon-btn" data-collab-remove="${escapeHtml(collab.id)}" title="Remove" aria-label="Remove"${teamCreateEnabled ? '' : ' disabled'}>${AM_SVG.close}</button>`
                        }
                      </div>`;
                    })
                    .join('')
                : `<div class="st-am-empty" style="min-height:70px">There were no results</div>`
            }
          </div>

          <div class="st-am-collab-card" style="padding:6px 8px">
            <div style="font-weight:600;font-size:12px;margin-bottom:4px">Invite Friends${groupsList.length ? ' & Groups' : ''}</div>
            ${
              friendsLoading
                ? `<div class="st-am-note">Loading friends...</div>`
                : filteredFriends.length > 0 || filteredGroups.length > 0
                  ? `${filteredFriends
                      .slice(0, 20)
                      .map((fr) => {
                        const already = collaborators.some(
                          (c) => c.name.toLowerCase() === fr.name.toLowerCase(),
                        );
                        return `<div class="st-am-collab-row" style="min-height:28px">
                          <div class="st-am-avatar">${escapeHtml((fr.displayName || fr.name || '?').slice(0, 1).toUpperCase())}</div>
                          <div class="st-am-row-main">
                            <div class="st-am-row-name">${escapeHtml(fr.displayName || fr.name)}</div>
                            <div class="st-am-row-sub">@${escapeHtml(fr.name)}</div>
                          </div>
                          ${
                            already
                              ? `<span class="st-am-status-pill">Added</span>`
                              : `<button type="button" class="st-am-btn" data-collab-invite-friend="${escapeHtml(fr.name)}"${teamCreateEnabled ? '' : ' disabled title="Enable Team Create to invite friends"'}>Invite</button>`
                          }
                        </div>`;
                      })
                      .join('')}${filteredGroups
                      .slice(0, 10)
                      .map((gr) => {
                        const already = collaborators.some(
                          (c) => c.name.toLowerCase() === gr.name.toLowerCase(),
                        );
                        return `<div class="st-am-collab-row" style="min-height:28px">
                          <div class="st-am-avatar">${escapeHtml((gr.name || 'G').slice(0, 1).toUpperCase())}</div>
                          <div class="st-am-row-main">
                            <div class="st-am-row-name">${escapeHtml(gr.name)}</div>
                            <div class="st-am-row-sub">Group</div>
                          </div>
                          ${
                            already
                              ? `<span class="st-am-status-pill">Added</span>`
                              : `<button type="button" class="st-am-btn" data-collab-invite-group="${escapeHtml(gr.name)}"${teamCreateEnabled ? '' : ' disabled title="Enable Team Create to invite groups"'}>Invite</button>`
                          }
                        </div>`;
                      })
                      .join('')}`
                  : `<div class="st-am-note">No friends or groups found.</div>`
            }
          </div>

          <div class="st-am-note">
            Permissions: <strong>Edit</strong> (Edit this experience) | <strong>Play</strong> (Playtest this experience) | <strong>No Access</strong> (Revoke all permissions)
          </div>
        </div>
        <div class="st-am-dialog-footer">
          <div style="display:flex;gap:6px">
            <button type="button" class="st-am-btn" data-collab-copy-edit="1" title="Copy link to edit this experience">Copy Edit Link</button>
            <button type="button" class="st-am-btn" data-collab-copy-test="1" title="Copy link to join Team Test play session">Copy Team Test Link</button>
          </div>
          <div style="display:flex;gap:6px">
            <button type="button" class="st-am-btn" data-collab-cancel="1"${saving ? ' disabled' : ''}>Cancel</button>
            <button type="button" class="st-am-btn st-am-btn-primary" data-collab-save="1"${saving ? ' disabled' : ''}>${saving ? 'Saving...' : 'Save'}</button>
          </div>
        </div>
      </div>
    `;

    const root = container.querySelector<HTMLElement>('[data-collab-root]');
    const dialogBody = container.querySelector<HTMLElement>('.st-am-dialog-body');
    if (dialogBody && prevDialogScroll > 0) dialogBody.scrollTop = prevDialogScroll;
    root?.addEventListener('contextmenu', (ev) => ev.preventDefault());
    root?.addEventListener('keydown', (ev) => {
      if (ev.key === 'Escape' && dirty) {
        ev.preventDefault();
        ev.stopPropagation();
        requestClose();
      }
    });

    const requestClose = () => {
      if (saving) return;
      if (dirty) {
        openConfirmDialog(
          'Discard Changes',
          'Would you like to discard all changes?',
          'Yes',
          'No',
          () => closeDialog(),
          true,
          doc,
        );
      } else {
        closeDialog();
      }
    };

    container.querySelector('[data-collab-close]')?.addEventListener('click', requestClose);
    container.querySelector('[data-collab-cancel]')?.addEventListener('click', requestClose);

    container.querySelector('[data-collab-refresh-room]')?.addEventListener('click', () => {
      loadRoomPlayers();
    });

    container.querySelector('[data-collab-team-test]')?.addEventListener('click', () => {
      logPlugin(ctx, 'Manage Collaborators: Starting Team Test session');
      Promise.resolve(ctx.startTeamTest?.()).catch((err) => {
        logPlugin(
          ctx,
          `Manage Collaborators: Team Test failed (${err instanceof Error ? err.message : String(err)})`,
        );
      });
      closeDialog();
    });

    container.querySelector('[data-collab-stop-test]')?.addEventListener('click', () => {
      ctx.cleanupTeamTest?.();
      activeRoomId = '';
      connectedPlayers = [];
      if (!teamCreateEnabled) stopRoomPolling();
      statusMessage = 'Team Test session stopped.';
      logPlugin(ctx, 'Manage Collaborators: Stopped Team Test session');
      paint();
    });

    container.querySelector<HTMLInputElement>('[data-collab-tc-toggle]')?.addEventListener('change', (ev) => {
      teamCreateEnabled = (ev.target as HTMLInputElement).checked;
      dirty = true;
      paint();
    });

    const searchInput = container.querySelector<HTMLInputElement>('[data-collab-search]');
    searchInput?.addEventListener('input', () => {
      searchQuery = searchInput.value;
      const pos = searchInput.selectionStart ?? searchQuery.length;
      paint();
      const next = container.querySelector<HTMLInputElement>('[data-collab-search]');
      if (next) {
        next.focus();
        next.setSelectionRange(pos, pos);
      }
    });

    searchInput?.addEventListener('keydown', (ev) => {
      if (isImeComposingEvent(ev)) return;
      if (ev.key === 'Escape' && searchQuery) {
        ev.preventDefault();
        ev.stopPropagation();
        searchQuery = '';
        paint();
        container.querySelector<HTMLInputElement>('[data-collab-search]')?.focus();
      } else if (ev.key === 'Enter' && canAddNew && teamCreateEnabled) {
        ev.preventDefault();
        addCollaborator('user');
      }
    });

    const addCollaborator = (kind: 'user' | 'group', explicitName?: string, explicitSubjectId?: number) => {
      if (!teamCreateEnabled) return;
      const name = (explicitName !== undefined ? explicitName : searchQuery).trim();
      if (!name) return;
      if (collaborators.some((c) => c.name.toLowerCase() === name.toLowerCase())) return;
      const matchedId =
        explicitSubjectId && explicitSubjectId > 0
          ? explicitSubjectId
          : kind === 'user'
            ? friendsList.find((f) => f.name.toLowerCase() === name.toLowerCase())?.id
            : groupsList.find((g) => g.name.toLowerCase() === name.toLowerCase())?.id;
      const validId = matchedId && matchedId > 0 ? matchedId : undefined;
      if (validId) {
        removedSubjectIds = removedSubjectIds.filter((sid) => sid !== validId);
      }
      collaborators.push({
        id: `${kind}:${Date.now()}-${Math.floor(Math.random() * 1000)}`,
        name,
        kind,
        permission: 'Edit',
        subjectId: validId,
      });
      if (explicitName === undefined) searchQuery = '';
      dirty = true;
      paint();
    };

    container.querySelector('[data-collab-add-user]')?.addEventListener('click', () => addCollaborator('user'));
    container.querySelector('[data-collab-add-group]')?.addEventListener('click', () => addCollaborator('group'));
    container.querySelectorAll<HTMLButtonElement>('[data-collab-invite-friend]').forEach((btn) => {
      btn.addEventListener('click', () => {
        const fname = btn.dataset.collabInviteFriend || '';
        if (fname) addCollaborator('user', fname);
      });
    });
    container.querySelectorAll<HTMLButtonElement>('[data-collab-invite-group]').forEach((btn) => {
      btn.addEventListener('click', () => {
        const gname = btn.dataset.collabInviteGroup || '';
        if (gname) addCollaborator('group', gname);
      });
    });

    container.querySelectorAll<HTMLSelectElement>('[data-collab-perm]').forEach((sel) => {
      sel.addEventListener('change', () => {
        const id = sel.dataset.collabPerm || '';
        const target = collaborators.find((c) => c.id === id);
        if (target && !target.isOwner) {
          const val = sel.value;
          target.permission =
            val === 'Play' || val === 'No Access' ? val : 'Edit';
          dirty = true;
        }
      });
    });

    container.querySelectorAll<HTMLButtonElement>('[data-collab-remove]').forEach((btn) => {
      btn.addEventListener('click', () => {
        const id = btn.dataset.collabRemove || '';
        const target = collaborators.find((c) => c.id === id);
        if (target?.subjectId && target.subjectId > 0 && !removedSubjectIds.includes(target.subjectId)) {
          removedSubjectIds.push(target.subjectId);
        }
        collaborators = collaborators.filter((c) => c.id !== id);
        dirty = true;
        paint();
      });
    });

    const copyLink = (kind: 'edit' | 'test', btn: HTMLButtonElement | null) => {
      const origin =
        win && win.location?.origin && win.location.origin !== 'null'
          ? win.location.origin
          : '';
      const roomParam = activeRoomId ? `roomId=${encodeURIComponent(activeRoomId)}&` : '';
      const url =
        kind === 'test'
          ? `${origin}/studio/play?${roomParam}placeId=${encodeURIComponent(resolvedPlaceId)}`
          : `${origin}/studio/${encodeURIComponent(resolvedPlaceId)}`;
      copyTextToClipboard(
        url,
        (ok) => {
          if (ok && btn) {
            const orig = btn.textContent;
            btn.textContent = 'Copied!';
            const setT = win && typeof win.setTimeout === 'function' ? win.setTimeout.bind(win) : setTimeout;
            setT(() => {
              if (btn.isConnected) btn.textContent = orig;
            }, 1400);
          } else if (!ok) {
            logPlugin(ctx, `Manage Collaborators: ${url}`);
          }
        },
        doc,
      );
    };

    const editLinkBtn = container.querySelector<HTMLButtonElement>('[data-collab-copy-edit]');
    const testLinkBtn = container.querySelector<HTMLButtonElement>('[data-collab-copy-test]');
    editLinkBtn?.addEventListener('click', () => copyLink('edit', editLinkBtn));
    testLinkBtn?.addEventListener('click', () => copyLink('test', testLinkBtn));

    container.querySelector('[data-collab-save]')?.addEventListener('click', () => {
      if (saving) return;
      saving = true;
      paint();
      void (async () => {
        try {
          writeCollaboratorState({ teamCreateEnabled, collaborators }, win);
          ctx.dispatchEvent(
            EV_SET_GAME_SETTING,
            0,
            `teamCreateEnabled=${teamCreateEnabled ? 'true' : 'false'}`,
          );
          if (resolvedUniverseId && resolvedUniverseId !== '0') {
            const uid = encodeURIComponent(resolvedUniverseId);
            try {
              await fetch(`/team-create-api/v1/universes/${uid}/settings`, {
                method: 'PATCH',
                credentials: 'include',
                headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
                body: JSON.stringify({ isEnabled: teamCreateEnabled }),
              });
            } catch {
              // Best-effort sync with Studio Team Create API; local + RCC state remains authoritative.
            }
            for (const subId of removedSubjectIds) {
              try {
                const delResp = await fetch(
                  `/team-create-api/v1/universes/${uid}/collaborators?subjectId=${encodeURIComponent(String(subId))}`,
                  {
                    method: 'DELETE',
                    credentials: 'include',
                    headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
                    body: JSON.stringify({ subjectId: subId }),
                  },
                );
                if (!delResp.ok) {
                  logPlugin(ctx, `Manage Collaborators: failed to remove subject ${subId} (HTTP ${delResp.status})`);
                }
              } catch (err) {
                logPlugin(
                  ctx,
                  `Manage Collaborators: remove error for subject ${subId} (${err instanceof Error ? err.message : String(err)})`,
                );
              }
            }
            removedSubjectIds = [];
            for (const collab of collaborators) {
              if (collab.isOwner) continue;
              try {
                const payload: Record<string, unknown> = {
                  username: collab.name,
                  action: collab.permission,
                };
                if (collab.subjectId && collab.subjectId > 0) {
                  payload.subjectId = collab.subjectId;
                }
                const resp = await fetch(`/team-create-api/v1/universes/${uid}/collaborators`, {
                  method: 'POST',
                  credentials: 'include',
                  headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
                  body: JSON.stringify(payload),
                });
                if (resp.ok) {
                  const json = (await resp.json().catch(() => null)) as Record<string, unknown> | null;
                  if (json && Array.isArray(json.data)) {
                    const matched = (json.data as Array<Record<string, unknown>>).find(
                      (row) => String(row.username || row.name || '').toLowerCase() === collab.name.toLowerCase(),
                    );
                    const assignedId = Number(matched?.subjectId || matched?.userId || 0);
                    if (Number.isFinite(assignedId) && assignedId > 0) {
                      collab.subjectId = assignedId;
                    }
                  } else if (json) {
                    const assignedId = Number(json.subjectId || json.userId || 0);
                    if (Number.isFinite(assignedId) && assignedId > 0) {
                      collab.subjectId = assignedId;
                    }
                  }
                } else {
                  logPlugin(ctx, `Manage Collaborators: failed to sync "${collab.name}" (HTTP ${resp.status})`);
                }
              } catch (err) {
                logPlugin(
                  ctx,
                  `Manage Collaborators: sync error for "${collab.name}" (${err instanceof Error ? err.message : String(err)})`,
                );
              }
            }
            writeCollaboratorState({ teamCreateEnabled, collaborators }, win);
          }
          let roomOpFailed = false;
          if (teamCreateEnabled && !activeRoomId) {
            try {
              const resp = await fetch('/rcc/rooms', {
                method: 'POST',
                credentials: 'include',
                headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
                body: JSON.stringify({
                  placeId: Number(resolvedPlaceId) || resolvedPlaceId,
                  isPrivate: false,
                  maxPlayers: 8,
                }),
              });
              if (resp.ok) {
                const data = (await resp.json().catch(() => null)) as Record<string, unknown> | null;
                const newRid = String(data?.roomId || data?.id || '').trim();
                if (newRid) {
                  activeRoomId = newRid;
                  statusMessage = `Shared room created: ${newRid}`;
                  logPlugin(ctx, `Team Create: created shared room ${newRid}`);
                }
              } else {
                roomOpFailed = true;
                statusMessage = `Failed to create Team Create room (HTTP ${resp.status}).`;
                logPlugin(ctx, `Team Create: failed to create room (HTTP ${resp.status})`);
              }
            } catch (err) {
              roomOpFailed = true;
              const msg = err instanceof Error ? err.message : String(err);
              statusMessage = `Failed to create Team Create room (${msg}).`;
              logPlugin(ctx, `Team Create: room create error (${msg})`);
            }
          } else if (!teamCreateEnabled && activeRoomId) {
            const ridToDelete = activeRoomId;
            try {
              const resp = await fetch(`/rcc/rooms/${encodeURIComponent(ridToDelete)}?force=1`, {
                method: 'DELETE',
                credentials: 'include',
              });
              if (resp.ok || resp.status === 404) {
                activeRoomId = '';
                connectedPlayers = [];
                logPlugin(ctx, `Team Create: deleted shared room ${ridToDelete}`);
              } else {
                roomOpFailed = true;
                statusMessage = `Failed to close shared room ${ridToDelete} (HTTP ${resp.status}).`;
                logPlugin(ctx, `Team Create: failed to delete room ${ridToDelete} (HTTP ${resp.status})`);
              }
            } catch (err) {
              roomOpFailed = true;
              const msg = err instanceof Error ? err.message : String(err);
              statusMessage = `Failed to close shared room ${ridToDelete} (${msg}).`;
              logPlugin(ctx, `Team Create: room delete error (${msg})`);
            }
          }
          dirty = false;
          logPlugin(
            ctx,
            `Manage Collaborators: Saved ${collaborators.length} collaborator(s) (Team Create: ${teamCreateEnabled ? 'On' : 'Off'})`,
          );
          if (roomOpFailed) {
            saving = false;
            paint();
          } else {
            closeDialog();
          }
        } finally {
          saving = false;
        }
      })();
    });
  };

  const loadRoomPlayers = (silent = false) => {
    if (isStale()) {
      stopRoomPolling();
      return;
    }
    if (!activeRoomId && !(resolvedUniverseId && resolvedUniverseId !== '0')) return;
    const seq = ++roomFetchSeq;
    if (!silent) {
      roomLoading = true;
      paint();
    }
    const merged: Array<{ label: string; accountId?: number; sessionId?: number }> = [];
    const seenLabels = new Set<string>();
    const addPlayer = (entry: { label: string; accountId?: number; sessionId?: number }) => {
      const key = entry.accountId ? `id:${entry.accountId}` : `lbl:${entry.label.toLowerCase()}`;
      if (seenLabels.has(key)) return;
      seenLabels.add(key);
      merged.push(entry);
    };
    const tasks: Array<Promise<void>> = [];
    if (activeRoomId) {
      tasks.push(
        fetch(`/rcc/rooms/${encodeURIComponent(activeRoomId)}`, {
          credentials: 'include',
          headers: { Accept: 'application/json' },
          signal: abortController?.signal,
        })
          .then((resp) => (resp.ok ? resp.json() : null))
          .then((json: Record<string, unknown> | null) => {
            if (json && Array.isArray(json.players)) {
              json.players.forEach((p: unknown, idx: number) => {
                if (typeof p === 'string') {
                  addPlayer({ label: p });
                  return;
                }
                const obj = (p && typeof p === 'object' ? p : {}) as Record<string, unknown>;
                addPlayer({
                  label: String(obj.username || obj.displayName || obj.name || `Player ${idx + 1}`),
                  accountId: Number(obj.accountId || obj.userId || 0) || undefined,
                  sessionId: Number(obj.sessionId || obj.id || 0) || undefined,
                });
              });
            }
          })
          .catch(() => {}),
      );
    }
    if (resolvedUniverseId && resolvedUniverseId !== '0') {
      tasks.push(
        fetch(
          `/team-create-api/v1/universes/${encodeURIComponent(resolvedUniverseId)}/active-session-members`,
          {
            credentials: 'include',
            headers: { Accept: 'application/json' },
            signal: abortController?.signal,
          },
        )
          .then((resp) => (resp.ok ? resp.json() : null))
          .then((json: Record<string, unknown> | null) => {
            if (json && Array.isArray(json.data)) {
              json.data.forEach((m: unknown, idx: number) => {
                if (!m || typeof m !== 'object') return;
                const obj = m as Record<string, unknown>;
                const lbl = String(obj.username || obj.displayName || obj.name || `Collaborator ${idx + 1}`);
                addPlayer({
                  label: lbl,
                  accountId: Number(obj.userId || obj.accountId || obj.id || 0) || undefined,
                });
              });
            }
          })
          .catch(() => {}),
      );
    }
    void Promise.all(tasks).finally(() => {
      if (isStale() || seq !== roomFetchSeq) return;
      connectedPlayers = merged;
      roomLoading = false;
      paint();
    });
  };

  const startRoomPolling = () => {
    if (isStale() || roomPollTimer !== null) return;
    if (!activeRoomId && !(teamCreateEnabled && resolvedUniverseId && resolvedUniverseId !== '0')) return;
    const setInt = win && typeof win.setInterval === 'function' ? win.setInterval.bind(win) : setInterval;
    roomPollTimer = setInt(() => {
      if (isStale() || (!activeRoomId && !teamCreateEnabled)) {
        stopRoomPolling();
        return;
      }
      if (!saving) loadRoomPlayers(true);
    }, 5000) as unknown as ReturnType<typeof setInterval>;
  };

  paint();

  if (activeRoomId || (teamCreateEnabled && resolvedUniverseId && resolvedUniverseId !== '0')) {
    loadRoomPlayers();
    startRoomPolling();
  }

  if (resolvedUniverseId && resolvedUniverseId !== '0') {
    void fetch(
      `/team-create-api/v1/universes/${encodeURIComponent(resolvedUniverseId)}/settings`,
      {
        credentials: 'include',
        headers: { Accept: 'application/json' },
        signal: abortController?.signal,
      },
    )
      .then((resp) => (resp.ok ? resp.json() : null))
      .then((json: Record<string, unknown> | null) => {
        if (isStale()) return;
        if (
          !dirty &&
          !activeRoomId &&
          json &&
          typeof json.isEnabled === 'boolean' &&
          json.isEnabled !== teamCreateEnabled
        ) {
          teamCreateEnabled = json.isEnabled;
          if (teamCreateEnabled) {
            loadRoomPlayers();
            startRoomPolling();
          } else {
            stopRoomPolling();
            connectedPlayers = [];
          }
          paint();
        }
      })
      .catch(() => {});

    void fetch(
      `/team-create-api/v1/universes/${encodeURIComponent(resolvedUniverseId)}/collaborators`,
      {
        credentials: 'include',
        headers: { Accept: 'application/json' },
        signal: abortController?.signal,
      },
    )
      .then((resp) => (resp.ok ? resp.json() : null))
      .then((json: Record<string, unknown> | null) => {
        if (isStale() || dirty || !json || !Array.isArray(json.data)) return;
        let changed = false;
        const byLower = new Map<string, StudioCollaboratorRecord>();
        for (const c of collaborators) byLower.set(c.name.toLowerCase(), c);
        for (const item of json.data) {
          if (!item || typeof item !== 'object') continue;
          const obj = item as Record<string, unknown>;
          const name = String(obj.name || obj.username || obj.displayName || '').trim();
          if (!name) continue;
          const lower = name.toLowerCase();
          const rawPerm = String(obj.action || obj.permission || 'Edit');
          const permission: CollaboratorPermission =
            rawPerm === 'Play' || rawPerm === 'No Access' ? rawPerm : 'Edit';
          const subId = Number(obj.subjectId || obj.userId || obj.id || 0);
          const validSubId = Number.isFinite(subId) && subId > 0 ? subId : undefined;
          const existing = byLower.get(lower);
          if (existing) {
            if (!existing.subjectId && validSubId) {
              existing.subjectId = validSubId;
              changed = true;
            }
            if (!existing.isOwner && existing.permission !== permission) {
              existing.permission = permission;
              changed = true;
            }
            continue;
          }
          const created: StudioCollaboratorRecord = {
            id: `api:${String(validSubId ?? lower)}`,
            name,
            kind:
              obj.subjectType === 'Group' || obj.groupId || obj.kind === 'group' ? 'group' : 'user',
            permission,
            subjectId: validSubId,
          };
          collaborators.push(created);
          byLower.set(lower, created);
          changed = true;
        }
        if (changed) paint();
      })
      .catch(() => {});
  }

  void fetch('/roblox/social/friends', {
    credentials: 'include',
    headers: { Accept: 'application/json' },
    signal: abortController?.signal,
  })
    .then((resp) => (resp.ok ? resp.json() : null))
    .then((json: unknown) => {
      if (isStale()) return;
      const list = Array.isArray(json)
        ? json
        : json && typeof json === 'object' && Array.isArray((json as Record<string, unknown>).data)
          ? ((json as Record<string, unknown>).data as unknown[])
          : json && typeof json === 'object' && Array.isArray((json as Record<string, unknown>).friends)
            ? ((json as Record<string, unknown>).friends as unknown[])
            : [];
      const seenFriends = new Set<string>();
      friendsList = list
        .map((item) => {
          if (!item || typeof item !== 'object') return null;
          const obj = item as Record<string, unknown>;
          const name = String(obj.name || obj.username || '').trim();
          if (!name || seenFriends.has(name.toLowerCase())) return null;
          seenFriends.add(name.toLowerCase());
          return {
            id: Number(obj.id || obj.userId || 0),
            name,
            displayName: obj.displayName ? String(obj.displayName) : undefined,
          };
        })
        .filter((x): x is { id: number; name: string; displayName?: string } => Boolean(x));
    })
    .catch(() => {})
    .finally(() => {
      if (isStale()) return;
      friendsLoading = false;
      paint();
    });

  void fetch('/creator-home-api/v1/groups', {
    credentials: 'include',
    headers: { Accept: 'application/json' },
    signal: abortController?.signal,
  })
    .then((resp) => (resp.ok ? resp.json() : null))
    .then((json: unknown) => {
      if (isStale()) return;
      const list = Array.isArray(json)
        ? json
        : json && typeof json === 'object' && Array.isArray((json as Record<string, unknown>).groups)
          ? ((json as Record<string, unknown>).groups as unknown[])
          : json && typeof json === 'object' && Array.isArray((json as Record<string, unknown>).data)
            ? ((json as Record<string, unknown>).data as unknown[])
            : [];
      const seen = new Set<string>();
      groupsList = list
        .map((item) => {
          if (!item || typeof item !== 'object') return null;
          const obj = item as Record<string, unknown>;
          const name = String(obj.name || '').trim();
          if (!name || seen.has(name.toLowerCase())) return null;
          seen.add(name.toLowerCase());
          return { id: Number(obj.id || obj.groupId || 0), name };
        })
        .filter((x): x is { id: number; name: string } => Boolean(x));
      if (groupsList.length > 0) paint();
    })
    .catch(() => {});
}
