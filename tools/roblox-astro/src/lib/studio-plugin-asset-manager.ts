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
  source: 'workspace' | 'place' | 'imported';
  assetId: string;
  addedAt: number;
  usedAt: number;
  mimeType?: string;
  dataUrl?: string;
  sizeBytes?: number;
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

const EV_SELECT_INSTANCE = 10;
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

function logPlugin(ctx: StudioPluginContext, msg: string): void {
  if (ctx.logOutput) ctx.logOutput(msg);
  else ctx.dispatchEvent(EV_LOG_OUTPUT, 0, msg);
}

function getStorage(): Storage | null {
  try {
    if (typeof window !== 'undefined' && window.localStorage) return window.localStorage;
  } catch {
    return null;
  }
  return null;
}

function readAssetState(): PersistedAssetState {
  const store = getStorage();
  if (!store) return { imported: [], renames: {}, removed: [], usedAt: {} };
  try {
    const raw = store.getItem(AM_STORAGE_KEY);
    if (!raw) return { imported: [], renames: {}, removed: [], usedAt: {} };
    const parsed = JSON.parse(raw) as Partial<PersistedAssetState>;
    return {
      imported: Array.isArray(parsed.imported) ? parsed.imported : [],
      renames: parsed.renames && typeof parsed.renames === 'object' ? parsed.renames : {},
      removed: Array.isArray(parsed.removed) ? parsed.removed : [],
      usedAt: parsed.usedAt && typeof parsed.usedAt === 'object' ? parsed.usedAt : {},
    };
  } catch {
    return { imported: [], renames: {}, removed: [], usedAt: {} };
  }
}

function writeAssetState(state: PersistedAssetState): void {
  const store = getStorage();
  if (!store) return;
  try {
    store.setItem(AM_STORAGE_KEY, JSON.stringify(state));
  } catch {
    // Ignore quota errors in restricted storage environments.
  }
}

function readCollaboratorState(ownerName: string): PersistedCollaboratorState {
  const ownerRow: StudioCollaboratorRecord = {
    id: 'owner',
    name: ownerName,
    kind: 'user',
    permission: 'Edit',
    isOwner: true,
    badge: 'Owner',
  };
  const store = getStorage();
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
    const hasOwner = list.some((c) => c.isOwner);
    return {
      teamCreateEnabled: Boolean(parsed.teamCreateEnabled),
      collaborators: hasOwner
        ? list.map((c) => (c.isOwner ? { ...c, name: ownerName, permission: 'Edit' } : c))
        : [ownerRow, ...list],
    };
  } catch {
    return { teamCreateEnabled: false, collaborators: [ownerRow] };
  }
}

function writeCollaboratorState(state: PersistedCollaboratorState): void {
  const store = getStorage();
  if (!store) return;
  try {
    store.setItem(COLLAB_STORAGE_KEY, JSON.stringify(state));
  } catch {
    // Ignore quota errors in restricted storage environments.
  }
}

function injectPluginStyles(): void {
  if (typeof document === 'undefined') return;
  if (document.getElementById(STYLE_ELEMENT_ID)) return;
  const style = document.createElement('style');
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
  color: #c93b3b;
  border-color: rgba(201, 59, 59, 0.45);
}

.st-am-btn-danger:hover:not(:disabled) {
  background: rgba(201, 59, 59, 0.12);
  border-color: #c93b3b;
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
  color: #c93b3b;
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
  background: rgba(217, 142, 0, 0.18);
  color: #a86b00;
}

.st-am-status-pill.is-danger {
  background: rgba(201, 59, 59, 0.16);
  color: #c93b3b;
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
`;
  document.head.appendChild(style);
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

function showContextMenu(x: number, y: number, items: ContextMenuAction[]): void {
  closeContextMenu();
  const menu = document.createElement('div');
  menu.className = 'st-am-ctx-menu';
  menu.setAttribute('role', 'menu');
  menu.addEventListener('contextmenu', (ev) => {
    ev.preventDefault();
  });

  for (const item of items) {
    if (item.separator) {
      const sep = document.createElement('div');
      sep.className = 'st-am-ctx-sep';
      menu.appendChild(sep);
      continue;
    }
    const btn = document.createElement('button');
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

  document.body.appendChild(menu);
  const rect = menu.getBoundingClientRect();
  const left = Math.min(Math.max(4, x), window.innerWidth - rect.width - 4);
  const top = Math.min(Math.max(4, y), window.innerHeight - rect.height - 4);
  menu.style.left = `${left}px`;
  menu.style.top = `${top}px`;

  const onDown = (ev: MouseEvent) => {
    if (!menu.contains(ev.target as Node)) closeContextMenu();
  };
  const onKey = (ev: KeyboardEvent) => {
    if (ev.key === 'Escape') closeContextMenu();
  };
  window.addEventListener('mousedown', onDown, true);
  window.addEventListener('keydown', onKey, true);
  activeContextMenu = menu;
  activeContextCleanup = () => {
    window.removeEventListener('mousedown', onDown, true);
    window.removeEventListener('keydown', onKey, true);
  };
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

function classifyExplorerNode(node: StudioPluginExplorerNode): AssetFolderKey | null {
  const cls = node.className;
  if (cls === 'Decal' || cls === 'Texture' || cls === 'ImageLabel' || cls === 'ImageButton') {
    return 'images';
  }
  if (cls === 'MeshPart' || cls === 'SpecialMesh' || cls === 'FileMesh' || cls === 'UnionOperation') {
    return 'meshes';
  }
  if (cls === 'PackageLink') {
    return 'packages';
  }
  if (cls === 'Sound' || cls === 'AudioPlayer' || cls === 'AudioEmitter') {
    return 'audio';
  }
  if (cls === 'Model' || cls === 'Tool' || cls === 'Accessory') {
    return 'models';
  }
  return null;
}

function collectLiveAssets(ctx: StudioPluginContext, persisted: PersistedAssetState): AssetManagerEntry[] {
  const state = ctx.getState();
  const removed = new Set(persisted.removed);
  const entries: AssetManagerEntry[] = [];
  const placeTitle = state?.placeTitle || 'My Project';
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
  }

  for (const node of state?.explorer || []) {
    const folder = classifyExplorerNode(node);
    if (!folder) continue;
    const key = `${folder}:${node.id}`;
    if (removed.has(key)) continue;
    entries.push({
      id: node.id,
      name: persisted.renames[key] || node.name,
      folder,
      className: node.className,
      source: 'workspace',
      assetId: String(node.id),
      addedAt: node.id,
      usedAt: persisted.usedAt[key] || node.id,
    });
  }

  for (const imp of persisted.imported) {
    const key = `${imp.folder}:${imp.id}`;
    if (removed.has(key)) continue;
    entries.push({
      ...imp,
      name: persisted.renames[key] || imp.name,
      usedAt: persisted.usedAt[key] || imp.usedAt || imp.addedAt,
    });
  }

  return entries;
}

function entryKey(entry: AssetManagerEntry): string {
  return entry.source === 'place' ? `place:${entry.id}` : `${entry.folder}:${entry.id}`;
}

function copyTextToClipboard(text: string, onDone: (ok: boolean) => void): void {
  if (typeof navigator !== 'undefined' && navigator.clipboard && navigator.clipboard.writeText) {
    navigator.clipboard.writeText(text).then(
      () => onDone(true),
      () => onDone(false),
    );
    return;
  }
  onDone(false);
}

function openConfirmDialog(
  title: string,
  message: string,
  confirmLabel: string,
  cancelLabel: string,
  onConfirm: () => void,
  danger = false,
): void {
  const backdrop = document.createElement('div');
  backdrop.className = 'st-am-dialog-backdrop';
  backdrop.addEventListener('contextmenu', (ev) => ev.preventDefault());

  const dialog = document.createElement('div');
  dialog.className = 'st-am-dialog';
  dialog.style.maxWidth = '400px';
  dialog.innerHTML = `
    <div class="st-am-dialog-header">
      <span>${escapeHtml(title)}</span>
      <button type="button" class="st-am-icon-btn" data-am-close="1" aria-label="Close">x</button>
    </div>
    <div class="st-am-dialog-body">
      <div>${escapeHtml(message)}</div>
    </div>
    <div class="st-am-dialog-footer" style="justify-content:flex-end">
      <button type="button" class="st-am-btn" data-am-cancel="1">${escapeHtml(cancelLabel)}</button>
      <button type="button" class="st-am-btn ${danger ? 'st-am-btn-danger' : 'st-am-btn-primary'}" data-am-confirm="1">${escapeHtml(confirmLabel)}</button>
    </div>
  `;
  backdrop.appendChild(dialog);
  document.body.appendChild(backdrop);

  const close = () => backdrop.remove();
  dialog.querySelector('[data-am-close]')?.addEventListener('click', close);
  dialog.querySelector('[data-am-cancel]')?.addEventListener('click', close);
  dialog.querySelector('[data-am-confirm]')?.addEventListener('click', () => {
    close();
    onConfirm();
  });
}

function openRenameDialog(currentName: string, onSave: (nextName: string) => void): void {
  const backdrop = document.createElement('div');
  backdrop.className = 'st-am-dialog-backdrop';
  backdrop.addEventListener('contextmenu', (ev) => ev.preventDefault());

  const dialog = document.createElement('div');
  dialog.className = 'st-am-dialog';
  dialog.style.maxWidth = '360px';
  dialog.innerHTML = `
    <div class="st-am-dialog-header">
      <span>Rename</span>
      <button type="button" class="st-am-icon-btn" data-am-close="1" aria-label="Close">x</button>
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
  document.body.appendChild(backdrop);

  const input = dialog.querySelector<HTMLInputElement>('[data-am-rename-input]');
  const close = () => backdrop.remove();
  const submit = () => {
    const val = (input?.value || '').trim();
    if (val) onSave(val);
    close();
  };

  dialog.querySelector('[data-am-close]')?.addEventListener('click', close);
  dialog.querySelector('[data-am-cancel]')?.addEventListener('click', close);
  dialog.querySelector('[data-am-save]')?.addEventListener('click', submit);
  input?.addEventListener('keydown', (ev) => {
    if (ev.key === 'Enter') submit();
    else if (ev.key === 'Escape') close();
  });
  input?.focus();
  input?.select();
}

function classifyImportedFile(file: File): AssetFolderKey {
  const name = file.name.toLowerCase();
  if (file.type.startsWith('image/') || /\.(png|jpe?g|webp|gif|bmp)$/.test(name)) return 'images';
  if (file.type.startsWith('audio/') || /\.(mp3|ogg|wav|flac|m4a)$/.test(name)) return 'audio';
  if (/\.(obj|fbx|gltf|glb|mesh)$/.test(name)) return 'meshes';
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
  injectPluginStyles();

  let ui = amStateMap.get(container);
  if (!ui) {
    const initialW = container.getBoundingClientRect().width || 0;
    ui = {
      currentFolder: null,
      history: [null],
      historyIndex: 0,
      viewMode: 'grid',
      sortMode: 'name-asc',
      query: '',
      selectedId: null,
      sidebarOpen: initialW === 0 || initialW >= 480,
    };
    amStateMap.set(container, ui);
  }

  const navigateTo = (folder: AssetFolderKey | null) => {
    if (ui!.currentFolder === folder) return;
    ui!.history = ui!.history.slice(0, ui!.historyIndex + 1);
    ui!.history.push(folder);
    ui!.historyIndex = ui!.history.length - 1;
    ui!.currentFolder = folder;
    ui!.selectedId = null;
    renderAssetManagerView(container, ctx);
  };

  const persisted = readAssetState();
  const allEntries = collectLiveAssets(ctx, persisted);
  const placeTitle = ctx.getState()?.placeTitle || 'My Project';
  const activeFolderDef = ASSET_FOLDERS.find((f) => f.key === ui!.currentFolder) || null;
  const queryLower = ui!.query.trim().toLowerCase();

  const sortEntries = (list: AssetManagerEntry[]): AssetManagerEntry[] => {
    const copy = list.slice();
    if (ui!.sortMode === 'name-asc') copy.sort((a, b) => a.name.localeCompare(b.name));
    else if (ui!.sortMode === 'name-desc') copy.sort((a, b) => b.name.localeCompare(a.name));
    else if (ui!.sortMode === 'recent-added') copy.sort((a, b) => b.addedAt - a.addedAt);
    else copy.sort((a, b) => b.usedAt - a.usedAt);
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

  const visibleFolders =
    ui!.currentFolder === null && !queryLower
      ? ASSET_FOLDERS
      : ui!.currentFolder === null
        ? ASSET_FOLDERS.filter((f) => f.label.toLowerCase().includes(queryLower))
        : [];

  const canBack = ui.historyIndex > 0;
  const canForward = ui.historyIndex < ui.history.length - 1;
  const selectedEntry =
    ui.selectedId !== null
      ? visibleEntries.find((e) => entryKey(e) === ui!.selectedId) ||
        allEntries.find((e) => entryKey(e) === ui!.selectedId) ||
        null
      : null;

  const containerW = container.getBoundingClientRect().width || 0;
  const showSidebar = ui.sidebarOpen && !(selectedEntry && containerW > 0 && containerW < 680);

  container.innerHTML = `
    <div class="st-am-root" data-am-root="1">
      <div class="st-am-topbar">
        <button type="button" class="st-am-icon-btn${showSidebar ? ' is-active' : ''}" data-am-sidebar-toggle="1" title="Toggle Sidebar" aria-label="Toggle Sidebar">${AM_SVG.sidebar}</button>
        <button type="button" class="st-am-icon-btn" data-am-back="1" title="Go Back" aria-label="Back"${canBack ? '' : ' disabled'}>${AM_SVG.back}</button>
        <button type="button" class="st-am-icon-btn" data-am-fwd="1" title="Go Forward" aria-label="Forward"${canForward ? '' : ' disabled'}>${AM_SVG.fwd}</button>
        <div class="st-am-breadcrumbs" aria-label="Breadcrumbs">
          <button type="button" class="st-am-crumb${activeFolderDef ? '' : ' is-current'}" data-am-crumb="root">${escapeHtml(placeTitle)}</button>
          ${
            activeFolderDef
              ? `<span class="st-am-crumb-sep">${AM_SVG.crumbSep}</span><span class="st-am-crumb is-current">${escapeHtml(activeFolderDef.label)}</span>`
              : ''
          }
        </div>
        <button type="button" class="st-am-btn" data-am-bulk-import="1" title="Import">${AM_SVG.import}<span>Import</span></button>
        <div class="st-am-view-toggle" role="group" aria-label="View Mode">
          <button type="button" class="st-am-icon-btn${ui.viewMode === 'grid' ? ' is-active' : ''}" data-am-view="grid" title="Grid View" aria-label="Grid View">${AM_SVG.grid}</button>
          <button type="button" class="st-am-icon-btn${ui.viewMode === 'list' ? ' is-active' : ''}" data-am-view="list" title="List View" aria-label="List View">${AM_SVG.list}</button>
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
      <div class="st-am-split">
        ${
          showSidebar
            ? `<nav class="st-am-sidebar" aria-label="Asset folders">
                <div class="st-am-sidebar-header">This Experience</div>
                <button type="button" class="st-am-sidebar-item${ui.currentFolder === null ? ' is-active' : ''}" data-am-sidebar-folder="">
                  <span class="st-am-sidebar-ico">${AM_SVG.allAssets}</span>
                  <span class="st-am-sidebar-lbl">All Assets</span>
                  <span class="st-am-sidebar-count">${allEntries.length}</span>
                </button>
                ${ASSET_FOLDERS.map((folder) => {
                  const count = folderCount(folder.key);
                  const active = ui!.currentFolder === folder.key ? ' is-active' : '';
                  return `<button type="button" class="st-am-sidebar-item${active}" data-am-sidebar-folder="${folder.key}">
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
            ui.currentFolder === null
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
                ? `<div class="${ui.viewMode === 'grid' ? 'st-am-grid' : 'st-am-list'}">
                    ${visibleEntries
                      .map((entry) => {
                        const key = entryKey(entry);
                        const sel = ui!.selectedId === key ? ' is-selected' : '';
                        const thumb = entry.dataUrl
                          ? `<img src="${escapeHtml(entry.dataUrl)}" alt="${escapeHtml(entry.name)}" />`
                          : assetIconSvg(entry.folder);
                        if (ui!.viewMode === 'grid') {
                          return `<div class="st-am-tile${sel}" data-am-entry="${escapeHtml(key)}" tabindex="0">
                            <div class="st-am-tile-icon">${thumb}</div>
                            <div class="st-am-tile-name" title="${escapeHtml(entry.name)}">${escapeHtml(entry.name)}</div>
                            <div class="st-am-tile-meta">${escapeHtml(entry.className)}</div>
                          </div>`;
                        }
                        return `<div class="st-am-row${sel}" data-am-entry="${escapeHtml(key)}" tabindex="0">
                          <span>${assetIconSvg(entry.folder)}</span>
                          <div class="st-am-row-main">
                            <div class="st-am-row-name">${escapeHtml(entry.name)}</div>
                            <div class="st-am-row-sub">${escapeHtml(entry.className)} | ID: ${escapeHtml(entry.assetId)}</div>
                          </div>
                          <span class="st-am-tile-meta">${escapeHtml(entry.source)}</span>
                        </div>`;
                      })
                      .join('')}
                  </div>`
                : `<div class="st-am-empty">
                    <div>${escapeHtml(queryLower ? 'No results found' : activeFolderDef?.emptyLabel || 'No results found')}</div>
                  </div>`
          }
        </div>
        ${
          selectedEntry
            ? `<aside class="st-am-details" data-am-details="1" aria-label="Asset Details">
                <div class="st-am-details-header">
                  <div class="st-am-details-title" title="${escapeHtml(selectedEntry.name)}">${escapeHtml(selectedEntry.name)}</div>
                  <button type="button" class="st-am-icon-btn" data-am-details-close="1" title="Close" aria-label="Close Details">${AM_SVG.close}</button>
                </div>
                <div class="st-am-details-thumb">
                  ${
                    selectedEntry.dataUrl
                      ? `<img src="${escapeHtml(selectedEntry.dataUrl)}" alt="${escapeHtml(selectedEntry.name)}" />`
                      : assetIconSvg(selectedEntry.folder)
                  }
                </div>
                <div class="st-am-details-actions">
                  <button type="button" class="st-am-btn st-am-btn-primary" data-am-details-primary="1">${selectedEntry.folder === 'places' ? 'Open Place' : 'Insert'}</button>
                  <button type="button" class="st-am-btn" data-am-details-copy-uri="1" title="Copy rbxassetid URI">${AM_SVG.copy}<span>Copy URI</span></button>
                </div>
                <div class="st-am-details-section">
                  <div class="st-am-details-section-title">Details</div>
                  <div class="st-am-details-row"><span class="st-am-details-key">Asset Type</span><span class="st-am-details-val">${escapeHtml(selectedEntry.className)}</span></div>
                  <div class="st-am-details-row"><span class="st-am-details-key">Asset ID</span><span class="st-am-details-val">${escapeHtml((selectedEntry.assetId && selectedEntry.assetId !== '0') ? selectedEntry.assetId : (selectedEntry.id > 0 ? String(selectedEntry.id) : '-'))}</span></div>
                  <div class="st-am-details-row"><span class="st-am-details-key">Source</span><span class="st-am-details-val">${escapeHtml(selectedEntry.source)}</span></div>
                  <div class="st-am-details-row"><span class="st-am-details-key">Added</span><span class="st-am-details-val">${formatAssetDate(selectedEntry.addedAt)}</span></div>
                </div>
              </aside>`
            : ''
        }
      </div>
    </div>
  `;

  const root = container.querySelector<HTMLElement>('[data-am-root]');
  root?.addEventListener('contextmenu', (ev) => {
    ev.preventDefault();
  });

  const handleInsert = (entry: AssetManagerEntry) => {
    const next = readAssetState();
    next.usedAt[entryKey(entry)] = Date.now();
    writeAssetState(next);
    if (ctx.onInsertAsset) {
      ctx.onInsertAsset(entry);
    } else if (entry.source === 'workspace') {
      ctx.dispatchEvent(EV_SELECT_INSTANCE, entry.id);
    } else {
      ctx.dispatchEvent(EV_INSERT_OBJECT, 0, entry.className === 'Place' ? 'Model' : entry.className);
    }
    logPlugin(ctx, `Asset Manager: Insert "${entry.name}" (${entry.className})`);
  };

  const handleCopyId = (entry: AssetManagerEntry) => {
    const idText = entry.assetId || String(entry.id);
    copyTextToClipboard(idText, (ok) => {
      logPlugin(
        ctx,
        ok
          ? `Asset Manager: Copied ID ${idText} to clipboard`
          : `Asset Manager: Asset ID ${idText}`,
      );
    });
  };

  const handleRename = (entry: AssetManagerEntry) => {
    openRenameDialog(entry.name, (nextName) => {
      const next = readAssetState();
      next.renames[entryKey(entry)] = nextName;
      writeAssetState(next);
      logPlugin(ctx, `Asset Manager: Renamed "${entry.name}" to "${nextName}"`);
      renderAssetManagerView(container, ctx);
    });
  };

  const handleOpenPlace = (entry: AssetManagerEntry) => {
    if (ctx.onOpenPlace) ctx.onOpenPlace(entry);
    else logPlugin(ctx, `Asset Manager: Open Place "${entry.name}" (ID: ${entry.assetId})`);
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
        const next = readAssetState();
        const key = entryKey(entry);
        if (!next.removed.includes(key)) next.removed.push(key);
        writeAssetState(next);
        ui!.selectedId = null;
        logPlugin(ctx, `Asset Manager: Removed "${entry.name}" from game`);
        renderAssetManagerView(container, ctx);
      },
      true,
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

  if (selectedEntry) {
    container.querySelector('[data-am-details-close]')?.addEventListener('click', () => {
      ui!.selectedId = null;
      renderAssetManagerView(container, ctx);
    });
    container.querySelector('[data-am-details-primary]')?.addEventListener('click', () => {
      if (selectedEntry.folder === 'places') handleOpenPlace(selectedEntry);
      else handleInsert(selectedEntry);
    });
    container.querySelector('[data-am-details-copy-uri]')?.addEventListener('click', () => {
      const uri = `rbxassetid://${selectedEntry.assetId || String(selectedEntry.id)}`;
      copyTextToClipboard(uri, (ok) => {
        logPlugin(ctx, ok ? `Asset Manager: Copied ${uri}` : `Asset Manager: ${uri}`);
      });
    });
  }

  container.querySelector('[data-am-back]')?.addEventListener('click', () => {
    if (ui!.historyIndex > 0) {
      ui!.historyIndex -= 1;
      ui!.currentFolder = ui!.history[ui!.historyIndex];
      ui!.selectedId = null;
      renderAssetManagerView(container, ctx);
    }
  });

  container.querySelector('[data-am-fwd]')?.addEventListener('click', () => {
    if (ui!.historyIndex < ui!.history.length - 1) {
      ui!.historyIndex += 1;
      ui!.currentFolder = ui!.history[ui!.historyIndex];
      ui!.selectedId = null;
      renderAssetManagerView(container, ctx);
    }
  });

  container.querySelector('[data-am-crumb="root"]')?.addEventListener('click', () => navigateTo(null));

  container.querySelectorAll<HTMLButtonElement>('[data-am-view]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const mode = btn.dataset.amView as AssetViewMode;
      if (mode === 'grid' || mode === 'list') {
        ui!.viewMode = mode;
        renderAssetManagerView(container, ctx);
      }
    });
  });

  container.querySelector('[data-am-refresh]')?.addEventListener('click', () => {
    renderAssetManagerView(container, ctx);
  });

  container.querySelector<HTMLSelectElement>('[data-am-sort]')?.addEventListener('change', (ev) => {
    const val = (ev.target as HTMLSelectElement).value as AssetSortMode;
    ui!.sortMode = val;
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

  container.querySelector('[data-am-bulk-import]')?.addEventListener('click', () => {
    const input = document.createElement('input');
    input.type = 'file';
    input.multiple = true;
    input.accept = 'image/*,audio/*,.obj,.fbx,.gltf,.glb,.rbxm,.rbxmx,.rbxl,.rbxlx';
    input.addEventListener('change', () => {
      const files = Array.from(input.files || []);
      if (!files.length) return;
      const next = readAssetState();
      const baseTime = Date.now();
      let importedCount = 0;
      const finishOne = () => {
        importedCount += 1;
        if (importedCount === files.length) {
          writeAssetState(next);
          logPlugin(ctx, `Asset Manager: Added ${files.length} asset(s) to game`);
          renderAssetManagerView(container, ctx);
        }
      };
      files.forEach((file, idx) => {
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
        const id = baseTime + idx;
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
        };
        if (folder === 'images' && file.size < 256 * 1024) {
          const reader = new FileReader();
          reader.onload = () => {
            if (typeof reader.result === 'string') entry.dataUrl = reader.result;
            next.imported.push(entry);
            finishOne();
          };
          reader.onerror = () => {
            next.imported.push(entry);
            finishOne();
          };
          reader.readAsDataURL(file);
        } else {
          next.imported.push(entry);
          finishOne();
        }
      });
    });
    input.click();
  });

  container.querySelectorAll<HTMLElement>('[data-am-folder]').forEach((el) => {
    const key = el.dataset.amFolder as AssetFolderKey;
    el.addEventListener('dblclick', () => navigateTo(key));
    el.addEventListener('click', () => navigateTo(key));
    el.addEventListener('contextmenu', (ev) => {
      ev.preventDefault();
      showContextMenu(ev.clientX, ev.clientY, [
        { label: 'Open', onClick: () => navigateTo(key) },
        { label: 'Refresh', onClick: () => renderAssetManagerView(container, ctx) },
      ]);
    });
  });

  container.querySelectorAll<HTMLElement>('[data-am-entry]').forEach((el) => {
    const key = el.dataset.amEntry || '';
    const entry = visibleEntries.find((e) => entryKey(e) === key);
    if (!entry) return;

    el.addEventListener('click', () => {
      if (ui!.selectedId === key) return;
      ui!.selectedId = key;
      renderAssetManagerView(container, ctx);
    });

    el.addEventListener('dblclick', () => {
      if (entry.folder === 'places') handleOpenPlace(entry);
      else handleInsert(entry);
    });

    el.addEventListener('contextmenu', (ev) => {
      ev.preventDefault();
      if (ui!.selectedId !== key) {
        ui!.selectedId = key;
        container.querySelectorAll('.is-selected').forEach((n) => n.classList.remove('is-selected'));
        el.classList.add('is-selected');
      }
      const uri = `rbxassetid://${entry.assetId || String(entry.id)}`;
      showContextMenu(ev.clientX, ev.clientY, [
        { label: 'Insert', onClick: () => handleInsert(entry) },
        {
          label: 'Copy URI',
          onClick: () => {
            copyTextToClipboard(uri, (ok) => {
              logPlugin(ctx, ok ? `Asset Manager: Copied ${uri}` : `Asset Manager: ${uri}`);
            });
          },
        },
        { label: 'Copy ID to Clipboard', onClick: () => handleCopyId(entry) },
        { label: 'Rename', onClick: () => handleRename(entry) },
        {
          label: 'Open Place',
          disabled: entry.folder !== 'places',
          onClick: () => handleOpenPlace(entry),
        },
        { separator: true },
        {
          label: 'Remove From Game',
          danger: true,
          onClick: () => handleRemove(entry),
        },
      ]);
    });
  });
}

/* -------------------------------------------------------------------------- */
/* 2. Drafts Widget                                                           */
/* -------------------------------------------------------------------------- */

function computeLineDiff(beforeText: string, afterText: string): DiffLine[] {
  const a = beforeText.split('\n');
  const b = afterText.split('\n');
  const out: DiffLine[] = [];
  const max = Math.max(a.length, b.length);
  let left = 1;
  let right = 1;
  for (let i = 0; i < max; i += 1) {
    const la = i < a.length ? a[i] : null;
    const lb = i < b.length ? b[i] : null;
    if (la === lb && la !== null) {
      out.push({ kind: 'same', leftLine: left++, rightLine: right++, text: la });
    } else {
      if (la !== null) out.push({ kind: 'del', leftLine: left++, rightLine: null, text: la });
      if (lb !== null) out.push({ kind: 'add', leftLine: null, rightLine: right++, text: lb });
    }
  }
  return out;
}

function openDraftDiffDialog(draft: StudioScriptDraftTab): void {
  const backdrop = document.createElement('div');
  backdrop.className = 'st-am-dialog-backdrop';
  backdrop.addEventListener('contextmenu', (ev) => ev.preventDefault());

  const diff = computeLineDiff(draft.savedSource || '', draft.source || '');
  const hasChanges = diff.some((l) => l.kind !== 'same');

  const dialog = document.createElement('div');
  dialog.className = 'st-am-dialog';
  dialog.style.maxWidth = '640px';
  dialog.innerHTML = `
    <div class="st-am-dialog-header">
      <span>Compare with server: ${escapeHtml(draft.name)}</span>
      <button type="button" class="st-am-icon-btn" data-am-close="1" aria-label="Close">x</button>
    </div>
    <div class="st-am-dialog-body">
      <div class="st-am-note">${escapeHtml(draft.className)} | Left: last committed source | Right: uncommitted draft</div>
      <div class="st-am-diff-box">
        ${
          hasChanges
            ? diff
                .map(
                  (line) =>
                    `<div class="st-am-diff-line${line.kind === 'add' ? ' is-add' : line.kind === 'del' ? ' is-del' : ''}">
                      <span class="st-am-diff-ln">${line.leftLine ?? ''}</span>
                      <span class="st-am-diff-ln">${line.rightLine ?? ''}</span>
                      <span>${line.kind === 'add' ? '+' : line.kind === 'del' ? '-' : ' '}</span>
                      <span>${escapeHtml(line.text)}</span>
                    </div>`,
                )
                .join('')
            : '<div style="padding:12px;color:var(--st-muted)">No line differences from last saved source.</div>'
        }
      </div>
    </div>
    <div class="st-am-dialog-footer" style="justify-content:flex-end">
      <button type="button" class="st-am-btn st-am-btn-primary" data-am-close-btn="1">Close</button>
    </div>
  `;
  backdrop.appendChild(dialog);
  document.body.appendChild(backdrop);

  const close = () => backdrop.remove();
  dialog.querySelector('[data-am-close]')?.addEventListener('click', close);
  dialog.querySelector('[data-am-close-btn]')?.addEventListener('click', close);
}

export function renderDraftsWidgetView(container: HTMLElement | null, ctx: StudioPluginContext): void {
  if (!container) return;
  injectPluginStyles();

  const openTabs = ctx.getOpenScriptTabs?.() || [];
  const drafts = openTabs.filter((tab) => tab.dirty || tab.deletedOnServer || tab.outdated);

  container.innerHTML = `
    <div class="st-am-root" data-drafts-root="1">
      <div class="st-am-topbar">
        <strong style="font-size:12px;padding:0 4px">Drafts (${drafts.length})</strong>
        <span style="flex:1 1 auto"></span>
        <button type="button" class="st-am-btn st-am-btn-primary" data-draft-commit-all="1"${drafts.length ? '' : ' disabled'}>Commit All</button>
        <button type="button" class="st-am-icon-btn" data-draft-refresh="1" title="Refresh" aria-label="Refresh">R</button>
      </div>
      <div class="st-am-body">
        ${
          drafts.length
            ? drafts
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
                  return `<div class="st-am-draft-row" data-draft-row="${draft.id}">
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
                      <button type="button" class="st-am-btn" data-draft-revert="${draft.id}" title="Discard Draft">Revert</button>
                      <button type="button" class="st-am-btn st-am-btn-primary" data-draft-commit="${draft.id}">Commit</button>
                    </div>
                  </div>`;
                })
                .join('')
            : `<div class="st-am-empty">
                <div>(Empty)</div>
                <div class="st-am-note">All scripts are committed. Edit a script to see drafts here.</div>
              </div>`
        }
      </div>
      <div class="st-am-statusbar">
        <span>${drafts.length ? `${drafts.length} uncommitted draft${drafts.length === 1 ? '' : 's'}` : 'Saved'}</span>
        <span>Drafts</span>
      </div>
    </div>
  `;

  const root = container.querySelector<HTMLElement>('[data-drafts-root]');
  root?.addEventListener('contextmenu', (ev) => ev.preventDefault());

  const commitDraft = (draft: StudioScriptDraftTab) => {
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
    openConfirmDialog(
      'Discard Edits to Scripts',
      `Are you sure you want to discard your uncommited edits to the following scripts?\n\n${draft.name}`,
      'Yes',
      'No',
      () => {
        if (ctx.revertScriptTab) {
          ctx.revertScriptTab(draft.id);
        } else {
          draft.source = draft.savedSource ?? draft.source;
          draft.dirty = false;
        }
        logPlugin(ctx, `Drafts: Discarded draft for ${draft.name}`);
        renderDraftsWidgetView(container, ctx);
      },
      true,
    );
  };

  container.querySelector('[data-draft-commit-all]')?.addEventListener('click', () => {
    for (const draft of drafts) {
      ctx.saveScriptTab?.(draft.id);
    }
    logPlugin(ctx, `Drafts: ${drafts.length} draft(s) committed`);
    renderDraftsWidgetView(container, ctx);
  });

  container.querySelector('[data-draft-refresh]')?.addEventListener('click', () => {
    renderDraftsWidgetView(container, ctx);
  });

  container.querySelectorAll<HTMLButtonElement>('[data-draft-diff]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const id = Number(btn.dataset.draftDiff || 0);
      const draft = drafts.find((d) => d.id === id);
      if (draft) openDraftDiffDialog(draft);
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

  container.querySelectorAll<HTMLElement>('[data-draft-row]').forEach((row) => {
    const id = Number(row.dataset.draftRow || 0);
    const draft = drafts.find((d) => d.id === id);
    if (!draft) return;

    row.addEventListener('dblclick', () => {
      ctx.openScriptTab?.({ id: draft.id, name: draft.name, className: draft.className });
    });

    row.addEventListener('contextmenu', (ev) => {
      ev.preventDefault();
      showContextMenu(ev.clientX, ev.clientY, [
        {
          label: 'Open Draft',
          onClick: () =>
            ctx.openScriptTab?.({ id: draft.id, name: draft.name, className: draft.className }),
        },
        { label: 'Compare with server', onClick: () => openDraftDiffDialog(draft) },
        { label: 'Commit', onClick: () => commitDraft(draft) },
        { separator: true },
        { label: 'Discard Draft', danger: true, onClick: () => revertDraft(draft) },
      ]);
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
  injectPluginStyles();

  const state = ctx.getState();
  const ownerName = state?.user || 'Creator';
  const placeTitle = state?.placeTitle || 'My Project';
  const initial = readCollaboratorState(ownerName);

  const liveInfo = ctx.getLiveRoomInfo?.();
  const resolvedPlaceId = String(
    (liveInfo?.placeId && liveInfo.placeId !== '0' ? liveInfo.placeId : '') ||
      ctx.activePlaceId ||
      (state?.placeId || state?.gameId || '1818'),
  );
  let activeRoomId = String(liveInfo?.roomId || liveInfo?.teamTestRoomId || '');
  let connectedPlayers: Array<{ label: string; accountId?: number; sessionId?: number }> =
    Array.isArray(liveInfo?.players) ? liveInfo!.players.slice() : [];
  let friendsList: Array<{ id: number; name: string; displayName?: string }> = [];
  let roomLoading = Boolean(activeRoomId);
  let friendsLoading = true;
  let statusMessage = '';

  let teamCreateEnabled =
    Boolean(activeRoomId) ||
    (typeof state?.gameSettings?.teamCreateEnabled === 'boolean'
      ? Boolean(state.gameSettings.teamCreateEnabled)
      : initial.teamCreateEnabled);
  let collaborators: StudioCollaboratorRecord[] = initial.collaborators.map((c) => ({ ...c }));
  let searchQuery = '';
  let dirty = false;

  const paint = () => {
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

    container.innerHTML = `
      <div class="st-am-dialog" style="max-width:100%;height:100%;box-shadow:none;border:none;border-radius:0" data-collab-root="1">
        <div class="st-am-dialog-header">
          <span>Collaboration - ${escapeHtml(placeTitle)}</span>
          <button type="button" class="st-modal-close" data-collab-close="1" aria-label="Close">x</button>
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
            ${statusMessage ? `<div class="st-am-note" style="margin-top:6px;color:var(--st-accent,#00a2ff)">${escapeHtml(statusMessage)}</div>` : ''}
          </div>

          <div class="st-am-collab-card" style="padding:6px 8px">
            <div style="font-weight:600;font-size:12px;margin-bottom:4px">Connected Players${connectedPlayers.length ? ` (${connectedPlayers.length})` : ''}</div>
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
            <input
              type="search"
              class="st-am-search-input"
              data-collab-search="1"
              placeholder="Search Collaborators / Add Users and Groups"
              value="${escapeHtml(searchQuery)}"
            />
            ${
              canAddNew
                ? `<button type="button" class="st-am-btn st-am-btn-primary" data-collab-add-user="1">Add User</button>
                   <button type="button" class="st-am-btn" data-collab-add-group="1">Add Group</button>`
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
                            : `<select class="st-am-select" data-collab-perm="${escapeHtml(collab.id)}" aria-label="Permission for ${escapeHtml(collab.name)}">
                                <option value="Edit"${collab.permission === 'Edit' ? ' selected' : ''}>Edit</option>
                                <option value="Play"${collab.permission === 'Play' ? ' selected' : ''}>Play</option>
                                <option value="No Access"${collab.permission === 'No Access' ? ' selected' : ''}>No Access</option>
                              </select>
                              <button type="button" class="st-am-icon-btn" data-collab-remove="${escapeHtml(collab.id)}" title="Remove" aria-label="Remove">x</button>`
                        }
                      </div>`;
                    })
                    .join('')
                : `<div class="st-am-empty" style="min-height:70px">There were no results</div>`
            }
          </div>

          <div class="st-am-collab-card" style="padding:6px 8px">
            <div style="font-weight:600;font-size:12px;margin-bottom:4px">Invite Friends</div>
            ${
              friendsLoading
                ? `<div class="st-am-note">Loading friends...</div>`
                : filteredFriends.length > 0
                  ? filteredFriends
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
                              : `<button type="button" class="st-am-btn" data-collab-invite-friend="${escapeHtml(fr.name)}">Invite</button>`
                          }
                        </div>`;
                      })
                      .join('')
                  : `<div class="st-am-note">No friends found.</div>`
            }
          </div>

          <div class="st-am-note">
            Permissions: <strong>Edit</strong> (Edit this experience) | <strong>Play</strong> (Playtest this experience) | <strong>No Access</strong> (Revoke all permissions)
          </div>
        </div>
        <div class="st-am-dialog-footer">
          <div style="display:flex;gap:6px">
            <button type="button" class="st-am-btn" data-collab-copy-edit="1">Copy Edit Link</button>
            <button type="button" class="st-am-btn" data-collab-copy-test="1">Copy Team Test Link</button>
          </div>
          <div style="display:flex;gap:6px">
            <button type="button" class="st-am-btn" data-collab-cancel="1">Cancel</button>
            <button type="button" class="st-am-btn st-am-btn-primary" data-collab-save="1">Save</button>
          </div>
        </div>
      </div>
    `;

    const root = container.querySelector<HTMLElement>('[data-collab-root]');
    root?.addEventListener('contextmenu', (ev) => ev.preventDefault());

    container.querySelector('[data-collab-close]')?.addEventListener('click', () => {
      ctx.onCloseDialog?.();
    });

    container.querySelector('[data-collab-cancel]')?.addEventListener('click', () => {
      if (dirty) {
        openConfirmDialog(
          'Discard Changes',
          'Would you like to discard all changes?',
          'Yes',
          'No',
          () => ctx.onCloseDialog?.(),
          true,
        );
      } else {
        ctx.onCloseDialog?.();
      }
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

    const addCollaborator = (kind: 'user' | 'group', explicitName?: string) => {
      const name = (explicitName !== undefined ? explicitName : searchQuery).trim();
      if (!name) return;
      if (collaborators.some((c) => c.name.toLowerCase() === name.toLowerCase())) return;
      collaborators.push({
        id: `${kind}:${Date.now()}-${Math.floor(Math.random() * 1000)}`,
        name,
        kind,
        permission: 'Edit',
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

    container.querySelectorAll<HTMLSelectElement>('[data-collab-perm]').forEach((sel) => {
      sel.addEventListener('change', () => {
        const id = sel.dataset.collabPerm || '';
        const target = collaborators.find((c) => c.id === id);
        if (target) {
          target.permission = sel.value as CollaboratorPermission;
          dirty = true;
        }
      });
    });

    container.querySelectorAll<HTMLButtonElement>('[data-collab-remove]').forEach((btn) => {
      btn.addEventListener('click', () => {
        const id = btn.dataset.collabRemove || '';
        collaborators = collaborators.filter((c) => c.id !== id);
        dirty = true;
        paint();
      });
    });

    const copyLink = (kind: 'edit' | 'test', btn: HTMLButtonElement | null) => {
      const origin = window.location.origin;
      const roomParam = activeRoomId ? `roomId=${encodeURIComponent(activeRoomId)}&` : '';
      const url =
        kind === 'test'
          ? `${origin}/studio/play?${roomParam}placeId=${encodeURIComponent(resolvedPlaceId)}`
          : `${origin}/studio/${encodeURIComponent(resolvedPlaceId)}`;
      copyTextToClipboard(url, () => {
        if (btn) {
          const orig = btn.textContent;
          btn.textContent = 'Copied!';
          window.setTimeout(() => {
            btn.textContent = orig;
          }, 1400);
        }
      });
    };

    const editLinkBtn = container.querySelector<HTMLButtonElement>('[data-collab-copy-edit]');
    const testLinkBtn = container.querySelector<HTMLButtonElement>('[data-collab-copy-test]');
    editLinkBtn?.addEventListener('click', () => copyLink('edit', editLinkBtn));
    testLinkBtn?.addEventListener('click', () => copyLink('test', testLinkBtn));

    container.querySelector('[data-collab-save]')?.addEventListener('click', () => {
      void (async () => {
        writeCollaboratorState({ teamCreateEnabled, collaborators });
        ctx.dispatchEvent(
          EV_SET_GAME_SETTING,
          0,
          `teamCreateEnabled=${teamCreateEnabled ? 'true' : 'false'}`,
        );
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
              logPlugin(ctx, `Team Create: failed to create room (HTTP ${resp.status})`);
            }
          } catch (err) {
            logPlugin(ctx, `Team Create: room create error (${err instanceof Error ? err.message : String(err)})`);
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
              logPlugin(ctx, `Team Create: failed to delete room ${ridToDelete} (HTTP ${resp.status})`);
            }
          } catch (err) {
            logPlugin(ctx, `Team Create: room delete error (${err instanceof Error ? err.message : String(err)})`);
          }
        }
        dirty = false;
        logPlugin(
          ctx,
          `Manage Collaborators: Saved ${collaborators.length} collaborator(s) (Team Create: ${teamCreateEnabled ? 'On' : 'Off'})`,
        );
        ctx.onCloseDialog?.();
      })();
    });
  };

  paint();

  if (activeRoomId) {
    void fetch(`/rcc/rooms/${encodeURIComponent(activeRoomId)}`, {
      credentials: 'include',
      headers: { Accept: 'application/json' },
    })
      .then((resp) => (resp.ok ? resp.json() : null))
      .then((json: Record<string, unknown> | null) => {
        if (json && Array.isArray(json.players)) {
          connectedPlayers = json.players.map((p: unknown, idx: number) => {
            if (typeof p === 'string') return { label: p };
            const obj = (p && typeof p === 'object' ? p : {}) as Record<string, unknown>;
            return {
              label: String(obj.username || obj.displayName || obj.name || `Player ${idx + 1}`),
              accountId: Number(obj.accountId || obj.userId || 0) || undefined,
              sessionId: Number(obj.sessionId || obj.id || 0) || undefined,
            };
          });
        }
      })
      .catch(() => {})
      .finally(() => {
        roomLoading = false;
        paint();
      });
  }

  void fetch('/roblox/social/friends', {
    credentials: 'include',
    headers: { Accept: 'application/json' },
  })
    .then((resp) => (resp.ok ? resp.json() : null))
    .then((json: unknown) => {
      const list = Array.isArray(json)
        ? json
        : json && typeof json === 'object' && Array.isArray((json as Record<string, unknown>).data)
          ? ((json as Record<string, unknown>).data as unknown[])
          : json && typeof json === 'object' && Array.isArray((json as Record<string, unknown>).friends)
            ? ((json as Record<string, unknown>).friends as unknown[])
            : [];
      friendsList = list
        .map((item) => {
          if (!item || typeof item !== 'object') return null;
          const obj = item as Record<string, unknown>;
          const name = String(obj.name || obj.username || '').trim();
          if (!name) return null;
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
      friendsLoading = false;
      paint();
    });
}
