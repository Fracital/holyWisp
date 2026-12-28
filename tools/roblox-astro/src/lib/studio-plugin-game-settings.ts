/* Roblox Studio 0.578 Game Settings and Publish Place As Dialog Renderers
 * Strings extracted from BuiltInPlugins/Optimized_Embedded_Signature/:
 *   - GameSettings.rbxm (LocalizationTable SourceStrings, 685 entries)
 *   - PublishPlaceAs.rbxm (LocalizationTable SourceStrings, 163 entries)
 *
 * Scoped theme-aware `.st-gs-*` CSS is injected once into document.head.
 * Zero external dependencies, pure DOM, Node 24 type-strip safe.
 */

export type GameSettingsCategoryId =
  | 'basic_info'
  | 'permissions'
  | 'monetization'
  | 'security'
  | 'places'
  | 'localization'
  | 'avatar'
  | 'world'
  | 'other';

export type WorldPresetId = 'classic' | 'realistic' | 'action';
export type AvatarTypeMode = 'R6' | 'R15' | 'PlayerChoice';
export type AvatarCollisionMode = 'InnerBox' | 'OuterBox';
export type AvatarAnimationMode = 'Standard' | 'PlayerChoice';
export type AvatarScalePresetId =
  | 'default'
  | 'classic_scale'
  | 'full_classic'
  | 'rthro'
  | 'player_choice';

export type PlayableDeviceId = 'Computer' | 'Phone' | 'Tablet' | 'Console' | 'VR';
export type PlayabilityMode = 'Public' | 'Friends' | 'Private';
export type PublishFlowMode = 'create' | 'overwrite';

export interface GameSettingsNavItem {
  id: GameSettingsCategoryId;
  label: string;
}

export interface WorldPresetConfig {
  id: WorldPresetId;
  label: string;
  tooltip: string;
  gravity: number;
  jumpHeight: number;
  jumpPower: number;
  walkSpeed: number;
  maxSlopeAngle: number;
}

export interface AvatarScaleValues {
  height: number;
  width: number;
  head: number;
  bodyType: number;
  proportions: number;
}

export interface GameSettingsPlaceEntry {
  id: string;
  name: string;
  isStartPlace?: boolean;
  maxPlayers?: number;
}

export interface GameSettingsLocalSecret {
  name: string;
  domain: string;
  hasValue: boolean;
}

export interface GameSettingsState {
  activeCategory: GameSettingsCategoryId;
  title?: string;
  isDirty?: boolean;
  validationError?: string | null;
  basicInfo: {
    name: string;
    description: string;
    creator: string;
    genre: string;
    subgenre?: string;
    playableDevices: Record<PlayableDeviceId, boolean>;
    iconUrl?: string;
  };
  permissions: {
    playability: PlayabilityMode;
    collaborators: string[];
  };
  monetization: {
    paidAccessEnabled: boolean;
    paidAccessPrice: number;
    privateServersEnabled: boolean;
    privateServerPrice: number;
    subscriptionsEnabled: boolean;
  };
  security: {
    allowHttpRequests: boolean;
    enableStudioAccessToApiServices: boolean;
    allowThirdPartySales: boolean;
    allowThirdPartyTeleports: boolean;
    allowClientSideTeleports?: boolean;
    allowMeshTextureApis?: boolean;
    localSecrets?: GameSettingsLocalSecret[];
  };
  places: GameSettingsPlaceEntry[];
  localization: {
    sourceLocale: string;
    autoTextCapture: boolean;
    autoTranslate: boolean;
  };
  avatar: {
    avatarType: AvatarTypeMode;
    animation: AvatarAnimationMode;
    collision: AvatarCollisionMode;
    preset?: AvatarScalePresetId;
    scale: AvatarScaleValues;
  };
  world: {
    preset: WorldPresetId | null;
    gravity: number;
    useJumpPower: boolean;
    jumpHeight: number;
    jumpPower: number;
    walkSpeed: number;
    maxSlopeAngle: number;
  };
  other: {
    allowCopying: boolean;
    collaborativeEditing: boolean;
    draftsMode: boolean;
  };
}

export interface GameSettingsCallbacks {
  onSelectCategory?: (category: GameSettingsCategoryId) => void;
  onChange?: (next: GameSettingsState) => void;
  onApplyWorldPreset?: (preset: WorldPresetConfig) => void;
  onSave?: (state: GameSettingsState) => void;
  onCancel?: () => void;
  onClose?: () => void;
  iconSrc?: string;
  onAddPlace?: () => void;
  onShutdownServers?: () => void;
  onRestartServers?: () => void;
}

export interface PublishPlaceAsTarget {
  id: string;
  name: string;
  creator: string;
  updatedAt?: string;
}

export interface PublishPlaceAsState {
  mode: PublishFlowMode;
  name: string;
  description: string;
  creator: string;
  creators: string[];
  genre: string;
  genres?: string[];
  playableDevices: Record<PlayableDeviceId, boolean>;
  teamCreate: boolean;
  playability?: PlayabilityMode;
  existingPlaces?: PublishPlaceAsTarget[];
  selectedTargetId?: string | null;
  isSubmitting?: boolean;
  errorMessage?: string | null;
  statusMessage?: string | null;
}

export interface PublishPlaceAsCallbacks {
  onChange?: (next: PublishPlaceAsState) => void;
  onModeChange?: (mode: PublishFlowMode) => void;
  onCreate?: (state: PublishPlaceAsState) => void;
  onOverwrite?: (state: PublishPlaceAsState, targetId: string) => void;
  onSaveToFile?: (state: PublishPlaceAsState) => void;
  onCancel?: () => void;
  onClose?: () => void;
  iconSrc?: string;
}

export interface StudioDialogHandle {
  destroy: () => void;
}

/* Authentic labels from GameSettings.rbxm SourceStrings */
export const GAME_SETTINGS_CATEGORIES: readonly GameSettingsNavItem[] = [
  { id: 'basic_info', label: 'Basic Info' },
  { id: 'permissions', label: 'Permissions' },
  { id: 'monetization', label: 'Monetization' },
  { id: 'security', label: 'Security' },
  { id: 'places', label: 'Places' },
  { id: 'localization', label: 'Localization' },
  { id: 'avatar', label: 'Avatar' },
  { id: 'world', label: 'World' },
  { id: 'other', label: 'Other' },
];

export const WORLD_PRESETS: readonly WorldPresetConfig[] = [
  {
    id: 'classic',
    label: 'Classic',
    tooltip: 'Classic Roblox, heavier gravity, higher jump',
    gravity: 196.2,
    jumpHeight: 7.2,
    jumpPower: 50,
    walkSpeed: 16,
    maxSlopeAngle: 89,
  },
  {
    id: 'realistic',
    label: 'Realistic',
    tooltip: 'Real world gravity, athletic human',
    gravity: 35,
    jumpHeight: 3.1,
    jumpPower: 14.7,
    walkSpeed: 13.7,
    maxSlopeAngle: 60,
  },
  {
    id: 'action',
    label: 'Action',
    tooltip: 'Slightly heavier gravity, jump higher, walk faster',
    gravity: 75,
    jumpHeight: 11.4,
    jumpPower: 41.3,
    walkSpeed: 24,
    maxSlopeAngle: 75,
  },
];

export const PLAYABLE_DEVICES: readonly { id: PlayableDeviceId; label: string }[] = [
  { id: 'Computer', label: 'Computer' },
  { id: 'Phone', label: 'Phone' },
  { id: 'Tablet', label: 'Tablet' },
  { id: 'Console', label: 'Console' },
  { id: 'VR', label: 'VR' },
];

export const STUDIO_GENRES: readonly string[] = [
  'N/A',
  'Action',
  'Adventure',
  'Education',
  'Entertainment',
  'Obby & Platformer',
  'Party & Casual',
  'Puzzle',
  'RPG',
  'Roleplay & Avatar Sim',
  'Shooter',
  'Shopping',
  'Simulation',
  'Social',
  'Sports & Racing',
  'Strategy',
  'Survival',
  'Utility & Other',
];

const AVATAR_SCALE_SLIDERS: readonly {
  key: keyof AvatarScaleValues;
  label: string;
  min: number;
  max: number;
}[] = [
  { key: 'height', label: 'Height', min: 90, max: 105 },
  { key: 'width', label: 'Width', min: 70, max: 100 },
  { key: 'head', label: 'Head', min: 95, max: 100 },
  { key: 'bodyType', label: 'Body Type', min: 0, max: 100 },
  { key: 'proportions', label: 'Proportions', min: 0, max: 100 },
];

const AVATAR_SCALE_PRESETS: readonly {
  id: AvatarScalePresetId;
  label: string;
  values: AvatarScaleValues;
}[] = [
  {
    id: 'default',
    label: 'Default',
    values: { height: 100, width: 100, head: 100, bodyType: 0, proportions: 0 },
  },
  {
    id: 'classic_scale',
    label: 'Classic Scale',
    values: { height: 100, width: 100, head: 100, bodyType: 0, proportions: 0 },
  },
  {
    id: 'full_classic',
    label: 'Full Classic',
    values: { height: 95, width: 95, head: 100, bodyType: 0, proportions: 0 },
  },
  {
    id: 'rthro',
    label: 'Rthro',
    values: { height: 105, width: 85, head: 95, bodyType: 100, proportions: 100 },
  },
  {
    id: 'player_choice',
    label: 'Player Choice',
    values: { height: 100, width: 100, head: 100, bodyType: 30, proportions: 100 },
  },
];

const STYLE_ELEMENT_ID = 'st-gs-plugin-styles';

const SCOPED_CSS = `
.st-gs-dialog {
  display: flex;
  flex-direction: column;
  width: 760px;
  max-width: calc(100vw - 32px);
  height: 100%;
  min-height: 460px;
  background: var(--st-modal-bg, #f8f8f8);
  color: var(--st-fg, #1f1f1f);
  font-family: var(--st-font, 'Builder Sans', 'Source Sans Pro', 'Segoe UI', Arial, sans-serif);
  font-size: 13px;
  box-sizing: border-box;
}
.st-gs-dialog *, .st-gs-dialog *::before, .st-gs-dialog *::after {
  box-sizing: border-box;
}
.st-gs-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex: 0 0 30px;
  height: 30px;
  padding: 0 4px 0 10px;
  background: var(--st-dock-title-bg, #e3e3e3);
  border-bottom: 1px solid var(--st-dock-title-border, #cbcbce);
}
.st-gs-title {
  margin: 0;
  display: inline-flex;
  align-items: center;
  gap: 6px;
  font-size: 12px;
  font-weight: 600;
  color: var(--st-dock-title-fg, var(--st-text-emphasis, #202227));
}
.st-gs-title img {
  width: 16px;
  height: 16px;
  display: block;
  flex-shrink: 0;
}
.st-gs-close {
  width: 24px;
  height: 24px;
  border: 0;
  border-radius: 2px;
  background: transparent;
  color: var(--st-dock-title-fg, var(--st-text-emphasis, #202227));
  cursor: pointer;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  padding: 0;
}
.st-gs-close:hover {
  background: #e81123;
  color: #ffffff;
}
.st-gs-close:focus-visible {
  outline: 1px solid var(--st-accent, #2f6fbf);
  outline-offset: -1px;
}
.st-gs-body {
  display: flex;
  flex: 1 1 auto;
  min-height: 0;
  overflow: hidden;
}
.st-gs-nav {
  width: 172px;
  flex: 0 0 172px;
  background: var(--st-dock-row-alt, #f7f7f7);
  border-right: 1px solid var(--st-group-sep, #e3e3e3);
  padding: 6px 0;
  overflow-y: auto;
}
.st-gs-nav-btn {
  display: flex;
  align-items: center;
  width: 100%;
  border: 0;
  border-left: 2px solid transparent;
  background: transparent;
  color: var(--st-fg, #1f1f1f);
  padding: 7px 12px 7px 12px;
  font-family: inherit;
  font-size: 12px;
  text-align: left;
  cursor: pointer;
}
.st-gs-nav-btn:hover {
  background: var(--st-dock-row-hover, #e8f1fc);
}
.st-gs-nav-btn:focus-visible {
  outline: 1px solid var(--st-accent, #2f6fbf);
  outline-offset: -1px;
}
.st-gs-nav-btn.is-active {
  background: var(--st-selection-fill, #d6e6fa);
  color: var(--st-selection-text, #183b6b);
  border-left-color: var(--st-accent, #2f6fbf);
  font-weight: 600;
}
.st-gs-content {
  flex: 1 1 auto;
  min-width: 0;
  min-height: 0;
  padding: 16px 20px;
  overflow-y: auto;
  background: var(--st-dock-bg, #ffffff);
}
.st-gs-page-title {
  margin: 0 0 12px 0;
  font-size: 15px;
  font-weight: 600;
  color: var(--st-fg, #1f1f1f);
  padding-bottom: 6px;
  border-bottom: 1px solid var(--st-group-sep, #e3e3e3);
}
.st-gs-section {
  margin-bottom: 16px;
}
.st-gs-section-title {
  margin: 0 0 6px 0;
  font-size: 12px;
  font-weight: 600;
  color: var(--st-fg, #1f1f1f);
}
.st-gs-row {
  display: grid;
  grid-template-columns: 160px minmax(0, 1fr);
  gap: 10px 14px;
  align-items: start;
  margin-bottom: 10px;
}
.st-gs-row > div {
  min-width: 0;
}
.st-gs-label {
  font-size: 12px;
  font-weight: 600;
  color: var(--st-fg, #1f1f1f);
  padding-top: 4px;
}
.st-gs-desc {
  margin: 3px 0 0 0;
  font-size: 11px;
  line-height: 1.4;
  color: var(--st-muted, #61656b);
}
.st-gs-warning {
  margin: 0 0 12px 0;
  padding: 7px 10px;
  border: 1px solid rgba(217, 130, 43, 0.45);
  border-radius: 2px;
  background: rgba(217, 130, 43, 0.12);
  color: var(--st-fg, #1f1f1f);
  font-size: 12px;
  line-height: 1.4;
}
.st-gs-error {
  margin: 0 0 12px 0;
  padding: 7px 10px;
  border: 1px solid rgba(209, 52, 56, 0.55);
  border-radius: 2px;
  background: rgba(209, 52, 56, 0.12);
  color: var(--st-fg, #1f1f1f);
  font-size: 12px;
}
.st-gs-input,
.st-gs-textarea,
.st-gs-select {
  width: 100%;
  max-width: 420px;
  padding: 4px 7px;
  border: 1px solid var(--st-input-border, #cfd0d4);
  border-radius: 2px;
  background: var(--st-input-bg, #ffffff);
  color: var(--st-fg, #1f1f1f);
  font-family: inherit;
  font-size: 12px;
}
.st-gs-textarea {
  min-height: 76px;
  resize: vertical;
}
.st-gs-input-num {
  width: 110px;
}
.st-gs-input:focus,
.st-gs-textarea:focus,
.st-gs-select:focus {
  border-color: var(--st-input-focus, #2f6fbf);
  outline: none;
}
.st-gs-toggle-row {
  display: flex;
  align-items: flex-start;
  justify-content: space-between;
  gap: 16px;
  padding: 10px 0;
  border-bottom: 1px solid var(--st-group-sep, #e3e3e3);
}
.st-gs-toggle-info {
  flex: 1 1 auto;
  min-width: 0;
}
.st-gs-toggle-label {
  font-size: 13px;
  font-weight: 600;
  color: var(--st-fg, #1f1f1f);
}
.st-gs-switch {
  position: relative;
  display: inline-flex;
  align-items: center;
  width: 38px;
  height: 20px;
  flex: 0 0 38px;
  border-radius: 10px;
  border: 1px solid var(--st-input-border, #8a9099);
  background: #8a9099;
  cursor: pointer;
  padding: 0;
  transition: background 0.14s ease, border-color 0.14s ease;
}
:root[data-studio-theme="dark"] .st-gs-switch {
  background: #4f545d;
  border-color: #666c78;
}
.st-gs-switch:hover {
  border-color: var(--st-accent, #2f6fbf);
}
.st-gs-switch:focus-visible {
  outline: 2px solid var(--st-accent, #2f6fbf);
  outline-offset: 2px;
}
.st-gs-switch.is-on {
  background: var(--st-accent, #2f6fbf);
  border-color: var(--st-accent, #2f6fbf);
}
.st-gs-switch-knob {
  width: 14px;
  height: 14px;
  border-radius: 50%;
  background: #ffffff;
  box-shadow: 0 1px 2px rgba(0, 0, 0, 0.28);
  transform: translateX(2px);
  transition: transform 0.14s ease;
}
.st-gs-switch.is-on .st-gs-switch-knob {
  transform: translateX(20px);
}
.st-gs-preset-group {
  display: flex;
  flex-wrap: wrap;
  gap: 8px;
}
.st-gs-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  height: 26px;
  padding: 0 14px;
  border: 1px solid var(--st-input-border, #cfd0d4);
  border-radius: 2px;
  background: var(--st-modal-card-bg, #ffffff);
  color: var(--st-fg, #1f1f1f);
  font-family: inherit;
  font-size: 12px;
  cursor: pointer;
}
.st-gs-btn:hover:not(:disabled) {
  background: var(--st-btn-hover, #e5f1fb);
}
.st-gs-btn:focus-visible {
  outline: 1px solid var(--st-accent, #2f6fbf);
  outline-offset: 1px;
}
.st-gs-btn:disabled {
  opacity: 0.55;
  cursor: not-allowed;
}
.st-gs-btn-primary {
  background: var(--st-accent, #2f6fbf);
  border-color: var(--st-accent, #2f6fbf);
  color: #ffffff;
  font-weight: 600;
}
.st-gs-btn-primary:hover:not(:disabled) {
  background: var(--st-accent-hover, #245ca3);
  border-color: var(--st-accent-hover, #245ca3);
}
.st-gs-btn.is-selected {
  background: var(--st-btn-active-bg, #d6e6fa);
  border-color: var(--st-btn-active-border, #2f6fbf);
  color: var(--st-btn-active-fg, #183b6b);
  font-weight: 600;
}
.st-gs-radio-group,
.st-gs-check-grid {
  display: flex;
  flex-wrap: wrap;
  gap: 10px 18px;
  align-items: center;
  padding-top: 4px;
}
.st-gs-check-label,
.st-gs-radio-label {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  font-size: 13px;
  color: var(--st-fg, #1f1f1f);
  cursor: pointer;
}
.st-gs-slider-row {
  display: grid;
  grid-template-columns: 120px minmax(0, 1fr) 52px;
  gap: 10px;
  align-items: center;
  margin-bottom: 10px;
  max-width: 460px;
}
.st-gs-slider {
  width: 100%;
  accent-color: var(--st-accent, #2f6fbf);
}
.st-gs-slider-val {
  font-family: var(--st-mono, monospace);
  font-size: 12px;
  text-align: right;
  color: var(--st-fg, #1f1f1f);
}
.st-gs-table {
  width: 100%;
  border-collapse: collapse;
  font-size: 12px;
  margin-top: 8px;
}
.st-gs-table th,
.st-gs-table td {
  text-align: left;
  padding: 7px 10px;
  border-bottom: 1px solid var(--st-group-sep, #e3e3e3);
}
.st-gs-table th {
  color: var(--st-muted, #61656b);
  font-weight: 600;
}
.st-gs-target-list {
  display: flex;
  flex-direction: column;
  gap: 6px;
  max-width: 480px;
  max-height: 180px;
  overflow-y: auto;
}
.st-gs-target-item {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 8px 10px;
  border: 1px solid var(--st-input-border, #cfd0d4);
  border-radius: 3px;
  background: var(--st-modal-card-bg, #ffffff);
  color: var(--st-fg, #1f1f1f);
  cursor: pointer;
  text-align: left;
}
.st-gs-target-item:hover:not(.is-selected) {
  background: var(--st-dock-row-hover, #e8f1fc);
  border-color: var(--st-accent, #2f6fbf);
}
.st-gs-target-item:focus-visible {
  outline: 1px solid var(--st-accent, #2f6fbf);
  outline-offset: 1px;
}
.st-gs-target-item.is-selected {
  border-color: var(--st-accent, #2f6fbf);
  background: var(--st-selection-fill, #d6e6fa);
  color: var(--st-selection-text, #183b6b);
}
.st-gs-footer {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  flex: 0 0 40px;
  height: 40px;
  padding: 0 12px;
  background: var(--st-dock-row-alt, #f7f7f7);
  border-top: 1px solid var(--st-group-sep, #e3e3e3);
}
.st-gs-footer-actions {
  display: flex;
  align-items: center;
  gap: 8px;
  margin-left: auto;
}
.st-gs-mode-tabs {
  display: inline-flex;
  gap: 6px;
  margin-bottom: 14px;
}
.st-gs-meta {
  font-size: 11px;
  color: var(--st-muted, #61656b);
}
.st-gs-char-count {
  font-size: 11px;
  color: var(--st-muted, #61656b);
  margin-top: 2px;
}
`;

export function ensureGameSettingsStyles(): void {
  if (typeof document === 'undefined') return;
  if (document.getElementById(STYLE_ELEMENT_ID)) return;
  const style = document.createElement('style');
  style.id = STYLE_ELEMENT_ID;
  style.textContent = SCOPED_CSS;
  document.head.appendChild(style);
}

function el<K extends keyof HTMLElementTagNameMap>(
  tag: K,
  className?: string,
  text?: string
): HTMLElementTagNameMap[K] {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}

function isEditableTextTarget(target: EventTarget | null): boolean {
  if (!(target instanceof HTMLElement)) return false;
  if (target.isContentEditable) return true;
  if (target.tagName === 'TEXTAREA') return true;
  if (target.tagName === 'INPUT') {
    const type = ((target as HTMLInputElement).type || 'text').toLowerCase();
    return (
      type === 'text' ||
      type === 'search' ||
      type === 'number' ||
      type === 'url' ||
      type === 'email' ||
      type === 'password' ||
      type === 'tel'
    );
  }
  return false;
}

function createDialogHeader(
  title: string,
  iconSrc: string | undefined,
  onClose: (() => void) | undefined,
): HTMLDivElement {
  const header = el('div', 'st-gs-header');
  const titleEl = el('h1', 'st-gs-title');
  if (iconSrc) {
    const img = document.createElement('img');
    img.src = iconSrc;
    img.alt = '';
    img.width = 16;
    img.height = 16;
    titleEl.appendChild(img);
  }
  titleEl.appendChild(document.createTextNode(title));
  header.appendChild(titleEl);

  if (onClose) {
    const closeBtn = el('button', 'st-gs-close');
    closeBtn.type = 'button';
    closeBtn.title = 'Close (Esc)';
    closeBtn.setAttribute('aria-label', 'Close');
    const ns = 'http://www.w3.org/2000/svg';
    const svg = document.createElementNS(ns, 'svg');
    svg.setAttribute('viewBox', '0 0 10 10');
    svg.setAttribute('width', '10');
    svg.setAttribute('height', '10');
    svg.setAttribute('aria-hidden', 'true');
    const path = document.createElementNS(ns, 'path');
    path.setAttribute('d', 'M1 1 L9 9 M9 1 L1 9');
    path.setAttribute('stroke', 'currentColor');
    path.setAttribute('stroke-width', '1.3');
    path.setAttribute('stroke-linecap', 'round');
    svg.appendChild(path);
    closeBtn.appendChild(svg);
    closeBtn.addEventListener('click', onClose);
    header.appendChild(closeBtn);
  }

  return header;
}

function createSwitch(checked: boolean, ariaLabel: string, onToggle: (next: boolean) => void): HTMLButtonElement {
  const btn = el('button', checked ? 'st-gs-switch is-on' : 'st-gs-switch');
  btn.type = 'button';
  btn.setAttribute('role', 'switch');
  btn.setAttribute('aria-checked', checked ? 'true' : 'false');
  btn.setAttribute('aria-label', ariaLabel);
  btn.appendChild(el('span', 'st-gs-switch-knob'));
  btn.addEventListener('click', () => {
    onToggle(!checked);
  });
  return btn;
}

function createToggleRow(
  label: string,
  description: string,
  checked: boolean,
  onToggle: (next: boolean) => void
): HTMLDivElement {
  const row = el('div', 'st-gs-toggle-row');
  const info = el('div', 'st-gs-toggle-info');
  info.appendChild(el('div', 'st-gs-toggle-label', label));
  if (description) {
    info.appendChild(el('p', 'st-gs-desc', description));
  }
  row.appendChild(info);
  row.appendChild(createSwitch(checked, label, onToggle));
  return row;
}

function createFormRow(label: string, control: HTMLElement, desc?: string): HTMLDivElement {
  const row = el('div', 'st-gs-row');
  const lbl = el('label', 'st-gs-label', label);
  const right = el('div');
  right.appendChild(control);
  if (desc) right.appendChild(el('p', 'st-gs-desc', desc));
  row.appendChild(lbl);
  row.appendChild(right);
  return row;
}

function cloneGameSettingsState(state: GameSettingsState): GameSettingsState {
  return {
    ...state,
    basicInfo: {
      ...state.basicInfo,
      playableDevices: { ...state.basicInfo.playableDevices },
    },
    permissions: {
      ...state.permissions,
      collaborators: [...state.permissions.collaborators],
    },
    monetization: { ...state.monetization },
    security: {
      ...state.security,
      localSecrets: state.security.localSecrets
        ? state.security.localSecrets.map((s) => ({ ...s }))
        : undefined,
    },
    places: state.places.map((p) => ({ ...p })),
    localization: { ...state.localization },
    avatar: {
      ...state.avatar,
      scale: { ...state.avatar.scale },
    },
    world: { ...state.world },
    other: { ...state.other },
  };
}

function clonePublishState(state: PublishPlaceAsState): PublishPlaceAsState {
  return {
    ...state,
    creators: [...state.creators],
    genres: state.genres ? [...state.genres] : undefined,
    playableDevices: { ...state.playableDevices },
    existingPlaces: state.existingPlaces
      ? state.existingPlaces.map((p) => ({ ...p }))
      : undefined,
  };
}

function countSelectedDevices(devices: Record<PlayableDeviceId, boolean>): number {
  let count = 0;
  for (const d of PLAYABLE_DEVICES) {
    if (devices[d.id]) count += 1;
  }
  return count;
}

function createDeviceCheckboxes(
  devices: Record<PlayableDeviceId, boolean>,
  onToggle: (id: PlayableDeviceId, next: boolean) => void
): HTMLDivElement {
  const grid = el('div', 'st-gs-check-grid');
  for (const dev of PLAYABLE_DEVICES) {
    const label = el('label', 'st-gs-check-label');
    const cb = document.createElement('input');
    cb.type = 'checkbox';
    cb.checked = Boolean(devices[dev.id]);
    cb.addEventListener('change', () => {
      onToggle(dev.id, cb.checked);
    });
    label.appendChild(cb);
    label.appendChild(document.createTextNode(dev.label));
    grid.appendChild(label);
  }
  return grid;
}

function createGenreSelect(
  selected: string,
  genres: readonly string[],
  onChange: (genre: string) => void
): HTMLSelectElement {
  const sel = el('select', 'st-gs-select');
  for (const g of genres) {
    const opt = document.createElement('option');
    opt.value = g;
    opt.textContent = g;
    if (g === selected) opt.selected = true;
    sel.appendChild(opt);
  }
  sel.addEventListener('change', () => onChange(sel.value));
  return sel;
}

function createNumberInput(
  value: number,
  min: number,
  max: number,
  step: number,
  onChange: (val: number) => void
): HTMLInputElement {
  const input = el('input', 'st-gs-input st-gs-input-num');
  input.type = 'number';
  input.min = String(min);
  input.max = String(max);
  input.step = String(step);
  input.value = String(value);
  input.addEventListener('change', () => {
    const parsed = Number(input.value);
    if (!Number.isFinite(parsed)) return;
    const clamped = Math.min(max, Math.max(min, parsed));
    input.value = String(clamped);
    onChange(clamped);
  });
  return input;
}

export function renderGameSettingsDialog(
  container: HTMLElement,
  state: GameSettingsState,
  callbacks: GameSettingsCallbacks = {}
): StudioDialogHandle {
  ensureGameSettingsStyles();
  const draft = cloneGameSettingsState(state);

  const emitChange = (rerender = false): void => {
    draft.isDirty = true;
    callbacks.onChange?.(cloneGameSettingsState(draft));
    if (rerender) render();
  };

  const renderCategoryContent = (content: HTMLElement): void => {
    const cat = GAME_SETTINGS_CATEGORIES.find((c) => c.id === draft.activeCategory)
      ?? GAME_SETTINGS_CATEGORIES[0];
    content.appendChild(el('h2', 'st-gs-page-title', cat.label));

    if (draft.validationError) {
      content.appendChild(el('div', 'st-gs-error', draft.validationError));
    }

    switch (draft.activeCategory) {
      case 'basic_info': {
        const nameInput = el('input', 'st-gs-input');
        nameInput.type = 'text';
        nameInput.maxLength = 50;
        nameInput.value = draft.basicInfo.name;
        nameInput.addEventListener('input', () => {
          draft.basicInfo.name = nameInput.value;
          emitChange(false);
        });
        content.appendChild(createFormRow('Name', nameInput));

        const descInput = el('textarea', 'st-gs-textarea');
        descInput.maxLength = 1000;
        descInput.value = draft.basicInfo.description;
        descInput.addEventListener('input', () => {
          draft.basicInfo.description = descInput.value;
          emitChange(false);
        });
        content.appendChild(createFormRow('Description', descInput));

        const creatorLabel = el('div', 'st-gs-meta', draft.basicInfo.creator);
        creatorLabel.style.paddingTop = '4px';
        content.appendChild(createFormRow('Game Owner', creatorLabel));

        const genreSelect = createGenreSelect(draft.basicInfo.genre, STUDIO_GENRES, (g) => {
          draft.basicInfo.genre = g;
          emitChange(false);
        });
        content.appendChild(createFormRow('Genre', genreSelect));

        const devGrid = createDeviceCheckboxes(draft.basicInfo.playableDevices, (id, next) => {
          draft.basicInfo.playableDevices[id] = next;
          draft.validationError =
            countSelectedDevices(draft.basicInfo.playableDevices) === 0
              ? 'You must select at least one playable device.'
              : null;
          emitChange(true);
        });
        content.appendChild(createFormRow('Playable Devices', devGrid));
        break;
      }

      case 'permissions': {
        const group = el('div', 'st-gs-radio-group');
        for (const mode of ['Public', 'Friends', 'Private'] as PlayabilityMode[]) {
          const label = el('label', 'st-gs-radio-label');
          const radio = document.createElement('input');
          radio.type = 'radio';
          radio.name = 'st-gs-playability';
          radio.value = mode;
          radio.checked = draft.permissions.playability === mode;
          radio.addEventListener('change', () => {
            if (!radio.checked) return;
            draft.permissions.playability = mode;
            emitChange(false);
          });
          label.appendChild(radio);
          label.appendChild(document.createTextNode(mode));
          group.appendChild(label);
        }
        content.appendChild(createFormRow('Playability', group));

        const collabWrap = el('div');
        if (draft.permissions.collaborators.length === 0) {
          collabWrap.appendChild(el('p', 'st-gs-desc', 'No collaborators added.'));
        } else {
          for (const name of draft.permissions.collaborators) {
            collabWrap.appendChild(el('div', 'st-gs-meta', name));
          }
        }
        content.appendChild(createFormRow('Collaborators', collabWrap));
        break;
      }

      case 'monetization': {
        content.appendChild(
          createToggleRow(
            'Paid Access',
            'Require players to pay Robux to play this experience.',
            draft.monetization.paidAccessEnabled,
            (next) => {
              draft.monetization.paidAccessEnabled = next;
              emitChange(true);
            }
          )
        );
        if (draft.monetization.paidAccessEnabled) {
          content.appendChild(
            createFormRow(
              'Price (Robux)',
              createNumberInput(draft.monetization.paidAccessPrice, 25, 1000, 1, (v) => {
                draft.monetization.paidAccessPrice = v;
                emitChange(false);
              })
            )
          );
        }
        content.appendChild(
          createToggleRow(
            'Private Servers',
            'Allow players to create private servers for this experience.',
            draft.monetization.privateServersEnabled,
            (next) => {
              draft.monetization.privateServersEnabled = next;
              emitChange(true);
            }
          )
        );
        if (draft.monetization.privateServersEnabled) {
          content.appendChild(
            createFormRow(
              'Monthly Price (Robux)',
              createNumberInput(draft.monetization.privateServerPrice, 0, 10000, 1, (v) => {
                draft.monetization.privateServerPrice = v;
                emitChange(false);
              })
            )
          );
        }
        content.appendChild(
          createToggleRow(
            'Subscriptions',
            'Enable recurring subscription products managed in Creator Hub.',
            draft.monetization.subscriptionsEnabled,
            (next) => {
              draft.monetization.subscriptionsEnabled = next;
              emitChange(true);
            }
          )
        );
        break;
      }

      case 'security': {
        content.appendChild(
          el(
            'div',
            'st-gs-warning',
            'Enabling security bypasses may make your experience vulnerable to third party attacks.'
          )
        );
        content.appendChild(
          createToggleRow(
            'Allow HTTP Requests',
            'Allow experience server to issue requests to remote servers.',
            draft.security.allowHttpRequests,
            (next) => {
              draft.security.allowHttpRequests = next;
              emitChange(true);
            }
          )
        );
        content.appendChild(
          createToggleRow(
            'Enable Studio Access to API Services',
            'Allow scripts in Studio playtests to access DataStore and other API services.',
            draft.security.enableStudioAccessToApiServices,
            (next) => {
              draft.security.enableStudioAccessToApiServices = next;
              emitChange(true);
            }
          )
        );
        content.appendChild(
          createToggleRow(
            'Allow Third Party Sales',
            'By enabling, players can purchase items provided by third parties.',
            draft.security.allowThirdPartySales,
            (next) => {
              draft.security.allowThirdPartySales = next;
              emitChange(true);
            }
          )
        );
        content.appendChild(
          createToggleRow(
            'Allow Third Party Teleports',
            'By enabling, players can be teleported to other experiences. However, teleports between places in this experience and between experiences owned by the same creator will be permitted.',
            draft.security.allowThirdPartyTeleports,
            (next) => {
              draft.security.allowThirdPartyTeleports = next;
              emitChange(true);
            }
          )
        );
        if (draft.security.allowClientSideTeleports !== undefined) {
          content.appendChild(
            createToggleRow(
              'Allow Client Side Teleports',
              'Teleports can be initiated from local scripts. Disabling the setting ensures only server scripts can initiate teleports.',
              draft.security.allowClientSideTeleports,
              (next) => {
                draft.security.allowClientSideTeleports = next;
                emitChange(true);
              }
            )
          );
        }
        if (draft.security.allowMeshTextureApis !== undefined) {
          content.appendChild(
            createToggleRow(
              'Allow Mesh / Image APIs',
              'This experience can access EditableMesh and EditableImage APIs.',
              draft.security.allowMeshTextureApis,
              (next) => {
                draft.security.allowMeshTextureApis = next;
                emitChange(true);
              }
            )
          );
        }
        if (draft.security.localSecrets && draft.security.localSecrets.length > 0) {
          const sec = el('div', 'st-gs-section');
          sec.appendChild(el('h3', 'st-gs-section-title', 'Local Secrets'));
          sec.appendChild(
            el(
              'p',
              'st-gs-desc',
              'Secrets are stored locally on this device and are available in local Playtest mode. To use secrets in Team Test or in a live experience, please set them on Creator Hub.'
            )
          );
          const table = el('table', 'st-gs-table');
          const thead = document.createElement('thead');
          const hr = document.createElement('tr');
          hr.appendChild(el('th', undefined, 'Name'));
          hr.appendChild(el('th', undefined, 'Domain'));
          hr.appendChild(el('th', undefined, 'Value'));
          thead.appendChild(hr);
          table.appendChild(thead);
          const tbody = document.createElement('tbody');
          for (const item of draft.security.localSecrets) {
            const tr = document.createElement('tr');
            tr.appendChild(el('td', undefined, item.name));
            tr.appendChild(el('td', undefined, item.domain));
            tr.appendChild(el('td', undefined, item.hasValue ? 'hidden' : ''));
            tbody.appendChild(tr);
          }
          table.appendChild(tbody);
          sec.appendChild(table);
          content.appendChild(sec);
        }
        break;
      }

      case 'places': {
        const headerActions = el('div', 'st-gs-section');
        const addBtn = el('button', 'st-gs-btn', 'Add New');
        addBtn.type = 'button';
        addBtn.addEventListener('click', () => callbacks.onAddPlace?.());
        headerActions.appendChild(addBtn);
        content.appendChild(headerActions);

        const table = el('table', 'st-gs-table');
        const thead = document.createElement('thead');
        const hr = document.createElement('tr');
        hr.appendChild(el('th', undefined, 'Name'));
        hr.appendChild(el('th', undefined, 'Place ID'));
        hr.appendChild(el('th', undefined, 'Role'));
        thead.appendChild(hr);
        table.appendChild(thead);
        const tbody = document.createElement('tbody');
        for (const place of draft.places) {
          const tr = document.createElement('tr');
          tr.appendChild(el('td', undefined, place.name));
          tr.appendChild(el('td', undefined, place.id));
          tr.appendChild(el('td', undefined, place.isStartPlace ? 'Start Place' : 'Place'));
          tbody.appendChild(tr);
        }
        table.appendChild(tbody);
        content.appendChild(table);
        break;
      }

      case 'localization': {
        const localeSelect = createGenreSelect(
          draft.localization.sourceLocale,
          ['en-us', 'es-es', 'fr-fr', 'de-de', 'pt-br', 'ja-jp', 'ko-kr', 'zh-cn'],
          (loc) => {
            draft.localization.sourceLocale = loc;
            emitChange(false);
          }
        );
        content.appendChild(createFormRow('Source Language', localeSelect));
        content.appendChild(
          createToggleRow(
            'Automatic Text Capture',
            'Automatically collect in-experience text strings for translation tables.',
            draft.localization.autoTextCapture,
            (next) => {
              draft.localization.autoTextCapture = next;
              emitChange(true);
            }
          )
        );
        content.appendChild(
          createToggleRow(
            'Use Translated Content',
            'Serve localized strings when supported translations exist.',
            draft.localization.autoTranslate,
            (next) => {
              draft.localization.autoTranslate = next;
              emitChange(true);
            }
          )
        );
        break;
      }

      case 'avatar': {
        content.appendChild(
          el(
            'div',
            'st-gs-warning',
            'Change Avatar Type will shut down the running game when save settings'
          )
        );

        const typeGroup = el('div', 'st-gs-radio-group');
        const avatarTypes: { id: AvatarTypeMode; label: string }[] = [
          { id: 'R6', label: 'R6' },
          { id: 'R15', label: 'R15' },
          { id: 'PlayerChoice', label: 'Player Choice' },
        ];
        for (const opt of avatarTypes) {
          const label = el('label', 'st-gs-radio-label');
          const radio = document.createElement('input');
          radio.type = 'radio';
          radio.name = 'st-gs-avatar-type';
          radio.value = opt.id;
          radio.checked = draft.avatar.avatarType === opt.id;
          radio.addEventListener('change', () => {
            if (!radio.checked) return;
            draft.avatar.avatarType = opt.id;
            emitChange(false);
          });
          label.appendChild(radio);
          label.appendChild(document.createTextNode(opt.label));
          typeGroup.appendChild(label);
        }
        content.appendChild(createFormRow('Avatar Type', typeGroup));

        const animGroup = el('div', 'st-gs-radio-group');
        const animOpts: { id: AvatarAnimationMode; label: string }[] = [
          { id: 'Standard', label: 'Standard' },
          { id: 'PlayerChoice', label: 'Player Choice' },
        ];
        for (const opt of animOpts) {
          const label = el('label', 'st-gs-radio-label');
          const radio = document.createElement('input');
          radio.type = 'radio';
          radio.name = 'st-gs-avatar-anim';
          radio.value = opt.id;
          radio.checked = draft.avatar.animation === opt.id;
          radio.addEventListener('change', () => {
            if (!radio.checked) return;
            draft.avatar.animation = opt.id;
            emitChange(false);
          });
          label.appendChild(radio);
          label.appendChild(document.createTextNode(opt.label));
          animGroup.appendChild(label);
        }
        content.appendChild(createFormRow('Animation', animGroup));

        const collisionGroup = el('div', 'st-gs-radio-group');
        const collisionOpts: { id: AvatarCollisionMode; label: string }[] = [
          { id: 'OuterBox', label: 'Outer Box' },
          { id: 'InnerBox', label: 'Inner Box' },
        ];
        for (const opt of collisionOpts) {
          const label = el('label', 'st-gs-radio-label');
          const radio = document.createElement('input');
          radio.type = 'radio';
          radio.name = 'st-gs-avatar-collision';
          radio.value = opt.id;
          radio.checked = draft.avatar.collision === opt.id;
          radio.addEventListener('change', () => {
            if (!radio.checked) return;
            draft.avatar.collision = opt.id;
            emitChange(false);
          });
          label.appendChild(radio);
          label.appendChild(document.createTextNode(opt.label));
          collisionGroup.appendChild(label);
        }
        content.appendChild(createFormRow('Collision', collisionGroup));

        const presetBar = el('div', 'st-gs-preset-group');
        for (const p of AVATAR_SCALE_PRESETS) {
          const btn = el(
            'button',
            draft.avatar.preset === p.id ? 'st-gs-btn is-selected' : 'st-gs-btn',
            p.label
          );
          btn.type = 'button';
          btn.addEventListener('click', () => {
            draft.avatar.preset = p.id;
            draft.avatar.scale = { ...p.values };
            emitChange(true);
          });
          presetBar.appendChild(btn);
        }
        content.appendChild(createFormRow('Presets', presetBar));

        const scaleWrap = el('div', 'st-gs-section');
        scaleWrap.appendChild(el('h3', 'st-gs-section-title', 'Scale'));
        for (const slider of AVATAR_SCALE_SLIDERS) {
          const sRow = el('div', 'st-gs-slider-row');
          sRow.appendChild(el('span', undefined, slider.label));
          const range = el('input', 'st-gs-slider');
          range.type = 'range';
          range.min = String(slider.min);
          range.max = String(slider.max);
          range.step = '1';
          const currentVal = draft.avatar.scale[slider.key];
          range.value = String(currentVal);
          const valOut = el('span', 'st-gs-slider-val', `${currentVal}%`);
          range.addEventListener('input', () => {
            const v = Number(range.value);
            draft.avatar.scale[slider.key] = v;
            draft.avatar.preset = undefined;
            valOut.textContent = `${v}%`;
            emitChange(false);
          });
          sRow.appendChild(range);
          sRow.appendChild(valOut);
          scaleWrap.appendChild(sRow);
        }
        content.appendChild(scaleWrap);
        break;
      }

      case 'world': {
        const presetBar = el('div', 'st-gs-preset-group');
        for (const preset of WORLD_PRESETS) {
          const btn = el(
            'button',
            draft.world.preset === preset.id ? 'st-gs-btn is-selected' : 'st-gs-btn',
            preset.label
          );
          btn.type = 'button';
          btn.title = preset.tooltip;
          btn.addEventListener('click', () => {
            draft.world.preset = preset.id;
            draft.world.gravity = preset.gravity;
            draft.world.jumpHeight = preset.jumpHeight;
            draft.world.jumpPower = preset.jumpPower;
            draft.world.walkSpeed = preset.walkSpeed;
            draft.world.maxSlopeAngle = preset.maxSlopeAngle;
            callbacks.onApplyWorldPreset?.(preset);
            emitChange(true);
          });
          presetBar.appendChild(btn);
        }
        content.appendChild(createFormRow('Presets', presetBar));

        content.appendChild(
          createFormRow(
            'Workspace Gravity:',
            createNumberInput(draft.world.gravity, 0, 1000, 0.1, (v) => {
              draft.world.gravity = v;
              draft.world.preset = null;
              emitChange(false);
            })
          )
        );

        content.appendChild(
          createToggleRow(
            'Use Jump Power',
            'Switch between Jump Height (studs) and legacy Jump Power.',
            draft.world.useJumpPower,
            (next) => {
              draft.world.useJumpPower = next;
              emitChange(true);
            }
          )
        );

        if (draft.world.useJumpPower) {
          content.appendChild(
            createFormRow(
              'Jump Power:',
              createNumberInput(draft.world.jumpPower, 0, 1000, 0.1, (v) => {
                draft.world.jumpPower = v;
                draft.world.preset = null;
                emitChange(false);
              })
            )
          );
        } else {
          content.appendChild(
            createFormRow(
              'Jump Height:',
              createNumberInput(draft.world.jumpHeight, 0, 500, 0.1, (v) => {
                draft.world.jumpHeight = v;
                draft.world.preset = null;
                emitChange(false);
              })
            )
          );
        }

        content.appendChild(
          createFormRow(
            'Walk Speed:',
            createNumberInput(draft.world.walkSpeed, 0, 500, 0.1, (v) => {
              draft.world.walkSpeed = v;
              draft.world.preset = null;
              emitChange(false);
            })
          )
        );

        content.appendChild(
          createFormRow(
            'Max Slope Angle:',
            createNumberInput(draft.world.maxSlopeAngle, 0, 89, 1, (v) => {
              draft.world.maxSlopeAngle = v;
              draft.world.preset = null;
              emitChange(false);
            })
          )
        );
        break;
      }

      case 'other': {
        content.appendChild(
          createToggleRow(
            'Allow Copying',
            'Allow other creators to open and copy this uncopylocked place.',
            draft.other.allowCopying,
            (next) => {
              draft.other.allowCopying = next;
              emitChange(true);
            }
          )
        );
        content.appendChild(
          createToggleRow(
            'Enable Collaborative Editing',
            'Allow team collaborators to edit scripts in parallel drafts.',
            draft.other.collaborativeEditing,
            (next) => {
              draft.other.collaborativeEditing = next;
              emitChange(true);
            }
          )
        );
        content.appendChild(
          createToggleRow(
            'Enable Drafts Mode',
            'Keep script edits as local drafts until explicitly committed.',
            draft.other.draftsMode,
            (next) => {
              draft.other.draftsMode = next;
              emitChange(true);
            }
          )
        );

        const serverActions = el('div', 'st-gs-preset-group');
        serverActions.style.marginTop = '14px';
        const restartBtn = el('button', 'st-gs-btn', 'Restart Servers');
        restartBtn.type = 'button';
        restartBtn.addEventListener('click', () => callbacks.onRestartServers?.());
        const shutdownBtn = el('button', 'st-gs-btn', 'Shutdown All Servers');
        shutdownBtn.type = 'button';
        shutdownBtn.addEventListener('click', () => callbacks.onShutdownServers?.());
        serverActions.appendChild(restartBtn);
        serverActions.appendChild(shutdownBtn);
        content.appendChild(serverActions);
        break;
      }
    }
  };

  const render = (): void => {
    container.replaceChildren();
    const root = el('div', 'st-gs-dialog');
    root.setAttribute('role', 'dialog');
    root.setAttribute('aria-label', draft.title ?? 'Game Settings');
    root.addEventListener('contextmenu', (ev) => {
      if (isEditableTextTarget(ev.target)) return;
      ev.preventDefault();
    });

    const header = createDialogHeader(
      draft.title ?? 'Game Settings',
      callbacks.iconSrc ?? '/studio-icons/file_gamesettings.png',
      callbacks.onClose ?? callbacks.onCancel,
    );
    root.appendChild(header);

    const body = el('div', 'st-gs-body');
    const nav = el('nav', 'st-gs-nav');
    nav.setAttribute('aria-label', 'Game Settings Categories');

    for (const item of GAME_SETTINGS_CATEGORIES) {
      const btn = el(
        'button',
        item.id === draft.activeCategory ? 'st-gs-nav-btn is-active' : 'st-gs-nav-btn',
        item.label
      );
      btn.type = 'button';
      btn.setAttribute('data-category', item.id);
      btn.addEventListener('click', () => {
        draft.activeCategory = item.id;
        callbacks.onSelectCategory?.(item.id);
        render();
      });
      nav.appendChild(btn);
    }

    const content = el('div', 'st-gs-content');
    renderCategoryContent(content);

    body.appendChild(nav);
    body.appendChild(content);
    root.appendChild(body);

    const footer = el('div', 'st-gs-footer');
    const actions = el('div', 'st-gs-footer-actions');

    const cancelBtn = el('button', 'st-gs-btn', 'Cancel');
    cancelBtn.type = 'button';
    cancelBtn.addEventListener('click', () => callbacks.onCancel?.());

    const saveBtn = el('button', 'st-gs-btn st-gs-btn-primary', 'Save');
    saveBtn.type = 'button';
    saveBtn.disabled = Boolean(draft.validationError);
    saveBtn.addEventListener('click', () => {
      if (countSelectedDevices(draft.basicInfo.playableDevices) === 0) {
        draft.validationError = 'You must select at least one playable device.';
        render();
        return;
      }
      draft.isDirty = false;
      callbacks.onSave?.(cloneGameSettingsState(draft));
    });

    actions.appendChild(cancelBtn);
    actions.appendChild(saveBtn);
    footer.appendChild(actions);
    root.appendChild(footer);

    container.appendChild(root);
  };

  render();

  return {
    destroy: () => {
      container.replaceChildren();
    },
  };
}

export function renderPublishPlaceAsDialog(
  container: HTMLElement,
  state: PublishPlaceAsState,
  callbacks: PublishPlaceAsCallbacks = {}
): StudioDialogHandle {
  ensureGameSettingsStyles();
  const draft = clonePublishState(state);

  const emitChange = (rerender = false): void => {
    callbacks.onChange?.(clonePublishState(draft));
    if (rerender) render();
  };

  const validateCreate = (): string | null => {
    if (!draft.name.trim()) return 'Name cannot be empty.';
    if (countSelectedDevices(draft.playableDevices) === 0) {
      return 'You must select at least one playable device.';
    }
    return null;
  };

  const render = (): void => {
    container.replaceChildren();
    const root = el('div', 'st-gs-dialog');
    root.setAttribute('role', 'dialog');
    root.setAttribute('aria-label', 'Publish Place As');
    root.addEventListener('contextmenu', (ev) => {
      if (isEditableTextTarget(ev.target)) return;
      ev.preventDefault();
    });

    const header = createDialogHeader(
      'Publish Place As',
      callbacks.iconSrc ?? '/studio-icons/file_publishas.png',
      callbacks.onClose ?? callbacks.onCancel,
    );
    root.appendChild(header);

    const content = el('div', 'st-gs-content');

    const modeTabs = el('div', 'st-gs-mode-tabs');
    const createTab = el(
      'button',
      draft.mode === 'create' ? 'st-gs-btn is-selected' : 'st-gs-btn',
      'Create new experience...'
    );
    createTab.type = 'button';
    createTab.addEventListener('click', () => {
      draft.mode = 'create';
      draft.errorMessage = null;
      callbacks.onModeChange?.('create');
      render();
    });

    const overwriteTab = el(
      'button',
      draft.mode === 'overwrite' ? 'st-gs-btn is-selected' : 'st-gs-btn',
      'Update existing experience...'
    );
    overwriteTab.type = 'button';
    overwriteTab.addEventListener('click', () => {
      draft.mode = 'overwrite';
      draft.errorMessage = null;
      callbacks.onModeChange?.('overwrite');
      render();
    });

    modeTabs.appendChild(createTab);
    modeTabs.appendChild(overwriteTab);
    content.appendChild(modeTabs);

    if (draft.errorMessage) {
      content.appendChild(el('div', 'st-gs-error', draft.errorMessage));
    }
    if (draft.statusMessage) {
      content.appendChild(el('div', 'st-gs-warning', draft.statusMessage));
    }

    if (draft.mode === 'create') {
      const nameWrap = el('div');
      const nameInput = el('input', 'st-gs-input');
      nameInput.type = 'text';
      nameInput.maxLength = 50;
      nameInput.value = draft.name;
      const nameCount = el('div', 'st-gs-char-count', `${draft.name.length}/50`);
      nameInput.addEventListener('input', () => {
        draft.name = nameInput.value;
        nameCount.textContent = `${draft.name.length}/50`;
        emitChange(false);
      });
      nameWrap.appendChild(nameInput);
      nameWrap.appendChild(nameCount);
      content.appendChild(createFormRow('Name', nameWrap));

      const descWrap = el('div');
      const descInput = el('textarea', 'st-gs-textarea');
      descInput.maxLength = 1000;
      descInput.value = draft.description;
      const descCount = el('div', 'st-gs-char-count', `${draft.description.length}/1000`);
      descInput.addEventListener('input', () => {
        draft.description = descInput.value;
        descCount.textContent = `${draft.description.length}/1000`;
        emitChange(false);
      });
      descWrap.appendChild(descInput);
      descWrap.appendChild(descCount);
      content.appendChild(createFormRow('Description', descWrap));

      const creatorList = draft.creators.length > 0 ? draft.creators : [draft.creator];
      const creatorSelect = createGenreSelect(draft.creator, creatorList, (c) => {
        draft.creator = c;
        emitChange(false);
      });
      content.appendChild(createFormRow('Creator', creatorSelect));

      const genreList = draft.genres && draft.genres.length > 0 ? draft.genres : STUDIO_GENRES;
      const genreSelect = createGenreSelect(draft.genre, genreList, (g) => {
        draft.genre = g;
        emitChange(false);
      });
      content.appendChild(createFormRow('Genre', genreSelect));

      const devGrid = createDeviceCheckboxes(draft.playableDevices, (id, next) => {
        draft.playableDevices[id] = next;
        emitChange(false);
      });
      content.appendChild(createFormRow('Playable Devices', devGrid));

      content.appendChild(
        createToggleRow(
          'Team Create',
          'Team Create enables collaboration and autosave to cloud!',
          draft.teamCreate,
          (next) => {
            draft.teamCreate = next;
            emitChange(true);
          }
        )
      );
    } else {
      content.appendChild(
        el('h2', 'st-gs-page-title', 'Choose an existing game to add this place')
      );
      const targets = draft.existingPlaces ?? [];
      if (targets.length === 0) {
        content.appendChild(el('p', 'st-gs-desc', 'No existing experiences available.'));
      } else {
        const list = el('div', 'st-gs-target-list');
        for (const t of targets) {
          const isSelected = draft.selectedTargetId === t.id;
          const item = el(
            'button',
            isSelected ? 'st-gs-target-item is-selected' : 'st-gs-target-item'
          );
          item.type = 'button';
          const left = el('div');
          left.appendChild(el('div', 'st-gs-toggle-label', t.name));
          left.appendChild(el('div', 'st-gs-meta', `${t.creator} (${t.id})`));
          item.appendChild(left);
          if (t.updatedAt) {
            item.appendChild(el('span', 'st-gs-meta', t.updatedAt));
          }
          item.addEventListener('click', () => {
            draft.selectedTargetId = t.id;
            emitChange(true);
          });
          list.appendChild(item);
        }
        content.appendChild(list);
      }
    }

    root.appendChild(content);

    const footer = el('div', 'st-gs-footer');
    if (callbacks.onSaveToFile) {
      const fileBtn = el('button', 'st-gs-btn', 'Save to file...');
      fileBtn.type = 'button';
      fileBtn.addEventListener('click', () => {
        callbacks.onSaveToFile?.(clonePublishState(draft));
      });
      footer.appendChild(fileBtn);
    }

    const actions = el('div', 'st-gs-footer-actions');
    const cancelBtn = el('button', 'st-gs-btn', 'Cancel');
    cancelBtn.type = 'button';
    cancelBtn.addEventListener('click', () => callbacks.onCancel?.());

    const submitLabel = draft.mode === 'create' ? 'Create' : 'Overwrite';
    const submitBtn = el('button', 'st-gs-btn st-gs-btn-primary', submitLabel);
    submitBtn.type = 'button';
    submitBtn.disabled =
      Boolean(draft.isSubmitting) ||
      (draft.mode === 'overwrite' && !draft.selectedTargetId);
    submitBtn.addEventListener('click', () => {
      if (draft.mode === 'create') {
        const err = validateCreate();
        if (err) {
          draft.errorMessage = err;
          render();
          return;
        }
        draft.errorMessage = null;
        callbacks.onCreate?.(clonePublishState(draft));
      } else if (draft.selectedTargetId) {
        draft.errorMessage = null;
        callbacks.onOverwrite?.(clonePublishState(draft), draft.selectedTargetId);
      }
    });

    actions.appendChild(cancelBtn);
    actions.appendChild(submitBtn);
    footer.appendChild(actions);
    root.appendChild(footer);

    container.appendChild(root);
  };

  render();

  return {
    destroy: () => {
      container.replaceChildren();
    },
  };
}
